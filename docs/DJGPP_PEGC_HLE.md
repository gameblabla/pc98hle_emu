# DJGPP/go32 protected-mode HLE + PC-9821 PEGC support

This build extends the PC-98 HLE emulator to run **`qslow.exe`**, the PC-9821
Quake port (Quake compiled with DJGPP `gcc`, wrapped by the go32 v2.02 stub with
embedded CWSDPMI r5). Reference sources consulted: the `quake_pc9821/` port
tree (`vid_pc9821.c`, `sys_nspire.c`, `pc98.h`, `gdc.h`) and NP2kai's PEGC/VRAM
handlers. Neither was compiled or run.

## Approach

`qslow.exe` is a 32-bit protected-mode program. Rather than execute the real
go32 stub and CWSDPMI, the loader **bypasses them** and runs the embedded COFF
image directly in a flat, identity-mapped 32-bit address space, servicing the
DPMI/DOS calls the DJGPP C runtime makes. This avoids emulating real→protected
mode switching, paging, LDT/GDT plumbing and V86 reflection while still running
the unmodified binary.

### CPU (`src/cpu/i386.c`, `i386.h`)
- Protected-mode segment bases now come from a per-selector descriptor cache
  (`CPUState.desc[]`) instead of `selector << 4`. Defaults are base 0 (identity
  flat); the DPMI host installs non-zero bases for the aliases it hands out
  (e.g. the DOS transfer-buffer selector). String-instruction ES bases and the
  segment-override prefixes all resolve through this cache in protected mode.
- Added instructions used by the DJGPP crt0 and Quake: `LAR`/`LSL` (0F 02/03),
  `PUSH/POP FS/GS` (0F A0/A1/A8/A9), `SHLD`/`SHRD` (0F A4/A5/AC/AD).
- `flat_mmio` flag: for the flat DJGPP program the legacy PC-98 planar graphics
  MMIO window (0xA8000-0xC0000, 0xE0000-0xE8000) is treated as ordinary program
  RAM, because Quake's `.text` occupies that linear range. Routing it through
  the graphics MMIO handler returned zeros and derailed execution. Only the PEGC
  control registers at 0xE0100/0xE0102 remain memory-mapped in this mode.

### x87 FPU (`src/cpu/fpu.c`, `fpu.h`)
- Full replacement of the previous stub, backed by host `long double` (80-bit
  on x86-64) so 64-bit integer `FILD`/`FISTP` round-trips (used by the port's
  fast framebuffer blit) stay exact. Covers loads/stores (m32/m64/m80/int),
  arithmetic and its reverse/pop forms, compares, transcendentals, control-word
  and status-word ops, and rounding per the control word.
- The `DC`/`DE` register-form escapes honour the x87 encoding quirk that swaps
  `FSUB`↔`FSUBR` and `FDIV`↔`FDIVR` (the destination is `ST(i)`, not `ST(0)`).
  Without this, DJGPP's `_ldtoa` long-double digit loop oscillated instead of
  converging and `printf("%f")` emitted thousands of `0` digits, overflowing a
  guest stack buffer (first tripped by the `"%4.1f megabyte heap"` line).

### DJGPP/DPMI/DOS HLE (`src/pc98/pc98.c`)
- `pc98_load_djgpp()` detects the go32 stub + i386 COFF, loads sections flat at
  their vaddr, zeroes `.bss`, and enters the COFF entry in 32-bit protected mode
  with flat CS/DS/SS/ES selectors (base 0, limit 4 GB).
- A `_go32_info_block` is built above the framebuffer and reached through FS
  (custom descriptor base); the DOS transfer buffer and PSP live in the
  sub-`0x18a8` null-guard so they remain real-mode-segment addressable.
- INT 31h DPMI host: descriptor alloc/get/set base/limit/rights, DOS-memory
  alloc, real-mode interrupt simulation (0300), version, linear memory
  alloc/resize (sbrk arena), lock/unlock, physical mapping (identity), virtual
  interrupt state.
- INT 21h DOS: file open (0x3D/0x3C/0x6C), read/write/seek/close, IOCTL, cwd,
  truename, etc. — serviced against the host filesystem, with data bounced
  through the guest transfer buffer exactly as DJGPP libc expects.
- Address space (32 MiB): image + heap in the low ~14 MiB, PEGC linear
  framebuffer at 0x00F00000.

### PC-9821 PEGC (`src/pc98/pc98.c`, `render.c`, `pc98.h`)
- 256-colour packed-pixel mode: port 6Ah mode commands, the 8-bit DAC on
  0xA8/0xAA(G)/0xAC(R)/0xAE(B), the 24/31 kHz select (9A8h), the 9A0h status
  register, and the E0100h/E0102h MMIO pixel-mode / framebuffer-enable
  registers. The linear framebuffer at physical 0x00F00000 is scanned out
  through the 256-entry palette at 640×400 (or 640×480 in 31 kHz mode).

## Status

`qslow.exe` boots the Quake engine end-to-end and **renders through PEGC**: it
enters protected mode, runs the DJGPP crt0, mounts `id1/pak0.pak` (339 files),
loads the palette/colormap, allocates the surface cache, executes `quake.rc` /
`default.cfg`, enters the demo loop, loads the first demo map
(`maps/e1m3.bsp`, "the Necropolis"), completes the signon handshake, precaches
all entity models, and **plays `demo1.dem` as a live 3D scene** through PEGC:
the console retracts, the software renderer draws the animated world, weapon
viewmodel, HUD and pickup messages, and the camera/enemies move frame-to-frame
(see `validation/qslow_demo_playing.png`). Rendered at 640×400×8 via the
256-colour linear framebuffer.

Fixed (the former "3D playback frozen" bug): the CPU decoder was missing opcode
`0x18` (`SBB r/m8, r8`). The Quake binary hits it via the GCC `cmp; sbb reg,reg`
carry-mask idiom in a precache/table-build loop reached during signon; the
unimplemented opcode halted the CPU exactly there, so the demo never advanced.
Adding `case 0x18` (and the also-missing `0x14`, `ADC AL, imm8`) to
`src/cpu/i386.c` unblocked full demo playback. Verified: frame-dump md5s differ
across frames 200/240/280, and the demo's `svc_print` events
(`You got the shells`, `You got the Grenade Launcher`) now reach the console.

## Running

```
make
PC98_FAST=1 ./pc98_hle qslow.exe        # with id1/pak0.pak alongside
```

Useful trace toggles: `PC98_TRACE_INTS`, `PC98_TRACE_DJDOS`,
`WIN32_TRACE_INSN_LIMIT` + `WIN32_TRACE_CYCLE_START`.
