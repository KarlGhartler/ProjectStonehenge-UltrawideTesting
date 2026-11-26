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
simshaker_exportcore = 1        ; the export-core TCP stand-in for SimShaker (below)
simshaker_exportcore_port = 12842
dcs.F-14A = F-14B      ; per-plane override of the DCS type the SimShaker feed presents
wing_sweep_dcs = Su-33 ; DCS type for the swing-wing F-14A and TND-IDS ("none" = their dcs.* default)
```

`dcs.<aircraft>` takes the hangar name (`F-14A`, `F/A-18C`, `MIR-2000`, `TND-IDS`, `SU-37`,
`F-15 ACTIVE`), the game's code (`F14A`, `MR2K`), a common spelling (`Tornado`, `Rafale`, `Su-47`) or
the id number; case, `-`, `/` and spaces do not matter. The value is a DCS type name, case-sensitive,
exactly as DCS's `LoGetSelfData().Name` spells it (see the table below).

## JSON feed (default, port 20404)

One flat JSON object per tick (59.94/s), numbers only except `"Game":"AC04"`, `AircraftName` and
`DcsName`. Flags are 0/1.

| Key | Meaning | Source |
|---|---|---|
| AircraftId, AircraftName | AC4 aircraft id and hangar name (table below); -1 / "" outside a flight | unit +0x69 (= game[0x00] 0x0029F350 for player 1) |
| DcsName | the DCS type the SimShaker feed presents for this aircraft | telemetry.ini `dcs.*` or the default |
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
| HasWingSweep, WingSweep, WingSweepRate, WingMoving | aircraft with moving wings (F-14A, TND-IDS, X-02 wingtips); sweep 0 forward .. 1 swept; per second; 1 while the wings move (held `pulse_ms`) | moving-part node 19, player state +0x1C0 + 19·4 (`UpdateAircraftMovingParts`; "Wing sweep" below) |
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
Running: `name` = the DCS type for the current aircraft (below), `cannonShells` = gun ammo, `payload`
= two stations (missiles 4.4.7, special 4.5 bomb or 4.4.8 missile) with their counts, `acceleration`
= forward g ~ GLoad ~ 0, `aoa` from the stall state (18-24 degrees while stalling), plus the fields
SimShaker.lua's branch for that type adds:

| DCS types | Extra fields (SimShaker.lua) | From AC4 |
|---|---|---|
| F-15C, Su-27, Su-33, J-11A, MiG-29A/G/S, A-10A, Su-25/25T (Flaming Cliffs) | mcpState, dcsFlaps, dcsCanopy, dcsWings, rpm "L~R" | rpm from throttle + afterburner; mcpState MasterWarning on a hit or above 50 % damage, StallSignalization on the stall warning; flaps/canopy/wings 0 |
| F-5E-3_FC, F-86F_FC, MiG-15bis_FC | the same, wings 0 | the same |
| FA-18C_hornet, F-15ESE, F-4E-45MC, F-5E(-3), Mirage-F1CE/EE/BE | rpm "L~R" | throttle + afterburner |
| M-2000C | panelShake (cockpit args 181/180/189), no rpm | 0~0~0 (AC4 has no such animation) |
| any "F-14" name | additionalData (Heatblur's own values), no rpm | "" |
| anything else (F-16C_50, JF-17, AV8BNA, ...) | none | none |

**How SimShaker knows the plane.** Only the `name` field of this feed: SimShaker's DCS export is
`SimShaker.lua` (this feed) plus the export core (`dcs-export-core`), a TCP server inside DCS on
port 12842 that SimShaker connects to. `ExportDevice.lua`'s `NEW_UNIT=<type>` datagram to
127.0.0.1:12846 goes from DCS's aircraft device to that export core inside DCS, not to SimShaker, so
the port does not send it. The export core tells SimShaker the type again (`{"msg_type":"new_unit",
"type":...}` and `_UNITTYPE` in every `newdata`) and answers SimShaker's subscriptions to cockpit
(`c<n>`) and draw (`e<n>`) arguments. With `simshaker_exportcore = 1` (the default with the feed) the
port runs a stand-in on 127.0.0.1:12842 (TCP; subscriptions also on UDP 12843) that does the same:
new_unit on connect and plane change, newdata 15/s with draw arguments 28/29 = afterburner, 21/182 =
air brake, everything else 0. Each key SimShaker subscribes to is logged once ("SimShaker subscribed
to e28 (F-15C)"), which shows what an aircraft's SimShaker effects read. Not started when the port
cannot bind 12842 (DCS running).

### Wing sweep

AC4 has no wing-sweep logic of its own: the wings are one of the data-driven moving parts
(`UpdateAircraftMovingParts` 0x001206E0, aircraft block 3, `../formats/AIRCRAFT.md`). Dumping block 3
of the 24 variant-0 aircraft entries (DATA 101-124) shows a speed-driven record on **node 19** only
for the variable-geometry aircraft:

| Aircraft | Node 19 record | Meaning |
|---|---|---|
| F-14A (and ZERO, an F-14A data copy) | source 6 (speed +0x130 via +0x25C), 13.89-16.20 -> 0.5-1, rate 0.01/tick; node 24 the same | wings sweep between about 500 and 583 km/h (x 36 = km/h), ~0.8 s for the full travel. Node 20 (41.67-43.98, ~1500-1580 km/h) is probably the glove vanes |
| TND-IDS | 13.89-16.20 -> 0.5-1, rate 0.01 | the same sweep, 500-583 km/h |
| X-02 | 23.15-23.84 -> 0.5-1, rate 0.01 | the morphing wingtips, ~833-858 km/h |

No other aircraft has node 19 (there is no MiG-23 or Su-24 in AC4). The sampler reads the animated
angle (rate-limited towards the target, so it moves the way the model does) and maps 0.5..1 to
WingSweep 0..1. That node 19 is the wing is inferred from this data (it is exactly the swing-wing
aircraft), not checked against the model.

**SimShaker.** Its effect list has "Wings Fold/Unfold" ("vibration at unfolding or moving wings";
`wings_moving.uwv`); the app tracks the wing position over time (`WingsPosition_t1/_t2`, a
WingsMovementFilter setting) and plays it while the position changes. Two inputs feed it in DCS:
- Flaming Cliffs types: `dcsWings` = `LoGetMechInfo().wing.value`, sent by SimShaker.lua for all
  FC3 types; the only FC3 type with moving wings is the **Su-33** (wing fold), so the Su-33's effect
  table is the one that surely has the effect (the app has `Su_33_WingsPosition` /
  `Su_33_WingsFoldVibro`).
- F-14: `F14_WingPosLeft/Right` from Heatblur's own export device (`additionalData`, "name=value;"
  with names only Heatblur's module knows); the F-14's engine values come the same way, so an F-14
  type here would have neither engine nor wings.

So by default the F-14A and TND-IDS present themselves as **Su-33** (`wing_sweep_dcs`), with
`dcsWings` = WingSweep: full FC3 engine/AoA/gun effects plus Wings Fold/Unfold while the wings sweep.
All FC3 types carry `dcsWings` = WingSweep, so with `wing_sweep_dcs = none` the F-14A goes back to
F-15C and still sends the wing value, which only plays if SimShaker's F-15C table has the effect
(probably not). A `dcs.F-14A = ...` line always wins.

**SimHub** (UDPConnector), a ShakeIt custom effect while the wings move, stronger the faster they go:

```
return $prop('UDPConnectorDataPlugin.WingMoving') ? Math.min(100, 30 + 50 * Math.abs($prop('UDPConnectorDataPlugin.WingSweepRate'))) : 0;
```

(a low frequency, 25-40 Hz, suits a hydraulic rumble; WingSweepRate is about 1.2/s at the game's rate).

### Per-plane effects: AC4 aircraft -> DCS type

AC4's aircraft id is unit +0x69 of the player's unit (player 1 also game[0x00] 0x0029F350); the
order is the ELF's code table at 0x002A1C70 (`ZERO F-5E F-4E F16C F14A ...`) and hangar-name table at
0x00384588. Checked against the code: ids 1, 6, 7 are the two-gun aircraft in `FirePlayerWeapons`
(F-5E, MIR-2000, TND-IDS), the "RETURN TO CARRIER" mask 0x00204114 is ids 2, 4, 8, 14, 21 (F-4E,
F-14A, F/A-18C, R-M01, X-02), and enemy type 0x12 (Yellow 13) is 18 = SU-37.

The rule for the defaults: the exact DCS module when SimShaker.lua feeds it from the export data
alone; otherwise the closest Flaming Cliffs type, because SimShaker drives those entirely from this
feed. Modules whose SimShaker effects read cockpit arguments or the module's own data (F-16C_50,
F-14, AV-8B, JF-17) would lose their engine and afterburner effects here.

| Id | AC4 | DCS type (default) | Why |
|---|---|---|---|
| 1 | F-5E | F-5E-3 | exact module |
| 2 | F-4E | F-4E-45MC | exact module |
| 3 | F-16C | FA-18C_hornet | DCS's F-16C_50 has no SimShaker.lua branch (its rpm comes from cockpit args); the Hornet is the nearest light multirole fighter fed from the export data |
| 4 | F-14A | Su-33 (wing_sweep_dcs; F-15C with `none`) | swing wings: see "Wing sweep". F-15C reason: SimShaker reads the F-14's engines/afterburner/wings from Heatblur's own data (`additionalData`), which AC4 cannot supply; the F-15C is the nearest twin-engine air-superiority fighter with full FC3 effects (and SimShaker's F-15C critical-AoA buffet). `dcs.F-14A = F-14B` to try the real one |
| 5 | A-10A | A-10A | exact (FC3) |
| 6 | MIR-2000 | M-2000C | exact module (panelShake 0; SimShaker's M-2000C may take its engine from cockpit args: if its rumble stays silent, `dcs.MIR-2000 = F-15C` or `MiG-29A`) |
| 7 | TND-IDS | Su-33 (wing_sweep_dcs; F-15ESE with `none`) | swing wings; otherwise the two-seat twin-engine strike F-15ESE |
| 8 | F/A-18C | FA-18C_hornet | exact module |
| 9 | F-15C | F-15C | exact (FC3) |
| 10 | MIG-29A | MiG-29A | exact (FC3) |
| 11 | F-15E | F-15ESE | exact module |
| 12 | F-117A | FA-18C_hornet | no stealth type in DCS; twin-engine single-seat attack jet. `A-10A` is the subsonic, no-afterburner alternative |
| 13 | EF-2000 | MiG-29S | no Typhoon in SimShaker; light twin-engine agile fighter (FC3) |
| 14 | R-M01 | M-2000C | Dassault delta (Rafale M lineage) |
| 15 | F-2A | FA-18C_hornet | F-16 derivative, same reason as the F-16C |
| 16 | SU-35 | Su-27 | Flanker derivative (FC3) |
| 17 | F-22A | F-15C | the F-15's successor in role (FC3) |
| 18 | SU-37 | Su-33 | canard Flanker (FC3); keeps it apart from the Su-35 |
| 19 | S-37A | J-11A | Sukhoi Flanker-family stand-in for the Berkut (FC3); a third Flanker profile |
| 20 | F-15 ACTIVE | F-15C | F-15 (FC3) |
| 21 | X-02 | F-15C | fictional; heavy twin-engine fighter (FC3) |
| 0, 22, 23 | ZERO, SOLV, F04T | F-15C, F-15C, F-4E-45MC | not selectable (23 = the opening sequence's F-4E) |

Untested against SimShaker itself: whether it accepts the feed without DCS running, and which of its
per-aircraft effects it enables for these types (its effect table per aircraft is in its settings).

## Listeners

`tools/telemetry_listen.py [port]` (Python 3) or `tools/telemetry_listen.ps1 -Port 20404` print a
status line 4 times a second and every event. `telemetry_listen.py 29375 --raw` shows the SimShaker feed.
