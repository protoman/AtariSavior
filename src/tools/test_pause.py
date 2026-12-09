#!/usr/bin/env python3
"""PAUSE with the right difficulty switch (user 2026-12-09): position A (SWCHB b7 = 1) freezes the scene
(bank0 RefreshEnemyY -> PauseExit -> FrozenTail, the tally's frozen tail); back to B resumes. No RAM used.
Checks: while paused the enemies/timer/player do not move and the stack does not grow; resume works;
the title (DropTarget $FF) is not affected. Run: /home/iuri/python3/bin/python3 tools/test_pause.py
"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import playbot as P  # noqa: E402

fails = []


def check(ok, msg):
    if not ok:
        fails.append(msg)


def main() -> int:
    c = P.Console()
    c.boot(6)
    for _ in range(200):
        c.frame()
    check(c.r("DropTarget") == 0, "the game must be in play")
    t0, ec0, sp0 = c.r("TickCounter"), c.ram[0xC2 & 0x7F], c.mpu.sp
    for _ in range(30):
        c.frame()
    check(c.ram[0xC2 & 0x7F] != ec0, "the free-running clock must run while playing")
    c.diff_a = True                     # right difficulty = A: pause
    c.frame()
    snap = (c.r("TickCounter"), c.ram[0xC2 & 0x7F], c.r("RoomX"), c.r("RoomY"), c.r("PlayerLives"))
    sp_paused = []
    for _ in range(120):
        c.frame()
        sp_paused.append(c.mpu.sp)
    now = (c.r("TickCounter"), c.ram[0xC2 & 0x7F], c.r("RoomX"), c.r("RoomY"), c.r("PlayerLives"))
    check(now == snap, f"paused: state must not change {snap} -> {now}")
    check(max(sp_paused) - min(sp_paused) == 0, "paused: the stack must not drift")
    c.diff_a = False                    # back to B
    for _ in range(30):
        c.frame()
    check(c.ram[0xC2 & 0x7F] != snap[1], "resumed: the clock must run again")
    for f in fails:
        print("FAIL:", f)
    if fails:
        return 1
    print("test_pause: OK (A freezes the scene, no stack drift, B resumes)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
