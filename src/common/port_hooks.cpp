#include "common/port_hooks.h"

#include <cmath>
#include <numeric>

namespace ac04::port {

MenuOptions& Menu() {
    static MenuOptions options;
    return options;
}

RenderMarks& Render() {
    static RenderMarks marks;
    return marks;
}

BootOptions& Boot() {
    static BootOptions options;
    return options;
}

InputHooks& Input() {
    static InputHooks hooks;
    return hooks;
}

DisplayOptions& Display() {
    static DisplayOptions options;
    return options;
}

HeadTracking& Head() {
    static HeadTracking head;
    return head;
}

TelemetryEvents& Telemetry() {
    static TelemetryEvents events;
    return events;
}

void TelemetryNoteSpecial(s32 player, s32 weapon_id) {
    if (player < 0 || player > 1) return;
    TelemetryEvents& t = Telemetry();
    const size_t p = static_cast<size_t>(player);
    t.specials[p] += 1;
    if (TelemetryIsBomb(weapon_id)) t.bombs[p] += 1;
    t.last_special_id[p] = static_cast<u8>(weapon_id);
}

void TelemetryNoteDamageStep(s32 player, u32 hit_flags, u16 hp_before, u16 hp_after) {
    if (player < 0 || player > 1) return;
    // Damaging flags (UpdateUnitStates' damage table): 0x01 bullet, 0x02 missile, 0x04 special
    // weapon blast, 0x08 flak, 0x20 cannon blast, 0x40 collision with a unit, 0x80 terrain/mesh
    // impact. HP 9999 (invulnerable) never drops, so the flags alone also count as a hit.
    const u32 flags = hit_flags & 0xEFu;
    const s32 lost = static_cast<s32>(static_cast<s16>(hp_before)) - static_cast<s32>(static_cast<s16>(hp_after));
    if (flags == 0 && lost <= 0) return;
    TelemetryEvents& t = Telemetry();
    const size_t p = static_cast<size_t>(player);
    t.hits[p] += 1;
    const u32 dmg = lost > 0 ? static_cast<u32>(lost) : 0u;
    t.hit_damage[p] += dmg;
    t.last_hit_damage[p] = static_cast<u16>(dmg > 0xFFFFu ? 0xFFFFu : dmg);
    t.last_hit_flags[p] = static_cast<u8>(hit_flags & 0xFFu);
}

void SetDisplayOptions(bool wide, bool ultrawide, int window_width, int window_height, bool keep_4x3_fov) {
    DisplayOptions& o = Display();
    o.aspect_w = wide ? 16 : 4;
    o.aspect_h = wide ? 9 : 3;
    o.projection_x_scale = 1.0f;
    o.hud_x_scale = 1.0f;
    o.ultrawide = false;
    o.keep_4x3_fov = keep_4x3_fov;
    o.window_aspect = 0.0f;
    if (!wide || !ultrawide || window_width <= 0 || window_height <= 0) return;
    // A small tolerance avoids treating rounding around exactly 16:9 as an ultrawide display.
    if (900LL * window_width <= 1616LL * window_height) return;
    const float aspect = static_cast<float>(window_width) / static_cast<float>(window_height);
    o.ultrawide = true;
    o.window_aspect = aspect;
    o.projection_x_scale = aspect / (16.0f / 9.0f);
    o.hud_x_scale = 1.0f / o.projection_x_scale;
    const int divisor = std::gcd(window_width, window_height);
    o.aspect_w = window_width / divisor;
    o.aspect_h = window_height / divisor;
}

float UltrawideProjectionWidth(float width_4x3, float width_16x9) {
    const DisplayOptions& o = Display();
    if (!o.ultrawide) return width_16x9;
    if (o.keep_4x3_fov) return width_4x3 * (o.window_aspect / (4.0f / 3.0f));
    return width_16x9 * o.projection_x_scale;
}

bool UltrawideUses4x3Distances() {
    const DisplayOptions& o = Display();
    return o.ultrawide && o.keep_4x3_fov;
}

s32 UltrawideWorldMarkerX(s32 x, s32 centre) {
    const DisplayOptions& o = Display();
    if (!o.ultrawide || !(o.hud_x_scale > 0.01f) || !(o.hud_x_scale < 1.0f)) return x;
    const double d = static_cast<double>(x) - static_cast<double>(centre);
    return centre + static_cast<s32>(std::lround(d / static_cast<double>(o.hud_x_scale)));
}

}  // namespace ac04::port
