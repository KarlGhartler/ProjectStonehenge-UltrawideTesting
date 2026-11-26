// Telemetry sampler (docs/port/telemetry.md). Offsets: docs/subsystems/flight.md (unit struct,
// player aircraft state), weapons.md (hit flags), camera-hud.md (HUD warnings and units).
#include "game/telemetry_sample.h"

#include <cmath>

#include "common/guest_memory.h"
#include "game/flight_common.h"
#include "game/game.h"
#include "game/main_context.h"

namespace ac04::game {

using guest::GRef;
using namespace fl;

namespace {

bool InRam(u32 a, u32 size) { return a >= 0x00100000u && a < guest::kRamSize && size <= guest::kRamSize - a; }

}  // namespace

void SampleTelemetry(s32 player, port::TelemetrySample& out) {
    out = {};
    const MainContext& ctx = g_MainContext();
    out.scene = ctx.scene;
    out.sub = ctx.sub;
    out.vblank = ctx.frame_count;
    out.paused = (ctx.flags & 0x100u) != 0;
    if (ctx.scene != 2 || player < 0 || player > 1) return;
    const u16 sub = ctx.sub;
    // Sub-states 2-9 load the mission; the unit table is only filled from the mission start on.
    if (sub < 0xA) return;
    if (!InRam(UnitList(), 4) || UnitCount() <= player) return;
    const u32 u = Unit(player);
    if (!InRam(u, 0xA0) || GRef<u8>(u + 0x54) != 0) return;  // class 0 = player aircraft
    const u32 P = W(u + 0x44);
    if (!InRam(P, 0x4C0)) return;

    out.valid = true;
    out.alive = (W(u + 0x4C) & 0x1000000u) != 0;
    out.demo = Game(0x29) == 4;
    out.replay = sub >= 0x10 && sub <= 0x12;
    out.in_control = !out.paused && !out.demo && (sub == 0xB || sub == 0x1A);

    // HUD metric constants (hud.cpp HudSpeed / func_00160710): km/h = |v| x a x 3600 x 60 / 1000
    // x b, so one unit is a x b metres and velocities are units per 1/60 s; altitude m = -y x c.
    const f32 a = F(0x0040E81C), b = F(0x0040E820), c = F(0x0040E830);
    const float m_per_unit = a * b;
    const float alt_k = c;
    const float vx = F(u + 0x20), vy = F(u + 0x24), vz = F(u + 0x28);
    out.vel_mps[0] = vx * 60.0f * m_per_unit;
    out.vel_mps[1] = -vy * 60.0f * m_per_unit;  // the game's y points down
    out.vel_mps[2] = vz * 60.0f * m_per_unit;
    out.pos_m[0] = F(u + 0x00) * m_per_unit;
    out.pos_m[1] = -F(u + 0x04) * alt_k;
    out.pos_m[2] = F(u + 0x08) * m_per_unit;
    // Host sqrt, not GetVectorLength: the sampler must not touch the VU0 state the game uses.
    out.speed_kmh = std::sqrt(vx * vx + vy * vy + vz * vz) * a * 3600.0f * 60.0f / 1000.0f * b;
    out.altitude_m = -F(u + 0x04) * alt_k;
    out.pitch = F(u + 0x10);
    out.yaw = F(u + 0x14);
    out.roll = F(u + 0x18);

    out.throttle = F(P + 0x240);
    out.afterburner = F(P + 0x244);
    out.air_brake = F(P + 0x24C);
    const u32 st = W(P + 0x188);
    out.afterburner_on = (st & 0x100000u) != 0;
    out.stall_warning = (st & 0x1000000u) != 0;
    // Stall sink (func_00128E80): below the stall speed +0x12C the sink grows as the speed falls
    // towards +0x128; 0 at the stall speed, 1 at +0x128 or slower.
    const float speed = F(P + 0x130), stall_speed = F(P + 0x12C), floor_speed = F(P + 0x128);
    if (speed < stall_speed) {
        const float span = stall_speed - floor_speed;
        float r = span != 0.0f ? (speed - floor_speed) / span : 0.0f;
        if (r < 0.0f) r = 0.0f;
        if (r > 1.0f) r = 1.0f;
        out.stall = 1.0f - r;
    }
    out.gun_firing = GRef<s32>(P + 0x2BC) > 0 || GRef<s32>(P + 0x2C0) > 0;
    out.gun_ammo = GRef<u16>(P + 0x158);
    out.missiles_left = GRef<u8>(P + 0x15A);
    out.specials_left = GRef<u8>(P + 0x15B);
    out.special_id = GRef<s8>(P + 0x173);
    out.view = GRef<u8>(P + 0x149);

    out.hp = GRef<s16>(u + 0x5E);
    out.aircraft_id = GRef<u8>(u + 0x69);
    if (port::TelemetryHasWingSweep(out.aircraft_id)) {
        float w = F(P + 0x1C0 + 19 * 4);
        w = (w - 0.5f) * 2.0f;
        out.has_wing_sweep = true;
        out.wing_sweep = w < 0.0f ? 0.0f : (w > 1.0f ? 1.0f : w);
    }
    out.hp_max = func_0011E878(GRef<u8>(u + 0x69));
    const u32 hit = W(u + 0x50);
    out.missile_alert = (hit & 0x3000300u) != 0;
    out.locked_on = (hit & 0x60006000u) != 0;
}

}  // namespace ac04::game
