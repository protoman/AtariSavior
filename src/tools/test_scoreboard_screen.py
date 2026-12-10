#!/usr/bin/env python3
"""Scoreboard SCREENS (bank3 board.inc, entered through bank4 SkService ops 9 / 10).

Drives the frozen banks through the real bank switches with the TIA/RIOT model of
tools/tia_render.py: op 9 = the scoreboard (BoardBuf loaded), op 10 = the GAME OVER name entry.
Checks the frame length (262 lines), that the screens return, the name entry with a scripted stick,
the lock-out of a fire held at the start, the stack depth, and writes PNGs when SHOTS=<dir> is set.

Run: /home/iuri/python3/bin/python3 tools/test_scoreboard_screen.py
"""
import os
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import tia_render as T  # noqa: E402
from test_cell_map import Mem, RTS_SENTINEL, parse_labels  # noqa: E402
from py65.devices.mpu6502 import MPU  # noqa: E402

FROZEN = Path(os.environ.get("TEST_FROZEN") or ROOT / "tests" / "frozen")
L3 = parse_labels(FROZEN / "bank3.lst", {"BoardFrameLoop"})
L4 = parse_labels(FROZEN / "bank4.lst", {"SkService"})
FRAME_PC, SERVICE = L3["BoardFrameLoop"], L4["SkService"]
BOARD, NAME = 0xC5, 0xE6
SC = (0xF3, 0xF4, 0xF5)
fails = []


def check(ok, msg):
    if not ok:
        fails.append(msg)
        print("FAIL:", msg)


class IoMem(Mem):
    swcha, inpt4 = 0xFF, 0x80

    def __getitem__(self, a):
        a &= 0xFFFF
        if a == 0x0280:
            return self.swcha
        if a == 0x0C:
            return self.inpt4
        return super().__getitem__(a)


class Con(T.TiaConsole, IoMem):
    def __init__(self):
        IoMem.__init__(self)
        self.mpu = MPU(memory=self)
        self.frames = 0
        self.tia_init()
        self.min_sp = 0xFD

    def start(self, op, score=0):
        r = self.ram
        for i, v in enumerate(f"{score:06d}"[k:k + 2] for k in (0, 2, 4)):
            r[SC[i] & 0x7F] = int(v, 16)
        m = self.mpu
        self.bank = 4
        m.pc, m.a, m.x, m.y, m.sp = SERVICE, op, 0, 0, 0xFD
        self.ram[0x7F] = 0x01          # $1FF: the return address pushed by "jsr" (hi, lo -> RTS_SENTINEL)
        self.ram[0x7E] = 0x00
        # the real jsr pushed RTS_SENTINEL-1; test_savekey does the same
        self.ram[0x7F], self.ram[0x7E] = ((RTS_SENTINEL - 1) >> 8) & 0xFF, (RTS_SENTINEL - 1) & 0xFF
        self.t_start = 0
        self.stall = 0
        self.mpu.processorCycles = 0

    def frame(self):
        """Run to the next BoardFrameLoop; -> (log, lines) or None when the op returned."""
        self.log = []
        first = True
        while True:
            if self.mpu.pc == RTS_SENTINEL:
                return None
            if self.mpu.pc == FRAME_PC and not first:
                break
            first = False
            self.tia_step()
            self.min_sp = min(self.min_sp, self.mpu.sp)
        return self.log


def board(con, entries):
    for i, (name, score) in enumerate(entries):
        for k, ch in enumerate(name):
            con.ram[(BOARD + 2 + 6 * i + k) & 0x7F] = 26 if ch == "-" else ord(ch) - 65
        for k, v in enumerate(f"{score:06d}"[j:j + 2] for j in (0, 2, 4)):
            con.ram[(BOARD + 5 + 6 * i + k) & 0x7F] = int(v, 16)


def shot(rows, name):
    d = os.environ.get("SHOTS")
    if d:
        Path(d).mkdir(parents=True, exist_ok=True)
        T.rows_to_image(rows, (4, 2)).save(Path(d) / name)


def lines_of(log):
    ts = [t for t, _r, _v in log]
    return (max(ts) - min(ts)) / 76 if ts else 0


