# 2D performance

## P96Speed 1.2 (1024x768x16, 13 s per test)

This A4000: 68060/50, Kickstart 40.70, Prometheus, Radeon HD 5450. The
Radeon 9200 column is a different A4000 (68LC060/50, OS 3.2) with
Radeon9200.chip, from a colleague's photo; the Intuition rows depend on the
OS version as much as on the driver (see below), so compare those with care.

| Test | 1.1 | 1.2 | Radeon 9200 |
|---|---:|---:|---:|
| RectFill | 3307 | 5042 | 6411 |
| RectFill Pattern | 2388 | 3171 | 6124 |
| WritePixel | 66306 | 131981 | 137888 |
| WriteChunkyPixels | 125 | 125 | 135 |
| WritePixelArray8 | 125 | 125 | 134 |
| WritePixelLine8 | 8376 | 8537 | 9153 |
| DrawEllipse | 5758 | 5687 | 6452 |
| DrawCircle | 6700 | 6737 | 7602 |
| Draw | 1829 | 3140 | 14126 |
| Draw Hor/Ver | 6231 | 8233 | 21274 |
| ScrollRaster X / Y | 306 / 306 | 507 / 507 | 505 / 521 |
| PutText | 2338 | 2899 | 9737 |
| BlitBitMap | 3457 | 5155 | 13652 |
| BlitBitMapRastPort | 2425 | 3421 | 10584 |
| BitMapScale | 42 | 42 | 57 |
| OpenWindow | 62 | 66 | 103 |
| MoveWindow | 336 | 453 | 3694 |
| SizeWindow | 71 | 115 | 230 |
| CON-Output | 360 | 450 | 938 |
| ScreenToFront | 19 | 19 | 60 |

The 1.1 column is the build before this work with the same settings; the
1.1 release on a 68040/37 with OS 3.2 (also from the photo) showed RectFill
Pattern 23, Draw 1392 and ScrollRaster 1 op/s, because patterns and lines
were not accelerated. Reports: `docs/p96speed/`.

## Where the time goes

graphics.library calls `WaitBlit()` at the start of its drawing functions and
Picasso96 turns that into `WaitBlitter`, so every operation waits for the
one before it. The cost per operation is what counts, not the throughput:

| Item | Cost (egstats BUS, 68060) |
|---|---:|
| VRAM write over the bridges | ~0.67 us per long |
| VRAM or register read | ~2.3 us |
| a 4x4 fill, queued (16 ring dwords, 6 vertex longs, commit) | ~38 us |
| the same plus the WaitBlitter sync | ~60 us |
| rtg.library's own work per RectFill (`egstats STUB`) | ~17 us |
| 1000x900 fill at 16 bits on the GPU | ~0.9 ms |

What 1.2 removed from each operation, in the order it was found:

1. A separate fence, commit and 100 us sleeps in every `WaitBlitter`: each
   operation now ends with its EOP fence in its own commit and WaitBlitter
   polls it (~2.3 us per read).
2. The render target re-emitted on most calls: its height was `y+h` rounded
   to 256 rows; it is the surface height now.
3. xati's `evergreen_finish_op` (27 dwords): the vertex resource spans the
   stream area and each draw moves `SQ_VTX_BASE_VTX_LOC` (6 dwords; MiniGL
   gets it back as 0 when it takes the ring).
4. Ring padding written one NOP at a time; a full read-cache invalidation in
   the per-operation fence; `I2F` normalising in a bit loop; ten divisions
   per call; byte-wise `memset` for the xati structures; a WPTR read-back.
5. The texture rebound for every copy from the same surface.
6. Template and planar bits reversed by the CPU byte by byte: the expand
   shader mirrors the bit order, the CPU copies longs.

New on the engine: area patterns (a pattern shader with a wrapping sampler)
and solid lines (a line shader that keeps exactly the pixels of rtg.library's
Bresenham, long lines in up to four pieces). Render targets with a 64-pixel
pitch are linear-aligned (fills 1.7x faster than linear-general).

## What is left

- Lines (Draw 3140 vs 14126): the shader runs over the line's box; the
  Radeon 9200 has a 2D line engine.
- Text, blits and fills are at ~60 us per operation plus GPU time; the
  Radeon 9200 needs ~25 us for its few MMIO register writes. Through the
  ring and the Prometheus bridges the floor is the ~20 us of bus traffic.
- Intuition rows: with all fill and copy hooks replaced by empty functions,
  a window move here still takes ~4.6 ms (`egstats MOVEWIN`): Kickstart
  40.70's layers and Intuition, not the driver. OS 3.2 machines are faster
  there.

## Checking a build

```
egstats RESET
egstats BENCH SECS=1 DEPTH=16   ; op/s and which path each call took
egstats BUS                     ; bus and engine costs
p96screen 16 1 test             ; correctness at 8, 16 and 32 bits
p2ctest                         ; planar-to-chunky, 492 cases
```

`make PROFILE=1` builds E-clock timers into the hooks (egstats shows them);
`PROFILE=2` also times the sections of `eg_draw_fill` (each clock read costs
~15 us, so subtract it).
