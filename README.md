# Falcon 3.0 Gold on Linux

The Linux host runs the original 16-bit `FALCONCD.EXE` in Unicorn.
C code handles DOS and BIOS calls, timers, expanded memory, VGA and
sound hardware. SDL3 presents the game at a 4:3 aspect ratio, plays
audio and handles the keyboard and mouse. The flight model, game logic
and 3D rendering still run in the original executable.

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
- Press Alt+Enter to toggle fullscreen.
- The original settings can leave the game silent. In **System Setup**,
  select **SNDBLASTER** under **Sound and Music**, turn **Music** on
  and select **Done**.

The host reads the game directory as drive C and the ISO 9660 image
`game.gld` as drive D. It redirects writes to `falcon-saves/` inside the
installation, keeping changes separate from the original files.

## Compare with DOSBox-X

```sh
nix run .#falcon
```

The reference launcher also accepts a game directory. It starts
`FALCONCD.EXE` in DOSBox-X with aspect correction and uses its own
`cloud_saves/` overlay. Configure sound separately in each version.

## Test the host

`nix flake check` assembles small DOS programs and builds a test CD.
It exercises MZ relocation, repeated divide exceptions, EMS banking,
planar VGA, resolution changes, mouse callbacks, CD reads and save
isolation without game data. The Unicorn patch lets Falcon handle
successive divide overflows in its projection calculations.

With the game installed, capture an Instant Action frame headlessly.

```sh
SDL_VIDEO_DRIVER=dummy SDL_AUDIO_DRIVER=dummy nix run . -- \
  --replay tests/instant-action.txt --snapshot 16500 local/cockpit.png
```

The replay uses milliseconds from startup and mouse positions in
320×200 game pixels. Loading time can affect the timing. The snapshot
saves the active VGA resolution before aspect correction and exits.
Use `--snapshot 9000 local/logo.png` without a replay to capture the
320×400 logo. Set `FALCON_TRACE=1` to log resolution changes,
interrupts, file access and input events.

## Scope

The intro, command center and Instant Action have been tested on x86-64
Linux. The audio code uses Nuked OPL3 for FM synthesis and SDL streams
for Sound Blaster samples. FM music has been captured through SDL's
disk driver. Digitized speech and full campaigns still need testing.
Joystick input, multiplayer, Roland MIDI and PC speaker emulation are
unsupported. Native GLES 2.0, OpenGL 3.3 and VR rendering are future work.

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
