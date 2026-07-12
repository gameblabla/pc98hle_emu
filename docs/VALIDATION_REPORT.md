# Variable Geo 2 gameplay validation

## Route reached

The emulator was run through the actual VG2 program chain and into player-controlled gameplay:

`SHSW.EXE -> VG2OP.EXE -> VG_MENU.EXE -> VG_CS.EXE -> VG_KAO.EXE -> VG_VS.EXE`

The title uses **Z** as confirm. Character selection, portrait/story transitions, fight initialization, movement and attacks were exercised. The final binary was rendered from saved states produced by that route at the title, character-select and fight stages.

## Newly fixed gameplay defect

The LR=2 fight display occasionally contained a single odd raster from a different scroll/page state. In a deterministic same-input comparison:

- Before: frame 125 had 50 differing pixels between output rasters 328 and 329; frame 395 had 7 differing pixels between rasters 366 and 367.
- After: all 141 sampled frames had zero unequal raster pairs.

The correction frame-latches LR/double-scan gameplay instead of using the approximate per-raster history. LR=1 partition effects remain on the raster-history path.

## Stress validation

- Native build: 1,801 emulated frames, 181 sampled 640x400 frames.
- Inputs: left/right movement, jump, crouch, Z/X attacks.
- Graphics exercised: horizontal stage scrolling, both display pages, sprites, masks, hit sparks, airborne sprites and knockdowns.
- Result: process exit 0, `halted=0`, zero unequal LR=2 raster pairs.
- Portable build: separate 701-frame run, 71 sampled frames, exit 0, zero unequal LR=2 raster pairs.

No persistent EGC sprite trails, page-boundary seams, one-line overruns or repeated/omitted fight rasters were observed in these runs.

## Scope limits

One character-selection route and one fight/stage were stressed. Not every character, stage, special move, ending or full-game path was tested. NP2Kai was used only as a source-code reference and was not executed.

A final cold boot of the exact last binary was started but did not reach the title within the available execution window. The complete title-to-fight route had already been completed on the immediately preceding source revision; the last revision changes only the LR>1 scanout-latching condition. The exact final binary was separately rendered and validated from title, character-select and fight snapshots created by the real route.
