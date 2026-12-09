# Scoreboard (user 2026-12-09)

The best 5 scores with a 3-letter name each, kept in the SaveKey (the same chip as the run save).

## Decisions (user)
- Name entry only on a GAME OVER (not after clearing the last stage). Only when the score makes the top 5.
- Entry screen: black, "GAME OVER" on top, three letter slots; the joystick picks letters (A-Z only).
- A tie stays BELOW the older score.
- The scoreboard is shown when the title's idle demo ends (title -> demo -> scoreboard -> title).
- The demo plays in its own room (done, docs/agents/kernel_and_rom.md).

## Storage (phase 1, DONE: bank4 SkService ops 5-8, tools/test_scoreboard_store.py)
One 33-byte block at `$7F80` (64-byte aligned: one page write; the run record stays at `$7FE0`):
`$42 $01` magic, 5 entries x 6 bytes (3 letters 0-25 = A-Z, 26 = `-`; score packed BCD Th,Hu,Te), best first,
checksum `$A5 eor` bytes 0-31. Blank or damaged data reads as the default board (5 x `---` 000000).

| op | what | result |
|---|---|---|
| 5 BOARD_LOAD | chip -> BoardBuf (`$AF-$CF`) | C=1 no key |
| 6 BOARD_SAVE | BoardBuf -> chip (magic + checksum, ACK-polled) | C=1 not written |
| 7 BOARD_RANK | where does ScoreTh/Hu/Te go | SkT (`$8B`) = rank 0-4; C=1 = not on the board |
| 8 BOARD_INSERT | NameBuf (`$D0-$D2`) + score into that rank | C=1 = does not qualify |

BoardBuf / NameBuf are scratch that is dead on the screens that use them; the room is reloaded afterwards
(the demo's `DHabort` path already does that for the title preview). No key = no name entry and no
scoreboard (the same as the high score today).

## Text kernel (phase 2, decided 2026-12-09)
One row per entry, 12 columns: rank, space, 3 letters, space, 6 digits ("1 ABC 012345"). The 12-column kernel of
github.com/dadecoza/atari2600-text-kernel (MIT; credit line for credits.txt is the user's to add): NUSIZ %110 on both
players + a mid-scanline HMOVE shift, so every scanline shows half the columns. Variant chosen by the user after
trying all three in Stella: doubled glyph rows (14 scanlines per text row), parity never flips = no flicker at all
(tools/proto_board12/, `board12_doubled_static.asm`). The GAME OVER entry screen uses the same kernel.

## Phases
1. Storage ops + tests - DONE.
2. Text kernel: font (A-Z, digits, dash), "GAME OVER" + letter-entry screen, scoreboard screen.
3. Hooks: `LoseLife` game over -> rank -> entry -> insert -> save -> the existing GAMEOVER restart;
   `DemoHook` end of the demo -> scoreboard -> back to the title.
4. Tests: entry flow with scripted joystick (frozen banks), the title cycle, frame budget of the new screens.

## Space
bank4 has the first 445 bytes before `$F453` free (the storage ops use ~370 of them... check `bank4.lst`);
phase 2 needs its own bank region (~1 KB: font, kernels): candidates are bank3's free run `$F34E-$F8C0` or
bank5/7 gaps - decide before writing the kernel.
