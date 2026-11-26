#!/usr/bin/env python3
"""Print Project Stonehenge telemetry packets (docs/port/telemetry.md).

Usage: python tools/telemetry_listen.py [port]          (default 20404)
       python tools/telemetry_listen.py 29375 --raw     (any UDP feed, printed as received)

Shows one status line a few times a second and a line for every event (gun, missile, bomb,
special weapon, hit, stall, afterburner). Only listens; Ctrl+C stops it.
"""
import json
import socket
import sys
import time

port = int(sys.argv[1]) if len(sys.argv) > 1 and sys.argv[1].isdigit() else 20404
raw = "--raw" in sys.argv
sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
sock.bind(("0.0.0.0" if raw else "127.0.0.1", port))
sock.settimeout(1.0)
print(f"listening on UDP {port} ... (start a mission in ProjectStonehenge-telemetry.exe)")

prev = {}
last_status = 0.0
count = 0
while True:
    try:
        data, _ = sock.recvfrom(65535)
    except socket.timeout:
        continue
    except KeyboardInterrupt:
        break
    count += 1
    if raw:
        print(data.decode("utf-8", "replace"))
        continue
    try:
        d = json.loads(data)
    except ValueError:
        print("not JSON:", data[:120])
        continue
    events = []
    for key, label in (("GunRounds", "GUN"), ("Missiles", "MISSILE"), ("Bombs", "BOMB"), ("Specials", "SPECIAL"), ("Hits", "HIT")):
        if key in prev and d.get(key, 0) != prev.get(key, 0):
            events.append(label)
    if "HIT" in events:
        events[-1] = f"HIT dmg={d['HitDamage']} flags=0x{d['HitFlags']:02X} -> DamagePct {d['DamagePct']:.0f}%"
    if "SPECIAL" in events:
        events.append(f"(special id {d['SpecialId']})")
    if prev is None or d.get("AircraftId") != prev.get("AircraftId"):
        print(f"aircraft {d.get('AircraftId')} {d.get('AircraftName', '')} -> SimShaker {d.get('DcsName', '')}")
    for key, label in (("StallWarning", "STALL"), ("AfterburnerOn", "AFTERBURNER"), ("MissileAlert", "MISSILE ALERT"), ("WingMoving", "WINGS MOVING")):
        if prev and d.get(key) != prev.get(key):
            events.append(label + (" on" if d.get(key) else " off") + (f" (sweep {d.get('WingSweep', 0):.2f})" if key == "WingMoving" else ""))
    if events:
        print(f"  [{d['Tick']:>7}] " + "  ".join(events))
    now = time.time()
    if now - last_status > 0.25:
        last_status = now
        print(f"seq {d['Seq']:>7} run={d['Running']} ctl={d['InControl']} pause={d['Paused']} "
              f"spd {d['SpeedKmh']:6.0f} km/h alt {d['AltitudeM']:6.0f} m thr {d['Throttle']:.2f} "
              f"ab {d['Afterburner']:.2f} G {d['GLoad']:4.1f} stall {d['Stall']:.2f} "
              f"dmg {d['DamagePct']:3.0f}% gun {d['GunFiring']} ammo {d['GunAmmo']} "
              f"msl {d['MissilesLeft']} sp {d['SpecialsLeft']} rumble {d['RumbleSmall']}/{d['RumbleLarge']}")
    prev = d
