# PC-98 HLE emulator — Variable Geo 2 gameplay build

This package extends the earlier title-screen build through character selection and player-controlled combat.

Key additions since the title build include:

- real IVT-based CRT/VSync interrupt dispatch;
- correct 16-bit `JCXZ/LOOP/LOOPcc` count semantics;
- preserved resident D6 data and GDC/EGC/page state across DOS child `EXEC`;
- PC-98 BIOS-visible keyboard input, including VG2's Z/X and movement mappings;
- Japanese CG-ROM access support without bundling a font;
- corrected LR=2 GDC scanout and final frame-latching fix for odd-scanline tears;
- a real PC-98 text layer (master GDC, CRTC row registers, CG-ROM glyphs and
  attribute decoding) composited over the graphics planes;
- the GDC dot-clock DIP switch on port 31h, selectable with `--gdc-clock`;
- a CPU clock tied to the vertical period, so VSync-paced titles run at the
  rate they were written for (`--cpu-mhz`);
- the INT 18h CRT display controls, which VG2's opening uses to lift its text
  mask for the full-width title and character cards;
- VG2's own resident sound drivers (MIMIC, FMP3, PCM4DRV) loaded as real DOS
  TSRs, over a PC-9801-86 YM2608 with timers, IRQ 12, FM and SSG.

The FM generator is a C-only port of NP2Kai's OPN core. Its BSD license is
kept in `src/np2/LICENSE.txt`.

## Options

- `--hdi <image>`: mount and boot a PC-98 hard disk image.
- A positional `.FDI` mounts the floppy and boots its `CONFIG.SYS` shell.
- `98font.ttf` supplies the PC-98 CG-ROM glyphs by default.
- `--gdc-clock 2.5|5`: uPD7220 dot clock reported through the port 31h DIP
  switch, defaulting to 2.5MHz.  Titles derive their display pitch and
  parameter-RAM addressing from it; Variable Geo 2 needs 2.5MHz.
- `--cpu-mhz <n>`: emulated CPU clock, default 16MHz.  One emulator frame is
  one 56.42Hz vertical period, so this decides how much work the guest gets
  between retraces.  VG2's opening needs a 386-class machine; above about
  16MHz it is display-locked and plays identically, and higher values only
  shorten loading.  The interpreter manages roughly 10 emulated MHz on a
  modern host, so 16MHz runs a little under the 56.42Hz frame rate; lower
  clocks trade fidelity for speed.
- `--fm-driver` / `--no-fm-driver`: load `FMP3.COM` and `PCM4DRV.COM` from the
  mounted image as resident TSRs, the way `HDVG2.BAT` does, and emulate the
  PC-9801-86 sound board they drive. `MIMIC.COM` is also loaded for the GS
  bank. On by default:
  VG2's opening waits on FMP3's song clock, so with the HLE's INT D2h stubs
  instead its scene timing collapses (see below).
- `--sound-mode fm|fm-pcm|midi|midi-pcm|cd|off|saved`: select VG2's sound
  bank; defaults to `saved`, which preserves the image's setting.
- `--sf2 <file>`: General MIDI SoundFont. Defaults to `General_User.sf2`.
- `--wav <file>`: record the emulated sound board to a WAV file.  Useful in
  `PC98_FAST` batch runs, where no audio device is opened.
- `--frames <n>`, `--dump-bmp <file>`: batch/validation helpers.

## Controls

Keys use the corresponding PC-98 layout. VG2 player one uses keypad 8/4/2/6
and Z/X/T/F/B/H. Alt is GRPH; Pause is STOP; Print is COPY; End is HELP;
left/right Super are NFER/XFER. Caps and Scroll Lock latch Caps/Kana. F12 exits.

## Sound

`--fm-driver` runs the game's real driver chain instead of answering INT D2h
from the HLE.  The emulated board is a PC-9801-86: a YM2608 at 7.987200MHz
with both timers (`18us*(1024-NA)` and `288us*(256-NB)`), the
status flags, IRQ 12 through the slave PIC, six FM channels, three SSG tones,
ADPCM-B, and six rhythm voices. Rhythm uses built-in generated
percussion because NP2Kai's external `2608_*.wav` assets are unavailable.

This matters beyond audio: VG2's opening is a per-VSync state machine whose
scene changes wait until FMP3 reports the song has reached a given clock, so
the driver's timer is what paces the whole sequence. The MPU-PC98II at
`E0D0h/E0D2h` sends MIDI to TinySoundFont and mixes it with the sound board.
CD output is not implemented.

## Binaries

- `pc98_hle_linux_x86_64`: portable `-O2` Linux x86-64 build using the local SDL stub.
- `pc98_hle_linux_x86_64_native_tested`: `-O3 -march=native` binary used for the long gameplay validation.

The HDI is not included.

See `docs/VALIDATION_REPORT.md`, `docs/NP2KAI_GDC_COMPARISON.md`, and the montage under `validation/`.
