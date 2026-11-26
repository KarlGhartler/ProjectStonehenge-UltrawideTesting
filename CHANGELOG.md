# Changelog (local fork)

## 2026-11-26 - telemetry branch
- Telemetry over UDP for bass shakers and dashboards (docs/port/telemetry.md): player 1's speed,
  altitude, throttle, afterburner, air brake, stall, G-load, attitude and rates, damage, and gun,
  missile, bomb, special-weapon and hit events (counters + pulses), the game's rumble motors.
  JSON on 127.0.0.1:20404 by default; optional SimShaker for Aviators DCS-style feed.
  Config: optional %LOCALAPPDATA%\ProjectStonehenge\telemetry.ini (never written by the port).
- Game code: host-only counters in FirePlayerWeapons (FireBullet / FireMissile / FireSpecialWeapon)
  and the UpdateUnitStates damage step; guest RAM and game logic unchanged.
- tools/telemetry_listen.py and tools/telemetry_listen.ps1; tests/test_telemetry.cpp.
