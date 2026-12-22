# Falcon 3.0 Gold on Linux

The first milestone runs the original DOS game in DOSBox-X. It provides
a reference for a native Linux port using SDL3 for video, audio and input.
The longer-term rendering targets are GLES 2.0, OpenGL 3.3 and VR.

## Run the reference

From this checkout with Nix flakes enabled, run

```sh
nix run .
```

The launcher expects the GOG installation in `local/Falcon Gold/`.
To use an existing installation elsewhere, pass its directory directly.

```sh
nix run . -- "/path/to/Falcon Gold"
```

The launcher starts `FALCONCD.EXE` directly, skipping GOG's game selector.
It mounts the game directory as C: and the CD image `game.gld` as D:.
DOSBox-X uses a writable `cloud_saves/` overlay inside the game directory
for squadron files, settings and campaigns. The launcher uses DOSBox-X
defaults with 4:3 aspect correction.

For a quick check, press Esc through the intro screens. At the command
center, move the pointer over **Instant Action** in the upper right and
press Enter. The F-16 cockpit should appear with a working HUD and radar.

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
