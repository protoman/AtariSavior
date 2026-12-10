#!/usr/bin/env python3
"""The bomb rattle repeats while the fuse burns (user 2026-12-09): BombTick re-arms the 14-frame rattle every
32 fuse frames (bank0 BombRattle), so a 180-frame fuse gives ~5-6 bursts, with gaps, and none after the blast.
Run: /home/iuri/python3/bin/python3 tools/test_bomb_rattle.py"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import playbot as P  # noqa: E402


def main() -> int:
    c = P.Console()
    c.boot(6)
    for _ in range(200):
        c.frame()
    c.ram[0xB5 & 0x7F] = (c.ram[0xB5 & 0x7F] & 0xFC) | 1     # fuse burning, as BombDrop sets it
    c.ram[0xF7 & 0x7F] = 180
    c.ram[0xF1 & 0x7F] = 0
    vol, state = [], []
    for _ in range(190):
        c.frame()
        vol.append((c.tia[0x15] & 0x0F, c.tia[0x19] & 0x0F, c.ram[0xF1 & 0x7F], c.ram[0xB5 & 0x7F] & 3))
    # bursts = runs of frames where the rattle type is active (BombSnd type bits = 1) during the fuse
    fuse = [v for v in vol if v[3] == 1]
    bursts = sum(1 for i, v in enumerate(fuse) if (v[2] >> 5) == 1 and (i == 0 or (fuse[i-1][2] >> 5) != 1))
    ok = True
    if bursts < 4:
        print(f"FAIL: only {bursts} rattle bursts during the fuse"); ok = False
    if len([v for v in fuse if v[2] == 0]) < 20:
        print("FAIL: no gaps between bursts"); ok = False
    if ok:
        print(f"test_bomb_rattle: OK ({bursts} bursts over the {len(fuse)}-frame fuse)")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
