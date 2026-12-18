# 2D performance

## P96Speed 1.2 (1024x768x16, 13 s per test)

This A4000: 68060/50, Kickstart 40.70, Prometheus, Radeon HD 5450. The
Radeon 9200 column is a different A4000 (68LC060/50, OS 3.2) with
Radeon9200.chip, from a colleague's photo. "Ceiling" is P96Speed on this
machine with every drawing hook replaced by an empty function (`egstats
NULLHOOKS`): what a driver that takes no time at all would score here. Where
the Radeon 9200 figure is near or above it, the rest of the difference is
the OS, not the driver.

| Test | 1.1 | 1.2 | 1.3/1.4 | 1.5 | Ceiling here | Radeon 9200 |
|---|---:|---:|---:|---:|---:|---:|
| RectFill | 3307 | 5042 | 4826 | 6699 | 25752 | 6411 |
| RectFill Pattern | 2388 | 3171 | 3806 | 4860 | 24979 | 6124 |
| WritePixel | 66306 | 131981 | 132159 | 132634 | | 137888 |
| WritePixelLine8 | 8376 | 8537 | 8506 | 8376 | | 9153 |
| DrawEllipse | 5758 | 5687 | 5870 | 5761 | | 6452 |
| DrawCircle | 6700 | 6737 | 6808 | 6669 | | 7602 |
| Draw | 1829 | 3140 | 5514 | 5766 | 28430 | 14126 |
| Draw Hor/Ver | 6231 | 8233 | 8090 | 8322 | 28692 | 21274 |
| ScrollRaster X / Y | 306 / 306 | 507 / 507 | 498 / 499 | 518 / 519 | | 505 / 521 |
| PutText | 2338 | 2899 | 3341 | 3420 | 11774 | 9737 |
| BlitBitMap | 3457 | 5155 | 5584 | 5547 | 16499 | 13652 |
| BlitBitMapRastPort | 2425 | 3421 | 3416 | 3483 | 9125 | 10584 |
| MoveWindow | 336 | 453 | 333 | 357 | | 3694 |
| CON-Output | 360 | 450 | 454 | 467 | | 938 |

1.6 (one P96Speed run, `docs/p96speed/2026-12-18-fill-block.txt`): RectFill
7884, Draw Hor/Ver 9443, ScrollRaster 555 / 554, SizeWindow 94; the other
rows are within run-to-run noise of 1.5 (MoveWindow alone read 357, 410 and
344 in three runs). It sends only the state that differs when the kind of
operation or the target changes, and writes a fill on an unchanged target as
one pre-built 16-dword block. Per call, measured with `egstats STUB`: the
time is now mostly the driver's own hook (fill 34 us, pattern 88, line 110,
blit 138, text 164), waiting for the GPU is 10-20 us.

1.5 skips rtg.library's wait right after each engine operation (the GPU
finishes a large fill while the CPU runs on; `LAZYSYNC=NO` turns it off).
For Text, BltBitMap and Draw the Radeon 9200 rows are out of reach here:
the Radeon 9200's time per call minus this machine's OS time with an empty
driver leaves 18, 12 and 36 us for the driver, less than one HD 5450 engine
operation costs through the bridge.

What P96Speed draws (`egstats RECORD` while a test runs): RectFill and the
pattern fill average 86,000 pixels per rectangle, Draw's lines 883 pixels,
BltBitMap copies 64x64 from a bitmap to the screen, PutText templates of
about 1200 pixels (a string of ~19 characters).

The 1.1 release on a 68040/37 with OS 3.2 (also from the photo) showed
RectFill Pattern 23, Draw 1392 and ScrollRaster 1 op/s, because patterns
and lines were not accelerated. Reports: `docs/p96speed/`.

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

## The floor of a command-ring driver behind Prometheus

Every engine operation crosses the Zorro III bus: ~30 writes at ~0.66 us
(ring packets, vertices), two reads at ~2.3 us (commit, fence) and the GPU's
end-of-pipe latency of ~20 us before WaitBlitter may return. A 64x64 copy
including that wait costs ~70 us, a 4x4 fill ~60 us (`egstats BUS`). The
Radeon 9200 has a 2D engine programmed with a few direct register writes
and needs ~15-25 us for a small operation. The HD 5450 has no 2D engine, so
for small operations the gap stays; for large ones the GPU's fill rate
(~1.1 Gpixel/s at 16 and 32 bits, linear surfaces) decides.

What 1.3 changed on top of 1.2:

- Lines: the line shader runs on a strip two steps wide around the line
  instead of its bounding box.
- Patterns: the last pattern's upload and texture binding are reused.
- Templates and planar blits: 1-bit rows go to a 1 MB region bound once as
  a texture; a draw only moves the row coordinate.
- Surface lookups cached for two bitmaps (a blit's source and destination).

Tried and dropped: a lighter end-of-pipe event (no measurable change),
linear-aligned copy sources (slower than linear-general).

## 3D clients

GLQuake (RadeonGL-GLQuake) demo1, 640x480x16, `-nosound`, through Evergreen
MiniGL 29.1, this boot setup (no MuFastROM, no NonSerial VRAM mapping):
1.1 30.0 fps; 1.2 and 1.3 26.0-26.4 (a base-vertex reset with its own commit
on every Eg3DLock, found by bisecting); 1.4 29.8 / 29.7. During demo1 the 2D
hooks run 263 fills and 3 blits.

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
