# Key bindings

The keys come from the Falcon 3.0 reference card, the manual and the
`READF3.TXT` of version 3.05 on the game disc. Where they disagree, the
readme wins, as the latest. Not every key has been tried in the port.

The game knows keys by their position on a US keyboard, whatever layout
is active. On a German keyboard, for example, Y and Z trade places.
"Keypad" marks the numeric keypad, "+" joins keys held together.
Home, End, Page Up and Page Down act like keypad 7, 1, 9 and 3.

## Keys of the port

The Linux host handles these itself and does not pass them to the game.

| Key | Action |
| --- | --- |
| Alt+Enter | Toggle fullscreen |
| Scroll Lock | Switch between native and original 3D graphics |
| Pause | Recenter the view, only with `--vr` |

This has some side effects:

- The original uses Scroll Lock to move the cockpit view up and down, and
  Shift+Scroll Lock to toggle the lowered view for landing. Neither
  reaches the game. With a gamepad, pressing D-pad up in the front view
  should still give the heads-up view.
- Keypad / is not passed on. Use / on the main keyboard for the
  afterburner.

The [gamepad](../README.md#gamepad) and the
[model viewer](../README.md#inspect-3d-models) have their own tables.

## Flight

### Stick, throttle and systems

| Key | Action |
| --- | --- |
| Up, I or keypad 8 | Nose down |
| Down, M or keypad 2 | Nose up |
| Left, J or keypad 4 | Bank left |
| Right, L or keypad 6 | Bank right |
| [ / ] | Rudder left / right |
| + / - (also keypad) | Increase / decrease throttle. + starts the engine |
| / | Afterburner on / off |
| > / < | Increase / decrease afterburner stage |
| A | Autopilot |
| B | Speed brakes |
| F | Flaps |
| G | Landing gear |
| W | Wheel brakes |
| Ctrl+E three times | Eject |

+, > and < work without Shift, as the =, . and , keys.

### Weapons and countermeasures

| Key | Action |
| --- | --- |
| Enter (also keypad) | Select air-to-air weapon |
| Backspace | Select air-to-ground weapon |
| Space | Fire weapon, or designate the target for bombs |
| ' / ; | Increase / decrease bomb ripple |
| V | Step through the stores |
| Ctrl+K | Jettison all stores except wingtip missiles and ECM pod |
| Ctrl+F | Jettison external fuel tanks |
| Ctrl+C | Jettison ECM pod |
| E | ECM pod on / off |
| Insert or keypad 0 | Drop flares |
| Delete or keypad . | Drop chaff |

The text of the manual swaps flares and chaff. The table follows the
reference card and was checked in the game.

### Radar, HUD and navigation

| Key | Action |
| --- | --- |
| R | Radar on / standby |
| C | Switch between radar and map |
| T | Select next target |
| Z | Lock radar |
| X | Clear radar lock |
| N | Identify friend or foe (IFF) |
| F5 | NAM radar mode |
| F6 | ACM radar mode |
| Shift+F6 | Switch ACM scan pattern |
| F7 | Ground map radar on / off |
| F8 | Radar range |
| F9 | Scan azimuth |
| F10 | Scan elevation |
| Shift+F8 / F9 / F10 | The same in the opposite direction |
| Y | Rivers and roads on the ground map on / off |
| F1 / F2 | Zoom the ground map in / out |
| Shift+I / J / L / M | Move the zoom rectangle of the ground map |
| \\ | ILS HUD mode |
| Shift+\\ | Switch ILS between directional and beacon |
| H | Change HUD color |

### Views

| Key | View |
| --- | --- |
| 1 | Satellite |
| 2 | Ground |
| 3 or keypad 1 | Front |
| 4 or keypad 7 | Left |
| 5 or keypad 3 | Rear |
| 6 or keypad 9 | Right |
| 7 | Wingman, again for the next one |
| 8 or keypad * | Padlock |
| 9 | Track |
| 0 | Chase |
| Q | Missile, enemy, then target |
| U | Up |

In padlock and track view, T switches between aircraft. Press the key of
the view again to track an incoming missile.

The outside views can be moved.

| Key | Action |
| --- | --- |
| F1 / F2 | Zoom in / out |
| F3 / F4 | Rotate left / right |
| Shift+F3 / Shift+F4 | Rotate up / down |
| Ctrl with these keys | Rotate slowly |

### Wingmen and AWACS

| Key | Command |
| --- | --- |
| Shift+A / Shift+D | Break left / right |
| Shift+W / Shift+X | Break high / low |
| Shift+S | Fly straight and level |
| Shift+Z / Shift+C | Bracket left / right |
| Shift+2 / Shift+3 | Drag left / right |
| Shift+E / Shift+Q | Engage / disengage |
| Shift+F / Shift+G | Close up / spread formation |
| Shift+H | Return to base |
| Shift+R | Keep radio silence |
| Shift+N | Ask AWACS for navigation information |
| Shift+B / Shift+V | Skip the waypoint / return to the previous one |

### Game

| Key | Action |
| --- | --- |
| Esc | Menu bar, which also halts the game. End the mission here |
| P | Pause |
| Tab | Hold for 4× speed, meant for use with the autopilot |
| Shift+Tab | Lock 4× speed, Tab ends it |
| S | Sound on / off |
| Ctrl+R | Flight recorder (AVTR) on / off |
| Ctrl+S | Save the recording |
| Alt+X | Exit the game |

In the menu bar, press the underlined letter of an entry.

## Menus and maps

| Key | Action |
| --- | --- |
| Arrow keys | Move the cursor |
| Enter | Select |
| Tab | Next area of the screen |
| Esc | Back |
| + / - | Zoom the map in / out |
| Left Shift+arrow keys | Drag the waypoint under the cursor |
| Right Shift+arrow keys | Scroll the map |
| Alt+X | Exit the game |

With a mouse, the left button drags waypoints and the right one scrolls.

## Replay and ACMI

| Key | Action |
| --- | --- |
| V / B | Play / stop |
| N | Step a frame, hold to run |
| M | Fast forward |
| < / > | Previous / next index |
| P, then ; / ' | Move the tape left / right, P again to play |
| C | Reset the counter |
| Tab | Switch between ACMI and replay |
| L | Load or save a tape |
| Enter | Hide the control panel |
| Esc | Leave |
| F1 / F2 | Zoom in / out |
| F3 / F4 | Rotate left / right |
| F5 / F6 | Rotate up / down |
| 1 | Satellite view |
| 2 | Enemy view |
| 3 / 4 / 5 / 6 | Front / left / rear / right view |
| 7 | Wingman view |
| 8 | Missile view |
| 9 | Track view |
| 0 | Independent view |

The arrow keys, Page Up and Page Down move the camera of the independent
view. These keys work only in ACMI mode:

| Key | Action |
| --- | --- |
| [ / ] | Lengthen / shorten the trails |
| F7 | Altitude lines on / off |
| F8 | Plane information |
| F9 / F10 | Next / previous plane |

In the dialog for tapes, L loads, S saves, Up and Down select a tape, Page
Up and Page Down turn the page, Tab clears the file name and Esc cancels.

## Multiplayer

The port does not support multiplayer. In the original, the backquote key opens the chat,
Alt+Q ends the mission for the caller and Alt+A aborts it.
