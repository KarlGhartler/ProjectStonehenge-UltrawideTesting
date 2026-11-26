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

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "common/port_hooks.h"

namespace ac04::platform {

// AC4's aircraft ids (unit +0x69 / game[0x00]; the ELF's short-code table 0x002A1C70 and name
// table 0x00384588 list them in this order). 1-21 are the hangar's aircraft; 0, 22 and 23 are not
// player-selectable (23 is the opening sequence's F-4E).
constexpr int kAc4AircraftCount = 24;
struct Ac4Aircraft {
    const char* code;   // the game's 4-letter code ("F14A")
    const char* name;   // the hangar name ("F-14A")
    const char* dcs;    // default DCS type name for the SimShaker feed (see docs/port/telemetry.md)
};
extern const std::array<Ac4Aircraft, kAc4AircraftCount> kAc4Aircraft;
// The hangar name, or "" for an id outside the table.
const char* Ac4AircraftName(int id);
// Index into kAc4Aircraft for "4", "F14A", "F-14A", "f-14a" (letters and digits compared,
// case-insensitive); -1 if none.
int FindAc4Aircraft(const std::string& key);

struct TelemetryConfig {
    bool enabled = true;
    std::string host = "127.0.0.1";
    uint16_t port = 20404;
    int pulse_ms = 120;  // 16-2000
    // Second, optional output: the DCS export feed of SimShaker for Aviators (the JSON its
    // SimShaker.lua sends, 15 per second), presented as a DCS type per AC4 aircraft (dcs_names),
    // so its built-in per-aircraft effects (gun, weapon release, G, AoA/stall buffet, engine) run
    // without a profile. Off by default.
    bool simshaker = false;
    std::string simshaker_host = "127.255.255.255";
    uint16_t simshaker_port = 29375;
    // The DCS type name sent as "name" per AC4 aircraft id (defaults kAc4Aircraft[].dcs; ini keys
    // "dcs.<aircraft> = <DCS name>", e.g. "dcs.F-14A = F-14B").
    std::array<std::string, kAc4AircraftCount> dcs_names;
    std::array<bool, kAc4AircraftCount> dcs_set{};  // set by a dcs.* line (wins over wing_sweep_dcs)
    // The DCS type for the swing-wing aircraft (F-14A, TND-IDS; kWingSweepSwap) so SimShaker's
    // "Wings Fold/Unfold" effect plays when their wings sweep: the Su-33 is the Flaming Cliffs type
    // whose wing value (dcsWings) SimShaker animates, with full engine effects. "" (ini: none) keeps
    // their dcs_names entries (F-15C / F-15ESE); the FC3 types still carry dcsWings = the sweep.
    std::string wing_sweep_dcs = "Su-33";
    // Stand-in for DCS's export-core TCP server (127.0.0.1:12842): SimShaker connects to it to
    // learn the unit type ("new_unit") and to subscribe to cockpit/draw arguments. On with the feed.
    bool simshaker_exportcore = true;
    uint16_t simshaker_exportcore_port = 12842;

    TelemetryConfig();
    const std::string& DcsName(int aircraft_id) const;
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
    int32_t aircraft_id = -1;
    bool has_wing_sweep = false;
    float wing_sweep = 0.0f;       // 0 forward .. 1 swept (F-14A, TND-IDS, X-02 wingtips)
    float wing_sweep_rate = 0.0f;  // per second, signed
    bool wing_moving = false;      // the wings moved within the last pulse_ms
};

// Aircraft that wing_sweep_dcs applies to: ZERO (F-14A data), F-14A, TND-IDS.
bool WingSweepSwap(int aircraft_id);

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
    float prev_wing_ = -1.0f;
    int wing_left_ = 0;
};

// dcs_name: the DCS type the SimShaker feed presents (DcsName); "" leaves "DcsName" out.
std::string FormatTelemetryJson(const TelemetryFrame& f, const std::string& dcs_name = {});

// Which of SimShaker.lua's per-type branches a DCS name falls into (the fields it adds).
enum class SimShakerProfile {
    Fc3,        // MiG-29A/G/S, Su-25/25T, Su-27, Su-33, F-15C, A-10A, J-11A: mcpState, flaps, canopy, wings, rpm
    Fc3Lite,    // F-5E-3_FC, F-86F_FC, MiG-15bis_FC: the same with wings 0
    EngineRpm,  // FA-18C_hornet, F-15ESE, F-4E-45MC, F-5E(-3), Mirage-F1*: rpm "left~right"
    PanelShake, // M-2000C: panelShake (no rpm)
    F14,        // anything with "F-14": additionalData (Heatblur's values; none here)
    Basic,      // any other name: the common fields only
};
SimShakerProfile SimShakerProfileFor(const std::string& dcs_name);

// SimShaker for Aviators feed (DCS SimShaker.lua layout: string values, "~"-joined vectors), with
// the per-type fields SimShaker.lua adds for dcs_name. model_time in seconds. Returns "" when
// nothing should be sent (not running).
std::string FormatSimShakerJson(const TelemetryFrame& f, double model_time, const std::string& dcs_name = "F-15C");

// Minimal stand-in for DCS's SimShaker export core (dcs-export-core: Network.lua, Protocol.lua):
// a TCP server for SimShaker's client plus the UDP subscription port. Sends {"msg_type":"new_unit",
// "type":...} on connect and on a plane change, and 15 times a second {"msg_type":"newdata",
// "data":{"_UNITTYPE":..., subscribed keys}}. Subscribed cockpit arguments ("c<n>") are 0; draw
// arguments ("e<n>") use the AC4 equivalents in ExportCoreArgValue. Non-blocking, loopback only.
class ExportCoreServer {
public:
    ExportCoreServer() = default;
    ~ExportCoreServer();
    ExportCoreServer(const ExportCoreServer&) = delete;
    ExportCoreServer& operator=(const ExportCoreServer&) = delete;
    bool Open(uint16_t tcp_port, uint16_t udp_port, std::string& error);
    bool IsOpen() const { return listen_ != kNone; }
    void Close();
    // Once per game tick. unit_type "NONE" outside a flight. send_data: time for a newdata message.
    void Poll(const std::string& unit_type, const TelemetryFrame& f, bool send_data);
    size_t Clients() const;
    // Keys subscribed since the last call (for the log: shows what SimShaker wants per plane).
    std::vector<std::string> TakeNewSubscriptions();

private:
    static constexpr uintptr_t kNone = ~uintptr_t{0};
    struct Client {
        uintptr_t sock = kNone;
        std::string rx;
    };
    void HandleLine(const std::string& line);
    void SendAll(const std::string& msg);
    uintptr_t listen_ = kNone, udp_ = kNone;
    std::vector<Client> clients_;
    std::vector<std::string> keys_, new_keys_;
    std::string unit_type_ = "NONE";
};

// The value DCS would report for a subscribed export-core key, from AC4's state: draw arguments
// e28/e29 (afterburner) = afterburner, e21/e182 (air brake) = air brake; everything else 0.
float ExportCoreArgValue(const std::string& key, const TelemetryFrame& f);

// Parses one line from SimShaker ({"action":"subscribe","keys":["c13","e28"]}); false if not a
// subscribe message.
bool ParseExportCoreSubscribe(const std::string& line, std::vector<std::string>& keys);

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
