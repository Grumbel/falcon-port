# Falcon Gold model records

These notes describe the local GOG installation used by the port. The
decoder in [src/model.c](../src/model.c) is independent of SDL, GL and
Unicorn. `model_archive` and `model_open` borrow the input bytes.
`model_decode` produces one mesh for a level, pose and camera octant.
It keeps the original primitive order, flags, color words and group
offsets. The free camera triangulates polygons only when drawing them.
DOS trace playback can also reconstruct their original horizontal spans.

## Files and addressing

The Instant Action DOS trace opens `SMAPOBJ.IRQ`, `MAPOBJ`,
`FALCOBJ.BIN` and `SOBJECTS`. The first file is outside the scope of
this decoder. Use `FALCON_TRACE=1` with the README replay to check the
files used by another scenario.

| Container | Entries | Contents |
| --- | ---: | --- |
| `OBJECTS`, `SOBJECTS` | 71 each | Aircraft, ground vehicles, ships and other objects. The two sets share slot numbers and differ in detail. |
| `MAPOBJ`, `MANOBJ`, `MAJOBJ`, `MABOBJ` | 128 each | Scenery, including buildings, line work and effects |
| `FALCOBJ.BIN`, `FULCOBJ.BIN`, `HORNOBJ.BIN` | 4 each | Player aircraft and related shapes |
| `FSXOBJ.BIN`, `JFULCOBJ.BIN`, `HORNYBJ.BIN` | 5 each | Other player aircraft bundles |

All integers are little endian. There are two container layouts.

* The first two rows use a table of 32-bit file offsets. The first
  offset divided by four is the entry count. Each record starts with a
  16-bit payload length excluding the length word. All internal offsets
  are relative to the byte after that word.
* Each aircraft bundle starts with the shared payload length followed
  by 16-bit header offsets. Subtract the length from the file size to
  find the payload base. Even the models with nonzero header offsets
  address vertices and display lists relative to this common base.

The viewer prints payload offsets in hexadecimal. For example, slot 3
in `OBJECTS` starts at file offset `0x2b0e`. Its F16 payload starts at
`0x2b10`. Mesh descriptor `@003E` is at `0x2b4e` and gives 74 points
at `@0066` and a view table at `@0222`. The point data ends exactly
at that table (`0x66 + 74 * 6 = 0x222`).

## Levels of detail

The first byte of a header gives the distance table offset **relative
to that header**. Sizes 10 and 18 have an eight-byte, space-padded name
at +2. The unnamed forms use sizes 1, 2 and 9, so word accesses may be
unaligned. Slot 55 of the object archives has a longer prefix with the
table offset at +34.

Each row starts with a 16-bit distance threshold and a mode word.
Modes `0x8000` and `0x4000` end mesh selection. Other rows contain
a payload offset and a type, for eight bytes total. A threshold of
`0xffff` includes the current row and ends the table. Some rows share
a descriptor. The viewer shows the raw thresholds and lets the user
select rows directly. The trace uses the effective comparison range
after the guest applies its zoom adjustment. The physical units of
that value are still unknown.

| Type | Interpretation used by the viewer |
| --- | --- |
| `00` | Mesh with eight directional display lists |
| `04`, `08`, `1c` | Mesh with one list. Additional fields can differ. |
| `0c` | Three components, each with a separate mesh and origin |
| `10` | Vertex replacement for rotors and moving scenery |
| `18` | Player aircraft with landing gear positions |
| `2c` | Eight wing sweep positions |
| `30`, `34` | Special records with a different command stream, skipped |

A mesh descriptor begins with three words giving vertex count, vertex
offset and display list offset. Vertices are signed 16-bit triples.
For aircraft, X runs across the wings, Y increases downward and Z points
toward the nose. Some vertices are unused in a given view. The camera
fits the union of referenced points across all poses and directions.

For type `00` the display list offset points to eight *offsets*. The
free camera estimates an octant from its direction in object space.
Bit 0 selects negative X, bit 1 positive Z and bit 2 positive Y.
Player trace playback uses the actual helper points and the fixed-point
test described below.

## Display lists

A list contains 16-bit group offsets terminated by `0xffff`. A group
starts with flags and a color word. Flag `0x1000` introduces a sequence
of primitives ending with a count of `0xffff`. Otherwise the group
contains a single primitive.

A count N is followed by N+1 references. Each reference is the vertex
index multiplied by 16, even though disk vertices occupy six bytes.
When the low two flag bits equal 2, the references form N connected
line segments. Coincident endpoints occur on point lights. Polygons
repeat their starting vertex at the end. Use comma and period in the
viewer to inspect the group offset, flags and color for a draw index.
Changing octants can change the primitive at that index.

