#!/usr/bin/env python3
"""Firing the laser must never darken rooms (user 2026-12-09: level 6, rooms went dark with no lamp touched).
Bug: a contact did `inc LaserState` for the b0 rearm; b0 could still be set from a contact before a release (a press
edge goes to .LaserInit without clearing it), so the inc carried b0+b1 into b2-5 = the dark-room bits of rooms 5-8.
Fixed with ora. Random stick/fire on level 6 room 1 (no lamp): the dark masks ($C1 b4-7, $C0 b2-5) stay 0.
Run: /home/iuri/python3/bin/python3 tools/test_laser_dark_bits.py"""
import random
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import playbot as P  # noqa: E402


def main() -> int:
    for seed in range(6):
        rnd = random.Random(seed)
        c = P.Console()
        c.boot(6)
        sw, fire = 0xFF, False
        for f in range(3000):
            if f % rnd.randint(8, 40) == 0:
                sw = 0xFF
                for b in rnd.sample([0x80, 0x40, 0x20, 0x10], rnd.randint(0, 2)):
                    sw &= ~b
                fire = rnd.random() < 0.7
            c.frame(swcha=sw, fire=fire)
            if c.r("RoomNo") == 2:
                break                              # room 3 has a lamp: leave it
            if (c.ram[0xC1 & 0x7F] & 0xF0) or (c.ram[0xC0 & 0x7F] & 0x3C):
                print(f"FAIL: seed {seed} frame {f} room {c.r('RoomNo') + 1}: dark mask set "
                      f"{c.ram[0xC1 & 0x7F] & 0xF0:#x}/{c.ram[0xC0 & 0x7F] & 0x3C:#x} without a lamp")
                return 1
    print("test_laser_dark_bits: OK (6 seeds x 3000 frames of random laser fire, no dark bit)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
