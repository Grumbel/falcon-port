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
| `8826` | Part of the height field, with one color or a shade per corner if CS:82cb is set. AL has the color, DS:SI the count and offsets of the points at BX. Called from `09ca:24ca`. |
| `9790`, `97d3` | Connected lines and one visible segment. |
| `7389` | Bitmap of a fixed size. The sun is an object seven million units away. |
| `7618` | Bitmap that scales with the distance, for smoke and explosions. |
| `1f01` | Distant object as a single pixel. SI has the color. |

The viewport is at CS:0c–12, the center at CS:14 and CS:16. The focal
length is the word at CS:1a minus two. The nine words at workspace
`3820` rotate world to camera space. The middle row is the direction
down, which defines the horizon in every attitude.

Transformed points are whole units, which wobble visibly on a large
screen. The capture repeats the calculation in floating point and keeps
points relative to the camera along the world axes (east, down, north).
It falls back to the guest's value, turned back into world axes, if the
two directions disagree.

Objects (`1d26`, `1d6e`) and terrain tiles (`91b4`) start with 32-bit
north, east and up coordinates at DS:DI. One unit is half a foot. The
size word at +20h gives the scale. A model unit is 16/size world units,
or -size/16 if negative, and flag 80h at +24h selects 16. Terrain uses
size world units. Both are multiplied by two to the power of CS:26.
Workspace `3838` rotates the model to world axes unless CS:7d is set.

The height field consists of three nested grids of 8x8 points with
spacings of 0ccdh units times 16, 4 and 1, at `69d1:0c65`, `1465` and
`1c65`. The guest adds up rounded steps in camera space. The capture
starts from the operands that `09ca:3f5d` patches into its code and from
the heights at `69d1:47a9`, `4769` and `46e9` instead. The files `ALT.*`
hold the heights in steps of 256 units, with an index of 32x32 regions
at 1000h and 16x16 heights for each from 1800h.

## Distant hills

At `09ca:35c2` the guest selects the grids by the altitude above the
ground. The coarse one ends 48 km ahead, the middle one 12 km and the
fine one 3 km. This is the selection for the two highest levels of
detail, lower ones leave out more.

| Altitude | Grids |
| --- | --- |
| Above 32000 ft | Coarse, none from 41000 ft |
| Above 2500 ft | Coarse and middle |
| Below 2500 ft | Middle |
| Below 250 ft | Middle and fine |
| Below 50 ft | Fine |

Mountains thus appeared late in low flight. When the guest starts with
the hills at `09ca:38e0`, the capture adds all visible squares of the
map up to 64 km away, from the farthest to the nearest. They have the
2 km spacing of the middle grid at any distance and fade in over the
last 16 km. The two finer grids of the guest cover them nearby, with its
objects in between. Its coarse grid is left out, as the map replaces it.

`09ca:1387` reads a height. The segment at 09ca:48 holds 5x5 regions
from 1f40h, centered on the region at 09ca:6e (column) and 70 (row).
They form a ring that starts at column 09ca:6c and row 6d. Rows run
south. Heights from 60h mean that there are no hills. The segment at
09ca:4a has two bits for each 4x4 points at 4040h, the kind of ground.
Every kind has eight colors from palette index 208, and 24 above them
the same in haze, used from a distance of 65536 units times two to the
power of 09ca:164. The slope selects one of the eight, see `09ca:25e8`.

Objects beyond the guest's own grids don't know about these hills and
show through them. The original graphics keep their range.

## Bitmaps

Bitmaps start at ES:SI with the offset of the center as two words, a
flag for packed pixels, the transparent color, the largest size in
pixels, the width in bytes, the height and 16 colors for the packed
format. With size +20h of the object, a pixel measures size/512 units,
times two to the power of CS:26. The regular view keeps the guest's
limit on the size. The panorama ignores it, so explosions keep growing.

## Compositing

While the guest is inside one of the drawing routines, every VGA write
marks its pixel with the number of the current scene. All other writes
clear the mark. Copies through the VGA latches carry the marks along.
A scene ends when the guest changes the display address.

[native.c](../src/native.c) finds the scene with the most marks on the
visible page among the last four. It draws the commands in the guest's
order without a depth buffer, then covers them with all pixels that lack
the mark. Drawing code unknown to the capture thus shows up as original
pixels in the right place.

The original fills at least one pixel per row. Polygons thinner than a
VGA pixel get an outline, so distant aircraft don't disappear. The
canopy's checkerboard mask turns into transparency.

## Ground speckle

Flat ground of one color gives no sense of motion, so the renderer adds
marks that the original does not have. The capture reads the camera's
position (north, east, up) through the far pointer at CS:5c. A hash of
each cell of the world grid places one mark, which therefore stays where
it is. Cells of 120, 40 and 13 m reach 1500, 600 and 200 m from the
camera, and marks fade out over the outer half.

