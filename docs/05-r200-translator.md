# r2eg: an R200 command stream on the HD 5450

Status 2026-11-21: the R200 side (packet walker, virtual register file) is
written and host-tested. The Evergreen side (state, shaders, draws) and
everything on the card is still to do. Nothing here has run on hardware yet.

## Why a translator

The HD 5450 has no fixed-function pipeline, and no MiniGL knows it. Two
MiniGL 29.1 libraries exist for the Radeon 9200, and both end in the same
thing, an R200 command stream:

- RadeonGL (Marcus Gerards), 68k: its core writes six packet types and a
  whitelist of about 80 registers, checked by its own `r2check.c`.
- The PPC DLL of R200_MiniGL_PPC, which emits R200 packets itself.

`src/r2eg` treats that stream as the interface. It keeps the R200's 3D
registers and TCL memory as a **virtual chip**, walks a stream, and at every
draw turns the state it finds there into Evergreen state, generated shaders,
constants and a draw. The GL libraries above stay as they are, with their
tuned paths.

```
GL library -> R200 stream (fast RAM) -> R2V_Walk -> virtual R200
                                              |  draw, fence, wait
                                              v
                              Evergreen back end -> indirect buffer in VRAM
                                              -> Eg3DSubmit (docs/03)
```

## The R200 side (`r2eg.h`, `r2eg_r200.c`)

- `struct R2Vchip`: registers `0x0000..0x33ff`, TCL vector memory (0x200
  vectors of four dwords), scalar memory, the arrays of the last
  `3D_LOAD_VBPNTR`. It outlives a stream, as the chip's state outlives a
  flush.
- `R2V_Walk(chip, stream, dwords, swap, sink)`: type 0 writes (consecutive
  or to one register, including the two TCL data ports), type 2 fillers,
  type 3 `NOP`, `3D_LOAD_VBPNTR`, `INDX_BUFFER`, `3D_DRAW_VBUF_2`,
  `3D_DRAW_IMMD_2`, `3D_DRAW_INDX_2`. Anything else ends the walk with an
  error: a stream that needs more would be drawn wrongly.
- The sink gets each draw (`struct R2Draw`: kind, control word, primitive,
  count, dwords per vertex, the immediate vertices as stored), each fence (a
  sequence number written to a scratch register) and each `WAIT_UNTIL`.
- Dirty groups (`R2D_*`): a register write that changes a value marks the
  group it belongs to (target, depth, blend, alpha test, viewport, scissor,
  raster, vertex-shader choice, pixel-shader choice, TCL memory, pixel
  constants, texture unit n). A write of the value a register already holds
  marks nothing.
- Byte order: a stream is stored either as the CPU holds its dwords or
  byte-reversed for the little-endian R200 (RadeonGL's default). The walker
  is told which and keeps logical values. Vertex data in the stream is not
  converted; the back end gets it as stored, with the flag.

`r200reg.h` and `r2pm4.h` are RadeonGL's (MIT; they follow the Linux radeon,
Mesa r200 and xf86-video-ati headers).

## Test inputs

`host/r2eg/fixtures/NAME.r2d.gz` are frame dumps in RadeonGL's own format
(`RadeonGLDump`, version 1: header, packets, texture heap), one per scene of
RadeonGL's simulator test, each with the picture its software R200 draws
from it (`NAME.ppm.gz`). They come from the EvergreenGL fork:

```
cd ~/amiga/EvergreenGL
R2D_DIR=<dir> ./build/host/test_sim
```

Scenes so far: a clear and a triangle, depth and culling, textures, the
present blit's source, immediate and locked (indexed) model draws in both
byte orders, and the polygon-mode cases. The same files will be replayed on
the card and compared with the same pictures.

`make test` runs `build/host/test_r2eg`: every dump walks without error,
draws into its colour target, and the two byte orders of a scene give the
same draws and the same virtual chip; malformed streams are refused.

## Next

1. Evergreen back end for the first scenes: window-space rectangles (clear),
   a transformed triangle with packed colour, depth. Needs the first use of
   a depth buffer, the clipper and the viewport transform on this card.
2. A replay tool on the Amiga (an `evergreen3d.h` client like `eg3ddemo`)
   that runs a dump through the translator and compares the readback with
   the reference picture.
3. Textures and the combiner, indexed draws from the heap, then lighting,
   texgen and fog.
