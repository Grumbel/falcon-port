# Falcon 3.0 Gold on Linux

The Linux host runs the original 16-bit `FALCONCD.EXE` in Unicorn.
C code handles DOS and BIOS calls, timers, expanded memory, VGA and
sound hardware. SDL3 plays audio and handles the keyboard, mouse and
gamepad.
The flight model and game logic run in the original executable. OpenGL
draws the 3D world at the resolution of the window, behind the original
cockpit and HUD pixels.

The opening Spectrum HoloByte logo uses 320×400 pixels. Falcon changes
the VGA scanline repetition within mode 13h to switch between that
resolution and the usual 320×200. Both fill the same 4:3 display.

## Play

Enable Nix flakes and run these commands from the checkout. Skip the
extraction step if `local/Falcon Gold/` already contains the game.

```sh
nix run .#extract
nix run .
```

The extractor looks for `../setup_falcon_gold_3.05_(28044).exe`.
To use an existing GOG installation elsewhere, pass its directory.

```sh
nix run . -- "/path/to/Falcon Gold"
```

- Press Esc through the intro and stop when the command center appears.
  Click **Instant Action** in the upper right to enter the F-16 cockpit.
  Hold the right arrow to bank.
- `--mission LESSON1` goes straight to the cockpit of a Red Flag mission,
  see [below](#red-flag-missions).
- All keys are listed in [key bindings](docs/keybindings.md).
- Press Alt+Enter to toggle fullscreen.
- Press Scroll Lock to switch between the native and the original 3D
  graphics. `--classic` starts with the original. Without OpenGL 3.3
  the game falls back to it.
- At low altitude, dots on land and white crests on water show how fast
  you move. They are an addition to the original. `--no-speckle` leaves
  them out.
- Hills are visible up to 64 km away. The original ends them after 12 km
  below 2500 feet and after 3 km close to the ground.
- `--vr` uses an OpenXR headset, see [below](#virtual-reality).
- The original settings can leave the game silent. In **System Setup**,
  select **SNDBLASTER** under **Sound and Music**, turn **Music** on
  and select **Done**.

The host reads the game directory as drive C and the ISO 9660 image
`game.gld` as drive D. It redirects writes to `falcon-saves/` inside the
installation, keeping changes separate from the original files. Use
`--saves DIR` for another location.

## Red Flag missions

Start any mission of the Red Flag list by name, including your own.

```sh
nix run . -- --mission LESSON1
```

The host takes the menus by itself in about 20 seconds. It ignores
your input until the flight loads. Without a squadron it forms one in the
save directory, otherwise it picks an existing one. The armament stays as
stored in the mission.

The missions are the `*.RFM` files in the game and save directories. Print
them with `tools/rfm.py`, or read about the [format](docs/missions.md).

## Gamepad

The game sees a gamepad as a CH FlightStick Pro with rudder pedals.
Connect it before you open **System Setup** and select **CH PROSTICK**
under **Flight Control**. Without a gamepad the game reports
**UNDETECTED**.

| Gamepad | Falcon |
| --- | --- |
| Left stick | Stick |
| Right stick left / right | Rudder |
| Right / left trigger | Advance / pull back the throttle, which stays where you leave it |
| A / B | Fire / select weapon |
| X / Y | Speed brakes / switch between air-to-air and air-to-ground |
| D-pad | Forward, left, right and padlock (down) view |

A to Y are named by their position on an Xbox controller. The game
calibrates the stick before the first flight. Follow the prompts, press
Y to activate the throttle and the rudder, then S to save the result as
the default. To calibrate the throttle, hold the right trigger for one
second and the left one for two.

- Full throttle engages the afterburner. Pulling it all the way back
  stops the engine. Advance it a little and press + to start again.
- If you decline the throttle, the + and - keys control it instead.
- Like the real stick, it sends one button at a time. The D-pad wins
  over the buttons, and the latest button over earlier ones.
- Avoid **THRUSTMSTR**, which expects a different hat and has no
  throttle.

## Virtual reality

Start the OpenXR runtime, such as SteamVR or Monado, then run

```sh
nix run . -- --vr
```

The view faces the direction set in the runtime, so recenter it there.
Pause overrides this with your current head position and heading. The world
surrounds you at its real scale, with the cockpit in front and the HUD
focused in the distance. Menus appear on a flat screen, and so does the
flight while Scroll Lock selects the original graphics. Keyboard and
mouse work as usual, and so does a gamepad. The window mirrors the left eye. If the runtime
quits, the game continues in the window.

SteamVR needs X11 or XWayland. Under Wayland, set
`SDL_VIDEO_DRIVER=x11`. VR has been tested on Monado's simulated headset.
It starts on SteamVR, but the view in a real headset is unverified.

## Inspect 3D models

The standalone viewer reads the installed game files directly. Start
with the F-14 in `OBJECTS`, inspect the player F-16, or try the M60
with a GLES 2.0 context. The default is OpenGL 3.3 core.

```sh
nix run .#viewer
nix run .#viewer -- --archive FALCOBJ.BIN
nix run .#viewer -- --gles2 --model 34
```

Append a game directory to use a different installation. Model, level
and pose numbers start at zero.

| Control | Action |
| --- | --- |
| Tab | Next archive |
| Up / Down or click a row | Select a model |
| Left / Right | Step through levels of detail |
| Space | Step through stored poses, including wing sweep and gear |
| Left drag / right drag / wheel | Orbit / pan / zoom |
| 1 / 2 / 3 / R | Front / side / top / reset camera and selection highlight |
| W | Cycle lighting, original palette, edges and wireframe |
| Comma / period | Inspect the preceding or following draw primitive |
| H / Esc | Toggle the interface / exit |

List and validate all levels, poses and views in an archive without
opening a window. With Mesa, capture a specific pose headlessly.

```sh
nix run .#viewer -- --archive SOBJECTS --list
SDL_VIDEO_DRIVER=offscreen nix run .#viewer -- \
  --model 0 --lod 0 --pose 7 --palette --hide-ui --snapshot local/f14.png
```

See [model format notes](docs/models.md) for the archive list,
offsets, rendering assumptions and unsupported records.

### Compare a player draw with DOS

Record an Instant Action flight, verify the trace against
`FALCOBJ.BIN` without a display and inspect an individual draw.
The recorder requires a new output file. The replay uses chase view,
lowers the landing gear, banks and switches to satellite view.

```sh
SDL_VIDEO_DRIVER=dummy SDL_AUDIO_DRIVER=dummy nix run . -- \
  --replay tests/player.txt --trace-player local/player.trace \
  --snapshot 40000 local/player.png
nix run .#viewer -- --player-trace local/player.trace --list
nix run .#viewer -- --player-trace local/player.trace --draw 50 --palette
```

Draw numbers start at zero and depend on emulator speed. Pick a row
from the listing. Left and Right step one draw, Page Up and Page Down
step ten. Click a row to jump to it. Pan, zoom, style and primitive
inspection still work. The camera follows the recorded transform.
Use `--gles2` or `--snapshot` as in the regular viewer.

With new traces, `--palette` selects **DOS** mode. It displays the
reconstructed scanlines in display-list order with the captured VGA
palette. Press W to cycle between this and the 3D inspection styles.
Comma and period select a primitive. DOS mode shows its remapped
palette index or `REJECTED` if no part survived. The headless listing
checks each clipped face and line segment, plus both X endpoints of
every polygon scanline. Older `F3D1` traces retain the original checks
and depth-buffered palette view.

To record interactively, run `nix run . -- --trace-player local/flight.trace`.
Enter Instant Action and press 0 for chase view. Only completed player
mesh draws are recorded. An empty trace can mean the replay needs more
time to load. See the [trace format and limits](docs/models.md#dos-player-trace).

## Compare with DOSBox-X

```sh
nix run .#falcon
```

The reference launcher also accepts a game directory. It starts
`FALCONCD.EXE` in DOSBox-X with aspect correction and uses its own
`cloud_saves/` overlay. Configure sound separately in each version.

## Tests

`nix flake check` assembles small DOS programs and builds a test CD.
It exercises MZ relocation, repeated divide exceptions, EMS banking,
planar VGA, resolution changes, mouse callbacks, CD reads and save
isolation without game data. It also checks the mission names. The Unicorn patch lets Falcon handle
successive divide overflows in its projection calculations. A separate
viewer check decodes synthetic models, rejects invalid references and
renders a triangle with software Mesa under both graphics profiles.
Another check composites a synthetic scene with VGA pixels, and one
measures the joystick like the game does.

With the game installed, capture an Instant Action frame headlessly.

```sh
SDL_VIDEO_DRIVER=dummy SDL_AUDIO_DRIVER=dummy nix run . -- \
  --replay tests/instant-action.txt --snapshot 16500 local/cockpit.png
```

Replay timestamps start at launch, in milliseconds. Mouse coordinates
use 320×200 game pixels. `500 axis leftx -32768` moves a gamepad axis and
`500 down pad-a` presses a button, with the names of SDL. Replays ignore
connected gamepads. To synchronize input with loading, put
`after-open COCKPIT` on a separate line before the next event. Times
then start from the next successful DOS open of that file. Use uppercase
paths without a drive letter and with forward slashes.

The snapshot timer always starts at launch. It saves the active VGA
resolution before aspect correction. `--screenshot` saves the window
instead and needs `SDL_VIDEO_DRIVER=offscreen` for native graphics
without a display. Both can be repeated in time order, the last one
exits. `--size 1920x1440` sets the window size. Add `--virtual-clock`
to get the same frames on every run, see [native 3D graphics](docs/renderer.md).
Use `--snapshot 9000 local/logo.png` without a replay to capture the
320×400 logo. Set `FALCON_TRACE=1` to log resolution changes,
interrupts, file access and input events.

## Scope

The intro, command center and Instant Action have been tested on x86-64
Linux. The audio code uses Nuked OPL3 for FM synthesis and SDL streams
for Sound Blaster samples. FM music has been captured through SDL's
disk driver. Digitized effects in flight reach the audio stream at their
full rate of 5120 samples per second. Full campaigns still need testing.
Multiplayer, Roland MIDI and PC speaker emulation are unsupported. VR
still needs testing on a real headset.

## Get the game files

Place the GOG offline installer `setup_falcon_gold_3.05_(28044).exe`
one directory above this checkout. Extract it once with

```sh
nix run .#extract
```

This verifies the DOS executable and CD image against the hashes in
`tools/reference.sha256`. It refuses to overwrite an existing installation.
You can supply both paths explicitly.

```sh
nix run .#extract -- "/path/to/installer.exe" "/path/to/Falcon Gold"
```

### Alternative download via Heroic

Sign in to Heroic with a GOG account that owns Falcon Gold, then run

```sh
nix run .#download
```

This uses Heroic's `gogdl` to fetch the English Windows release (build
`52095451761007213`) and checks the SHA-256 hashes of the DOS executable
and CD image. It can resume an interrupted download and refuses to
overwrite a completed installation. For a nonstandard Heroic config
location, use `nix run .#download -- /path/to/heroic/gog_store/auth.json`.

Game data and download manifests stay under the ignored `local/`
directory. The flake builds only the tools. Once installed, the game
can run offline without Heroic.
