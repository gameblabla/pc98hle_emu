# NP2Kai GDC comparison used for the gameplay fix

The supplied NP2Kai source was used as a code reference. NP2Kai was not built or run.

Relevant reference path: `vram/makegrph.c`.

NP2Kai derives the graphics line-repeat count as `(CSRFORM & 0x1f) + 1`. Its `mul` counter emits the configured number of output rasters before advancing the VRAM address by the partition pitch. Graphics are then presented from the completed display state.

The HLE already advanced the source address once per LR group, but its approximate per-raster history remained enabled for VG2's scrolling fight display. When the game changed the display page or SCROLL SAD at vertical blank, the approximation could place that latch between the two rasters of an LR=2 source row. This produced one isolated odd scanline from the next page/scroll position.

Per-raster history remains enabled for VG2's LR=1 SCROLL partition transitions, but is disabled for LR/double-scan modes. LR=2 gameplay is rendered from the completed frame-latched GDC state, matching NP2Kai's completed-frame behavior and guaranteeing that each repeated raster group uses one page/scroll state.

SCROLL partitions retain the programmed start, length, pitch and full active width. Active-line limits blank the remainder. Digital mode ignores the analog intensity plane.

Commands `70h` through `7Fh` select any parameter-RAM byte. Bytes 8 through 15 also supply the graphics pattern. Splitting those ranges corrupted upper partitions and patterns.

Mode-1 bit 4 selects NP2Kai's interleaved display path; its optional visible scanline shading is a separate host setting. The HLE previously turned the hardware bit into forced black odd rasters. VG2 inherits that bit from BIOS mode `0x98`, so the mistake affected every image. Scanout now renders each GDC raster without adding a host display effect.
