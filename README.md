# PC-98 HLE emulator — Variable Geo 2 gameplay build

This package extends the earlier title-screen build through character selection and player-controlled combat.

Key additions since the title build include:

- real IVT-based CRT/VSync interrupt dispatch;
- correct 16-bit `JCXZ/LOOP/LOOPcc` count semantics;
- preserved resident D6 data and GDC/EGC/page state across DOS child `EXEC`;
- PC-98 BIOS-visible keyboard input, including VG2's Z/X and movement mappings;
- Japanese CG-ROM access support without bundling a font;
- corrected LR=2 GDC scanout and final frame-latching fix for odd-scanline tears.

The supplied NP2Kai source was consulted, especially `vram/makegrph.c`; NP2Kai was not compiled or run.

## Binaries

- `pc98_hle_linux_x86_64`: portable `-O2` Linux x86-64 build using the local SDL stub.
- `pc98_hle_linux_x86_64_native_tested`: `-O3 -march=native` binary used for the long gameplay validation.

The HDI is not included.

See `docs/VALIDATION_REPORT.md`, `docs/NP2KAI_GDC_COMPARISON.md`, and the montage under `validation/`.
