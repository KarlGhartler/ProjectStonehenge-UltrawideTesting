// Telemetry over UDP (port feature, optional layer; docs/port/telemetry.md): after every game tick
// the port sends one small JSON object (flat keys, numbers only) with player 1's flight state and
// weapon/hit events, for bass shakers and dashboards (SimHub through the UDPConnector plugin, or
// any UDP listener; tools/telemetry_listen.py prints it).
//
// Events never get lost to a dropped packet: each has a counter that only grows (GunRounds,
// Missiles, Bombs, Specials, Hits) and a pulse flag that stays 1 for pulse_ms after the event
// (MissilePulse, BombPulse, SpecialPulse, HitPulse), for effects that only look at the current value.
//
// Configuration: optional file telemetry.ini in the user data folder (key = value lines; the port
// never writes it). Missing file = defaults: on, 127.0.0.1:20404, 120 ms pulses. Never active in
// validation runs. Nothing changes in guest memory or the game logic.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "common/port_hooks.h"

namespace ac04::platform {

struct TelemetryConfig {
    bool enabled = true;
    std::string host = "127.0.0.1";
    uint16_t port = 20404;
    int pulse_ms = 120;  // 16-2000
    // Second, optional output: the DCS export feed of SimShaker for Aviators (the JSON its
    // SimShaker.lua sends, 15 per second), presented as an F-15C, so its built-in effects (gun,
    // weapon release, G, AoA/stall buffet, engine) run without a profile. Off by default.
    bool simshaker = false;
    std::string simshaker_host = "127.255.255.255";
    uint16_t simshaker_port = 29375;
};

// "key = value" lines; '#' and ';' start comments. Unknown keys and bad values keep the default
// and add a warning.
TelemetryConfig ParseTelemetryConfig(const std::string& text, std::vector<std::string>* warnings);
// false when the file does not exist (out = defaults).
bool LoadTelemetryConfig(const std::filesystem::path& file, TelemetryConfig& out, std::vector<std::string>* warnings);

// What goes into one packet.
struct TelemetryFrame {
    uint32_t seq = 0;
    uint32_t tick = 0;
    bool running = false;     // in a mission with a live player aircraft (not replay)
    bool paused = false;
    bool in_control = false;
    bool demo = false, replay = false;
    uint16_t scene = 0, sub = 0;
    float speed_kmh = 0, altitude_m = 0, vertical_speed_mps = 0;
    float throttle = 0, afterburner = 0, air_brake = 0;
    bool afterburner_on = false;
    bool stall_warning = false;
    float stall = 0;
    float g_load = 1.0f;      // normal load factor (felt acceleration across the flight path), in g
    float g_total = 1.0f;     // magnitude of the felt acceleration, in g
    float pitch_deg = 0, yaw_deg = 0, roll_deg = 0;
    float pitch_rate = 0, yaw_rate = 0, roll_rate = 0;  // degrees per second
    int32_t hp = 0, hp_max = 0;
    float damage_pct = 0;     // as the HUD's DMG %
    uint32_t gun_rounds = 0, missiles = 0, bombs = 0, specials = 0, hits = 0;
    bool gun_firing = false;
    bool gun_round_pulse = false;   // 2 ticks per round (the gun fires every 4 ticks)
    bool missile_pulse = false, bomb_pulse = false, special_pulse = false, hit_pulse = false;
    uint32_t hit_damage = 0;  // HP lost by the latest hit, held while HitPulse is 1
    float hit_intensity = 0;  // 0..1 from that damage (collisions 1), held while HitPulse is 1
    uint32_t hit_flags = 0;   // hit flags of the latest hit (1 bullet, 2 missile, 4 special, 8 flak,
                              // 0x20 cannon blast, 0x40 unit collision, 0x80 terrain impact)
    int32_t special_id = -1;
    uint32_t gun_ammo = 0, missiles_left = 0, specials_left = 0;
    bool missile_alert = false, locked_on = false;
    uint32_t view = 0;
    uint32_t rumble_small = 0, rumble_large = 0;  // the game's own pad motors (0/1, 0-255)
    // Felt acceleration along the flight path / across it, in g (for the SimShaker feed).
    float accel_fwd_g = 0.0f;
    float tas_mps = 0.0f;
};

// Turns per-tick samples and event counters into frames (G-load, rates, pulses).
class TelemetryProcessor {
public:
    explicit TelemetryProcessor(int pulse_ms = 120) { SetPulseMs(pulse_ms); }
    void SetPulseMs(int ms);
    TelemetryFrame Update(const port::TelemetrySample& s, const port::TelemetryEvents& ev, int player,
                          uint32_t rumble_small, uint32_t rumble_large);

private:
    int pulse_ticks_ = 7;
    uint32_t seq_ = 0;
    bool have_prev_ = false;
    port::TelemetrySample prev_{};
    bool have_counts_ = false;
    uint32_t prev_gun_ = 0, prev_missiles_ = 0, prev_bombs_ = 0, prev_specials_ = 0, prev_hits_ = 0;
    int gun_round_left_ = 0, missile_left_ = 0, bomb_left_ = 0, special_left_ = 0, hit_left_ = 0;
    uint32_t hit_damage_ = 0, hit_flags_ = 0;
    float hit_intensity_ = 0;
    float g_load_ = 1.0f, g_total_ = 1.0f;
    float rates_[3] = {};
};

std::string FormatTelemetryJson(const TelemetryFrame& f);

// SimShaker for Aviators feed (DCS SimShaker.lua layout: string values, "~"-joined vectors).
// model_time in seconds. Returns "" when nothing should be sent (not running).
std::string FormatSimShakerJson(const TelemetryFrame& f, double model_time);

// Non-blocking UDP datagram sender.
class TelemetrySender {
public:
    TelemetrySender() = default;
    ~TelemetrySender();
    TelemetrySender(const TelemetrySender&) = delete;
    TelemetrySender& operator=(const TelemetrySender&) = delete;
    bool Open(const std::string& host, uint16_t port, std::string& error);
    bool IsOpen() const { return open_; }
    bool Send(const std::string& payload);
    void Close();
    uint64_t Sent() const { return sent_; }
    uint64_t Failed() const { return failed_; }

private:
    bool open_ = false;
    uintptr_t socket_ = 0;
    unsigned char addr_[16] = {};  // sockaddr_in
    uint64_t sent_ = 0, failed_ = 0;
};

}  // namespace ac04::platform
