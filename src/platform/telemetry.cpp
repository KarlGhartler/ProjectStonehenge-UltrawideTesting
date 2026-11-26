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
#include <cerrno>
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

void AppendEscaped(std::string& s, const char* v) {
    for (const char* c = v; *c; ++c) {
        const unsigned char ch = static_cast<unsigned char>(*c);
        if (ch == '"' || ch == '\\') {
            s += '\\';
            s += *c;
        } else if (ch >= 0x20) {
            s += *c;
        }
    }
}

void AppendStr(std::string& s, const char* key, const char* v) {
    s += '"';
    s += key;
    s += "\":\"";
    AppendEscaped(s, v);
    s += "\",";
}
void AppendStr(std::string& s, const char* key, float v, int decimals = 2) {
    char b[48];
    if (!std::isfinite(v)) v = 0.0f;
    std::snprintf(b, sizeof b, "%.*f", decimals, static_cast<double>(v));
    AppendStr(s, key, b);
}

std::string Normalise(const std::string& k) {
    std::string n;
    for (unsigned char c : k)
        if (std::isalnum(c)) n += static_cast<char>(std::toupper(c));
    return n;
}

}  // namespace

// Defaults: the DCS type SimShaker handles best for each AC4 aircraft (docs/port/telemetry.md,
// "Per-plane effects"). Exact modules where DCS has the type and SimShaker.lua feeds it from the
// export data alone; otherwise the nearest Flaming Cliffs type (whose effects need nothing but the
// export data), never a module whose effects need cockpit arguments AC4 cannot supply.
const std::array<Ac4Aircraft, kAc4AircraftCount> kAc4Aircraft = {{
    {"ZERO", "ZERO", "F-15C"},            // 0: not selectable
    {"F-5E", "F-5E", "F-5E-3"},
    {"F-4E", "F-4E", "F-4E-45MC"},
    {"F16C", "F-16C", "FA-18C_hornet"},   // DCS F-16C_50: SimShaker reads its engine from cockpit args
    {"F14A", "F-14A", "F-15C"},           // DCS F-14: SimShaker reads it from Heatblur's own values
    {"A10A", "A-10A", "A-10A"},
    {"MR2K", "MIR-2000", "M-2000C"},
    {"TNDI", "TND-IDS", "F-15ESE"},
    {"FA18", "F/A-18C", "FA-18C_hornet"},
    {"F15C", "F-15C", "F-15C"},
    {"MG29", "MIG-29A", "MiG-29A"},
    {"F15E", "F-15E", "F-15ESE"},
    {"F117", "F-117A", "FA-18C_hornet"},
    {"EF2K", "EF-2000", "MiG-29S"},
    {"RM01", "R-M01", "M-2000C"},
    {"F-2A", "F-2A", "FA-18C_hornet"},
    {"SU35", "SU-35", "Su-27"},
    {"F22A", "F-22A", "F-15C"},
    {"SU37", "SU-37", "Su-33"},
    {"S37A", "S-37A", "J-11A"},
    {"ACTV", "F-15 ACTIVE", "F-15C"},
    {"X-02", "X-02", "F-15C"},
    {"SOLV", "SOLV", "F-15C"},            // 22: not selectable
    {"F04T", "F-4E", "F-4E-45MC"},        // 23: the opening sequence's F-4E
}};

const char* Ac4AircraftName(int id) {
    return id >= 0 && id < kAc4AircraftCount ? kAc4Aircraft[static_cast<size_t>(id)].name : "";
}

int FindAc4Aircraft(const std::string& key) {
    const std::string k = Normalise(key);
    if (k.empty()) return -1;
    long n = 0;
    if (ParseInt(k, 0, kAc4AircraftCount - 1, n)) return static_cast<int>(n);
    for (int i = 0; i < kAc4AircraftCount; ++i) {
        const Ac4Aircraft& a = kAc4Aircraft[static_cast<size_t>(i)];
        if (i == 23) continue;  // "F-4E" is aircraft 2; 23 only by number
        if (k == Normalise(a.code) || k == Normalise(a.name)) return i;
    }
    // Common spellings.
    static const struct { const char* alias; int id; } kAliases[] = {
        {"MIRAGE2000", 6}, {"M2000", 6},   {"TORNADO", 7}, {"TNDIDS", 7}, {"FA18", 8},     {"F18", 8},
        {"F18C", 8},       {"MIG29", 10},  {"F117", 12},   {"TYPHOON", 13}, {"RAFALE", 14}, {"RAFALEM", 14},
        {"SU47", 19},      {"F15ACTV", 20}, {"F15ACTIVE", 20}, {"X02", 21}, {"F2", 15},      {"SU35", 16},
    };
    for (const auto& a : kAliases)
        if (k == a.alias) return a.id;
    return -1;
}