The free camera uses the low color byte to index 256 VGA RGB triples at
`VGRAPH + 0x4f3`. The blue-green aircraft ramp at indices 138–158
matches the VGA DAC captured in Instant Action. Other entries change at
runtime. Palette mode expands each channel from 0–63 to 0–255. Lit mode
adds two-sided lighting for inspection. The free camera uses orthographic
projection. Both free camera modes use a depth buffer. See below for the DOS
player's color lookup and masking rules.

## Components and poses

* Type `0c` has three 14-byte records. The origin pointer is at +2,
  point count at +4, local points pointer at +6, scratch pointer at +8,
  mesh pointer at +10 and mesh type at +12. The turret and gun mesh
  descriptors point into zero-filled scratch arrays. Add the origin to
  each original local point to recover the rest position.
* Types `10`, `18` and `2c` start with a mesh pointer and type. Each
  handler copies a block of XYZ triples into the mesh. The viewer
  patches a private copy so poses can be visited in any order.
* For `10` (`177c:7a7d`), +4 is the number of points, +6 the pose
  count and +8 the destination. The source table starts at +10. The
  guest advances the instance counter at +0x2a before fetching a pose.
* For `2c` (`177c:6e05`), +4 is the number of points and +6 the
  destination. The eight source offsets start at +8. The blocks can
  be outside the main vertex array.
* For `18` (`177c:758a`), pose zero uses the mesh at +0 unchanged.
  Other poses use the mesh at +4 and the point count at +6. The guest
  copies from the offset at `+8 + 2 * pose` to the offset at +8. The
  viewer infers the table length from the earlier mesh descriptor.
  In Instant Action, pressing G in chase view switched the F-16 from
  `@0132` (137 points) to `@0128` (177 points). The trace showed
  positions 1 through 7 in sequence, then held at 7.

## Coverage and limits

On the installed files, `--list` finds 681 entries and 1,572 mesh
levels. 43 entries have no mesh levels, including strobe and effect
records. Slot 104 in `MAPOBJ` and `MAJOBJ` has empty lists. The first
level of `MAJOBJ` slot 74 declares 24 vertices at `@002D` in a 151-byte
payload. Only ten fit before the list at `@0069`. The decoder rejects
that level and reports a validation failure for the archive. Level 1
remains viewable.

## DOS player trace

The read-only recorder in [player_trace.c](../src/player_trace.c)
uses Unicorn block boundaries in the GOG `FALCONCD.EXE` with the
host's standard load address. Code offsets below are in segment
`177c`, workspace offsets in segment `731e`. This is specific to the
F-16 in slot zero, whose far pointer is at workspace `3052`. The
payload segment is allocated at runtime. The header offset is `00ca`.

| Code | Observation |
| --- | --- |
| `1d6e–1de8` | DS:DI points to the object instance. +22h is the slot and +24h contains flags. The effective range in AX selects the first unsigned threshold greater than or equal to it. When the signed detail word at CS:5dd9 exceeds one, the loop first skips leading rows marked 1000h. ES:SI points to the selected row at 1de8. |
| `1ed7` | The type is a byte displacement in the far call table at CS:6d66. Type 18h dispatches gear using the F-16 instance word at +2ah. |
| `900e`, `90b4` | ES:SI points at a directional or single-list descriptor respectively. The guest saves the segment at CS:0052 and offset at CS:0056. |
| `8e43`, `5211` | The combined object-to-camera matrix occupies nine signed words at workspace 3850. Each consecutive triple is one transformed basis axis. Three translation words follow at 3862. |
| `8fd5`, `906a–90a7` | Directional meshes start with a pivot and three vectors. Rotate all four and add translation only to the pivot when testing directions. A negative dot product of the translated pivot with vector 1, 2 or 3 sets bit 0, 1 or 2. Zero clears the bit. The code stores the octant in an instruction operand at CS:9099. |
| `95e1–978f` | The guest transforms and projects the remaining points into 16-byte slots at workspace 441e. Single-list meshes start with point zero. |
| `90fe`, `90fb` | AX holds the next group offset at 90fe. SI is the list cursor after that word. The terminator at 90fb completes a draw. An interrupt may resume the same block with the same cursor. |

[model_view.c](../src/model_view.c) reproduces the signed Q15 matrix
products. Accumulate a 32-bit dot product, double it and take the
high word. Overflow saturates to ±32767. The translation is added
after rotation. The four helper slots hold rotation results alone.

Ordinary slots have camera XYZ at +0, clip bits at +6 and projected XY
at +8. Z below 2 sets bit 0. Otherwise X and Y are compared to ±floor(Z/2)
for bits 1–4. Only points passing these tests receive screen coordinates.
The guest adds the screen center to each component times the focal
length divided by Z, truncating toward zero. Vertical viewport tests
set bits 5 and 6. Chase view here used a focal length of 318, center
(160, 85) and rows 0–169.

### Face selection and clipping

