#!/usr/bin/env python3
"""Scoreboard storage leaf (bank4 SkService ops 5-8): the best 5 scores with 3-letter names.

Drives the frozen bank4 against the 24LC256 model (same harness as tools/test_savekey.py):
  5 BOARD_LOAD    chip -> BoardBuf ($AF-$CF); no key C=1; blank / damaged data = the default board
  6 BOARD_SAVE    BoardBuf -> chip with magic $42,$01 + checksum
  7 BOARD_RANK    SkT ($8B) = where the score (ScoreTh..) would go; C=1 = not on the board
  8 BOARD_INSERT  NameBuf ($D0-$D2) + the score into that rank, the rest moves down
Block: 33 bytes at $7F80 (the run record at $7FE0 is untouched). Ties stay below the older score.

Run: /home/iuri/python3/bin/python3 tools/test_scoreboard_store.py
"""
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import test_savekey as K  # noqa: E402

BOARD, BADDR, BLEN = 0xAF, 0x7F80, 33
NAME = 0xD0
SKT = 0x8B
OP_LOAD, OP_SAVE, OP_RANK, OP_INSERT = 5, 6, 7, 8
fails = []


def check(ok, msg):
    if not ok:
        fails.append(msg)
        print("FAIL:", msg)


def entries(con):
    r = con.mem.ram
    out = []
    for i in range(5):
        b = [r[(BOARD + 2 + 6 * i + k) & 0x7F] for k in range(6)]
        out.append(("".join("-" if v == 26 else chr(65 + v) for v in b[:3]), int(f"{b[3]:02x}{b[4]:02x}{b[5]:02x}")))
    return out


def set_name(con, name):
    for k, ch in enumerate(name):
        con.mem.ram[(NAME + k) & 0x7F] = 26 if ch == "-" else ord(ch) - 65


def play(con, name, score):
    """rank + insert + save, the way the game-over screen will: returns the rank or None."""
    con.set(score=score)
    c, _ = con.op(OP_RANK)
    if c:
        return None
    rank = con.mem.ram[SKT & 0x7F]
    set_name(con, name)
    c, _ = con.op(OP_INSERT)
    check(not c, f"insert {name} {score} refused after a rank")
    c, _ = con.op(OP_SAVE)
    check(not c, f"save after {name} {score} failed")
    return rank


def chip_block(con):
    return bytes(con.chip.mem[BADDR:BADDR + BLEN])


def main() -> int:
    # --- no key: every op ends at once ------------------------------------------------
    con = K.Console(present=False)
    c, _ = con.op(OP_LOAD)
    check(c, "BOARD_LOAD with no key must report C=1")

    # --- blank chip: the default board ---------------------------------------------------
    con = K.Console()
    c, cyc = con.op(OP_LOAD)
    check(not c, "BOARD_LOAD on a blank chip must give the default board (C=0)")
    check(entries(con) == [("---", 0)] * 5, f"default board {entries(con)}")
    check(cyc < 19912 * 2, f"BOARD_LOAD took {cyc} cycles")

    # --- a zero score never qualifies; the first score takes rank 0 ---------------------
    con.set(score=0)
    c, _ = con.op(OP_RANK)
    check(c, "a score of 0 must not qualify on an empty board")
    check(play(con, "AAA", 100) == 0, "first score not rank 0")
    block = chip_block(con)
    check(block[0:2] == b"\x42\x01", f"magic {block[0:2].hex()}")
    chk = 0xA5
    for b in block[:32]:
        chk ^= b
    check(block[32] == chk, "checksum")
    check(bytes(con.chip.mem[K.BASE:K.BASE + 12]) == bytes([0xFF]) * 12, "the run record block was touched")

    # --- ordering, shifting, the 5th falling off, ties ------------------------------------
    for name, score in (("BOB", 300), ("CAT", 200), ("DOG", 500), ("EEL", 50)):
        play(con, name, score)
    con.op(OP_LOAD)
    check(entries(con) == [("DOG", 500), ("BOB", 300), ("CAT", 200), ("AAA", 100), ("EEL", 50)],
          f"order {entries(con)}")
    check(play(con, "ZED", 40) is None, "40 must not enter a full board whose last is 50")
    check(play(con, "FOX", 50) is None, "a tie with the last entry stays below the older score")
    check(play(con, "GNU", 200) == 3, "a tie with an entry goes BELOW it (rank 3 here, after CAT)")
    con.op(OP_LOAD)
    check(entries(con) == [("DOG", 500), ("BOB", 300), ("CAT", 200), ("GNU", 200), ("AAA", 100)],
          f"after the tie {entries(con)}")
    check(play(con, "TOP", 999999) == 0, "a top score is rank 0")
    con.op(OP_LOAD)
    check(entries(con)[0] == ("TOP", 999999) and entries(con)[4] == ("GNU", 200), f"top {entries(con)}")

    # --- survives a power cycle ----------------------------------------------------------
    con.power_cycle()
    con.op(OP_LOAD)
    check(entries(con)[0] == ("TOP", 999999), "the board did not survive a power cycle")

    # --- damaged data -> the default board; the run record is independent --------------------
    con.chip.mem[BADDR + 10] ^= 0x55
    con.power_cycle()
    c, _ = con.op(OP_LOAD)
    check(not c and entries(con) == [("---", 0)] * 5, "a bad checksum must give the default board")

    # --- the run record (ops 0-3) still works and does not disturb the board ----------------
    con = K.Console()
    play(con, "ABC", 1234)
    con.set(level=3, lives=2, score=777)
    con.op(K.OP_CHECKPOINT)
    con.op(OP_LOAD)
    check(entries(con)[0] == ("ABC", 1234), "a checkpoint damaged the board")

    if fails:
        print(f"test_scoreboard_store: {len(fails)} FAIL")
        return 1
    print("test_scoreboard_store: OK (load/default, save, rank, insert, ties, cap 5, power cycle, damaged data)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
