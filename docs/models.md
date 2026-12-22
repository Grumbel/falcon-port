# Falcon Gold model records

These notes describe the local GOG installation used by the port. The
decoder in [src/model.c](../src/model.c) is independent of SDL, GL and
Unicorn. `model_archive` and `model_open` borrow the input bytes.
`model_decode` produces one mesh for a level, pose and camera octant.
It keeps the original primitive order, flags, color words and group
offsets. The viewer triangulates polygons only when drawing them.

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
select rows directly. Distance units and runtime mode bits are open
questions.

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
viewer infers a direction index from the camera position in object
space. Bit 0 selects negative X, bit 1 positive Z and bit 2 positive Y.
This matches the change in far-to-near order of the F16 faces. The
exact switching conditions in the executable remain unverified.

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

The low byte of the color word indexes 256 VGA RGB triples at
`VGRAPH + 0x4f3`. The blue-green aircraft ramp at indices 138–158
matches the VGA DAC captured in Instant Action. Other entries change at
runtime. Palette mode expands each channel from 0–63 to 0–255. Lit mode
adds two-sided lighting for inspection. The viewer uses orthographic
projection and a depth buffer. Original culling, shading, high color
bytes and special effects still need investigation.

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

The next useful comparison with the DOS renderer is to trace the
selected header, range row, octant and group addresses for a single
aircraft. Matching those to the viewer should isolate selection and
animation differences before comparing projected pixels.
