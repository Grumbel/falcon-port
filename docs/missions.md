# Red Flag missions

These notes describe the `*.RFM` files that Red Flag loads and saves, as
found in the GOG `FALCONCD.EXE` and its 42 missions. The names of
weapons, waypoint actions and formations come from the screens and
tables of the game. `tools/rfm.py` prints missions in readable form.

```sh
tools/rfm.py "local/Falcon Gold/LESSON2.RFM"
```

## File

A mission has a fixed size of 1504 bytes. Older files, such as most
lessons, end after 1496 and lack the last two fields. There is no header,
checksum or version. The game writes its editor state as it is, so unused
records often contain leftovers. Go by the counts and ignore the rest. All
integers are little endian.

| Offset | Size | Contents |
| --- | ---: | --- |
| `0x000` | 8 × 130 | Flights. The first four are allied, the others enemy |
| `0x410` | 2 | Number of allied flights |
| `0x412` | 2 | Number of enemy flights |
| `0x414` | 2 | Allied aircraft still available, 8 minus those in use |
| `0x416` | 2 | Enemy aircraft still available |
| `0x418` | 4 × 18 | Ground routes |
| `0x460` | 2 | Number of ground routes |
| `0x462` | 16 × 23 | Loadouts |
| `0x5d2` | 2 | Flags, see [unknown fields](#unknown-fields) |
| `0x5d4` | 2 | Number of ground units, unreliable in shipped files |
| `0x5d6` | 2 | Number of different aircraft types |
| `0x5d8` | 4 | Unknown |
| `0x5dc` | 4 | Unknown |

At takeoff the game saves the mission as `SQUADn.FLA`. This is the same
layout with one more word after `0x5d2`. It then converts the mission to
`REDFLAG.MIS` for the simulator.

## Flight

| Offset | Size | Contents |
| --- | ---: | --- |
| `0x00` | 2 | Unknown |
| `0x02` | 1 | Formation |
| `0x03` | 1 | Unknown, the armament screen changes it |
| `0x04` | 1 | Number of aircraft, 0 for an unused flight |
| `0x05` | 8 | Aircraft types |
| `0x0d` | 8 | Groups of stores for each aircraft |
| `0x15` | 1 | Number of waypoints, up to 9 |
| `0x16` | 9 × 12 | Waypoints |

Each side has at most 8 aircraft. The player starts in flight 0.

Formations count from 0: V stack, H stack, C stack, ladder, wedge, vic
and echelon.

Aircraft types index the names in `NELLIS.MSC`. That file has the offset
of a table of 16-bit name offsets in its second word.

| Type | Aircraft |
| --- | --- |
| `0x00` | F-14, Tornado, F-15, F-16, F/A-18, Kfir C7, F-4, A-4 |
| `0x08` | F-111, F-117A, A-10, AH-64, UH-60, B-52, C-130, E-3 |
| `0x10` | Cruise missile, Q5, J7, F1, F-5, FSX, FSX |
| `0x20` | MiG-29, Su-27, Mirage F1, MiG-21, MiG-19, MiG-23, Mirage 5, Mirage 3 |
| `0x28` | Su-24, MiG-27, Su-25, SA342, Mi-24, Tu-22, An-12, Il-76 |
| `0x30` | MiG-25, Q5, J7, UMF, MiG-31, Jaguar, Mirage 2000 |

The groups of stores are a bit mask. Bit 0 is the gun, bits 1 to 3
AIM-9P, AIM-9M and AIM-120, bit 4 all air-to-ground missiles and rockets,
bit 5 all bombs. The default is `0x3f`.

### Waypoint

| Offset | Type | Contents |
| --- | --- | --- |
| `0x0` | int16 | X |
| `0x2` | int16 | Y |
| `0x4` | uint16 | Altitude in hundreds of feet |
| `0x6` | uint16 | Speed in knots |
| `0x8` | uint8 | Unknown, usually `0xff` |
| `0x9` | uint8 | Action |
| `0xa` | uint8 | Target object, `0xff` for none |
| `0xb` | uint8 | Target site, `0xff` for none. Bit 7 is a flag |

The runway of Nellis is at -2092, 90, target object 0 of site `0x80`.
The coordinates have the same scale throughout the file. New waypoints
default to 8000 feet and 450 knots.

| Action | | Action | |
| ---: | --- | ---: | --- |
| 0 | Nothing | 7 | Loiter |
| 1 | CAP | 8 | Escort |
| 2 | CAS | 9 | Takeoff |
| 3 | S and D | 10 | Antiship |
| 4 | Bomb | 11 | SEAD |
| 5 | Land | 12 | SEAD ship |
| 6 | Intercept | | |

## Ground route

| Offset | Type | Contents |
| --- | --- | --- |
| `0x00` | uint8 | Number of units, the sum of the next seven counts |
| `0x01` | uint8 | Side, 1 for enemy |
| `0x02` | uint8 × 7 | Units of each type, up to 7 |
| `0x09` | uint8 | 0 |
| `0x0a` | int16 × 2 | X and Y of the start |
| `0x0e` | int16 × 2 | X and Y of the end |

The order of the types is taken from the manual and not confirmed in
the game: tanks, mechanized infantry, infantry, transports, artillery,
SAMs and AAA. The side is inferred from the lessons, which put 1 on the
targets of the player.

## Loadout

The stores of all aircraft on both sides, F-16s first, then the others in
the order of the flights. The game recomputes them at takeoff from the
masks above.

| Offset | Store | Offset | Store |
| --- | --- | --- | --- |
| `0x00` | Gun (word), 1 if loaded, or rounds | `0x0c` | Mk 82 HD |
| `0x02` | AIM-9P | `0x0d` | CBU |
| `0x03` | AIM-9M | `0x0e` | GBU-15 |
| `0x04` | AIM-120 | `0x0f` | Paveway |
| `0x05` | AGM-65B | `0x10` | AGM-88A |
| `0x06` | AGM-65D | `0x11` | AGM-45A |
| `0x07` | LAU pods of 19 rockets | `0x12`, `0x13` | Chaff and flares |
| `0x08` | Mk 82 | `0x14` | ALQ-131 |
| `0x09` | Mk 83 | `0x15` | 300 gallon tank |
| `0x0a` | Mk 84 | `0x16` | 370 gallon tanks |
| `0x0b` | Durandal | | |

Most of these were checked by loading missions with a single store and
reading the armament screen. Mk 82 HD, Paveway and the AIM-9M rest on the
tables in the executable alone. It is not known which of `0x12` and
`0x13` is chaff.

## Unknown fields

- The flags at `0x5d2` are 0 or `0xf3` to `0xff` in the shipped files.
  The game sets, clears and toggles single bits in the menus.
- The two values at `0x5d8` are mostly 0.
- Bytes 0, 1 and 3 of a flight and byte 8 of a waypoint.

## Starting a mission

The `--mission` option takes the menus like a player would. The code is
in [src/mission.c](../src/mission.c). It never relies on fixed times. All
screens are overlays in segment `5eaf` and wait for input in a shared
routine, so the return addresses on the stack tell which one is up.

| Address | Contents |
| --- | --- |
| `47d2:0132` | Current squadron, -1 for none |
| `583e:1336` | Index of the last squadron, -1 without any |
| `65f8:00fc` | Set while the player chooses an insignia |
| `70a4:13de` | Number of missions in the list |
| `70a4:13e0` | Selected mission |
| `70a4:14f2` | First visible row |
| `70a4:13fe` | Far pointer to the list, names of 20 bytes |

| Screen | Return address | Answer |
| --- | --- | --- |
| Intro | none of the below | Escape |
| War room | `0702` to `0988` | Pick or form a squadron, then **Red Flag** |
| Red Flag Control | `0387` | Select and load the mission, later **F-16 Pilots** |
| Question | `073a` | Y |
| F-16 Pilots | `02b6` | **F-16 Armament** |
| F-16 Armament | `03bd` | **Takeoff** |
| Takeoff movie | opens `MEDIA/ANM` | Escape |

The next screen can load while a click is still held and would take it
for a click on its own buttons. The host therefore releases the button as
soon as the game opens a file.
