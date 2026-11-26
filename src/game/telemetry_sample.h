// Telemetry sampler (port feature, optional layer; docs/port/telemetry.md): reads one player's
// flight state from guest RAM after a tick, for the host's UDP telemetry (platform/telemetry.h).
// Read only: nothing in guest memory or the game state changes.
#pragma once

#include "common/port_hooks.h"

namespace ac04::game {

// Fills `out` for player 0 or 1. Outside the flight scene, or before the player's unit and
// aircraft state exist, out.valid is false and only scene/sub/paused are set.
void SampleTelemetry(s32 player, port::TelemetrySample& out);

}  // namespace ac04::game
