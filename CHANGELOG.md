# Changelog

## 1.6 (18.12.2026)

- A change between operation types (fill, copy, text, line) and between
  drawing targets sends only the registers that differ: a ScrollRaster is
  224 command words instead of 288 (P96Speed 518 -> 555 op/s).
- A fill on the same target as the fill before it (same or new pen) is
  written as one pre-built 16-word block: P96Speed RectFill 6699 -> 7884,
  Draw Hor/Ver 8322 -> 9443 op/s; a small same-pen fill takes 60 us per
  call instead of 77.

## 1.5 (18.12.2026)

- rtg.library waits for the GPU right after every engine operation; that
  one wait is now skipped (every other wait stays: the next graphics call,
  ReadPixel, LockBitMap, a program's WaitBlit), so the GPU finishes while
  the CPU runs on. P96Speed RectFill 4826 -> 6699 op/s (Radeon9200.chip
  6411), RectFill Pattern 3806 -> 4860, ScrollRaster 518 / 519. ToolType
  `LAZYSYNC=NO` restores the old behaviour.

## 1.4 (18.12.2026)

- Fixed: 1.2 and 1.3 made 3D clients 13% slower (GLQuake demo1 through
  Evergreen MiniGL 30.0 -> 26.0 fps): the base vertex was reset with an extra
  commit on every Eg3DLock. Back to 29.8 fps.
- Constant uploads (new pens, line parameters, text colours): one
  shader-cache sync per stream generation instead of one per upload.

## 1.3 (18.12.2026)

- Lines drawn on a thin strip along the line instead of its bounding box:
  P96Speed Draw 3140 -> 5514 op/s.
- Area patterns reuse the last upload and texture binding: RectFill
  Pattern 3171 -> 3806.
- Text and planar blits through a 1-bit texture region bound once:
  PutText 2899 -> 3341.
- Blits remember the last two bitmaps: BlitBitMap 5155 -> 5584.
- docs/05-performance.md: P96Speed with empty hooks (the ceiling on a
  given machine) and the cost floor of the command ring behind Prometheus.
- egstats: RECORD (what a program draws), NULLHOOKS (ceiling), MOVEWIN.

## 1.2 (18.12.2026)

- Evergreen.chip 1.2: every Picasso96 drawing hook that Radeon9200.chip
  accelerates now runs on the engine. P96Speed (1024x768x16, 68060/50):
  RectFill 3307 -> 5042, RectFill Pattern 2388 -> 3171, Draw 1829 -> 3140,
  ScrollRaster 306 -> 507, BlitBitMap 3457 -> 5155, PutText 2338 -> 2899 op/s
  (docs/05-performance.md).
- Area patterns (RectFill with SetAfPt) on the engine: a 1-bit texture
  repeated by a pattern shader.
- Solid lines on the engine, pixel-exact with rtg.library's Bresenham
  (also clipped lines). `LINES=NO` keeps them in software.
- Much lower cost per operation: the fence goes with each operation and
  WaitBlitter polls it, lean draw packets, cached render target and
  texture, linear-aligned render targets, templates uploaded as they are.
  Templates use the engine from 96 px (JAM2) / 160 px (JAM1).
- Fixed: copies and text could run with the texture sampler a 3D client
  had left behind.
- New tool `egstats`: per-hook counters and quick benchmarks.
- prometheus.library 4.8 checks all buses and bridge windows when allocating
  PCI address space, avoiding overlap between PPC RAM and Radeon VRAM.
- Added `eguvd`, an optional diagnostic for Cedar's video decoder.

## 1.1 (22.11.2026)

- Evergreen.chip 1.1: planar-to-chunky blits (BlitPlanar2Chunky,
  BlitPlanar2Direct) on the engine through a 1-bit texture expansion, e.g.
  a 330x64 one-plane blit 18.4 -> 3.6 ms at 8 bits; large templates
  (BlitTemplate, from 384 px JAM2 / 1024 px JAM1) on the engine too.
  ToolTypes `PLANAR=NO` and `TEXT=NO` keep them in software.
- Host data path flushed after fences: fixes rare stale pixels read back
  after engine operations. `SYNC=YES` ToolType (diagnostics): every engine
  operation completes before returning.

## 1.0 (21.11.2026)

- First release: Radeon HD 5450 (Cedar) on Prometheus/Firebird.
- prometheus.library 4.7: bridge register BARs placed, bus-0 cards kept out
  of bridge windows.
- Prometheus.card 7.604: Evergreen probe, early DMA arena.
- Evergreen.chip 1.0: AtomBIOS POST, VGA (DVI/HDMI coded, picture test
  pending), big-endian 8/15/16/32-bit scanout, 2D on the 3D engine, hardware
  cursor, 3D hand-off API.
