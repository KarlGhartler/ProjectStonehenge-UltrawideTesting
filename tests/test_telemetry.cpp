#include <doctest/doctest.h>

#include <chrono>
#include <string>
#include <thread>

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

TEST_CASE("telemetry: AC4 aircraft table and DCS names") {
    CHECK(std::string(Ac4AircraftName(4)) == "F-14A");
    CHECK(std::string(Ac4AircraftName(18)) == "SU-37");  // Yellow 13's type code 0x12
    CHECK(std::string(Ac4AircraftName(21)) == "X-02");
    CHECK(std::string(Ac4AircraftName(-1)).empty());
    CHECK(std::string(Ac4AircraftName(24)).empty());
    CHECK(FindAc4Aircraft("F-14A") == 4);
    CHECK(FindAc4Aircraft("f14a") == 4);
    CHECK(FindAc4Aircraft("F/A-18C") == 8);
    CHECK(FindAc4Aircraft("fa-18c") == 8);
    CHECK(FindAc4Aircraft("MIR-2000") == 6);
    CHECK(FindAc4Aircraft("Tornado") == 7);
    CHECK(FindAc4Aircraft("F-15 ACTIVE") == 20);
    CHECK(FindAc4Aircraft("F-4E") == 2);
    CHECK(FindAc4Aircraft("23") == 23);
    CHECK(FindAc4Aircraft("Su-47") == 19);
    CHECK(FindAc4Aircraft("B-52") == -1);

    TelemetryConfig c;
    CHECK(c.DcsName(1) == "F-5E-3");
    CHECK(c.DcsName(2) == "F-4E-45MC");
    CHECK(c.DcsName(4) == "Su-33");   // swing wings: wing_sweep_dcs
    CHECK(c.DcsName(7) == "Su-33");
    CHECK(c.DcsName(21) == "F-15C");  // X-02: wingtips only, not swapped
    CHECK(c.DcsName(8) == "FA-18C_hornet");
    CHECK(c.DcsName(16) == "Su-27");
    CHECK(c.DcsName(-1) == "F-15C");
    CHECK(c.simshaker_exportcore);
    for (int i = 0; i < kAc4AircraftCount; ++i) CHECK_FALSE(c.DcsName(i).empty());

    std::vector<std::string> w;
    c = ParseTelemetryConfig("dcs.F-14A = F-14B\nDCS.su-37=Su-27\ndcs.17 = Su-33\ndcs.B-52 = B-52H\ndcs.F-16C =\nsimshaker_exportcore = 0\n", &w);
    CHECK(c.DcsName(4) == "F-14B");   // value keeps its case
    CHECK(c.DcsName(18) == "Su-27");
    CHECK(c.DcsName(17) == "Su-33");
    CHECK(c.DcsName(3) == "FA-18C_hornet");  // empty value: default kept
    CHECK_FALSE(c.simshaker_exportcore);
    CHECK(w.size() == 2);  // unknown aircraft, empty value
}

