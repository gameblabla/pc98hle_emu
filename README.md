# PC-98 HLE emulator

This package runs PC-98 DOS software through BIOS, DOS, and hardware HLE.

Key additions since the title build include:

- real IVT-based CRT/VSync interrupt dispatch;
- correct 16-bit `JCXZ/LOOP/LOOPcc` count semantics;
- resident TSR and video state across DOS child `EXEC`;
- PC-98 BIOS-visible keyboard input;
- Japanese CG-ROM access support without bundling a font;
- corrected LR=2 GDC scanout and final frame-latching fix for odd-scanline tears;
- a real PC-98 text layer (master GDC, CRTC row registers, CG-ROM glyphs and
  attribute decoding) composited over the graphics planes;
- the GDC dot-clock DIP switch on port 31h, selectable with `--gdc-clock`;
- a CPU clock tied to the vertical period, so VSync-paced titles run at the
  rate they were written for (`--cpu-mhz`);
- INT 18h CRT display controls;
- DOS startup through `CONFIG.SYS`, `COMMAND.COM`, and `AUTOEXEC.BAT`;
- real COM TSR execution over a PC-9801-86 YM2608.

The FM generator is Aaron Giles' ymfm (`src/ymfm`, BSD 3-clause, license in each
file). The ADPCM comes from NP2Kai; its BSD license is kept in
`src/np2/LICENSE.txt`.

## Options

- `--hdi <image>`: mount and boot a PC-98 hard disk image.
- A positional `.HDI`, `.FDI` or Virtual98 `.FDD` mounts the disk and boots its
  configured shell.
- Further disk images (or `--disk-b`, repeatable) load drive B:'s changer.  A
  file missing from the inserted disks brings in the B: image that has it, as
  answering an "insert disk" prompt would.
- Files the guest creates or writes live in RAM; images are never modified.
- `98font.ttf` supplies the PC-98 CG-ROM glyphs by default.
- `--gdc-clock 2.5|5`: uPD7220 dot clock reported through the port 31h DIP
  switch, defaulting to 2.5MHz.
- `--cpu-mhz <n>`: emulated CPU clock, default 16MHz.  One emulator frame is
  one 56.42Hz vertical period, so this sets work available between retraces.
- `--sf2 <file>`: General MIDI SoundFont. Defaults to `General_User.sf2`.
- `--wav <file>`: record the emulated sound board to a WAV file.  Useful in
  `PC98_FAST` batch runs, where no audio device is opened.
- `--frames <n>`, `--dump-bmp <file>`: batch/validation helpers.

## Headless front end

`make headless` builds `pc98_headless`, a separate binary that links no SDL at
all (only the in-tree stub) and needs no graphics, audio, or input libraries.
Everything it produces leaves through a file or through its MCP server.

    ./pc98_headless variable_geo_2.hdi --frames 600 \
        --png shot.png --record run.mkv --record-audio --cov-out cov.bin

Capture:

- `--png <file>`, `--png-dir <dir>`, `--png-every <n>`: PNG stills.
- `--keys F:KEY,...`: press KEY at frame F (released 4 frames later), e.g.
  `--keys 300:RETURN,420:ESC`.
- `--record <file.mkv>` (`--record-audio`): ZMBV video in a Matroska file,
  playable by ffmpeg/mpv/VLC.
- `--wav <file>`: sound board output.

Inspection:

- `--dump-mem <file>` with optional `--dump-range ADDR:LEN`, `--dump-vram <file>`.
- `--disasm ADDR[:N]`: disassemble N instructions; `ADDR` may be `pc`.
- `--asm "INSN"` with `--asm-at ADDR` and `--asm-write`: assemble and patch.
- `--step N` and `--trace`: single-step, optionally printing each instruction.
- `--cov` / `--cov-out <file>`: executed-byte coverage, one bit per guest byte.
- `--progress N`: periodic CPU state on stderr.

`--mcp` serves the Model Context Protocol over stdin/stdout after the run, so
an AI client can drive the machine with `emu_run`, `emu_step`, `emu_key`,
`cpu_regs`, `disasm`, `reasm`, `mem_read`, `mem_write`, `mem_dump`,
`screenshot`, `record_start`, `record_stop`, `cov_enable`, `cov_stats`, and
`cov_save`.

## Controls

Keys use the corresponding PC-98 layout. Alt is GRPH; Pause is STOP; Print is
COPY; End is HELP;
left/right Super are NFER/XFER. Caps and Scroll Lock latch Caps/Kana. F12 exits.

## Sound

Disk startup scripts load their own resident drivers. The emulated board is a
PC-9801-86: a YM2608 at 7.987200MHz
with both timers (`18us*(1024-NA)` and `288us*(256-NB)`), the
status flags, IRQ 12 through the slave PIC, six FM channels, three SSG tones,
ADPCM-B, and six rhythm voices. Rhythm uses built-in generated
percussion because NP2Kai's external `2608_*.wav` assets are unavailable.

The MPU-PC98II at `E0D0h/E0D2h` sends MIDI to TinySoundFont and mixes it with
the sound board. CD output is not implemented.

## Binaries

- `pc98_hle_linux_x86_64`: portable `-O2` Linux x86-64 build using the local SDL stub.
- `pc98_hle_linux_x86_64_native_tested`: `-O3 -march=native` binary used for the long gameplay validation.

The HDI is not included.

See `docs/VALIDATION_REPORT.md`, `docs/NP2KAI_GDC_COMPARISON.md`, and the montage under `validation/`.
