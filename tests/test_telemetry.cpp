#include <doctest/doctest.h>

#include <string>

#include "common/port_hooks.h"
#include "platform/telemetry.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

using namespace ac04;
using namespace ac04::platform;

namespace {

port::TelemetrySample Level(u32 vblank, float speed_mps) {
    port::TelemetrySample s;
    s.valid = s.alive = s.in_control = true;
    s.scene = 2;
    s.sub = 0xB;
    s.vblank = vblank;
    s.vel_mps[2] = speed_mps;
    s.speed_kmh = speed_mps * 3.6f;
    s.hp = s.hp_max = 100;
    return s;
}

bool Has(const std::string& json, const std::string& kv) { return json.find(kv) != std::string::npos; }

}  // namespace

TEST_CASE("telemetry: config file") {
    std::vector<std::string> w;
    TelemetryConfig c = ParseTelemetryConfig("", &w);
    CHECK(c.enabled);
    CHECK(c.host == "127.0.0.1");
    CHECK(c.port == 20404);
    CHECK_FALSE(c.simshaker);
    c = ParseTelemetryConfig("; comment\nenabled = 0\nport=20777 # F1\npulse_ms = 200\nsimshaker = on\nbogus = 1\nport = 99999\n", &w);
    CHECK_FALSE(c.enabled);
    CHECK(c.port == 20777);
    CHECK(c.pulse_ms == 200);
    CHECK(c.simshaker);
    CHECK(w.size() == 2);  // unknown key, bad port
}

TEST_CASE("telemetry: level flight is 1 g, a pull-up adds load") {
    TelemetryProcessor tp;
    port::TelemetryEvents ev;
    TelemetryFrame f = tp.Update(Level(100, 200.0f), ev, 0, 0, 0);
    CHECK(f.running);
    CHECK(f.g_load == doctest::Approx(1.0f));
    for (u32 t = 101; t < 110; ++t) f = tp.Update(Level(t, 200.0f), ev, 0, 0, 0);
    CHECK(f.g_load == doctest::Approx(1.0f).epsilon(0.01));
    // Turning the velocity upward by 4 g of centripetal acceleration: 5 g felt.
    port::TelemetrySample s = Level(110, 200.0f);
    float vy = 0.0f;
    for (u32 t = 110; t < 140; ++t) {
        vy += 4.0f * 9.80665f / 60.0f;
        s = Level(t, 200.0f);
        s.vel_mps[1] = vy;
        f = tp.Update(s, ev, 0, 0, 0);
    }
    CHECK(f.g_load == doctest::Approx(5.0f).epsilon(0.05));
    // Free fall: 0 g.
    for (u32 t = 140; t < 170; ++t) {
        vy -= 9.80665f / 60.0f;
        s = Level(t, 0.0f);
        s.vel_mps[1] = vy;
        f = tp.Update(s, ev, 0, 0, 0);
    }
    CHECK(f.g_total == doctest::Approx(0.0f).epsilon(0.02));
}

TEST_CASE("telemetry: events become counters and pulses") {
    TelemetryProcessor tp(100);  // 6 ticks
    port::TelemetryEvents ev;
    TelemetryFrame f = tp.Update(Level(1, 150.0f), ev, 0, 0, 0);
    CHECK_FALSE(f.missile_pulse);
    ev.missiles[0] = 1;
    ev.hits[0] = 1;
    ev.last_hit_damage[0] = 40;
    ev.last_hit_flags[0] = 2;
    f = tp.Update(Level(2, 150.0f), ev, 0, 0, 0);
    CHECK(f.missile_pulse);
    CHECK(f.missiles == 1);
    CHECK(f.hit_pulse);
    CHECK(f.hit_damage == 40);
    CHECK(f.hit_intensity == doctest::Approx(0.8f));
    for (u32 t = 3; t < 8; ++t) f = tp.Update(Level(t, 150.0f), ev, 0, 0, 0);
    CHECK(f.missile_pulse);  // 6th tick of the pulse
    f = tp.Update(Level(8, 150.0f), ev, 0, 0, 0);
    CHECK_FALSE(f.missile_pulse);
    CHECK_FALSE(f.hit_pulse);
    CHECK(f.hit_damage == 0);
    CHECK(f.hits == 1);
    // Player 2's counters do not show up for player 1.
    ev.bombs[1] = 3;
    f = tp.Update(Level(9, 150.0f), ev, 0, 0, 0);
    CHECK_FALSE(f.bomb_pulse);
}

