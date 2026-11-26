# Changelog (local fork)

## 2026-11-26 - telemetry branch: wing sweep
- WingSweep (0..1), WingSweepRate, WingMoving, HasWingSweep in the JSON for the aircraft with moving
  wings (F-14A, TND-IDS, X-02 wingtips): moving-part node 19 (aircraft block 3, speed-driven).
- SimShaker: dcsWings = the sweep for the FC3 types; the F-14A and TND-IDS present as Su-33 by
  default (telemetry.ini `wing_sweep_dcs`, `none` = F-15C / F-15ESE) so its Wings Fold/Unfold effect
  plays while they sweep. SimHub formula in docs/port/telemetry.md.

## 2026-11-26 - telemetry branch: per-plane SimShaker types
- AC4 aircraft id (unit +0x69) in the telemetry: AircraftId, AircraftName and DcsName in the JSON.
- SimShaker feed: `name` = a DCS type per AC4 aircraft (exact module where SimShaker feeds it from
  the export data, nearest Flaming Cliffs type otherwise; table in docs/port/telemetry.md), with the
  per-type fields of SimShaker.lua (FC3 mcpState/flaps/canopy/wings, rpm, M-2000C panelShake, F-14
  additionalData). Override per plane in telemetry.ini: `dcs.F-14A = F-14B`.
- Export-core stand-in (127.0.0.1:12842 TCP, 12843 UDP; `simshaker_exportcore`): new_unit on connect
  and plane change, newdata with _UNITTYPE and the subscribed arguments (afterburner, air brake;
  others 0); subscriptions are logged.

## 2026-11-26 - telemetry branch
- Telemetry over UDP for bass shakers and dashboards (docs/port/telemetry.md): player 1's speed,
  altitude, throttle, afterburner, air brake, stall, G-load, attitude and rates, damage, and gun,
  missile, bomb, special-weapon and hit events (counters + pulses), the game's rumble motors.
  JSON on 127.0.0.1:20404 by default; optional SimShaker for Aviators DCS-style feed.
  Config: optional %LOCALAPPDATA%\ProjectStonehenge\telemetry.ini (never written by the port).
- Game code: host-only counters in FirePlayerWeapons (FireBullet / FireMissile / FireSpecialWeapon)
  and the UpdateUnitStates damage step; guest RAM and game logic unchanged.
- tools/telemetry_listen.py and tools/telemetry_listen.ps1; tests/test_telemetry.cpp.