TelemetryConfig::TelemetryConfig() {
    for (size_t i = 0; i < dcs_names.size(); ++i) dcs_names[i] = kAc4Aircraft[i].dcs;
}

bool WingSweepSwap(int aircraft_id) { return aircraft_id == 0 || aircraft_id == 4 || aircraft_id == 7; }

const std::string& TelemetryConfig::DcsName(int aircraft_id) const {
    static const std::string kFallback = "F-15C";
    if (aircraft_id < 0 || aircraft_id >= kAc4AircraftCount) return kFallback;
    const size_t i = static_cast<size_t>(aircraft_id);
    if (!dcs_set[i] && WingSweepSwap(aircraft_id) && !wing_sweep_dcs.empty()) return wing_sweep_dcs;
    return dcs_names[i];
}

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
        else if (key == "simshaker_exportcore") ok = ParseBool(val, c.simshaker_exportcore);
        else if (key == "simshaker_exportcore_port")
            ok = ParseInt(val, 1, 65535, num) && (c.simshaker_exportcore_port = static_cast<uint16_t>(num), true);
        else if (key.rfind("dcs.", 0) == 0) {
            const int id = FindAc4Aircraft(key.substr(4));
            if (id < 0) {
                warn("unknown aircraft '" + key.substr(4) + "' (use the hangar name, e.g. dcs.F-14A)");
                continue;
            }
            ok = !val.empty() && (c.dcs_names[static_cast<size_t>(id)] = val, c.dcs_set[static_cast<size_t>(id)] = true, true);
        } else if (key == "wing_sweep_dcs") {
            std::string l = val;
            std::transform(l.begin(), l.end(), l.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            c.wing_sweep_dcs = (l.empty() || l == "none" || l == "off" || l == "0") ? std::string() : val;
        } else {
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
        prev_wing_ = -1.0f;
        wing_left_ = 0;
        have_prev_ = false;
        g_load_ = g_total_ = 1.0f;
        gun_round_left_ = missile_left_ = bomb_left_ = special_left_ = hit_left_ = 0;
        return f;
    }

    f.aircraft_id = s.aircraft_id;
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

    // Wing sweep: rate from the tick-to-tick change; WingMoving held for the pulse length.
    f.has_wing_sweep = s.has_wing_sweep;
    if (s.has_wing_sweep) {
        f.wing_sweep = s.wing_sweep;
        if (prev_wing_ >= 0.0f && !s.paused && have_prev_ && s.vblank == prev_.vblank + 1) {
            const float d = s.wing_sweep - prev_wing_;
            f.wing_sweep_rate = d * kTickHz;
            if (std::fabs(d) > 1e-4f) wing_left_ = pulse_ticks_;
        }
        prev_wing_ = s.wing_sweep;
    } else {
        prev_wing_ = -1.0f;
        wing_left_ = 0;
    }
    f.wing_moving = wing_left_ > 0;
    if (!s.paused && wing_left_ > 0) --wing_left_;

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

std::string FormatTelemetryJson(const TelemetryFrame& f, const std::string& dcs_name) {
    std::string s;
    s.reserve(1200);
    s += "{\"Game\":\"AC04\",";
    Append(s, "AircraftId", f.aircraft_id);
    AppendStr(s, "AircraftName", Ac4AircraftName(f.aircraft_id));
    if (!dcs_name.empty()) AppendStr(s, "DcsName", dcs_name.c_str());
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
    Append(s, "HasWingSweep", f.has_wing_sweep);
    Append(s, "WingSweep", f.wing_sweep);
    Append(s, "WingSweepRate", f.wing_sweep_rate);
    Append(s, "WingMoving", f.wing_moving);
    Append(s, "RumbleSmall", f.rumble_small);
    Append(s, "RumbleLarge", f.rumble_large);
    s.back() = '}';
    return s;
}

std::string FormatSimShakerJson(const TelemetryFrame& f, double model_time, const std::string& dcs_name) {
    if (!f.running) return {};
    constexpr float kDegToRad = 1.0f / kRadToDeg;
    std::string s;
    s.reserve(900);
    s += '{';
    AppendStr(s, "name", dcs_name.c_str());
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
    // Per-type fields, as SimShaker.lua's branch for that type adds them.
    // Engine RPM in %: throttle 0..1 -> 65..100, afterburner adds up to 2 %.
    const float rpm = 65.0f + 35.0f * Clamp(f.throttle, 0.0f, 1.0f) + 2.0f * f.afterburner;
    const SimShakerProfile profile = SimShakerProfileFor(dcs_name);
    switch (profile) {
        case SimShakerProfile::Fc3:
        case SimShakerProfile::Fc3Lite: {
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
            AppendStr(s, "dcsFlaps", "0");   // AC4 has no flaps or canopy value in flight
            AppendStr(s, "dcsCanopy", "0");
            // LoGetMechInfo().wing.value (Su-33 fold 0..1); here the swing wings' sweep. FC3-lite: 0.
            AppendStr(s, "dcsWings", profile == SimShakerProfile::Fc3 ? f.wing_sweep : 0.0f, 3);
            std::snprintf(b, sizeof b, "%.0f~%.0f", static_cast<double>(rpm), static_cast<double>(rpm));
            AppendStr(s, "rpm", b);
            break;
        }
        case SimShakerProfile::EngineRpm:
            // F-5E reads its gauges (%.2f), the others LoGetEngineInfo (%.0f).
            std::snprintf(b, sizeof b, dcs_name.rfind("F-5E", 0) == 0 ? "%.2f~%.2f" : "%.0f~%.0f", static_cast<double>(rpm),
                          static_cast<double>(rpm));
            AppendStr(s, "rpm", b);
            break;
        case SimShakerProfile::PanelShake:
            // Cockpit-panel shake arguments 181/180/189; AC4 has no such animation.
            AppendStr(s, "panelShake", "0.00~0.00~0.00");
            break;
        case SimShakerProfile::F14:
            AppendStr(s, "additionalData", "");  // Heatblur's values; nothing equivalent in AC4
            break;
        case SimShakerProfile::Basic:
            break;
    }
    s.back() = '}';
    return s;
}

SimShakerProfile SimShakerProfileFor(const std::string& n) {
    static const char* const kFc3[] = {"MiG-29A", "MiG-29G", "MiG-29S", "Su-25", "Su-25T", "Su-27", "Su-33", "F-15C", "A-10A", "J-11A"};
    for (const char* t : kFc3)
        if (n == t) return SimShakerProfile::Fc3;
    if (n == "F-5E-3_FC" || n == "F-86F_FC" || n == "MiG-15bis_FC") return SimShakerProfile::Fc3Lite;
    if (n == "FA-18C_hornet" || n == "F-15ESE" || n == "F-4E-45MC" || n == "F-5E" || n == "F-5E-3" || n == "Mirage-F1CE" ||
        n == "Mirage-F1EE" || n == "Mirage-F1BE")
        return SimShakerProfile::EngineRpm;
    if (n == "M-2000C") return SimShakerProfile::PanelShake;
    if (n.find("F-14") != std::string::npos) return SimShakerProfile::F14;
    return SimShakerProfile::Basic;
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

// ---- export-core stand-in ----------------------------------------------------------------------

namespace {

#ifdef _WIN32
using SockT = SOCKET;
constexpr SockT kBadSock = INVALID_SOCKET;
void CloseSock(SockT x) { closesocket(x); }
bool WouldBlock() { return WSAGetLastError() == WSAEWOULDBLOCK; }
void SetNonBlocking(SockT x) {
    u_long nb = 1;
    ioctlsocket(x, FIONBIO, &nb);
}
bool StartSockets() {
    static bool ok = false;
    if (!ok) {
        WSADATA d;
        ok = WSAStartup(MAKEWORD(2, 2), &d) == 0;
    }
    return ok;
}
#else
using SockT = int;
constexpr SockT kBadSock = -1;
void CloseSock(SockT x) { ::close(x); }
bool WouldBlock() { return errno == EAGAIN || errno == EWOULDBLOCK; }
void SetNonBlocking(SockT x) { fcntl(x, F_SETFL, fcntl(x, F_GETFL, 0) | O_NONBLOCK); }
bool StartSockets() { return true; }
#endif

SockT ToSock(uintptr_t v) { return static_cast<SockT>(v); }
uintptr_t FromSock(SockT x) { return static_cast<uintptr_t>(x); }

sockaddr_in Loopback(uint16_t port) {
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons(port);
    return a;
}

}  // namespace

bool ParseExportCoreSubscribe(const std::string& line, std::vector<std::string>& keys) {
    keys.clear();
    if (line.find("\"subscribe\"") == std::string::npos) return false;
    const size_t k = line.find("\"keys\"");
    if (k == std::string::npos) return false;
    const size_t open = line.find('[', k), close = line.find(']', k);
    if (open == std::string::npos || close == std::string::npos || close < open) return false;
    size_t i = open + 1;
    while (true) {
        const size_t q1 = line.find('"', i);
        if (q1 == std::string::npos || q1 > close) break;
        const size_t q2 = line.find('"', q1 + 1);
        if (q2 == std::string::npos || q2 > close) break;
        keys.push_back(line.substr(q1 + 1, q2 - q1 - 1));
        i = q2 + 1;
    }
    return true;
}

float ExportCoreArgValue(const std::string& key, const TelemetryFrame& f) {
    // Draw arguments of DCS's aircraft models: 28/29 afterburner flame, 21 and 182 air brake.
    if (key == "e28" || key == "e29") return Clamp(f.afterburner, 0.0f, 1.0f);
    if (key == "e21" || key == "e182") return Clamp(f.air_brake, 0.0f, 1.0f);
    return 0.0f;
}

ExportCoreServer::~ExportCoreServer() { Close(); }

bool ExportCoreServer::Open(uint16_t tcp_port, uint16_t udp_port, std::string& error) {
    Close();
    if (!StartSockets()) {
        error = "WSAStartup failed";
        return false;
    }
    const SockT l = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (l == kBadSock) {
        error = "socket() failed";
        return false;
    }
    sockaddr_in a = Loopback(tcp_port);
    if (::bind(l, reinterpret_cast<const sockaddr*>(&a), sizeof a) != 0 || ::listen(l, 4) != 0) {
        CloseSock(l);
        error = "TCP port " + std::to_string(tcp_port) + " is in use (DCS running?)";
        return false;
    }
    SetNonBlocking(l);
    listen_ = FromSock(l);
    // SimShaker may also send its subscriptions to the UDP port; optional.
    const SockT u = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (u != kBadSock) {
        sockaddr_in b = Loopback(udp_port);
        if (::bind(u, reinterpret_cast<const sockaddr*>(&b), sizeof b) == 0) {
            SetNonBlocking(u);
            udp_ = FromSock(u);
        } else {
            CloseSock(u);
        }
    }
    return true;
}

void ExportCoreServer::Close() {
    for (Client& c : clients_) CloseSock(ToSock(c.sock));
    clients_.clear();
    if (listen_ != kNone) CloseSock(ToSock(listen_));
    if (udp_ != kNone) CloseSock(ToSock(udp_));
    listen_ = udp_ = kNone;
    keys_.clear();
}

size_t ExportCoreServer::Clients() const { return clients_.size(); }

std::vector<std::string> ExportCoreServer::TakeNewSubscriptions() {
    std::vector<std::string> r;
    r.swap(new_keys_);
    return r;
}

void ExportCoreServer::HandleLine(const std::string& line) {
    std::vector<std::string> keys;
    if (!ParseExportCoreSubscribe(line, keys)) return;
    for (const std::string& k : keys) {
        if (std::find(keys_.begin(), keys_.end(), k) != keys_.end()) continue;
        keys_.push_back(k);
        new_keys_.push_back(k);
    }
}

void ExportCoreServer::SendAll(const std::string& msg) {
    for (Client& c : clients_) {
        if (c.sock == kNone) continue;
        // Small messages on a local socket: a short or failed send drops the client (it reconnects).
#ifdef _WIN32
        const int r = ::send(ToSock(c.sock), msg.data(), static_cast<int>(msg.size()), 0);
#else
        const auto r = ::send(ToSock(c.sock), msg.data(), msg.size(), MSG_NOSIGNAL);
#endif
        if (r != static_cast<decltype(r)>(msg.size())) {
            CloseSock(ToSock(c.sock));
            c.sock = kNone;
        }
    }
    clients_.erase(std::remove_if(clients_.begin(), clients_.end(), [](const Client& c) { return c.sock == kNone; }),
                   clients_.end());
}

void ExportCoreServer::Poll(const std::string& unit_type, const TelemetryFrame& f, bool send_data) {
    if (listen_ == kNone) return;
    std::string new_unit;
    {
        std::string esc;
        AppendEscaped(esc, unit_type.c_str());
        new_unit = "{\"msg_type\":\"new_unit\",\"type\":\"" + esc + "\"}\n";
    }
    // New clients get the current unit type first (Protocol.lua's init).
    while (clients_.size() < 8) {
        const SockT c = ::accept(ToSock(listen_), nullptr, nullptr);
        if (c == kBadSock) break;
        SetNonBlocking(c);
        clients_.push_back(Client{FromSock(c), {}});
#ifdef _WIN32
        ::send(c, new_unit.data(), static_cast<int>(new_unit.size()), 0);
#else
        ::send(c, new_unit.data(), new_unit.size(), MSG_NOSIGNAL);
#endif
    }
    char buf[4096];
    for (Client& c : clients_) {
        while (c.sock != kNone) {
#ifdef _WIN32
            const int n = ::recv(ToSock(c.sock), buf, sizeof buf, 0);
#else
            const auto n = ::recv(ToSock(c.sock), buf, sizeof buf, 0);
#endif
            if (n > 0) {
                c.rx.append(buf, static_cast<size_t>(n));
                if (c.rx.size() > 65536) c.rx.clear();
                continue;
            }
            if (n < 0 && WouldBlock()) break;
            CloseSock(ToSock(c.sock));  // closed or failed
            c.sock = kNone;
        }
        size_t nl;
        while ((nl = c.rx.find('\n')) != std::string::npos) {
            HandleLine(c.rx.substr(0, nl));
            c.rx.erase(0, nl + 1);
        }
    }
    clients_.erase(std::remove_if(clients_.begin(), clients_.end(), [](const Client& c) { return c.sock == kNone; }),
                   clients_.end());
    if (udp_ != kNone) {
        while (true) {
#ifdef _WIN32
            const int n = ::recv(ToSock(udp_), buf, sizeof buf - 1, 0);
#else
            const auto n = ::recv(ToSock(udp_), buf, sizeof buf - 1, 0);
#endif
            if (n <= 0) break;
            std::string text(buf, static_cast<size_t>(n));
            size_t start = 0, nl;
            while ((nl = text.find('\n', start)) != std::string::npos) {
                HandleLine(text.substr(start, nl - start));
                start = nl + 1;
            }
            if (start < text.size()) HandleLine(text.substr(start));
        }
    }
    // A plane change: new_unit, and the subscriptions start over (Protocol.lua newUnit).
    if (unit_type != unit_type_) {
        unit_type_ = unit_type;
        keys_.clear();
        SendAll(new_unit);
    }
    if (send_data && !clients_.empty()) {
        std::string m = "{\"msg_type\":\"newdata\",\"data\":{\"_UNITTYPE\":\"";
        AppendEscaped(m, unit_type.c_str());
        m += "\"";
        for (const std::string& k : keys_) {
            char v[48];
            std::snprintf(v, sizeof v, "%.4g", static_cast<double>(ExportCoreArgValue(k, f)));
            m += ",\"";
            AppendEscaped(m, k.c_str());
            m += "\":";
            m += v;
        }
        m += "}}\n";
        SendAll(m);
    }
}

}  // namespace ac04::platform