TEST_CASE("telemetry: per-plane SimShaker fields") {
    CHECK(SimShakerProfileFor("F-15C") == SimShakerProfile::Fc3);
    CHECK(SimShakerProfileFor("Su-33") == SimShakerProfile::Fc3);
    CHECK(SimShakerProfileFor("FA-18C_hornet") == SimShakerProfile::EngineRpm);
    CHECK(SimShakerProfileFor("F-4E-45MC") == SimShakerProfile::EngineRpm);
    CHECK(SimShakerProfileFor("M-2000C") == SimShakerProfile::PanelShake);
    CHECK(SimShakerProfileFor("F-14B") == SimShakerProfile::F14);
    CHECK(SimShakerProfileFor("F-16C_50") == SimShakerProfile::Basic);

    TelemetryProcessor tp;
    port::TelemetryEvents ev;
    port::TelemetrySample s = Level(5, 200.0f);
    s.aircraft_id = 4;
    s.throttle = 1.0f;
    const TelemetryFrame f = tp.Update(s, ev, 0, 0, 0);
    CHECK(f.aircraft_id == 4);
    const std::string j = FormatTelemetryJson(f, "F-15C");
    CHECK(Has(j, "\"AircraftId\":4,"));
    CHECK(Has(j, "\"AircraftName\":\"F-14A\","));
    CHECK(Has(j, "\"DcsName\":\"F-15C\","));
    CHECK_FALSE(Has(FormatTelemetryJson(f), "DcsName"));

    const std::string fc3 = FormatSimShakerJson(f, 1.0, "Su-27");
    CHECK(Has(fc3, "{\"name\":\"Su-27\","));
    CHECK(Has(fc3, "\"mcpState\":"));
    CHECK(Has(fc3, "\"rpm\":\"100~100\""));
    const std::string hornet = FormatSimShakerJson(f, 1.0, "FA-18C_hornet");
    CHECK(Has(hornet, "\"rpm\":\"100~100\""));
    CHECK_FALSE(Has(hornet, "mcpState"));
    CHECK(Has(FormatSimShakerJson(f, 1.0, "F-5E-3"), "\"rpm\":\"100.00~100.00\""));
    const std::string mirage = FormatSimShakerJson(f, 1.0, "M-2000C");
    CHECK(Has(mirage, "\"panelShake\":\"0.00~0.00~0.00\""));
    CHECK_FALSE(Has(mirage, "\"rpm\""));
    CHECK(Has(FormatSimShakerJson(f, 1.0, "F-14B"), "\"additionalData\":\"\""));
    const std::string viper = FormatSimShakerJson(f, 1.0, "F-16C_50");
    CHECK_FALSE(Has(viper, "\"rpm\""));
    CHECK(Has(viper, "\"cannonShells\""));
    CHECK(Has(FormatSimShakerJson(f, 1.0, "Odd\"Name"), "\"name\":\"Odd\\\"Name\""));
}

TEST_CASE("telemetry: export-core subscribe parsing and argument values") {
    std::vector<std::string> k;
    CHECK(ParseExportCoreSubscribe("{\"action\":\"subscribe\",\"keys\":[\"c13\",\"e28\"]}", k));
    REQUIRE(k.size() == 2);
    CHECK(k[0] == "c13");
    CHECK(k[1] == "e28");
    CHECK(ParseExportCoreSubscribe("{\"keys\": [], \"action\": \"subscribe\"}", k));
    CHECK(k.empty());
    CHECK_FALSE(ParseExportCoreSubscribe("{\"msg_type\":\"hello\"}", k));
    TelemetryFrame f;
    f.afterburner = 0.75f;
    f.air_brake = 1.0f;
    CHECK(ExportCoreArgValue("e28", f) == doctest::Approx(0.75f));
    CHECK(ExportCoreArgValue("e21", f) == doctest::Approx(1.0f));
    CHECK(ExportCoreArgValue("c615", f) == 0.0f);
}

