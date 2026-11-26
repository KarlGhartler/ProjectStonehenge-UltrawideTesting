# Telemetry over UDP (optional layer)

Local fork feature (branch `telemetry`, not upstream). After every game tick the port sends player 1's
flight state and weapon/hit events as one UDP datagram, for bass shakers (SimHub ShakeIt, SimShaker),
dashboards or any listener. Game logic and guest RAM are unchanged: the game code only bumps host-side
counters (`common/port_hooks.h` `TelemetryEvents`) and the host reads guest RAM after the tick
(`game/telemetry_sample.cpp`). Never active in validation runs.

## Configuration: `%LOCALAPPDATA%\ProjectStonehenge\telemetry.ini` (optional)

The port never writes this file, and it is separate from `settings.json` on purpose: an older exe
rejects (deletes and resets) a `settings.json` with keys it does not know. Missing file = defaults.

```
enabled = 1            ; 0 turns all telemetry off
host = 127.0.0.1       ; IPv4 address
port = 20404           ; JSON feed (not 20777: Codemasters/F1 games and SimHub use that)
pulse_ms = 120         ; how long the event pulse flags stay 1 (16-2000)
simshaker = 0          ; 1 = also send the SimShaker for Aviators feed (below)
simshaker_host = 127.255.255.255
simshaker_port = 29375
```

## JSON feed (default, port 20404)

One flat JSON object per tick (59.94/s), numbers only except `"Game":"AC04"`. Flags are 0/1.

| Key | Meaning | Source |
|---|---|---|
| Seq, Tick | packet counter, game frame counter | host, ctx +0x28 |
| Running | in a mission, player alive, not a replay | scene 2, unit +0x4C bit 0x1000000 |
| InControl, Paused, Demo, Replay, Scene, Sub | game state | sub 0xB/0x1A, ctx flags 0x100, game[0x29]==4, subs 0x10-0x12 |
| SpeedKmh, AltitudeM, VerticalSpeedMps | HUD metric speed and altitude | unit +0x20 velocity, +0x04 y; HUD constants 0x0040E81C/20/30 |
| Throttle | 0..1 (0.5 = stick neutral) | player state +0x240 (`UpdateThrottle` 0x00127CB0) |
| Afterburner, AfterburnerOn | 0..1 ramp, engaged flag | +0x244, +0x188 bit 0x100000 |
| AirBrake | 0..1 | +0x24C |
| StallWarning | HUD CAUTION / STALL | +0x188 bit 0x1000000 (`func_00127EC0`) |
| Stall | 0..1 below the stall speed | +0x130 speed vs +0x12C/+0x128 (`func_00128E80` stall sink) |
| GLoad, GTotal | load factor across the flight path / total felt acceleration, g (1 = level) | host: change of world velocity per tick + gravity |
| Pitch, Yaw, Roll, PitchRate, YawRate, RollRate | degrees, degrees/s | unit +0x10 Euler angles |
| Hp, HpMax, DamagePct | as the HUD DMG % | unit +0x5E, `func_0011E878` |
| GunFiring, GunRoundPulse, GunRounds, GunAmmo | firing, 2-tick pulse per round, counter, ammo | `FirePlayerWeapons` FireBullet hook; +0x2BC/+0x2C0, +0x158 |
| MissilePulse, Missiles, MissilesLeft | standard missile launch | FireMissile hook; +0x15A |
| BombPulse, Bombs | special weapons that are bombs (ids 0-2, 4-7) | FireSpecialWeapon hook |
| SpecialPulse, Specials, SpecialsLeft, SpecialId | any special weapon | FireSpecialWeapon hook; +0x15B, +0x173 |
| HitPulse, Hits, HitDamage, HitIntensity, HitFlags | player hit: counter, HP lost, 0..1 (collisions 1), flags 1 bullet 2 missile 4 special 8 flak 0x20 cannon 0x40 unit collision 0x80 terrain | `UpdateUnitStates` damage step hook (unit +0x50 bits 16-23, HP before/after) |
| MissileAlert, LockedOn | HUD MISSILE ALERT / WARNING | unit +0x50 & 0x3000300 / 0x60006000 |
| View | 0 HUD only, 1 cockpit, 2 external | +0x149 |
| RumbleSmall, RumbleLarge | the game's own pad motors (0/1, 0-255) | `scePadSetActDirect` |

Events survive packet loss: the counters only grow; the pulses last `pulse_ms`.

### SimHub

SimHub has no reader for an unknown game's UDP JSON on its own. Two ways:

1. **UDPConnector plugin** (free, DaZD, overtake.gg "SimHub UDPConnector"): copy `DaZD.UDPConnector.dll`
   into the SimHub folder, enable it, set its port to 20404. Every JSON key becomes a property
   `UDPConnectorDataPlugin.<Key>`. In ShakeIt Bass Shakers add **Custom effect** entries (JavaScript formula)
   such as `return $prop('UDPConnectorDataPlugin.HitPulse') ? 100*$prop('UDPConnectorDataPlugin.HitIntensity') : 0;`.
   The plugin author notes a game must be running in SimHub for properties to update.
2. **External sims** (SimHub 9.11.5 or later, beta): a `.simdef` made in SimHub's definition editor and
   a binary packet with SimHub's header. Not built yet: the packet's TelemetrySignature is computed by
   SimHub from the definition (GameSignature is the CRC-32 of the UniqueId), so it needs SimHub's editor.

### SimShaker for Aviators (`simshaker = 1`)

The same JSON layout as SimShaker's own DCS export script (`SimShaker.lua`: string values, `~`-joined
vectors, broadcast to 127.255.255.255:29375, "Go flight." / "Good luck, pilot."), 15 per second while
Running, presented as an F-15C: `cannonShells` = gun ammo, `payload` = two stations (missiles 4.4.7,
special 4.5 bomb or 4.4.8 missile) with their counts, `acceleration` = forward g ~ GLoad ~ 0, `aoa`
from the stall state (18-24 degrees while stalling), `rpm` from throttle and afterburner, `mcpState`
MasterWarning on a hit or above 50 % damage, StallSignalization on the stall warning. Untested against
SimShaker: whether it accepts the feed without DCS running is unknown.

## Listeners

`tools/telemetry_listen.py [port]` (Python 3) or `tools/telemetry_listen.ps1 -Port 20404` print a
status line 4 times a second and every event. `telemetry_listen.py 29375 --raw` shows the SimShaker feed.