TEST_CASE("telemetry: hooks classify specials and hits") {
    port::TelemetryEvents& t = port::Telemetry();
    const port::TelemetryEvents before = t;
    port::TelemetryNoteSpecial(0, 1);   // bomb
    port::TelemetryNoteSpecial(0, 10);  // air-to-air missile
    CHECK(t.specials[0] == before.specials[0] + 2);
    CHECK(t.bombs[0] == before.bombs[0] + 1);
    port::TelemetryNoteDamageStep(0, 0, 100, 100);  // nothing
    CHECK(t.hits[0] == before.hits[0]);
    port::TelemetryNoteDamageStep(0, 0x01, 9999, 9999);  // invulnerable, still a hit
    port::TelemetryNoteDamageStep(0, 0x02, 100, 60);
    CHECK(t.hits[0] == before.hits[0] + 2);
    CHECK(t.last_hit_damage[0] == 40);
    port::TelemetryNoteDamageStep(5, 0x02, 100, 60);  // not a player: ignored
    CHECK(t.hits[0] == before.hits[0] + 2);
}

TEST_CASE("telemetry: JSON and SimShaker packets") {
    TelemetryProcessor tp;
    port::TelemetryEvents ev;
    port::TelemetrySample s = Level(5, 100.0f);
    s.afterburner_on = true;
    s.afterburner = 1.0f;
    s.stall_warning = true;
    s.special_id = 1;
    s.specials_left = 4;
    s.gun_ammo = 500;
    const TelemetryFrame f = tp.Update(s, ev, 0, 1, 200);
    const std::string j = FormatTelemetryJson(f);
    CHECK(j.front() == '{');
    CHECK(j.back() == '}');
    CHECK(Has(j, "\"Running\":1,"));
    CHECK(Has(j, "\"AfterburnerOn\":1,"));
    CHECK(Has(j, "\"SpeedKmh\":360.000,"));
    CHECK(Has(j, "\"RumbleLarge\":200}"));
    const std::string ss = FormatSimShakerJson(f, 12.5);
    CHECK(Has(ss, "\"name\":\"F-15C\""));
    CHECK(Has(ss, "\"cannonShells\":\"500\""));
    CHECK(Has(ss, "\"payload\":\"4470*0~4590*4\""));
    CHECK(Has(ss, "\"aoa\":\"18.00\""));
    TelemetryFrame idle;
    CHECK(FormatSimShakerJson(idle, 0.0).empty());
}

TEST_CASE("telemetry: UDP loopback") {
#ifdef _WIN32
    WSADATA d;
    WSAStartup(MAKEWORD(2, 2), &d);
    const SOCKET rx = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
#else
    const int rx = socket(AF_INET, SOCK_DGRAM, 0);
#endif
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = 0;
    REQUIRE(bind(rx, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0);
#ifdef _WIN32
    int len = sizeof a;
#else
    socklen_t len = sizeof a;
#endif
    REQUIRE(getsockname(rx, reinterpret_cast<sockaddr*>(&a), &len) == 0);
    const uint16_t port = ntohs(a.sin_port);

    TelemetrySender tx;
    std::string err;
    REQUIRE(tx.Open("127.0.0.1", port, err));
    REQUIRE(tx.Send("{\"Seq\":1}"));
#ifdef _WIN32
    DWORD tmo = 2000;
    setsockopt(rx, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tmo), sizeof tmo);
#else
    timeval tmo{2, 0};
    setsockopt(rx, SOL_SOCKET, SO_RCVTIMEO, &tmo, sizeof tmo);
#endif
    char buf[256] = {};
    const int n = static_cast<int>(recv(rx, buf, sizeof buf - 1, 0));
    CHECK(std::string(buf, n > 0 ? static_cast<size_t>(n) : 0) == "{\"Seq\":1}");
    CHECK_FALSE(tx.Open("not-an-ip", port, err));
#ifdef _WIN32
    closesocket(rx);
#else
    close(rx);
#endif
}
