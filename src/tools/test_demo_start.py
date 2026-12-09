#!/usr/bin/env python3
"""Starting a game after the attract demo (user 2026-12-09: "the room is all wrong").

Root cause (fixed in bank6.asm LoadLevelB2): room bank A's LoadLevel did not clear RoomExits b7 ("this
level's data is in B"; `lsr`+`asl` put it straight back). After the demo room (a B level) the next A level's
EnterRoom stub ran in bank B and expanded a garbage room. Checks, on the live ROM (playbot Console):
  1. demo -> abort (RESET or FIRE) at several moments -> start: the PF buffers, start position and state equal
     a fresh start on the same stage;
  2. from a B-bank stage (24+) to an A-bank stage: the same.
Run: /home/iuri/python3/bin/python3 tools/test_demo_start.py
"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import playbot as P  # noqa: E402

LV = 5
fails = []


def pf(c):
    return [c.ram[a & 0x7F] for a in range(0xC3, 0xCC)]


def snap(c):
    return dict(room=c.r("RoomNo"), level=c.r("Level"), dt=c.r("DropTarget"), x=c.r("RoomX"), y=c.r("RoomY"),
                pf=pf(c), lives=c.r("PlayerLives"), bombs=c.r("PlayerBombs"))


def settle(c):
    c.swchb = 0xFF
    for _ in range(200):
        c.frame()
        if c.r("DropTarget") == 0:
            break
    for _ in range(60):
        c.frame()


def fresh():
    c = P.Console()
    c.boot(LV + 1)
    for _ in range(80):
        c.frame()
    return snap(c)


def main() -> int:
    base = fresh()
    for after in (30, 200, 420):
        for how in ("reset", "fire"):
            c = P.Console()
            for _ in range(6):
                c.frame()
            c.w("Level", LV)
            n = 0
            while not (c.ram[0xDD & 0x7F] & 0x40) and n < 800:
                c.frame()
                n += 1
            for _ in range(after):
                c.frame()
            for press in (1, 2):                   # 1 = the press that ends the demo, 2 = the one that starts
                if how == "reset":
                    c.swchb = 0xFE
                for _ in range(3):
                    c.frame(fire=(how == "fire"))
                c.swchb = 0xFF
                for _ in range(20):
                    c.frame()
            settle(c)
            s = snap(c)
            if s != base:
                fails.append(f"demo + {how} at {after}: {s} != fresh {base}")
    for lv_from in (24, 28, 31):
        c = P.Console()
        for _ in range(6):
            c.frame()
        c.w("Level", lv_from)
        c.swchb = 0xFD
        c.frame()
        c.swchb = 0xFF
        for _ in range(6):
            c.frame()
        c.w("Level", LV - 1)
        c.swchb = 0xFD
        c.frame()
        c.swchb = 0xFF
        for _ in range(6):
            c.frame()
        if pf(c) != base["pf"] or c.r("Level") != LV:
            fails.append(f"B level {lv_from + 1} -> A level {LV + 1}: pf {pf(c)} (want {base['pf']})")
    for f in fails:
        print("FAIL:", f)
    if fails:
        return 1
    print("test_demo_start: OK (demo + RESET/FIRE at 3 moments, and B -> A stage changes, start the same room as a fresh start)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