[model_view.c](../src/model_view.c) emits a packet for each surviving
polygon or line segment. The packet identifies a polygon by the
payload offset of its count word. For a line it uses the offset of
the first reference of that segment. This distinguishes consecutive
edges even when they collapse to the same VGA pixel.

* At `9101` bit 14 skips the group. Bit 1 dispatches to the line handler
  at `9790`. Otherwise the handler at `a0ce` processes a polygon.
  Both bytes of the color word pass through the table pointed to by
  CS:2b50. Results go to CS:006a and CS:006c. The F-16 trace uses the
  first for fill. The second can be used for outlines in other modes.
* Bit 0 enables the polygon facing test. For the first three camera
  points A, B and C, form (B−A) × (C−B). Routine `47b7` reduces the
  signed components together before the dot product. If the largest
  magnitude is at least 16384, divide by four, then by a further two
  for each significant bit above bit 16. Truncate toward zero. A
  negative dot with B rejects the face. Zero survives.
* The near plane is Z = 2. If any transformed mesh point fails this
  test, `a36d` walks all polygon edges, emitting the second endpoint
  when inside. This rotates the list even on untouched polygons.
  A nonzero intersection of the remaining vertex clip masks rejects
  the primitive. Clip first against negative and positive Y, then
  negative and positive X. Each boundary solves Z = ±2 times the
  corresponding component. Interpolate the other component using
  the larger change in depth or boundary coordinate.
* Finally clip against the top and bottom screen rows. For polygons
  the guest adds the truncated horizontal displacement to the outside
  endpoint. Lines start at the first endpoint. These can differ by one
  pixel. At `a257` for polygons and `97d3` for lines, CS:82ae points
  into the workspace at the clipped points, still 16 bytes apart.

### VGA spans

[model_raster.c](../src/model_raster.c) handles the 320×200 player
path. When the flag field masked by `0e00` equals `0400`, an unclipped
quad can be rounded. Routine `2094` starts at the midpoint of edge
AB and processes two halves meeting at the midpoint of CD. Each
recursive step at `2273` splits a four-point path into two using
integer midpoints. The leaf emits the last three points. The active
depth at CS:0079 was zero or two during the replay.

At `27f0` each directed edge writes one X per row to workspace
`0b9a`, with two words per row. Downward edges write the first word,
upward edges the second. Start at the upper endpoint and add a signed
16.16 step, omitting the lower endpoint. Later edges overwrite earlier
values. A face entirely on one row uses its minimum and maximum X.
This preserves thin parts such as wings in chase view. At `0f5b` the
recorder reads the first row and row count from CS:003e and CS:0040.

The VGA driver sorts each pair and fills both endpoints. Flag `8000`
uses an 8×8 bit mask at the workspace offset in CS:0050. The leftmost
pixel uses the high bit. The canopy used alternating `55` and `aa`.
The viewer batches these spans as GL rectangles in the original order
without depth testing. For line segments it uses the major-axis walk
observed at `7dbd:2267` in the loaded VGA driver.

### Comparing the results

`--trace-player` writes one `F3D2` line per completed mesh list. Each
number is a four-digit hexadecimal word. The fields in order are

1. Effective range, detail word, gear position, selected row offset,
   mesh descriptor offset and octant (zero for a single list).
2. Focal length, center X and Y, first and last viewport rows, nine
   matrix coefficients and three translation components.
3. Point count followed by one packed tuple per point. Each contains
   XYZ, followed for ordinary points by the clip word and, when the
   low five bits are clear, screen XY.
4. Group count and the ordered offsets actually visited.
5. For each of 256 indices, two words packing the lookup result and
   the DAC red channel, then green and blue, high byte first. The DAC
   is stored in index order. Apply the lookup when choosing the DAC
   entry. The subdivision depth follows, then four words containing
   the eight mask rows in order, high byte first.
6. Word count of the remaining packet stream. Each packet gives the
   payload cursor, remapped color word, vertex count and that many XY
   pairs. Count two denotes a line segment. For a polygon the pairs
   precede subdivision and are followed by the first fill row, row
   count and two directional X coordinates for each row.

The viewer checks each draw against the installed bundle before
displaying it and reports the first mismatch. A draw is one invocation
of the mesh renderer, which can include a preview during loading.
The DOS style (`--palette` with `F3D2`) recomputes the geometry and
scanlines from the model. The trace supplies camera and palette state
and serves as the comparison for the computed results. The inspector
outlines the clipped points before subdivision. A surviving primitive
can still be covered by later primitives.

Older `F3D1` traces end after field 4. They still verify selection,
transforms, clip bits, projections and list traversal. All 3D inspection
styles retain subpixel perspective and depth testing. World-to-camera
construction, special effects, final VGA writes and line pixel coverage
remain outside the comparison. The pixel rules here cover the observed
F-16 path and may differ with another driver or aircraft.
