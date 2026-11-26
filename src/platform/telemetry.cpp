// Telemetry over UDP (docs/port/telemetry.md).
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
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>

namespace ac04::platform {
namespace {

constexpr float kG = 9.80665f;
constexpr float kRadToDeg = 57.2957795f;
constexpr float kTickHz = 60.0f;  // the game's rates are per 1/60 s

std::string Trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

bool ParseBool(const std::string& v, bool& out) {
    std::string l = v;
    std::transform(l.begin(), l.end(), l.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (l == "1" || l == "true" || l == "on" || l == "yes") return out = true, true;
    if (l == "0" || l == "false" || l == "off" || l == "no") return out = false, true;
    return false;
}

bool ParseInt(const std::string& v, long lo, long hi, long& out) {
    char* end = nullptr;
    const long n = std::strtol(v.c_str(), &end, 10);
    if (end == v.c_str() || *end != '\0' || n < lo || n > hi) return false;
    out = n;
    return true;
}

float WrapPi(float a) {
    while (a > 3.14159265f) a -= 6.2831853f;
    while (a < -3.14159265f) a += 6.2831853f;
    return a;
}

float Clamp(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

void Append(std::string& s, const char* key, float v) {
    char b[64];
    if (!std::isfinite(v)) v = 0.0f;
    std::snprintf(b, sizeof b, "\"%s\":%.3f,", key, static_cast<double>(v));
    s += b;
}
void Append(std::string& s, const char* key, uint32_t v) {
    char b[64];
    std::snprintf(b, sizeof b, "\"%s\":%u,", key, v);
    s += b;
}
void Append(std::string& s, const char* key, int32_t v) {
    char b[64];
    std::snprintf(b, sizeof b, "\"%s\":%d,", key, v);
    s += b;
}
void Append(std::string& s, const char* key, bool v) { Append(s, key, static_cast<uint32_t>(v ? 1 : 0)); }

void AppendStr(std::string& s, const char* key, const char* v) {
    s += '"';
    s += key;
    s += "\":\"";
    s += v;
    s += "\",";
}
void AppendStr(std::string& s, const char* key, float v, int decimals = 2) {
    char b[48];
    if (!std::isfinite(v)) v = 0.0f;
    std::snprintf(b, sizeof b, "%.*f", decimals, static_cast<double>(v));
    AppendStr(s, key, b);
}

}  // namespace

TelemetryConfig ParseTelemetryConfig(const std::string& text, std::vector<std::string>* warnings) {
    TelemetryConfig c;
    std::istringstream in(text);
    std::string line;
    int n = 0;
    auto warn = [&](const std::string& w) {
        if (warnings) warnings->push_back("telemetry.ini line " + std::to_string(n) + ": " + w);
    };
    while (std::getline(in, line)) {
        ++n;
        const size_t hash = line.find_first_of("#;");
        if (hash != std::string::npos) line.erase(hash);
        line = Trim(line);
        if (line.empty()) continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) {
            warn("no '='");
            continue;
        }
        std::string key = Trim(line.substr(0, eq));
        const std::string val = Trim(line.substr(eq + 1));
        std::transform(key.begin(), key.end(), key.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        long num = 0;
        bool ok = true;
        if (key == "enabled") ok = ParseBool(val, c.enabled);
        else if (key == "host") ok = !val.empty() && (c.host = val, true);
        else if (key == "port") ok = ParseInt(val, 1, 65535, num) && (c.port = static_cast<uint16_t>(num), true);
        else if (key == "pulse_ms") ok = ParseInt(val, 16, 2000, num) && (c.pulse_ms = static_cast<int>(num), true);
        else if (key == "simshaker") ok = ParseBool(val, c.simshaker);
        else if (key == "simshaker_host") ok = !val.empty() && (c.simshaker_host = val, true);
        else if (key == "simshaker_port")
            ok = ParseInt(val, 1, 65535, num) && (c.simshaker_port = static_cast<uint16_t>(num), true);
        else {
            warn("unknown key '" + key + "'");
            continue;
        }
        if (!ok) warn("bad value for '" + key + "', default kept");
    }
    return c;
}

bool LoadTelemetryConfig(const std::filesystem::path& file, TelemetryConfig& out, std::vector<std::string>* warnings) {
    out = TelemetryConfig{};
    std::ifstream f(file, std::ios::binary);
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ParseTelemetryConfig(ss.str(), warnings);
    return true;
}

void TelemetryProcessor::SetPulseMs(int ms) {
    ms = std::clamp(ms, 16, 2000);
    pulse_ticks_ = std::max(1, static_cast<int>(std::lround(ms * kTickHz / 1000.0f)));
}

TelemetryFrame TelemetryProcessor::Update(const port::TelemetrySample& s, const port::TelemetryEvents& ev, int player,
                                          uint32_t rumble_small, uint32_t rumble_large) {
    TelemetryFrame f;
    f.seq = ++seq_;
    f.tick = s.vblank;
    f.scene = s.scene;
    f.sub = s.sub;
    f.paused = s.paused;
    f.demo = s.demo;
    f.replay = s.replay;
    f.rumble_small = rumble_small;
    f.rumble_large = rumble_large;

    // Event counters: deltas since the last frame start pulses (wrap-safe u32 arithmetic).
    const size_t p = static_cast<size_t>(player & 1);
    const uint32_t gun = ev.gun_rounds[p], mis = ev.missiles[p], bmb = ev.bombs[p], spc = ev.specials[p],
                   hit = ev.hits[p];
    if (have_counts_) {
        if (gun != prev_gun_) gun_round_left_ = 2;
        if (mis != prev_missiles_) missile_left_ = pulse_ticks_;
        if (bmb != prev_bombs_) bomb_left_ = pulse_ticks_;
        if (spc != prev_specials_) special_left_ = pulse_ticks_;
        if (hit != prev_hits_) {
            hit_left_ = pulse_ticks_;
            hit_damage_ = ev.last_hit_damage[p];
            hit_flags_ = ev.last_hit_flags[p];
            hit_intensity_ = (hit_flags_ & 0xC0u) != 0 ? 1.0f : Clamp(static_cast<float>(hit_damage_) / 50.0f, 0.2f, 1.0f);
        }
    }
    have_counts_ = true;
    prev_gun_ = gun;
    prev_missiles_ = mis;
    prev_bombs_ = bmb;
    prev_specials_ = spc;
    prev_hits_ = hit;
    f.gun_rounds = gun;
    f.missiles = mis;
    f.bombs = bmb;
    f.specials = spc;
    f.hits = hit;

    if (!s.valid) {
        have_prev_ = false;
        g_load_ = g_total_ = 1.0f;
        gun_round_left_ = missile_left_ = bomb_left_ = special_left_ = hit_left_ = 0;
        return f;
    }

    f.running = s.alive && !s.replay;
    f.in_control = s.in_control && s.alive;
    f.speed_kmh = s.speed_kmh;
    f.altitude_m = s.altitude_m;
    f.vertical_speed_mps = s.vel_mps[1];
    f.tas_mps = std::sqrt(s.vel_mps[0] * s.vel_mps[0] + s.vel_mps[1] * s.vel_mps[1] + s.vel_mps[2] * s.vel_mps[2]);
    f.throttle = s.throttle;
    f.afterburner = s.afterburner;
    f.afterburner_on = s.afterburner_on;
    f.air_brake = s.air_brake;
    f.stall_warning = s.stall_warning;
    f.stall = s.stall;
    f.pitch_deg = s.pitch * kRadToDeg;
    f.yaw_deg = s.yaw * kRadToDeg;
    f.roll_deg = s.roll * kRadToDeg;
    f.hp = s.hp;
    f.hp_max = s.hp_max;
    f.damage_pct = s.hp_max > 0 ? Clamp(static_cast<float>(s.hp_max - s.hp) * 100.0f / static_cast<float>(s.hp_max), 0.0f, 100.0f) : 0.0f;
    f.special_id = s.special_id;
    f.gun_ammo = s.gun_ammo;
    f.missiles_left = s.missiles_left;
    f.specials_left = s.specials_left;
    f.missile_alert = s.missile_alert;
    f.locked_on = s.locked_on;
    f.view = s.view;

    // G-load from the change of the world velocity over one tick, plus gravity (y up): the felt
    // (proper) acceleration. Across the flight path = normal load factor. A paused tick, a jump of
    // the frame counter or an implausible step (bounce, respawn) keeps the last values.
    const bool step = have_prev_ && !s.paused && s.vblank == prev_.vblank + 1;
    if (step) {
        float a[3];
        for (int i = 0; i < 3; ++i) a[i] = (s.vel_mps[i] - prev_.vel_mps[i]) * kTickHz;
        a[1] += kG;
        const float amag = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
        if (amag < 30.0f * kG) {
            float along = 0.0f;
            if (f.tas_mps > 1.0f) {
                along = (a[0] * s.vel_mps[0] + a[1] * s.vel_mps[1] + a[2] * s.vel_mps[2]) / f.tas_mps;
            }
            const float perp = std::sqrt(std::max(0.0f, amag * amag - along * along));
            // Light smoothing: the arcade model's velocity steps are not perfectly even.
            g_load_ += 0.5f * (perp / kG - g_load_);
            g_total_ += 0.5f * (amag / kG - g_total_);
            f.accel_fwd_g = along / kG;
        }
        const float r[3] = {WrapPi(s.pitch - prev_.pitch), WrapPi(s.yaw - prev_.yaw), WrapPi(s.roll - prev_.roll)};
        for (int i = 0; i < 3; ++i) rates_[i] = r[i] * kTickHz * kRadToDeg;
    } else if (!have_prev_) {
        g_load_ = g_total_ = 1.0f;
        rates_[0] = rates_[1] = rates_[2] = 0.0f;
    }
    f.g_load = Clamp(g_load_, 0.0f, 15.0f);
    f.g_total = Clamp(g_total_, 0.0f, 15.0f);
    f.pitch_rate = rates_[0];
    f.yaw_rate = rates_[1];
    f.roll_rate = rates_[2];
    prev_ = s;
    have_prev_ = true;

    // Pulses run on game ticks (frozen while paused).
    f.gun_firing = s.gun_firing || gun_round_left_ > 0;
    f.gun_round_pulse = gun_round_left_ > 0;
    f.missile_pulse = missile_left_ > 0;
    f.bomb_pulse = bomb_left_ > 0;
    f.special_pulse = special_left_ > 0;
    f.hit_pulse = hit_left_ > 0;
    if (f.hit_pulse) {
        f.hit_damage = hit_damage_;
        f.hit_intensity = hit_intensity_;
        f.hit_flags = hit_flags_;
    }
    if (!s.paused) {
        for (int* t : {&gun_round_left_, &missile_left_, &bomb_left_, &special_left_, &hit_left_})
            if (*t > 0) --*t;
    }
    return f;
}

std::string FormatTelemetryJson(const TelemetryFrame& f) {
    std::string s;
    s.reserve(1100);
    s += "{\"Game\":\"AC04\",";
    Append(s, "Seq", f.seq);
    Append(s, "Tick", f.tick);
    Append(s, "Running", f.running);
    Append(s, "Paused", f.paused);
    Append(s, "InControl", f.in_control);
    Append(s, "Demo", f.demo);
    Append(s, "Replay", f.replay);
    Append(s, "Scene", static_cast<uint32_t>(f.scene));
    Append(s, "Sub", static_cast<uint32_t>(f.sub));
    Append(s, "SpeedKmh", f.speed_kmh);
    Append(s, "AltitudeM", f.altitude_m);
    Append(s, "VerticalSpeedMps", f.vertical_speed_mps);
    Append(s, "Throttle", f.throttle);
    Append(s, "Afterburner", f.afterburner);
    Append(s, "AfterburnerOn", f.afterburner_on);
    Append(s, "AirBrake", f.air_brake);
    Append(s, "StallWarning", f.stall_warning);
    Append(s, "Stall", f.stall);
    Append(s, "GLoad", f.g_load);
    Append(s, "GTotal", f.g_total);
    Append(s, "Pitch", f.pitch_deg);
    Append(s, "Yaw", f.yaw_deg);
    Append(s, "Roll", f.roll_deg);
    Append(s, "PitchRate", f.pitch_rate);
    Append(s, "YawRate", f.yaw_rate);
    Append(s, "RollRate", f.roll_rate);
    Append(s, "Hp", f.hp);
    Append(s, "HpMax", f.hp_max);
    Append(s, "DamagePct", f.damage_pct);
    Append(s, "GunFiring", f.gun_firing);
    Append(s, "GunRoundPulse", f.gun_round_pulse);
    Append(s, "GunRounds", f.gun_rounds);
    Append(s, "GunAmmo", f.gun_ammo);
    Append(s, "MissilePulse", f.missile_pulse);
    Append(s, "Missiles", f.missiles);
    Append(s, "MissilesLeft", f.missiles_left);
    Append(s, "BombPulse", f.bomb_pulse);
    Append(s, "Bombs", f.bombs);
    Append(s, "SpecialPulse", f.special_pulse);
    Append(s, "Specials", f.specials);
    Append(s, "SpecialsLeft", f.specials_left);
    Append(s, "SpecialId", f.special_id);
    Append(s, "HitPulse", f.hit_pulse);
    Append(s, "Hits", f.hits);
    Append(s, "HitDamage", f.hit_damage);
    Append(s, "HitIntensity", f.hit_intensity);
    Append(s, "HitFlags", f.hit_flags);
    Append(s, "MissileAlert", f.missile_alert);
    Append(s, "LockedOn", f.locked_on);
    Append(s, "View", f.view);
    Append(s, "RumbleSmall", f.rumble_small);
    Append(s, "RumbleLarge", f.rumble_large);
    s.back() = '}';
    return s;
}

std::string FormatSimShakerJson(const TelemetryFrame& f, double model_time) {
    if (!f.running) return {};
    constexpr float kDegToRad = 1.0f / kRadToDeg;
    std::string s;
    s.reserve(900);
    s += '{';
    AppendStr(s, "name", "F-15C");
    AppendStr(s, "modelTime", static_cast<float>(model_time));
    AppendStr(s, "asl", f.altitude_m);
    AppendStr(s, "agl", f.altitude_m);
    AppendStr(s, "pitch", f.pitch_deg * kDegToRad);
    AppendStr(s, "bank", f.roll_deg * kDegToRad);
    AppendStr(s, "yaw", f.yaw_deg * kDegToRad);
    // No angle of attack in the arcade model: the stall state drives it (SimShaker's buffet
    // starts around 17-22 degrees), a hard turn adds a little.
    const float aoa = f.stall_warning ? 18.0f + 6.0f * f.stall : Clamp(2.0f + 1.5f * (f.g_load - 1.0f), 0.0f, 14.0f);
    AppendStr(s, "aoa", aoa);
    AppendStr(s, "ias", f.tas_mps);
    AppendStr(s, "machNumber", f.tas_mps / 340.3f);
    char b[160];
    // DCS LoGetAccelerationUnits: body axes x forward, y up, z right, in g (1 in level flight).
    std::snprintf(b, sizeof b, "%.2f~%.2f~%.2f", static_cast<double>(f.accel_fwd_g), static_cast<double>(f.g_load), 0.0);
    AppendStr(s, "acceleration", b);
    std::snprintf(b, sizeof b, "%.2f~%.2f~%.2f", static_cast<double>(f.yaw_deg * kDegToRad),
                  static_cast<double>(f.pitch_deg * kDegToRad), static_cast<double>(f.roll_deg * kDegToRad));
    AppendStr(s, "myselfData", b);
    AppendStr(s, "velocityVectors", "0.00~0.00~0.00");
    AppendStr(s, "windVelocityVectors", "0.00~0.00~0.00");
    AppendStr(s, "tas", f.tas_mps);
    AppendStr(s, "flare", "0");
    AppendStr(s, "chaff", "0");
    std::snprintf(b, sizeof b, "%u", f.gun_ammo);
    AppendStr(s, "cannonShells", b);
    // Stations as "level1 level2 level3 level4 * count": station 1 the standard missiles
    // (wsType 4.4.7 air-to-air), station 2 the special weapon (4.5 bomb or 4.4.8 missile).
    const bool bomb = port::TelemetryIsBomb(f.special_id);
    std::snprintf(b, sizeof b, "4470*%u~%s*%u", f.missiles_left, bomb ? "4590" : "4480", f.specials_left);
    AppendStr(s, "payload", b);
    // Engine RPM in %: throttle 0..1 -> 65..100, afterburner adds up to 2 %.
    const float rpm = 65.0f + 35.0f * Clamp(f.throttle, 0.0f, 1.0f) + 2.0f * f.afterburner;
    std::snprintf(b, sizeof b, "%.0f~%.0f", static_cast<double>(rpm), static_cast<double>(rpm));
    AppendStr(s, "rpm", b);
    // MCP state (FC3 order): index 5 MasterWarning (damage or a fresh hit), 11 StallSignalization.
    std::string mcp;
    for (int i = 0; i < 26; ++i) {
        bool v = false;
        if (i == 5) v = f.hit_pulse || f.damage_pct >= 50.0f;
        if (i == 11) v = f.stall_warning;
        if (i) mcp += '~';
        mcp += v ? "true" : "false";
    }
    AppendStr(s, "mcpState", mcp.c_str());
    AppendStr(s, "dcsFlaps", "0");
    AppendStr(s, "dcsCanopy", "0");
    AppendStr(s, "dcsWings", "0");
    s.back() = '}';
    return s;
}

TelemetrySender::~TelemetrySender() { Close(); }

bool TelemetrySender::Open(const std::string& host, uint16_t port, std::string& error) {
    Close();
#ifdef _WIN32
    static bool wsa = false;
    if (!wsa) {
        WSADATA d;
        if (WSAStartup(MAKEWORD(2, 2), &d) != 0) {
            error = "WSAStartup failed";
            return false;
        }
        wsa = true;
    }
    const SOCKET sock = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock == INVALID_SOCKET) {
        error = "socket() failed";
        return false;
    }
    u_long nb = 1;
    ioctlsocket(sock, FIONBIO, &nb);
    BOOL bc = TRUE;
    setsockopt(sock, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&bc), sizeof bc);
    socket_ = static_cast<uintptr_t>(sock);
#else
    const int sock = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0) {
        error = "socket() failed";
        return false;
    }
    fcntl(sock, F_SETFL, fcntl(sock, F_GETFL, 0) | O_NONBLOCK);
    int bc = 1;
    setsockopt(sock, SOL_SOCKET, SO_BROADCAST, &bc, sizeof bc);
    socket_ = static_cast<uintptr_t>(sock);
#endif
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    if (inet_pton(AF_INET, host.c_str(), &a.sin_addr) != 1) {
        error = "host must be an IPv4 address: " + host;
        open_ = true;  // so Close() releases the socket
        Close();
        return false;
    }
    static_assert(sizeof(a) <= sizeof(addr_), "sockaddr_in size");
    std::memcpy(addr_, &a, sizeof a);
    open_ = true;
    return true;
}

bool TelemetrySender::Send(const std::string& payload) {
    if (!open_ || payload.empty()) return false;
    sockaddr_in a;
    std::memcpy(&a, addr_, sizeof a);
#ifdef _WIN32
    const int r = ::sendto(static_cast<SOCKET>(socket_), payload.data(), static_cast<int>(payload.size()), 0,
                           reinterpret_cast<const sockaddr*>(&a), sizeof a);
#else
    const auto r = ::sendto(static_cast<int>(socket_), payload.data(), payload.size(), 0,
                            reinterpret_cast<const sockaddr*>(&a), sizeof a);
#endif
    if (r < 0) {
        ++failed_;
        return false;
    }
    ++sent_;
    return true;
}

void TelemetrySender::Close() {
    if (!open_) return;
#ifdef _WIN32
    closesocket(static_cast<SOCKET>(socket_));
#else
    ::close(static_cast<int>(socket_));
#endif
    open_ = false;
    socket_ = 0;
}

}  // namespace ac04::platform
