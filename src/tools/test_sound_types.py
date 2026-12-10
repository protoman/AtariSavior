#!/home/iuri/python3/bin/python3
"""Unit check for the sound TYPES of UpdateBombSound (bank1): BombSnd = type<<5 | frames.

Type 0 holds the registers (the old behaviour), 1 = rattle (loud/soft alternate), 2 = electric fry
(noise pitch jumps 0-3, loud), 3 = splash (pitch rises, volume fades); every effect ends with AUDV0 = 0
and BombSnd = 0 after its frames.

Run: /home/iuri/python3/bin/python3 tools/test_laser_sound.py
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT
BANK1 = (SRC / 'bank2.bin').read_bytes()

AUDC0, AUDF0, AUDV0 = 0x15, 0x17, 0x19
BOMBSND, LASERSTATE, ENEMYRAMP = 0xF1, 0xC0, 0xC2
RETURN_PAD = 0xFBF8
LASER_AUD_C, LASER_AUD_V = 12, 7
FREQ_TABLE = [0, 1, 2, 3, 4, 6, 8, 11]


def label(name: str) -> int:
    lst = (SRC / 'bank2.lst').read_text(errors='replace')
    m = re.search(rf'^\s*\d+\s+([0-9a-f]{{4}})\s+{name}\s*$', lst, re.M)
    if not m:
        sys.exit(f'test_laser_sound: label {name} not in bank2.lst')
    return int(m.group(1), 16)


class Mem:
    def __init__(self):
        self.ram = bytearray(128)
        self.tia = bytearray(0x40)

    def __getitem__(self, a):
        a &= 0xFFFF
        if 0xF000 <= a <= 0xFFFF:
            return BANK1[a - 0xF000]
        if 0x80 <= a <= 0xFF:
            return self.ram[a - 0x80]
        if a <= 0x003F:
            return self.tia[a]
        return 0

    def __setitem__(self, a, v):
        a &= 0xFFFF
        v &= 0xFF
        if 0xF000 <= a <= 0xFFFF:
            return
        if 0x80 <= a <= 0xFF:
            self.ram[a - 0x80] = v
        elif a <= 0x003F:
            self.tia[a] = v


def step(mem, snd, f=None):
    from py65.devices.mpu6502 import MPU
    mem[BOMBSND] = snd
    mpu = MPU(memory=mem)
    mpu.pc = label('UpdateBombSound')
    for _ in range(80):
        if mpu.pc == RETURN_PAD:
            return
        mpu.step()
    sys.exit('test_sound_types: never reached ReturnPad')


def play(snd, preset=None):
    mem = Mem()
    mem[0x19] = 7
    out = []
    while mem.ram[BOMBSND - 0x80 if BOMBSND >= 0x80 else BOMBSND] != 0 or not out:
        step(mem, mem.ram[BOMBSND - 0x80] if out else snd)
        out.append((mem.ram[BOMBSND - 0x80], mem.tia[0x17], mem.tia[0x19]))
        if len(out) > 40:
            break
    return out


def main() -> int:
    fails = []

    def check(c, m):
        if not c:
            fails.append(m)
    # type 0: held; ends silent after its frames
    o = play(3)
    check(len(o) == 3 and o[-1][0] == 0 and o[-1][2] == 0, f"plain 3 frames: {o}")
    # rattle: volume alternates
    o = play(0x20 | 10)
    vols = [v for _s, _f, v in o[:-1]]
    check(len(o) == 10 and set(vols) == {15, 5} and all(vols[k] != vols[k + 1] for k in range(len(vols) - 1)),
          f"rattle volumes {vols}")
    check(o[-1] == (0, o[-1][1], 0), f"rattle must end silent: {o[-1]}")
    # fry: loud, pitch 0-3 jumping
    o = play(0x40 | 22)
    check(len(o) == 22 and all(v == 15 for _s, _f, v in o[:-1]) and {f for _s, f, _v in o[:-1]} == {0, 1, 2, 3},
          f"fry: {o}")
    # splash: pitch rises, volume falls
    o = play(0x60 | 22)
    fs = [f for _s, f, _v in o[:-1]]
    vs = [v for _s, _f, v in o[:-1]]
    check(fs == sorted(fs) and fs[0] < fs[-1] and vs == sorted(vs, reverse=True) and vs[-1] <= 5 and vs[0] >= 14,
          f"splash pitch {fs} volume {vs}")
    check(o[-1][0] == 0 and o[-1][2] == 0, "splash must end silent")
    for m in fails:
        print("FAIL:", m)
    if fails:
        return 1
    print("test_sound_types: OK (plain hold, rattle, electric fry, splash; all end silent)")
    return 0


if __name__ == '__main__':
    sys.exit(main())
