# Native 3D graphics

The guest still runs its own renderer. The host watches it, collects the
geometry before projection and draws it again with OpenGL 3.3 at the
resolution of the window. The cockpit, HUD, instruments, menus and
anything not covered below keep the original VGA pixels.

## Capture

[scene.c](../src/scene.c) reads guest memory at basic block boundaries
in the resident segment `177c` of the GOG `FALCONCD.EXE`. It compares
the code at these addresses first and stays off for other versions.
Workspace offsets are in segment `731e`.

| Code | Observation |
| --- | --- |
| `069b` | Horizon with haze. Calls `1066` for the sky and ground, then shades two strips along the horizon. |
| `1066` | Horizon alone. The colors are at workspace `346e` (sky) and `346d` (ground). |
| `a0ce` | Polygon, for terrain and models alike. DS:SI points to the count followed by references into the transformed points at workspace `441e`. The byte at CS:7a enables culling, CS:7b the 8×8 fill mask at CS:50. CS:6a has the final color. |
| `a257` | A polygon that survived culling and clipping, including its outline. |
| `9790`, `97d3` | Connected lines and one visible segment. |

The viewport is at CS:0c–12, the center at CS:14 and CS:16. The focal
length is the word at CS:1a minus two. The nine words at workspace
`3820` rotate world to camera space. The middle row is the direction
down, which defines the horizon in every attitude.

Transformed points are whole units, which wobble visibly on a large
screen. For models the capture repeats the rotation in floating point
from the source vertices. It keeps the guest's value if the two differ
by more than four units, as for terrain, which uses another transform.

## Compositing

While the guest is inside one of the drawing routines, every VGA write
marks its pixel with the number of the current scene. All other writes
clear the mark. Copies through the VGA latches carry the marks along.
A scene ends when the guest changes the display address.

[native.c](../src/native.c) finds the scene with the most marks on the
visible page among the last four. It draws the commands in the guest's
order without a depth buffer, then covers them with all pixels that lack
the mark. Drawing code unknown to the capture thus shows up as original
pixels in the right place. This includes explosion and smoke sprites.

The original fills at least one pixel per row. Polygons thinner than a
VGA pixel get an outline, so distant aircraft don't disappear. The
canopy's checkerboard mask turns into transparency.

## Verification

`--virtual-clock` advances the guest by a fixed 250 ns per basic block.
A replay with fresh saves then gives identical frames on each run,
regardless of the machine's load. `tools/compare.py` (Python with
Pillow) scales a screenshot to the VGA size and counts pixels without a
matching color among the neighbors in the original page.

```sh
SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy nix run . -- \
  --virtual-clock --saves "$(mktemp -d)" --replay tests/player.txt \
  --snapshot 30000 local/vga.png --screenshot 30000 local/window.png
tools/compare.py local/vga.png local/window.png
```

In cockpit, chase, satellite, track and padlock views of Instant Action
the difference stayed below 0.4% of the pixels. The remainder lies on
terrain edges, where the guest rounds clipped points, and on outlines.
Ground attack, night palettes and the other aircraft are untested.