TEST_CASE("telemetry: export-core TCP stand-in") {
    ExportCoreServer srv;
    std::string err;
    // A high loopback port pair so a running DCS (12842) does not matter.
    uint16_t tcp = 0;
    for (uint16_t p = 41842; p < 41900 && tcp == 0; p += 2)
        if (srv.Open(p, static_cast<uint16_t>(p + 1), err)) tcp = p;
    REQUIRE(tcp != 0);
#ifdef _WIN32
    const SOCKET c = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    DWORD tmo = 2000;
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tmo), sizeof tmo);
#else
    const int c = socket(AF_INET, SOCK_STREAM, 0);
    timeval tmo{2, 0};
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tmo, sizeof tmo);
#endif
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons(tcp);
    REQUIRE(connect(c, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0);
    TelemetryFrame f;
    f.afterburner = 1.0f;
    std::string got;
    auto pump = [&](const std::string& type, bool data) {
        srv.Poll(type, f, data);
        char buf[2048];
        const int n = static_cast<int>(recv(c, buf, sizeof buf, 0));
        if (n > 0) got.append(buf, static_cast<size_t>(n));
    };
    // The connection can reach the listen queue a moment after connect() returns.
    for (int i = 0; i < 200 && srv.Clients() == 0; ++i) {
        srv.Poll("F-15C", f, false);
        if (srv.Clients() == 0) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    pump("F-15C", false);  // new_unit (sent on accept)
    CHECK(srv.Clients() == 1);
    CHECK(Has(got, "{\"msg_type\":\"new_unit\",\"type\":\"F-15C\"}\n"));
    const std::string sub = "{\"action\":\"subscribe\",\"keys\":[\"e28\",\"c42\"]}\n";
    send(c, sub.c_str(), static_cast<int>(sub.size()), 0);
    got.clear();
    for (int i = 0; i < 20 && !Has(got, "newdata"); ++i) pump("F-15C", true);
    CHECK(Has(got, "\"_UNITTYPE\":\"F-15C\""));
    CHECK(Has(got, "\"e28\":1"));
    CHECK(Has(got, "\"c42\":0"));
    const std::vector<std::string> ks = srv.TakeNewSubscriptions();
    CHECK(ks.size() == 2);
    got.clear();
    pump("Su-27", false);  // plane change
    CHECK(Has(got, "\"type\":\"Su-27\""));
#ifdef _WIN32
    closesocket(c);
#else
    close(c);
#endif
    srv.Close();
    CHECK_FALSE(srv.IsOpen());
}

TEST_CASE("telemetry: wing sweep") {
    std::vector<std::string> w;
    TelemetryConfig c = ParseTelemetryConfig("wing_sweep_dcs = none\n", &w);
    CHECK(w.empty());
    CHECK(c.DcsName(4) == "F-15C");
    CHECK(c.DcsName(7) == "F-15ESE");
    c = ParseTelemetryConfig("wing_sweep_dcs = MiG-29A\ndcs.TND-IDS = F-15ESE\n", &w);
    CHECK(c.DcsName(4) == "MiG-29A");
    CHECK(c.DcsName(7) == "F-15ESE");  // an explicit dcs.* line wins
    CHECK(port::TelemetryHasWingSweep(4));
    CHECK(port::TelemetryHasWingSweep(21));
    CHECK_FALSE(port::TelemetryHasWingSweep(9));

    TelemetryProcessor tp(100);  // 6 ticks
    port::TelemetryEvents ev;
    port::TelemetrySample s = Level(1, 150.0f);
    s.aircraft_id = 4;
    s.has_wing_sweep = true;
    TelemetryFrame f = tp.Update(s, ev, 0, 0, 0);
    CHECK(f.has_wing_sweep);
    CHECK_FALSE(f.wing_moving);
    // Sweeping back at the game's rate (node 0.01 per tick = 0.02 of the 0..1 sweep).
    for (u32 t = 2; t <= 11; ++t) {
        s = Level(t, 150.0f);
        s.aircraft_id = 4;
        s.has_wing_sweep = true;
        s.wing_sweep = 0.02f * static_cast<float>(t - 1);
        f = tp.Update(s, ev, 0, 0, 0);
    }
    CHECK(f.wing_moving);
    CHECK(f.wing_sweep == doctest::Approx(0.2f));
    CHECK(f.wing_sweep_rate == doctest::Approx(1.2f));
    const std::string j = FormatTelemetryJson(f);
    CHECK(Has(j, "\"HasWingSweep\":1,"));
    CHECK(Has(j, "\"WingSweep\":0.200,"));
    CHECK(Has(j, "\"WingMoving\":1,"));
    CHECK(Has(FormatSimShakerJson(f, 1.0, "Su-33"), "\"dcsWings\":\"0.200\""));
    CHECK(Has(FormatSimShakerJson(f, 1.0, "F-5E-3_FC"), "\"dcsWings\":\"0.000\""));
    // Held: WingMoving stays 1 for the pulse, then drops.
    for (u32 t = 12; t < 18; ++t) {
        s = Level(t, 150.0f);
        s.aircraft_id = 4;
        s.has_wing_sweep = true;
        s.wing_sweep = 0.2f;
        f = tp.Update(s, ev, 0, 0, 0);
    }
    CHECK_FALSE(f.wing_moving);
    CHECK(f.wing_sweep_rate == 0.0f);
}