The plane at sea level, terrain tiles in palette color 199 (water) or
204 (land) and the height field each draw their own marks directly after
their surface. Whatever the guest draws later covers them, such as
roads, hills and objects. Dots on land are lighter or darker than the
ground. On water the marks are short white lines, parallel to the
surface. White follows the brightness of the ground color at night.

## Panorama

The guest skips everything outside its field of view of 53 degrees and
picks terrain by heading. [panorama.c](../src/panorama.c) obtains the
rest without touching the game. When the world drawing code at
`2774:0708` has loaded the view angles (`177c:3b4b`), it copies the RAM,
registers and expanded memory. Four threads with their own Unicorn
engine continue from there, level and facing 0, 90, 180 and 270 degrees,
up to the end of the world at `177c:3195`.

Meshes are rejected outside |X| or |Y| = Z / 2. The copies divide the
first two columns of the camera matrix by 4 and 16 at `177c:3b55`, which
covers 63 degrees to both sides and 83 degrees up and down. Their
rasterizer returns immediately. The renderer limits each copy to its
quarter turn with clip planes and applies the camera of the original.

`--look YAW,PITCH` turns this view in the window. With `--look 0,0` it
has to match the original just like the regular renderer.

## Virtual reality

With `--vr` the emulation runs in its own thread, so the headset keeps
its frame rate whatever the guest does. When the guest flips the page,
the thread publishes the pixels, marks and palette. The main thread
pairs them with the panorama of the same scene, handles SDL and draws
both eyes in [vr.c](../src/vr.c). Without a panorama it shows the page
on a screen two meters away.

The origin and heading of OpenXR's local space match the guest's camera.
Pause moves them to the current head until the runtime recenters.

Seven routines of the VGA driver draw the lines, text, tracers and the
seeker circle of the HUD. Their pixels get mark 255 where they cover the
world. On the frame, instruments and message boxes they stay part of
those. The mark lasts until the routine returns, since an interrupt can
leave the driver in the middle of a symbol. The HUD is drawn 500 m away
and stays on its targets when the head moves. The remaining pixels form
the cockpit at 0.8 m. Both follow the rays of the original camera, which
cover 53 degrees.

Like on the real glass, symbols are only visible through the frame. A
flood fill from the center of the view finds the opening on each page,
and the shader follows the line of sight of each eye back to it. If the
fill reaches the sides, as in views from outside, nothing is cut off.
Leaning far to the side therefore hides part of the HUD.

Known limits:

- Tracers have no position in space. They appear at the distance of the
  HUD and only inside its frame.
- The world moves at the frame rate of the guest. Only the head's motion
  is smooth.

SteamVR's `vrclient.so` needs `libuuid.so.1`, `libGL.so.1` and
`libEGL.so.1` and looks for `libvulkan.so.1` by name. NixOS has none of
them on the default search path. `vr.c` loads them first and the package
lists them in its RUNPATH. SteamVR explains failures in Steam's
`logs/xrclient_falcon-sdl3.txt`. Only one program can use the headset at
a time.

Monado can stand in for a headset. Start `monado-service` with
`XRT_COMPOSITOR_NULL=1 SIMULATED_ENABLE=1` and a private
`XDG_RUNTIME_DIR`, point `XR_RUNTIME_JSON` to its `openxr_monado.json`
and add `--vr` to the command below. `--screenshot` then saves the
mirrored eye. The simulated eyes have non-square pixels, so the picture
looks too wide.

## Verification

`--virtual-clock` advances the guest by a fixed 250 ns per basic block.
Instant Action takes place in Kuwait, on flat ground. Files in the saves
directory replace those of the game, so another theater's `ALT`,
`ISLDAT`, `ILS`, `ALTPAL`, `COMED` and `MAPOBJ` (or `SMAPOBJ`) under the
names `ALT.IRQ` and so on, the latter as `SMAPOBJ.IRQ`, show its
landscape. Hills also need the byte at `177c:5dde` set to ffh when
`5de7` reads it, and shades the word at `5dd9` set to zero.

A replay with fresh saves then gives identical frames on each run,
regardless of the machine's load. `tools/compare.py` (Python with
Pillow) scales a screenshot to the VGA size and counts pixels without a
matching color among the neighbors in the original page.

```sh
SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy nix run . -- \
  --virtual-clock --no-speckle --saves "$(mktemp -d)" --replay tests/player.txt \
  --snapshot 30000 local/vga.png --screenshot 30000 local/window.png
tools/compare.py local/vga.png local/window.png
```

In cockpit, chase, satellite, track and padlock views of Instant Action
the difference stayed below 0.6% of the pixels. The remainder lies on
outlines and on nearby models, where the guest rounds the position.
Hills in six theaters differed by up to 0.7% from a low altitude, more
where smooth shades replace the bands of the original. A night mission
showed the same colors as the page. Ground attack and the
other aircraft are untested.

Drawing both eyes at 2016x2240 took 3.2 ms on a Radeon RX 6700. The
simulated headset runs at 20 Hz, so higher rates are untested.
Both EGL and GLX work with it on that card. On SteamVR 2.19 the session
and its images were created, but nobody has looked through the headset
yet.
