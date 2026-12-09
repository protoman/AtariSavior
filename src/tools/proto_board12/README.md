# 12-column text row prototype (scoreboard, 2026-12-09)

`board12.asm` = the per-scanline kernel of github.com/dadecoza/atari2600-text-kernel (MIT, (c) 2023 Johannes le Roux,
original author unknown) driving a small test font; rows of 12 characters, 8 scanlines each.
Build: `dasm board12.asm -f3 -oboard12.bin` (stub `vcs.h`/`macro.h` here).

How it gets 12 columns: both players NUSIZ=%110 (3 copies, 32 px pitch) with VDELP; mid-scanline an HMOVE shifts both
sprites, so each scanline shows only HALF of the columns and the other half on the next line; the order flips every
frame (`Counter&1`). Every column is therefore drawn on alternate scanlines per frame = 30 Hz vertical-interlace
flicker. Result in tools/tia_render.py (union of 2 frames): "1 AAA 012345" clean, 8 px pitch.
Not cycle-exact in our TIA model: confirm in Stella before building on it.
