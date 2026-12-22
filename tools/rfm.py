#!/usr/bin/env python3
# SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>
"""Print Red Flag missions (*.RFM). See docs/missions.md for the format."""
import argparse
import struct
import sys
from pathlib import Path

FORMATIONS = "V-stack H-stack C-stack ladder wedge vic echelon".split()
ACTIONS = ("nothing", "CAP", "CAS", "S and D", "bomb", "land", "intercept", "loiter", "escort",
           "takeoff", "antiship", "SEAD", "SEAD ship")
# The names in NELLIS.MSC
AIRCRAFT = dict(enumerate((
    "F-14", "Tornado", "F-15", "F-16", "F/A-18", "Kfir C7", "F-4", "A-4", "F-111", "F-117A",
    "A-10", "AH-64", "UH-60", "B-52", "C-130", "E-3", "cruise missile", "Q5", "J7", "F1", "F-5",
    "FSX", "FSX")))
AIRCRAFT |= dict(enumerate((
    "MiG-29", "Su-27", "Mirage F1", "MiG-21", "MiG-19", "MiG-23", "Mirage 5", "Mirage 3", "Su-24",
    "MiG-27", "Su-25", "SA342", "Mi-24", "Tu-22", "An-12", "Il-76", "MiG-25", "Q5", "J7", "UMF",
    "MiG-31", "Jaguar", "Mirage 2000"), 0x20))
UNITS = "tanks", "mech inf", "infantry", "transports", "artillery", "SAMs", "AAA"
STORES = {2: "AIM-9P", 3: "AIM-9M", 4: "AIM-120", 5: "AGM-65B", 6: "AGM-65D", 7: "LAU",
          8: "Mk 82", 9: "Mk 83", 10: "Mk 84", 11: "Durandal", 12: "Mk 82 HD", 13: "CBU",
          14: "GBU-15", 15: "Paveway", 16: "AGM-88A", 17: "AGM-45A", 20: "ALQ-131",
          21: "fuel 300", 22: "fuel 370"}


def name(names, i):
    try:
        return names[i]
    except (IndexError, KeyError):
        return f"{i:#x}"


def dump(data):
    if len(data) not in (1496, 1504):
        raise ValueError(f"expected 1496 or 1504 bytes, not {len(data)}")
    aircraft = 0
    for i in range(8):
        flight = data[i * 130:(i + 1) * 130]
        count, points = flight[4], flight[0x15]
        if count > 8 or points > 9:
            raise ValueError(f"flight {i} has {count} aircraft and {points} waypoints")
        if not count:
            continue
        aircraft += count
        types = ", ".join(name(AIRCRAFT, t) for t in flight[5:5 + count])
        side = "allied" if i < 4 else "enemy"
        print(f"  flight {i} {side}: {types}, {name(FORMATIONS, flight[2])}")
        for j in range(points):
            x, y, altitude, speed, _, action, target, site = struct.unpack_from(
                "<hhHH4B", flight, 0x16 + 12 * j)
            at = "" if target == site == 0xff else f", target {target:#x} at {site:#x}"
            print(f"    {x:6} {y:6} {altitude * 100:6} ft {speed:4} kt "
                  f"{name(ACTIONS, action)}{at}")
    routes, = struct.unpack_from("<H", data, 0x460)
    if routes > 4:
        raise ValueError(f"{routes} ground routes")
    for i in range(routes):
        route = data[0x418 + 18 * i:0x42a + 18 * i]
        units = ", ".join(f"{n} {unit}" for n, unit in zip(route[2:9], UNITS) if n)
        x0, y0, x1, y1 = struct.unpack_from("<4h", route, 10)
        print(f"  route {i} {'enemy' if route[1] else 'allied'}: {units} "
              f"from {x0} {y0} to {x1} {y1}")
    for i in range(min(aircraft, 16)):
        load = data[0x462 + 23 * i:0x479 + 23 * i]
        stores = [f"gun {struct.unpack_from('<H', load)[0]}"]
        stores += [f"{load[k]} {store}" for k, store in STORES.items() if load[k]]
        print(f"  loadout {i}: {', '.join(stores)}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("files", nargs="+", type=Path)
    status = 0
    for path in parser.parse_args().files:
        print(path.name)
        try:
            dump(path.read_bytes())
        except (OSError, ValueError) as error:
            print(f"{path}: {error}", file=sys.stderr)
            status = 1
    return status


if __name__ == "__main__":
    sys.exit(main())