def main() -> int:
    # ---- the scoreboard ------------------------------------------------------------------
    con = Con()
    board(con, [("ABC", 12345), ("BOB", 300), ("CAT", 200), ("DOG", 100), ("---", 0)])
    for i, stage in enumerate((32, 12, 7, 1)):
        con.ram[(BOARD + 2 + 6 * i) & 0x7F] |= (stage & 7) << 5
        con.ram[(BOARD + 3 + 6 * i) & 0x7F] |= (stage >> 3) << 5
    con.start(9)
    rows = []
    n = 0
    clock, long = None, []
    while True:
        log = con.frame()
        if log is None:
            break
        now = con.mpu.processorCycles + con.stall
        if clock is not None and n > 1 and not 261.5 < (now - clock) / 76 < 263.5:
            long.append(round((now - clock) / 76, 1))
        clock = now
        if n <= 3:
            rows = con.render(log)       # every early frame feeds the beam (NUSIZ is set once, in the first)
        if n == 3:
            shot(rows, "scoreboard.png")
            check(len(rows) > 150, f"scoreboard frame has {len(rows)} visible lines")
        n += 1
        if n > 400:
            break
    check(not long, f"scoreboard frames must stay 262/263 lines (the picture slides otherwise): {long[:4]}")
    check(n == 361, f"the scoreboard must stay 360 frames (+1 for the entry), ran {n}")
    check(con.min_sp >= 0xF9, f"stack depth: SP reached ${con.min_sp:02X}")
    check(con.bank == 0, "must return to bank0")

    # ---- the row "ABC012345 07": name, score, stage (0 = an old entry: blank) ----------------------
    for stage, tail in ((0, [37, 37]), (7, [0, 7]), (32, [3, 2])):
        con = Con()
        board(con, [("BOB", 300)] * 5)
        con.ram[(BOARD + 2 + 24) & 0x7F] |= (stage & 7) << 5      # the 5th entry = the last row built
        con.ram[(BOARD + 3 + 24) & 0x7F] |= (stage >> 3) << 5
        con.start(9)
        con.frame()
        con.frame()
        row = [con.ram[k] for k in range(12)]
        want = [11, 24, 11, 0, 0, 0, 3, 0, 0, 37] + tail
        check(row == want, f"stage {stage}: row {row} want {want}")

    # ---- fire leaves the scoreboard, but not a fire that is already held ----------------------
    con = Con()
    board(con, [("ABC", 1)] * 5)
    con.inpt4 = 0x00                       # held from the start
    con.start(9)
    for _ in range(10):
        check(con.frame() is not None, "a held fire must not leave the scoreboard")
    con.inpt4 = 0x80
    for _ in range(3):
        con.frame()
    con.inpt4 = 0x00
    left = False
    for _ in range(5):
        if con.frame() is None:
            left = True
            break
    check(left, "a fresh FIRE must leave the scoreboard")

    # ---- the name entry ---------------------------------------------------------------------
    con = Con()
    con.start(10, score=4321)
    for _ in range(4):
        rows = con.render(con.frame())
    shot(rows, "gameover.png")
    check(0 < con.ram[0x97 & 0x7F] < 40, "the new-high-score jingle must be playing at the start of the name entry")
    for _ in range(45):
        con.frame()
    check(con.ram[0x97 & 0x7F] == 40, "the jingle must run its 40 frames and stop")
    con = Con()
    con.ram[0xA3 & 0x7F] = 6               # Level (0-based): the game ended on stage 7
    con.start(10, score=4321)
    for _ in range(4):
        con.frame()

    def press(sw=0xFF, fire=False, frames=1):
        con.swcha = sw
        con.inpt4 = 0x00 if fire else 0x80
        for _ in range(frames):
            if con.frame() is None:
                return False
        return True

    UP, DOWN, LEFT, RIGHT = 0xEF, 0xDF, 0xBF, 0x7F
    press(UP, frames=1)
    press(frames=2)
    press(UP, frames=1)
    press(frames=2)                       # slot 0: A -> C
    press(fire=True, frames=1)
    press(frames=2)                       # next slot
    press(DOWN, frames=1)
    press(frames=2)                       # slot 1: A -> Z
    press(fire=True, frames=1)
    press(frames=2)
    press(fire=True, frames=1)            # slot 2 stays A; the third fire ends it
    ended = False
    for _ in range(6):
        press(frames=1)
        if con.mpu.pc == RTS_SENTINEL:
            ended = True
            break
    name = [con.ram[(NAME + k) & 0x7F] for k in range(3)]
    check(ended, "the name entry must end after the third FIRE")
    letters = [name[0] & 0x1F, name[1] & 0x1F, name[2]]
    check(letters == [2, 25, 0], f"name entered {letters} (want C Z A = [2, 25, 0])")
    stage = (name[0] >> 5) | ((name[1] >> 5) << 3)
    check(stage == 7, f"stage packed in the name bytes: {stage} (want 7)")
    check(con.min_sp >= 0xF9, f"stack depth (name entry): SP reached ${con.min_sp:02X}")

    # ---- the GAME OVER screen (op 12 shows it first): 3 seconds, sad tune, FIRE does nothing -------------
    con = Con()
    con.start(12, score=4321)
    con.inpt4 = 0x00                       # fire held the whole time: must not skip the screen
    n, voiced, rows = 0, 0, []
    while con.ram[0x90 & 0x7F] != 2 and n < 5:        # BScreen
        rows = con.render(con.frame())                # every early frame feeds the beam
        n += 1
    for k in range(175):
        log = con.frame()
        if log is None:
            break
        if k < 3:
            rows = con.render(log)
        if con.ram[0x90 & 0x7F] != 2:
            break
        n += 1
    check(con.ram[0x90 & 0x7F] == 2, "GAME OVER screen ended before 3 seconds (or fire skipped it)")
    check(con.ram[0x97 & 0x7F] >= 170, f"the sad tune must run for the whole screen (BSnd={con.ram[0x97 & 0x7F]})")
    shot(rows, "gameover_screen.png")
    check(con.min_sp >= 0xF9, f"stack depth (game over): SP reached ${con.min_sp:02X}")

    if fails:
        print(f"test_scoreboard_screen: {len(fails)} FAIL")
        return 1
    print("test_scoreboard_screen: OK (scoreboard 360 frames, FIRE lock-out, name entry C-Z-A, GAME OVER 3 s, stack)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
