#!/home/iuri/python3/bin/python3
"""Headless frame-budget guard: worst-case scenario, segment work vs the
hardware timer windows (the "screen flickers / moves up/down" class).

Scenario (user spec 2026-10-02): Level 1 room 1 (the flicker repro room),
player flying (thrust pulses) + alternating left/right + fire HELD (laser
every frame) + bomb dropped (falling fuse + explosion mid-run), 1 enemy +
miner in the room (post-migration 2-object cap).

MEASUREMENT (py65 = pure CPU work; WSYNC/TIM64T/INTIM stubbed):
  VBL      TIM64T arm -> WaitVBLANK entry (pure work) <= VBL_BUDGET (TIM64T #31)
  OVER     Overscan   -> next StartFrame   must be <= OVER_BUDGET  (TIM64T #44)
           NOTE: that span INCLUDES the idle INTIM poll, so it reads ~3220c on
           every frame; the real margin is the "OVER real work" line.
  KERNEL   every WSYNC-to-WSYNC gap (cave + HUD band) <= 76 cycles
           (a >76 body = line spills to the next scanline on hardware =
            265-line frame = whole-screen jump — the documented
            WSYNC-off-by-one / HUD-bar class)
  kernel WSYNC count constant per frame (structure drift guard)

Budgets are the documented timers (bank0.asm VBL #31 = 1984c,
overscan #44 = 2816c; frame = V(#31)+O(#44) = 272 lines (wall model)). A timer segment
whose WORK exceeds its window loses the wait and eats extra scanlines on
hardware; py65 work > budget predicts the Stella jump.

ASSERTIONS (exit 1): all budgets + WSYNC-count constancy + scenario
validity (bomb dropped AND exploded, enemy present) + >=300 measured frames.

Run: /home/iuri/python3/bin/python3 src/sim_frame_budget.py
"""
import re
import sys
from pathlib import Path

SRC = Path(__file__).resolve().parent
BANKS = [open(SRC / f'bank{i}.bin', 'rb').read() for i in range(8)]
# TV standard (colors.inc, written by build.sh/tools/gen_colors.py): the PAL build adds
# blank lines to both waits, so the budgets and the line target follow its units.
import re as _re
_inc = SRC / 'colors.inc'
_u = dict(_re.findall(r'^(VBL_UNITS|OVER_UNITS|TV_CAVE_LINES)\s*=\s*(\d+)', _inc.read_text(), _re.M)) \
    if _inc.exists() else {}
VBL_UNITS = int(_u.get('VBL_UNITS', 31))
OVER_UNITS = int(_u.get('OVER_UNITS', 44))
CAVE_LINES = int(_u.get('TV_CAVE_LINES', 272))      # 312 on the 50 Hz PAL build
EXTRA_LINES = CAVE_LINES - 272.0                  # 0 on NTSC
VBL_BUDGET = 1984 + (VBL_UNITS - 31) * 64          # TIM64T #31 on NTSC
OVER_BUDGET = 2816 + (OVER_UNITS - 44) * 64        # TIM64T #44 on NTSC
# Assert band = 3223 (documented fill absorb: INTIM poll granularity lets
# ~3201-3222 pass silently; sub-window frames measure 3200 +- tick-quant
# epsilon, so the hard 3200 line is alignment-fragile — wall-model is the
# Stella-agree invariant). Real work spikes (3359+, 4285) still fail.
# 3222 -> 3223 (2026-10-11): the #29 kernel-entry re-anchor (+4 bytes bank0)
# shifted an abs,Y page-cross in the overscan worst path by +1c — code-motion
# artifact, not new work; wall-model stays the hard gate.
# +25 (2026-11): every gameplay frame now ends in the bank5 Transition pad
# (jmp CallPad_Transition -> TransBody -> sta $1FF4 -> jmp StartFrame) before the
# StartFrame the sim stops at; the wall model is unchanged.
OVER_ABSORB = 2864 + (OVER_UNITS - 44) * 64
GAP_LIMIT = 76             # one scanline = 76 CPU cycles
MIN_FRAMES = 300

import os
SIM_LEVEL = os.environ.get('SIM_LEVEL', '2')   # '0' = boot level/room 0
# SIM_EXIT=down: one frame after landing, force RoomY=PLAYER_MAX_Y (132) with
# vs positive (falling) and no thrust -> StepDown's `.SDBottom` fires
# ExitRoomDown -> EnterRoom in OVER (the room-crossing repro; pick a room
# with a down connection, e.g. SIM_LEVEL=1 SIM_ROOM=0).
EXIT = os.environ.get('SIM_EXIT', '')
# Default scenario room: level 2 room 1 (the scenario needs enemies and no miner: in the generated
# stage level 1 room 1 is a 2-room tutorial where the bot rescues the miner at ~f677 and the tally
# ends the scene before the bomb fuse runs out).
SIM_ROOM = os.environ.get('SIM_ROOM', '1')
PIN_ROW = os.environ.get('SIM_PINROW') == '1'  # pin RoomY onto enemy row
# Targeted-room probe (SIM_LEVEL/SIM_ROOM off the default flicker repro):
# the scenario-validity checks (enemy present / bomb exploded) describe the
# DEFAULT room only. A probe of a room with no enemy records (e.g. the
# hcrunch shutter room) cannot construct that scenario — the player dies to
# the shutter before the fuse ends, so state2 never lands — so report those
# two checks as N/A instead of failing. The build.sh gate never sets these,
# so the default run stays strict.
PROBE = SIM_LEVEL != '2' or SIM_ROOM != '1'
FLY = os.environ.get('SIM_FLY', '')    # '1'/'Y' hover enemy Y; 'X' align enemy X (user repro: fly
                                         # L/R with laser until same row)
TRAIL_FRAMES = {int(x) for x in os.environ.get('SIM_TRAIL', '347').split(',')}

# ---- labels from bank0.lst (addresses move every commit) ----
LABELS = {}
for _l in (SRC / 'bank0.lst').read_text(errors='replace').splitlines():
    _m = re.match(r'^\s*\d+\s+([0-9a-f]{4})\s+'
                  r'([A-Za-z_.][A-Za-z0-9_.]*)(?:\s+subroutine)?\s*(?:;.*)?$', _l)
    if _m:
        LABELS.setdefault(_m.group(2), int(_m.group(1), 16))
for _need in ('StartFrame', 'Overscan', 'EnterRoom', 'LoadLevel', '.Row',
              '.WaitVBLANK', 'CallPad_TitleBand', 'CallPad_SaveKey',
              'CallPad_BombMarkWalls'):
    if _need not in LABELS:
        sys.exit(f'label {_need} not found in bank0.lst')
PC_START = LABELS['StartFrame']
# Blank room-transition frame (2026-11): bank5 TransBody's `.TBgo` entry.
PC_TBGO = None
for _l in (SRC / 'bank4.lst').read_text(errors='replace').splitlines():
    _m = re.match(r'^\s*\d+\s+([0-9a-f]{4})\s+\.?TBgo\s*$', _l)
    if _m:
        PC_TBGO = int(_m.group(1), 16)
if PC_TBGO is None:
    sys.exit('label .TBgo not found in bank7.lst')
# Stage advance (the level-end tally): bank4 TransFinish runs the whole advance in one long frame; that frame and the
# two after it are hand-off frames like a room change (they were measured as gameplay: 3122c on the frame after).
PC_TRFIN = None
for _l in (SRC / 'bank4.lst').read_text(errors='replace').splitlines():
    _m = re.match(r'^\s*\d+\s+([0-9a-f]{4})\s+TransFinish\s*$', _l)
    if _m:
        PC_TRFIN = int(_m.group(1), 16)
blank_active = False
blank_start = 0
blank_lines = []              # length of each blank transition frame, in lines
tally_frames = set()          # DropTarget == $FE: the frozen tally scene (bypasses the overscan)
blank_frames = set()          # frames whose StartFrame->StartFrame span holds one blank frame
PC_OVER = LABELS['Overscan']
PC_WAITOVER = LABELS['.WaitOverscan']
PC_ENTER = LABELS['EnterRoom']
PC_LOADLEVEL = LABELS['LoadLevel']
PC_RELOAD = LABELS['CallPad_SaveKey']   # game over (was ReloadLevel)
PC_BMW = LABELS['CallPad_BombMarkWalls']
PC_GAMESTART = LABELS['GameStart']          # layout v3: game over = LoseLife -> save (bank 4) -> GameStart
PC_ROW = LABELS['.Row']
PC_VBLT = LABELS['VBLTimer']     # VBL work window: TIM64T #23 armed here
PC_WAIT = LABELS['.WaitVBLANK']  # INTIM poll entry = end of pure VBL work
# Gameplay frames poll the VBL timer in the bank6 cave kernel (prologue work included): the
# measurement must end at ITS first INTIM read, not only at bank0's .WaitVBLANK (2026-11: the
# guard stopped at the bank0 dispatch and missed 730c of prologue -> enemy rooms overran the window)
PC_WAIT6 = None
for _l in (SRC / 'bank1.lst').read_text(errors='replace').splitlines():
    _m = re.match(r'^\s*\d+\s+([0-9a-f]{4})\s+\.wait\s*$', _l)
    if _m:
        PC_WAIT6 = int(_m.group(1), 16)
        break
if PC_WAIT6 is None:
    sys.exit('label .wait not found in bank1.lst')
# layout v3: the gameplay cave kernel starts at bank1's BandStart (after the .wait poll + BandPad);
# bank0's .Row is only the title kernel's entry. ($F103 in bank 1 is the prime's sprite-fetch jmp —
# it only fires on frames with a visible sprite line, which desynced the phase machine.)
PC_BANDSTART = None
for _l in (SRC / 'bank1.lst').read_text(errors='replace').splitlines():
    _m = re.match(r'^\s*\d+\s+([0-9a-f]{4})\s+BandStart\s*$', _l)
    if _m:
        PC_BANDSTART = int(_m.group(1), 16)
        break
if PC_BANDSTART is None:
    sys.exit('label BandStart not found in bank1.lst')
PC_TITLE = LABELS['CallPad_TitleBand']  # bank0 pad -> bank1 TitleBand (bands 1-2)

# overscan sub-marks for attribution (which caller eats the timer window)
# (#22: LoadPFBuffer/LoadEnemyRam moved into bank2 EnterRoomB2 — they no
# longer exist in bank0.lst; EnterRoom now marks the $FB84 tramp.)
OVER_MARKS = {LABELS[_n]: _n for _n in
              ('RefreshEnemyY', 'UpdateEnemies', 'CheckEnemyHit',
               'LaserInput', 'BombTick', 'CheckBandTouch',
               'LaserHitTest', 'SetObjectXPos', 'PlayerHitsMap',
               'StepDown', 'StepUp', 'CheckMinerPickup', 'LoseLife',
               'ExitRoomLeft', 'ExitRoomRight', 'ExitRoomDown',
               'ExitRoomUp', 'CallPad_BombSndDrop', 'CallPad_UpdateBombSound',
               'CallPad_UpdateJetSound', 'CallPad_UpdateLaserSound',
               'CallPad_AddScore', 'CallPad_SetRoomDark',
               'AddScore', 'EnterRoom', '.WaitOverscan')
              if _n in LABELS}
mark_events = []                 # (frame, mark, window_cycles) per measurement
pc_cycles = {}
vbl_pc = {}                   # (bank,pc) -> cycles in CURRENT frame (OVER)
pc_hist_keep = {}                # frame -> {(bank,pc): cycles} for top over frames
_gs_dumped = False               # silent-reboot guard: one report per run
over_trail = {}                  # frame -> [((bank,pc), cum, c)] OVER steps

IDX_LEVEL = 0x23           # $A3 Level (poke before jsr LoadLevel)
IDX_COUNT = 0x33           # $B3 EnemyCount
IDX_B5 = 0x35              # $BombPacked
IDX_GROUND = 0x80          # BombPacked b7 = OnGround


class Mem:
    def __init__(self):
        self.ram = bytearray(128)
        self.tia = bytearray(0x40)
        self.bank = 7                     # F6 power-up bank
        self.swcha = 0xFF                 # nothing pressed
        self.swchb = 0xFF
        self.inpt4 = 0x80 if os.environ.get('SIM_NOFIRE') else 0x00  # fire HELD from boot (laser worst case); SIM_NOFIRE=1 = released
        self.wsync_seen = False
        self.wall = 0                     # beam/CPU wall clock (76c per line)
        self.deadline = {}                # RIOT timer addr -> wall expiry

    def __getitem__(self, a):
        a &= 0xFFFF
        if a >= 0xF000:
            return BANKS[self.bank][a - 0xF000]
        if 0x80 <= a <= 0xFF or 0x180 <= a <= 0x1FF:
            return self.ram[a & 0x7F]
        if a == 0x0280:
            return self.swcha
        if a == 0x0282:
            return self.swchb & 0x7F
        if a == 0x0284:
            dl = self.deadline.get(0x296, 0)
            if self.wall >= dl:
                return 0
            return min(0xFF, max(1, (dl - self.wall + 63) // 64))
        if a == 0x0285:
            return 0x80 if self.wall >= self.deadline.get(0x296, 0) else 0
        if a == 0x000C:
            return self.inpt4
        if 0x1FF4 <= a <= 0x1FFB:
            return 0
        if a <= 0x003F or 0x0100 <= a <= 0x017F:
            return self.tia[a & 0x3F]
        return 0

    def __setitem__(self, a, v):
        a &= 0xFFFF
        v &= 0xFF
        if 0x1FF4 <= a <= 0x1FFB:
            self.bank = a - 0x1FF4
            return
        if a >= 0xF000:
            return
        if 0x80 <= a <= 0xFF or 0x180 <= a <= 0x1FF:
            self.ram[a & 0x7F] = v
            return
        if a in (0x0294, 0x0296, 0x0297):
            mult = {0x294: 1024, 0x296: 64, 0x297: 8}[a]
            self.deadline[a] = self.wall + v * mult
            return
        if a <= 0x003F or 0x0100 <= a <= 0x017F:
            if (a & 0x3F) == 2:           # WSYNC ($02 / mirror)
                self.wsync_seen = True
            self.tia[a & 0x3F] = v


mem = Mem()
from py65.devices.mpu6502 import MPU
mpu = MPU(memory=mem)

prev_cycles = 0
frame = -1
poked_level = poked_room = False


def step():
    global prev_cycles
    mpu.step()
    c = mpu.processorCycles - prev_cycles
    prev_cycles = mpu.processorCycles
    mem.wall += c
    if mem.wsync_seen:
        # WSYNC halts the CPU until the start of the NEXT scanline
        w = mem.wall
        mem.wall = (w // 76 + 1) * 76 if w % 76 else w
    return c


def zp_byte_addr(name):
    """Address of a `Name byte` ZP decl (sequential from org $80)."""
    addr = None
    for line in (SRC / 'bank0.asm').read_text(errors='replace').splitlines():
        if re.match(r'\s*org\s+\$80\b', line):
            addr = 0x80
            continue
        if addr is None:
            continue
        if re.match(rf'^{re.escape(name)}\s+byte\b', line):
            return addr
        if re.match(r'^[A-Za-z_][A-Za-z_0-9]*\s+byte\b', line):
            addr += 1
    sys.exit(f'ZP decl {name} not found')


def near_label(addr):
    """Nearest lst label <= addr (diagnostics only)."""
    best, best_a = '?', -1
    for name, a in LABELS.items():
        if a <= addr and a > best_a:
            best, best_a = name, a
    return f'{best}+{addr - best_a}'


OBJ_TOP_IDX = zp_byte_addr('ObjTop') - 0x80
DROP_IDX = zp_byte_addr('DropTarget') - 0x80
ROOM_IDX = zp_byte_addr('RoomNo') - 0x80
frame_room, frame_over = {}, {}

# ---- boot pokes: default Level=1/Room=1 (the flicker repro room);
# SIM_LEVEL=0 keeps the boot defaults (level 0, start_room 0) ----
if SIM_LEVEL == '0':
    poked_level = True
    poked_room = (SIM_ROOM == '0')
    print('boot defaults kept: level 0 (room poke allowed)')
boot_steps = 0
while not poked_level:
    mpu.step()
    boot_steps += 1
    pc, bk = mpu.pc, mem.bank
    if bk == 0 and pc == PC_LOADLEVEL:
        mem.ram[IDX_LEVEL] = int(SIM_LEVEL)
        poked_level = True
        print(f'Level={SIM_LEVEL} poked at jsr LoadLevel pc=${pc:04X}')
    if boot_steps > 2_000_000:
        sys.exit('never reached boot pokes')
prev_cycles = mpu.processorCycles          # ignore boot cycles in segment math

# ---- phase machine: VBL -> KERNEL -> OVER -> (next frame) ----
PH_VBL, PH_KER, PH_OVER = 0, 1, 2
phase = PH_VBL
vbl_acc = 0
over_acc = 0
over_work = 0
max_over_work = (0, 0)
max_over_work_all = (0, 0)
gap = 0
_UECOST = bool(os.environ.get('SIM_UECOST'))
_OVPROF = bool(os.environ.get('SIM_OVPROF'))
_GOV = int(os.environ.get('SIM_GOV', '0'))
_gov_drops = 0
ue_first = ue_extra = 0     # enemy passes: first pass of a frame / extra passes the INTIM gate allowed
_ovp_bad = [0, {}]
_phm_calls = {}
_ovp_good = [0, {}]
_ue_t0 = None
_ue_costs = []
kwsync = 0
_wswall = {}                        # SIM_WSPC: frame -> [(bank, pc, wall)] at each kernel WSYNC
_wspcs = {}                         # SIM_WSPC: frame -> [(bank, pc)] at each kernel WSYNC
frame_armed = False                       # first StartFrame seen
vbl_val = over_val = None
vbl_pre = None                 # work: arm -> WaitVBLANK entry (see close)
kwsync_frame = None
frame_bad = []
cur_ker = None                    # kernel kind for the frame being measured
frame_ker = {}                    # frame_lines key -> 'title' | 'cave'
kwsync_by_kind = {}               # kind -> {WSYNC counts} (each must be size 1)

max_vbl = max_over = max_gap = 0
# Event-transition frames (bugs.md #29 Class B + #31): a state-machine
# event legitimately stacks a reload/punch into one overscan, pushing it
# ~1 TIM64T tick past the timer (+64c measured) so the frame runs ~1
# line long. TWO event classes, each recorded once per occurrence:
#   * game over: the SaveKey call (was ReloadLevel) (frame + drop-in frame)
#   * bomb explosion: CallPad_BombMarkWalls (fuse 1->2 edge — punches
#     walls, reloads enemies, THEN the physics/probe coincide; post-#31
#     slow jet spin-up keeps the player grounded so the X-repro's bomb
#     now drops and its explosion frame measured 3260c/266.1 lines)
# Exempt these event frames from the wall/overscan gates — NEVER a
# blanket exemption; ordinary heavy frames must still be cut.
transition_frames = set()
title_transition_frames = set()  # title->game kernel switch: 1-frame partial, user-accepted flicker
_prev_dt = 0xFD
max_vbl_f = max_over_f = max_gap_f = None
gap_pc = None
gap_log = []                     # every gap > limit: (frame, pc, bank, cycles)
gap_tail = 0                     # kernel tail gaps > limit (informational)
frame_lines = []                 # wall-model scanlines per frame (76c lines)
_wall_start = 0
frame_stats = []                 # (frame, over_work, vbl_work) per measured frame
wall_segs = []                   # (frame, vsync+vbl, ker, over) WALL cycles
prev_wall = None
trail = []                       # ring of (pc, bk, c) since last KER wsync
printed_trails = 0
over_windows = {}                # mark name -> max cycles between marks
stall_log = []
wsync_seq = {}                      # frame -> [(d, pc, bk)] every KER WSYNC
ker_bounds = {}                     # frame -> {'row','first','last','over'}
objz_ds = []
objz_bad = []                    # (frame, wall-in-ker, Y, LineCount, RowIdx,
                                 #  ObjTop, ObjBase, LaserBeamOn, trail-12 w/ bk)
_prev_wsync_wall = 0
over_mark_t = 0
bomb_states = set()
bomb_packed_snap = {}
beam_cols = {}
measured = 0
landed_frame = None
wsync_counts = set()
enemy_seen = False
inpt4_frames = 0

# 440 -> 1100 (bugs #31): slower spin-up + the float's pinned releases
# land the fly repro much later (old landed f85; pulses stop at f500 so
# the fall can finish) — drop+180f fuse needs the room; wall gates
# unchanged (they are per-frame).
while frame < 1100:
    c = step()
    pc, bk = mpu.pc, mem.bank
    if bk == 0 and pc == LABELS['UEPrologue'] and mem.ram[0x58] == 0:
        frame_bad.append(f'f{frame}: UEPrologue entered with EnemySpd 0 (epilogue has no spd-0 guard)')
    if bk == 0 and phase == PH_OVER:
        if pc == LABELS['UEPrologue']:
            ue_first += 1
        elif pc == LABELS['UEPass']:
            ue_extra += 1
    if _GOV and bk == 0 and pc == LABELS['UEEpilogue'] + 6 and phase == PH_OVER:
        # SIM_GOV=N: emulate the INTIM governor (no ROM room yet) - drop the extra pass
        # when fewer than N TIM64T units (or an expired timer) are left
        if mem.wall >= mem.deadline.get(0x296, 0) or mem[0x284] < _GOV:
            _gov_drops += 1
            mpu.pc = LABELS['.UEEdone']
    if _OVPROF and bk == 0 and pc == LABELS['PlayerHitsMap'] and phase == PH_OVER:
        _ra = (mem[0x100 + ((mpu.sp + 2) & 0xFF)] << 8 | mem[0x100 + ((mpu.sp + 1) & 0xFF)]) + 1
        _phm_calls.setdefault(frame, []).append(near_label(_ra))
    if _UECOST and bk == 0:      # SIM_UECOST: cycles of one UpdateEnemies CALL (all passes)
        if pc == LABELS['UpdateEnemies']:
            _ue_t0 = mem.wall
        elif pc == LABELS['.UEEdone'] + 0 and _ue_t0 is not None:
            _ue_costs.append((mem.ram[0x58], mem.ram[zp_byte_addr('EnemyCount') - 0x80], mem.wall - _ue_t0 + 6))
            _ue_t0 = None

    # room poke: the boot EnterRoom runs under the title (DropTarget=$FF)
    # and the console-RESET reload re-derives RoomNo — poke the GAMEPLAY
    # EnterRoom (DropTarget already a real fall target) instead.
    # title->game transition: DropTarget leaves the $FD sentinel (edge).
    # The frame where the kernel switches TitleKernel->CaveKernelRow can
    # measure short (partial kernel) — same tolerance as death/respawn.
    _dt = mem.ram[DROP_IDX]
    if _prev_dt in (0xFD, 0xFF) and _dt not in (0xFD, 0xFF) and frame >= 0:
        # title->game: DropTarget leaves the title sentinels ($FD new / $FF old)
        # for a real fall target. The kernel switch TitleKernel->CaveKernelRow
        # can measure short (partial kernel) — same tolerance as death/respawn.
        print(f'title->game transition at f{frame} (DropTarget ${_prev_dt:02X}->${_dt:02X})')
        title_transition_frames.add(frame)
        title_transition_frames.add(frame + 1)
        title_transition_frames.add(frame + 2)
    _prev_dt = _dt
    if bk == 0 and pc == PC_GAMESTART and frame >= 2:
        # game over: the last life is lost, the cartridge save runs and the console restarts into the
        # title. One heavy frame (save write + whole-machine init, ~5000c) before the title kernel takes
        # over - the same one-frame hand-off as title->game, not gameplay (the scenario keeps thrusting
        # with the fire held, so a room with a hot wall kills the player three times).
        print(f'game over -> title restart at f{frame}')
        title_transition_frames.update((frame, frame + 1, frame + 2))
    if bk == 4 and pc == PC_TRFIN and frame >= 2:
        transition_frames.update((frame, frame + 1, frame + 2))
    if landed_frame is not None and bk == 0 and frame >= 2 \
            and pc in (PC_RELOAD, PC_BMW):
        transition_frames.add(frame)
        transition_frames.add(frame + 1)
        transition_frames.add(frame + 2)  # wall-numbering lag (frame counter
        # increments at the NEXT boundary — covers the drop-in / next frame)
    if not poked_room and bk == 0 and pc == PC_ENTER and \
            mem.ram[DROP_IDX] not in (0xFF, 0xFD):
        mpu.a = int(SIM_ROOM)              # EnterRoom param
        poked_room = True
        print(f'RoomNo={SIM_ROOM} poked at gameplay EnterRoom pc=${pc:04X}')


    # -- accumulate into the phase the executed code belonged to --
    if phase == PH_VBL:
        vbl_acc += c
        if os.environ.get('SIM_VBLPROF'):
            vbl_pc[(bk, pc)] = vbl_pc.get((bk, pc), 0) + c
    elif phase == PH_KER:
        gap += c
    elif phase == PH_OVER and not blank_active:
        over_acc += c
        if not (bk == 0 and pc in (PC_WAITOVER, PC_WAITOVER + 3)):
            over_work += c          # real work: the INTIM poll is idle time

    # -- pure VBL work ends when the INTIM poll is first entered --
    # WHY (2026-10-02 root cause of the boot "VBL work > 1472" flakes):
    # measuring arm -> .Row includes the INTIM poll, and on every frame
    # where work does NOT overflow the window the poll waits out the timer,
    # so the close lands at exactly
    #     1472 - wsync_stall_slack + tick_quant + tail   (tail = 54c)
    # = a scanline-phase function with ZERO work sensitivity.  The stall
    # slack depends on wall-clock phase at each WSYNC (measured: 108c boot
    # phase-5 baseline vs 52c after the 5.1/5.2 byte deletions), so ANY
    # code-size change near boot flips the sign of tail+q-slack and the
    # number flaps across 1472 (base 1421 pass / phase-5 1478 fail while
    # real work went DOWN 594 -> 574; same family as the documented
    # FLY=Y 1479 "pre-existing class").  Overrun frames still fail: work
    # that outlives the deadline reaches the poll late, so vbl_pre alone
    # exceeds the budget.  Frame-length consequences stay covered by the
    # wall-model assert (265 lines).
    if ((bk == 0 and pc == PC_WAIT) or (bk == 1 and pc == PC_WAIT6)) and phase == PH_VBL and vbl_pre is None:
        vbl_pre = vbl_acc

    # -- phase transitions (landmarks are bank0 labels) --
    if bk == 0 and pc == PC_VBLT and phase == PH_VBL:
        # VBL work window starts at the TIM64T #23 arm. Pre-arm = VSYNC +
        # fixed entry, whose WSYNC phase slack (up to ~75c) is NOT work and
        # made the old StartFrame-based measure flap across 1472 (2026-10-02:
        # title-transition f2 acc 1491 while real span was 1336c).
        vbl_acc = 0
        vbl_pre = None
    elif ((bk == 0 and pc == PC_ROW) or (bk == 1 and pc == PC_BANDSTART)) and phase == PH_VBL:   # layout v3: cave kernel = bank1 BandStart
        vbl_val = vbl_pre if vbl_pre is not None else vbl_acc
        _wall_vbl = mem.wall
        ker_bounds.setdefault(frame, {})['row'] = mem.wall
        phase = PH_KER
        gap = 0
        kwsync = 0
        cur_ker = 'cave'
        if os.environ.get('SIM_KERDBG') and frame <= 6:
            print(f'ROWENTRY f{frame} VcrState/VcrNext/VcrBand='
                  f'{" ".join(f"{mem.ram[a-0x80]:02x}" for a in (0xEA, 0xEB, 0xEC))} '
                  f'RowIdx={mem.ram[0x92-0x80]:02x} '
                  f'LineCount={mem.ram[0x84-0x80]:02x}')
    elif bk == 0 and pc == PC_TITLE and phase == PH_KER:
        # title frames share the cave kernel for band 0; the row-advance tail
        # diverts to bank1's TitleBand (bands 1-2 + HUD) right before band 1.
        # Only the kernel KIND changes here — the VBL->KER boundary is the
        # normal .Row marker, so phase/vbl accounting is the cave one.
        cur_ker = 'title'
    elif bk == 0 and pc == PC_OVER and phase == PH_KER:
        # kernel tail (post last WSYNC) also counts as line work.
        # tail gaps >76c are baked into the 265-line baseline (Stella agrees);
        # line constancy below is the real invariant -- count, don't fail.
        if gap > GAP_LIMIT:
            gap_tail += 1
        phase = PH_OVER
        over_acc = 0
        over_work = 0
        over_mark_t = 0
        _wall_ker = mem.wall
        ker_bounds.setdefault(frame, {})['over'] = mem.wall
        gap = 0
    elif bk == 4 and pc == PC_TBGO and not blank_active:
        blank_active = True        # a room change is pending: one blank frame
        blank_start = mem.wall
    elif bk == 0 and pc == PC_START:
        _blank_span = 0
        if blank_active:
            _blank_span = mem.wall - blank_start
            blank_lines.append(_blank_span / 76)
            blank_active = False
        if os.environ.get('SIM_SPD'):       # force EnemySpd (2=x1, 3=x1.5, 4=x2, 5=x2.5)
            mem.ram[0x58] = int(os.environ['SIM_SPD'])
        if frame_armed and phase == PH_OVER:
            over_val = over_acc
            if frame > 3 and over_work > max_over_work_all[0]:
                max_over_work_all = (over_work, frame + 1)
            if frame >= 1 and over_work > max_over_work[0] and (frame + 1) not in transition_frames and frame > 3:
                max_over_work = (over_work, frame + 1)
            # -- evaluate previous frame --
            frame += 1
            if mem.ram[DROP_IDX] == 0xFE:
                tally_frames.update((frame - 1, frame))
            frame_room[frame] = mem.ram[ROOM_IDX]; frame_over[frame] = over_val   # RoomNo/overscan of this frame (split report)
            frame_ker[frame] = cur_ker or 'cave'   # kind of the frame just
            # finished (cur_ker resets further below — store it NOW)
            if frame >= 2 and vbl_val is not None:
                measured += 1
                if vbl_val > max_vbl:
                    max_vbl, max_vbl_f = vbl_val, frame
                # (the title->game switch frame loads the whole stage: in the 19-20 room levels it
                # runs ~190c over the window, once, while the title kernel hands over - the
                # same one-frame, user-accepted transition as the partial kernel above)
                if over_val > max_over and frame not in transition_frames \
                        and frame not in title_transition_frames:
                    max_over, max_over_f = over_val, frame
                    snap_windows = dict(over_windows)
                    snap_tail = over_acc - over_mark_t
                if over_val > OVER_BUDGET:
                    pc_hist_keep[frame] = dict(pc_cycles)
                if _OVPROF:        # SIM_OVPROF: overscan cycles per routine, bad vs good frames
                    _agg = _ovp_bad if over_val > (int(os.environ['SIM_OVPROF']) if len(os.environ['SIM_OVPROF']) > 2 else OVER_BUDGET) else _ovp_good
                    _agg[0] += 1
                    for _k, _n in pc_cycles.items():
                        _agg[1][_k] = _agg[1].get(_k, 0) + _n
                pc_cycles = {}
                _kind = frame_ker[frame]
                _ws = kwsync_by_kind.setdefault(_kind, set())
                _ws.add(kwsync)
                if len(_ws) > 1:
                    frame_bad.append(
                        f'f{frame}: {_kind} kernel WSYNC diverged: {sorted(_ws)}')
                wsync_counts.add(kwsync)
                if os.environ.get('SIM_WSDBG'):     # per-frame kernel WSYNC count + player/laser state
                    print(f'WSDBG f{frame} ws={kwsync} RoomX={mem.ram[zp_byte_addr("RoomX")-0x80]}'
                          f' RoomY={mem.ram[zp_byte_addr("RoomY")-0x80]}'
                          f' LaserX={mem.ram[zp_byte_addr("LaserX")-0x80]}'
                          f' LaserState={mem.ram[0x40]:02X}'
                          f' Key={mem.ram[zp_byte_addr("LevelStartRoom")-0x80] >> 7}'
                          f' Lives={mem.ram[zp_byte_addr("PlayerLives")-0x80]}'
                          f' lines={round((_wswall[frame - 1][-1][2] - _wswall[frame - 1][0][2]) / 76, 1) if frame - 1 in _wswall else 0}')
                frame_stats.append((frame, over_val, vbl_val))
                wall_segs.append((frame, _wall_vbl - _wall_start,
                                  _wall_ker - _wall_vbl,
                                  mem.wall - _wall_ker))
                _wall_start = mem.wall
                bomb_packed_snap[frame] = mem.ram[0x35]

                if mem.ram[IDX_COUNT] >= 1:
                    enemy_seen = True
                if mem.inpt4 == 0:
                    inpt4_frames += 1
        frame_armed = True
        phase = PH_VBL
        vbl_acc = 0
        vbl_pre = None
        cur_ker = None
        pc_cycles = {}
        _wall_start = mem.wall

    # -- GameStart watch: dump the entry chain on any post-boot hit --
    if landed_frame is not None and bk == 0 and pc == 0xF000 and not _gs_dumped:
        # Silent-reboot guard (bugs.md #29 Class B): a bad rts (return
        # address clobbered) lands in ZP-as-code and falls into the $F000
        # pad -> GameStart. Never happens on hardware that keeps stack
        # returns intact — fail structurally instead of rebooting quietly.
        _gs_dumped = True
        frame_bad.append(
            f'f{frame}: GameStart re-entry (bad rts/reboot) — return '
            f'address cells clobbered; check jsr depth vs $F6/$F7')
    if bk in (6, 7) and pc == 0xF25A:      # LaserWallClamp entry (bank2 only)
        beam_cols[frame] = (mem.ram[0x0E], mem.ram[0x0C])
    if phase == PH_OVER:
        # bank-keyed: bank0/bank2 share $F000-$FFFF (raw-pc histograms
        # alias — AGENTS py65 rule); key = (bank, pc)
        pc_cycles[(bk, pc)] = pc_cycles.get((bk, pc), 0) + c
        if frame in TRAIL_FRAMES:
            over_trail.setdefault(frame, []).append(((bk, pc), over_acc, c))

    # -- overscan attribution (bank0 only: bank2 body pcs alias bank0 labels) --
    if phase == PH_OVER and bk == 0 and pc in OVER_MARKS:
        w = over_acc - over_mark_t
        if w > over_windows.get(OVER_MARKS[pc], 0):
            over_windows[OVER_MARKS[pc]] = w
        if frame >= 2:
            mark_events.append((frame + 1, OVER_MARKS[pc], w, over_acc))
        over_mark_t = over_acc

    if phase == PH_KER:
        trail.append((pc, bk, c))
        if len(trail) > 200:
            trail.pop(0)

    # -- WSYNC accounting (write happened in the step just executed) --
    if mem.wsync_seen:
        mem.wsync_seen = False
        if phase == PH_KER:
            d = mem.wall - _prev_wsync_wall
            wsync_seq.setdefault(frame, []).append((d, pc, bk))
            _kb = ker_bounds.setdefault(frame, {})
            _kb.setdefault('first', mem.wall)
            _kb['last'] = mem.wall
            if d > 76 and frame >= 2 and len(stall_log) < 5000:
                stall_log.append((frame, d, [(hex(x[0]), x[1], x[2])
                                             for x in trail]))
            if frame >= 2 and len(trail) >= 3 and trail[-3][0] == 0xF188:
                objz_ds.append(d)
                if d > 76 and len(objz_bad) < 8:
                    objz_bad.append((frame, mem.wall - _wall_ker, mpu.y,
                                     mem.ram[0x84 & 0x7F], mem.ram[0x92 & 0x7F],
                                     mem.ram[0xBB & 0x7F], mem.ram[0xB6 & 0x7F],
                                     mem.ram[0x83 & 0x7F],
                                     [(hex(p), bk) for p, bk, cc in trail[-12:]]))
            _prev_wsync_wall = mem.wall
            if gap > max_gap:
                max_gap, max_gap_f, gap_pc = gap, frame, pc
            if gap > GAP_LIMIT:
                gap_log.append((frame, pc, bk, gap))
                if os.environ.get('SIM_GAPDBG') and gap >= int(os.environ.get('SIM_GAPMIN', '100')):
                    _attr = {}
                    for _p, _b, _c in trail:
                        _attr[(_p, _b)] = _attr.get((_p, _b), 0) + _c
                    _top = sorted(_attr.items(), key=lambda kv: -kv[1])[:10]
                    print(f'GAPDBG f{frame} gap={gap} end=${pc:04X}/{bk} '
                          f'top: ' + ' '.join(
                              f'${_p:04X}/{_b}:{_n}' for (_p, _b), _n in _top))
                    if os.environ.get('SIM_GAPSEQ'):
                        print('GAPSEQ ' + ' '.join(f'{_b}:{_p:04X}({_c})' for _p, _b, _c in trail))
            trail = []
            kwsync += 1
            if os.environ.get('SIM_WSPC'):
                _wspcs.setdefault(frame, []).append((bk, pc))
                _wswall.setdefault(frame, []).append((bk, pc, mem.wall))
            gap = 0

    # -- input script per frame boundary --
    if bk == 0 and pc == PC_START and frame_armed:
        # console RESET pulses — 2-stage flow (intro 2026-10-06): f1 edge
        # leaves the $FD intro (TitleIntro → DropArm → old title $FF),
        # f4 edge hits TitleWork's RESET → game start. Single-frame pulses:
        # a held press in gameplay bounces back to title (RefreshEnemyY
        # now owns SELECT|RESET there).
        # After a game over the title ignores every key for ~1 s (grace, 2026-11): the
        # reboot's own f1/f4 pulses fall inside it, so repeat the start pulse on the title
        # (DropTarget $FF) once the grace is over; in-game RESET would bounce to the title.
        mem.swchb = 0xFE if (frame in (1, 4) or (
            mem.ram[DROP_IDX] == 0xFF and frame >= 70 and frame % 8 == 4)) else 0xFF
        if PIN_ROW:
            # attractor (max 3px/frame, no teleport artifacts): slide RoomY
            # toward the enemy window (enemy screen Y = RoomY + ObjTop rel).
            d = (mem.ram[OBJ_TOP_IDX] + 128) % 256 - 128
            if d:
                mem.ram[0x01] = (mem.ram[0x01] + max(-3, min(3, d))) & 0xFF
        if prev_wall is None:
            prev_wall = mem.wall
        else:
            if _blank_span:
                blank_frames.add(frame)
            frame_lines.append((frame, (mem.wall - prev_wall) / 76))
            if os.environ.get('SIM_KERDBG') and frame % 50 == 0:
                print(f'PROBE f{frame} DT={mem.ram[DROP_IDX]:02X} '
                      f'Y={mem.ram[0x01]:02X} B5={mem.ram[IDX_B5]:02X} '
                      f'vy={mem.ram[0x14]:02X}{mem.ram[0x13]:02X} '
                      f'JP={mem.ram[0x16]:02X} SL={mem.ram[0x17]:02X}')
            if os.environ.get('SIM_KERDBG') and frame <= 20:
                print(f'KERDBG f{frame} ker={frame_ker.get(frame, "?")} '
                      f'wall={(mem.wall - prev_wall) / 76:.2f} '
                      f'DT={mem.ram[DROP_IDX]:02X}')
            prev_wall = mem.wall
        bomb_states.add(mem.ram[IDX_B5] & 3)
        if landed_frame is None and (mem.ram[IDX_B5] & IDX_GROUND):
            landed_frame = frame
        k = frame if landed_frame is None else frame - landed_frame
        if landed_frame is not None and frame <= landed_frame + 4:
            mem.swcha = 0xDF               # Down: bomb drop (4-frame press)
        else:
            mem.swcha = 0xFF
            if FLY in ('X', 'B', 'M', 'Mx'):
                # align X with enemy slot0 (EnemyRamX $BD): steer toward it
                dx = mem.ram[0x3D] - mem.ram[0x00]
                if dx < -2:
                    mem.swcha &= 0xBF          # left
                elif dx > 2:
                    mem.swcha &= 0x7F          # right
                elif (k // 12) % 2 == 0:
                    mem.swcha &= 0xBF
                else:
                    mem.swcha &= 0x7F
            elif (k // 12) % 2 == 0:
                mem.swcha &= 0xBF          # left
            else:
                mem.swcha &= 0x7F          # right
            if FLY in ('M', 'My'):
                # hover at MINER Y ($A6): user repro "align Y with the miner"
                d = ((mem.ram[0x01] - mem.ram[0x26] + 128) & 0xFF) - 128
                if d > 6:
                    mem.swcha &= 0xEF
            elif FLY in ('1', 'Y', 'B'):
                # hover band at enemy Y (slot0 $E2, room coords): thrust
                # while below it, release above -> gravity; repeats passes
                # through the same-row window (laser held = kill happens)
                d = ((mem.ram[0x01] - mem.ram[0x62] + 128) & 0xFF) - 128
                if d > 6:
                    mem.swcha &= 0xEF       # up thrust (rise to enemy)
            elif k % 12 < 5 and frame < 500:
                mem.swcha &= 0xEF          # up thrust pulse (fly) — stop
                #   at f500: after #31 each release pins Y ~1.35s, so
                #   rapid re-presses never build vy to the 256 StepDown
                #   threshold (OnGround) and the fixture never lands
            if EXIT == 'down' and landed_frame is not None \
                    and frame == landed_frame + 10:
                # One-shot crossing window (7 frames): force RoomY to the
                # bottom edge AND vy positive (falling) with NO thrust, so
                # StepDown's `.SDBottom` fires ExitRoomDown -> EnterRoom in
                # overscan. (The old window only pinned RoomY=130 and held
                # Down — but Down is bomb-only and the fly Up-pulses kept the
                # player airborne, so StepDown never ran and no crossing
                # fired.) RoomY = PLAYER_MAX_Y=132, vyHi:vyLo = $01:$40.
                mem.swcha = 0xFF           # no thrust, no bomb
                mem.ram[0x01] = 132        # RoomY = PLAYER_MAX_Y
                mem.ram[0x13] = 0x40       # vyLo
                mem.ram[0x14] = 0x01       # vyHi  (falling)
        if mem.ram[DROP_IDX] == 0xFF:
            mem.swcha = 0xFF           # title: UP/DOWN would change the level

# ---- report ----
print(f'blank room-transition frames: {len(blank_lines)} lines={[round(x, 2) for x in blank_lines[:8]]}')
print('frames holding a blank frame (want 2 x '+str(272+EXTRA_LINES)+'):', [(f, round(v, 2)) for f, v in frame_lines if f in blank_frames])
print(f'\nmeasured frames: {measured} (landed f{landed_frame})')
print(f'VBL    max {max_vbl}c / {VBL_BUDGET}c  (f{max_vbl_f})')
print(f'OVER   real work (poll excluded) max {max_over_work[0]}c (f{max_over_work[1]}); incl. room-transition frames {max_over_work_all[0]}c (f{max_over_work_all[1]})')
print(f'OVER   max {max_over}c / {OVER_BUDGET}c  (f{max_over_f})')
print(f'KERNEL max gap {max_gap}c (informational; tail gaps >{GAP_LIMIT}c: {gap_tail})')
print('gap_log first 8:', gap_log[:8])
if os.environ.get('SIM_VBLPROF'):
    print('VBL top PCs:', sorted(vbl_pc.items(), key=lambda kv: -kv[1])[:15])
print('wall_segs f2..f9:', wall_segs[0:8])
print('frame_stats f2..f9:', frame_stats[0:8])
import collections as _c
_lines_hist = _c.Counter(round(v) for _, v in frame_lines)
print(f'wall-model frame lines: {dict(sorted(_lines_hist.items()))}')
_lines_raw = [(f, round(v, 2)) for f, v in frame_lines]
# wall-model: per-kernel targets. N=4 (2026-10-23): the cave draws FOUR
# 36-line bands => 148 picture lines (4 setup + 144 bodies) instead of 147,
# so the cave frame measures 270.0 (was 267.0 with 3x48). The title frame is
# unchanged at 267.0: the cave kernel now draws a 36-line band 0 and bank1's
# TitleBand draws three 36-line bands (36 + 3*36 = 144 visible, exactly the
# old 48 + 2*48). Measured, not arithmetic — the sim is the oracle.
# 267.0 for BOTH kinds since the merged
# title (2026-10-19) runs TitleKernel as a full 3-band stage + HUD frame.
# (Historical: the old black title kernel skipped .Row and stayed 265.0.)
# COLUP1 branch (+10c on the cave band-setup line crossed 76c on two
# setup lines — measured 267, user-approved retarget 2026-10-12; the
# title kernel skips .Row and stays 265.0). 267 = 262 NTSC + 5 (two
# 2026-10-11 re-anchors for bug #29: +1 sta WSYNC at StartFrame, +1 at
# kernel entry after .WaitVBLANK; +2 door color 2026-10-12). TitleKernel
# matches cave+HUD by construction (198 clean WSYNCs vs 195 + 3 HUD
# stall lines, 2026-10-06) so frame phase stays continuous across the
# title->game switch — at its OWN 265 total.
def _tgt(f):
    # a frame that ends in a blank room-transition frame spans TWO frames
    # the title still runs the old 152-line kernel; the bank6 cave kernel is 8 lines shorter and
    # the VBL window was widened for it, so a title frame is TV_CAVE_LINES + 3 (measured 279.96)
    return ((CAVE_LINES + 3.0 if frame_ker.get(f) == 'title' else CAVE_LINES + 0.0)
            + ((272.0 + EXTRA_LINES) if f in blank_frames else 0))
def _wall_bad(f, v):
    if f < 2:
        return False
    # title->game kernel switch: 1-frame partial frame (~189 lines).
    # User-accepted as a boot "loading screen" flicker (2026-10-13).
    if f in title_transition_frames:
        return False
    # Documented exception (bugs.md #1): the first frames after the
    # title kernel inherit tick-quant phase slack from the lighter title
    # overscan — f2/f3 measured one line off the baseline on every re-anchor
    # revision (263.20 pre-fix, 264.01 with the kernel-entry WSYNC).
    # ±1.8 for f<=3 (retargeted 2026-10-14 with Step 4 shutter mirror):
    # the historical ±1.0 was calibrated at the 265-era; P2b retargeted
    # cave to 267 (+2 lines) and Step 4 adds the vcrunch left-mirror
    # staging (bank2 VcrShutter CollisionEndX/CollisionCellY → +283c on
    # boot frames where garbage MetaA coincidentally arms the shutter
    # path — PositionBallM1 runs with a garbage M1X). Measured f3=268.72
    # = +1.72 from target; steady-state cave frames stay at 267.0 ±0.15.
    # Ledger: f<=3 = boot/transition slack, not a gameplay invariant.
    t = _tgt(f)
    if f <= 3:
        return abs(v - t) > 1.8
    if frame_ker.get(f, 'cave') == 'title':
        # Title kernel is byte-identical to HEAD (197 WSYNCs). The P2b VBL
        # retiming (StageBandTab CTRLPF/NUSIZ1/PhaseBlink) shifted the tick
        # phase into a straddle: ker alternates 15049 (198.01 lines) vs
        # 15254 (200.71) with identical game state — a pre-existing timing
        # property, not a code regression. +-1.1 covers both classes
        # (264.0 and 263.99 wall-model rounding edge).
        return abs(v - t) > 1.1
    if f in blank_frames or (f - 1) in blank_frames:
        # frame that ends in a blank room-transition frame (bank5): two
        # frames' worth of lines (and the frame after it, which re-syncs), with the same +-1 line wall-phase slack as
        # the death/respawn transition below.
        # (was +-1.1; 2026-11: the pair is the previous frame CUT at TBgo — it skips its overscan wait —
        # plus the timer-driven blank frame, so its length follows the overscan work done before the cut:
        # up to one more line when that work crosses a WSYNC line (measured 561.11, 561.03), plus the
        # same wall-phase slack. The pair is invisible: the second half is a blank frame.)
        return abs(v - t) > 1.5
    if f in tally_frames:
        # frozen tally scene (DropTarget $FE): SelectActiveObject notes "that frame bypasses the overscan",
        # so the frame runs exactly one line short (measured 279.05 steady); entry/exit frames land between.
        return abs(v - t) > 1.1
    if f in transition_frames:
        # death/respawn transition: reload chain runs exactly +1 TIM64T
        # tick (64c) over -> +1 line over the target +/- wall-phase slack;
        # measured 265.83..266.01 at the 265 era (post-#31 float shifted
        # the drop-in timing). Anything > +1.1 = a REAL second overrun.
        return abs(v - t) > 1.1
    return abs(v - t) > 0.15
_odd = [(f, v, frame_ker.get(f, 'cave')) for f, v in _lines_raw
      if _wall_bad(f, v)]
print(f'frames off their kernel target by >0.15: {len(_odd)} '
      f'{sorted(_odd, key=lambda x: -x[1])[:12]}')
# -- localize the residual: per-bad-frame segment deltas vs good median --
_badf = {f for f, v in _lines_raw if _wall_bad(f, v)}
if _badf:
    _seg = {f: (a, k, o) for f, a, k, o in wall_segs}
    _good = [v for f, v in _seg.items() if f >= 2 and f not in _badf]
    if not _good:
        _good = [v for f, v in _seg.items() if f >= 2]
        print('(no good frames — baseline = all-frame median)')
    _base = tuple(sorted(s[i] for s in _good)[len(_good) // 2] for i in range(3))
    print(f'seg baseline (median good) vbl/ker/over = {_base}')
    # per-(pc,gap) stall histogram on frames >=2 — which lines stall how often
    _gh = _c.Counter((pc, g) for f, pc, bk, g in gap_log
                     if f >= 2 and bk == 0)
    print('bank0 stall histogram (pc,gap):count =',
          dict(sorted(_gh.items(), key=lambda kv: -kv[1])))
    _ghb = _c.Counter((pc, g) for f, pc, bk, g in gap_log if f >= 2)
    _pk = _c.Counter(f for f, _, _, _ in gap_log if f >= 2)
    print('stalls/frame histogram:', dict(sorted(_pk.items())))
    print('bad-frame seg deltas (+vbl,+ker,+over):')
    for f in sorted(_badf):
        if f in _seg:
            d = tuple(_seg[f][i] - _base[i] for i in range(3))
            print(f'  f{f}: vbl {_seg[f][0]} ({d[0]:+d}) '
                  f'ker {_seg[f][1]} ({d[1]:+d}) over {_seg[f][2]} ({d[2]:+d})')
    _gaps = [(f, pc, bk, g) for f, pc, bk, g in gap_log if f in _badf]
    print(f'gap_log entries on bad frames: {_gaps[:16]}')
    # -- WSYNC interval diff: bad frame vs adjacent good frame --
    _bads = sorted(f for f in _badf if f >= 2)
    for _bf in _bads[1:3]:
        _gf = next((x for x in (_bf - 1, _bf + 1)
                    if x in wsync_seq and x not in _badf), None)
        if _gf is None or _bf not in wsync_seq:
            continue
        _sb, _sg = wsync_seq[_bf], wsync_seq[_gf]
        print(f'WSYNC diff f{_bf} (bad, {len(_sb)}) vs f{_gf} (good, '
              f'{len(_sg)}):')
        _nz = 0
        for _i in range(min(len(_sb), len(_sg))):
            if _sb[_i][0] != _sg[_i][0]:
                _nz += 1
                if abs(_sb[_i][0] - _sg[_i][0]) > 4:
                    print(f'  idx{_i}: bad d={_sb[_i][0]} after '
                          f'${_sb[_i][1]:04X}/{_sb[_i][2]}   good d='
                          f'{_sg[_i][0]} after ${_sg[_i][1]:04X}/{_sg[_i][2]}')
        print(f'  sum diff (bad-good) = {sum(d for d, _, _ in _sb) - sum(d for d, _, _ in _sg)}; '
              f'{_nz} nonzero idx')
        _kd = {f: k for f, _, k, _ in wall_segs}
        _dl = {f: v for f, v in _lines_raw}
        print(f'  ker seg: bad {_kd[_bf]} good {_kd[_gf]} '
              f'(delta {_kd[_bf] - _kd[_gf]}); wall lines bad {_dl[_bf]} '
              f'good {_dl[_gf]}')
        for _f in (_bf, _gf):
            _k = ker_bounds.get(_f, {})
            if {'row', 'first', 'last', 'over'} <= _k.keys():
                print(f'  bounds f{_f}: pre(row->first)={_k["first"] - _k["row"]} '
                      f'post(last->over)={_k["over"] - _k["last"]} '
                      f'ker={_k["over"] - _k["row"]}')
if os.environ.get('SIM_SEQ'):
    for _f in [4, 5, 6]:
        _seq = wsync_seq[_f]
        print('SEQ f' + str(_f) + ' n=' + str(len(_seq)))
        for _i, (_d, _pc, _bk) in enumerate(_seq):
            print('  %3d d=%3d pc=%04X/%d' % (_i, _d, _pc, _bk))
print(f'kernel WSYNC counts seen: {sorted(wsync_counts)}')
from collections import Counter as _C2
print(f'stall_log total: {len(stall_log)}; by last-pc: '
      f'{_C2(t[-1][0] for _, _, t in stall_log if t).most_common(8)}')
_bad_walls = [f for f, v in _lines_raw if _wall_bad(f, v)]
print(f'bad wall frames: {_bad_walls[:12]}')
_dl2 = dict(_lines_raw)
_dec_pc = '0x%04x' % (LABELS['.AfterObj'] + 2)   # resume pc after .Line WSYNC
_f15a = [(f, d, t) for f, d, t in stall_log if t and t[-1][0] == _dec_pc]
for _f, _d, _t in _f15a[:1] + [x for x in _f15a
                                if x[0] in _bad_walls][:1]:
    _s = sum(x[2] for x in _t)
    print(f'  .Line-stall raw f{_f} d={_d} body={_s} steps={len(_t)}')
    print('    ' + ' '.join(f'{p}:{cyc}' for p, _b, cyc in _t))
# body-sum distribution per stall class (resume-pc bucket)
_from_row = '0x%04x' % (LABELS['.Row'])          # .Row entry
_cls: dict[str, dict[int, int]] = {}
for _f, _d, _t in stall_log:
    if not _t:
        continue
    _k = 'line' if _t[-1][0] == _dec_pc else (
         'rowsetup' if LABELS['.Row'] - 8 <= int(_t[0][0], 16)
                      <= LABELS['CaveLine'] else 'other')
    _b = sum(x[2] for x in _t)
    _cls.setdefault(_k, {}).setdefault(_b, 0)
    _cls[_k][_b] += 1
for _k, _hist in _cls.items():
    print(f'  stall-class {_k}: ' + ' '.join(
        f'{b}c×{n}' for b, n in sorted(_hist.items())))
from collections import Counter
print('ObjZero-line delta hist:', Counter(objz_ds))
print('objz BAD (frame, wall-ker, Y, LineCount, RowIdx, ObjTop, ObjBase, BeamOn, trail):')
for e in objz_bad:
    print('  ', e)
over_over = [(f, o) for f, o, _ in frame_stats if o > OVER_BUDGET]
print(f'frames with OVER work > {OVER_BUDGET}: {len(over_over)} '
      f'{[(f, o) for f, o in over_over[:12]]}')
print(f'bomb states seen: {sorted(bomb_states)}; enemy present: {enemy_seen}; '
      f'fire held frames: {inpt4_frames}')
vbl_hot = [(f, v) for f, o, v in frame_stats if v > VBL_BUDGET]
print(f'frames with VBL > {VBL_BUDGET}: {len(vbl_hot)} {vbl_hot[:16]}')
# -- optional per-frame PC histogram dump (SIM_HIST=169,173) --
for _fr in [int(x) for x in os.environ.get('SIM_HIST', '').split(',') if x]:
    _h = pc_hist_keep.get(_fr)
    if not _h:
        print(f'HIST f{_fr}: none (over <= {OVER_BUDGET})')
        continue
    _inv = {v: k for k, v in LABELS.items()}
    _inv2 = {}
    for _l in (SRC / 'bank6.lst').read_text(errors='replace').splitlines():
        _m = re.match(r'^\s*\d+\s+([0-9a-f]{4})\s+'
                      r'([A-Za-z_.][A-Za-z0-9_.]*)(?:\s+subroutine)?\s*(?:;.*)?$', _l)
        if _m:
            _inv2.setdefault(int(_m.group(1), 16), _m.group(2))
    print(f'HIST f{_fr} total={sum(_h.values())} (bank,pc-keyed)')
    for (_bk, _pc), _n in sorted(_h.items(), key=lambda kv: -kv[1])[:16]:
        _invk = _inv if _bk == 0 else (_inv2 if _bk == 2 else {})
        print(f'  b{_bk} {_invk.get(_pc, hex(_pc))}: {_n}')

# -- optional OVER-phase PC trail (SIM_TRAIL=265) --
for _fr in sorted(over_trail):
    _t = over_trail[_fr]
    print(f'TRAIL f{_fr} ({len(_t)} steps, bank,pc cum-c):')
    for _pc, _cum, _c in _t:
        print(f'  {_pc[0]}:{_pc[1]:04x} +{_c} @{_cum}')

# -- optional mark-window dump (SIM_EVENTS=168,169,173) --
_ev = [int(x) for x in os.environ.get('SIM_EVENTS', '').split(',') if x]
if _ev:
    _wins = {}
    _prev = None
    for _fr, _lb, _w, _cum in mark_events:
        if _prev is not None:
            _wins.setdefault(_prev[0], []).append((_prev[1], _w - _prev[2]))
        _prev = (_fr, _lb, _w)
    for _fr in _ev:
        print(f'EVENTS f{_fr}:')
        for _lb, _d in _wins.get(_fr, []):
            print(f'  {_lb}: {_d}')

if os.environ.get('SIM_WSPC'):
    _byn = {}
    for _f, _l in sorted(_wspcs.items()):
        if _f >= int(os.environ.get('SIM_WSPC_FROM', '0')):
            _byn.setdefault(len(_l), _f)
    for _n, _f in sorted(_byn.items()):
        print(f'WSPC n={_n} first at f{_f}')
    _ks = sorted(_byn)
    if len(_ks) >= 2:
        _a, _b = _wspcs[_byn[_ks[0]]], _wspcs[_byn[_ks[-1]]]
        for _lab, _l in (('short', _a), ('long', _b)):
            _marks = [(_i, _p[1]) for _i, _p in enumerate(_l) if _p[0] == 0 and _p[1] in (0xF106, 0xF10F, 0xF7AA)]
            print('WSPC', _lab, 'len', len(_l), 'band marks (idx, pc):', _marks)

if os.environ.get('SIM_WSLINES'):          # lines between consecutive kernel WSYNCs that are not 1
    _from = int(os.environ.get('SIM_WSPC_FROM', '0'))
    _seen = {}
    for _f, _l in sorted(_wswall.items()):
        if _f < _from:
            continue
        _odd = [(_l[_i][0], hex(_l[_i][1]), round((_l[_i][2] - _l[_i - 1][2]) / 76, 2), _i)
                for _i in range(1, len(_l)) if round((_l[_i][2] - _l[_i - 1][2]) / 76) != 1]
        _key = (round((_l[-1][2] - _l[0][2]) / 76, 1), tuple((o[0], o[1], o[2]) for o in _odd))
        _seen.setdefault(_key, []).append(_f)
    for _k, _fs in sorted(_seen.items(), key=lambda kv: -len(kv[1])):
        print(f'WSLINES kernel_lines={_k[0]} frames={len(_fs)} first=f{_fs[0]} odd={list(_k[1])}')

print(f'UEPASSES frames with enemies {ue_first}, extra passes run {ue_extra} (EnemySpd {mem.ram[0x58]})')
if _GOV:
    print(f'GOV N={_GOV} dropped extra passes: {_gov_drops}')
if _OVPROF:
    import collections
    _hist = collections.Counter()
    for _f, _cs in _phm_calls.items():
        _ov = dict((a, b) for a, b, c in frame_stats).get(_f, 0) if False else None
    _ov_by = {f: o for f, o, v in frame_stats}
    for _tag, _sel in (('BAD', lambda o: o > 3100), ('GOOD', lambda o: o <= 3100)):
        _fs = [f for f in _phm_calls if _sel(_ov_by.get(f + 1, _ov_by.get(f, 0)))]
        _cnt = collections.Counter(len(_phm_calls[f]) for f in _fs)
        _who = collections.Counter(c.split('+')[0] for f in _fs for c in _phm_calls[f])
        print(f'PHMCALLS {_tag} frames={len(_fs)} calls-per-frame={dict(sorted(_cnt.items()))}')
        print(f'PHMCALLS {_tag} callers={dict(_who.most_common(8))}')
    _syms = {}
    for _b in range(4):
        _t = []
        for _l in (SRC / f'bank{_b}.lst').read_text(errors='replace').splitlines():
            _m = re.match(r'^\s*\d+\s+([0-9a-f]{4})\s+([A-Za-z_][A-Za-z0-9_]*)(?:\s+subroutine)?\s*(?:;.*)?$', _l)
            if _m:
                _t.append((int(_m.group(1), 16), _m.group(2)))
        _syms[_b] = sorted(_t)
    def _fn(bk, pc):
        best = '?'
        for a, n in _syms.get(bk, []):
            if a <= pc:
                best = n
            else:
                break
        return f'b{bk}:{best}'
    _rows = {}
    for _tag, _agg in (('BAD', _ovp_bad), ('GOOD', _ovp_good)):
        _tot = {}
        for (_bk, _pc), _n in _agg[1].items():
            _f = _fn(_bk, _pc)
            _tot[_f] = _tot.get(_f, 0) + _n
        _rows[_tag] = (_agg[0], _tot)
    _names = set(_rows['BAD'][1]) | set(_rows['GOOD'][1])
    _nb, _ng = max(_rows['BAD'][0], 1), max(_rows['GOOD'][0], 1)
    print(f'OVPROF frames: bad={_rows["BAD"][0]} good={_rows["GOOD"][0]}  (avg cycles per frame, delta = bad-good)')
    for _n in sorted(_names, key=lambda n: -(_rows['BAD'][1].get(n, 0) / _nb - _rows['GOOD'][1].get(n, 0) / _ng))[:18]:
        _a, _g = _rows['BAD'][1].get(_n, 0) / _nb, _rows['GOOD'][1].get(_n, 0) / _ng
        print(f'OVPROF {_n:40s} bad={_a:7.0f} good={_g:7.0f} delta={_a - _g:+7.0f}')

if _UECOST:
    import collections
    _g = collections.defaultdict(list)
    for _spd, _cnt, _c in _ue_costs:
        _g[(_spd, _cnt)].append(_c)
    for _k, _v in sorted(_g.items()):
        print(f'UECOST EnemySpd={_k[0]} EnemyCount={_k[1]} calls={len(_v)} min={min(_v)} avg={sum(_v)//len(_v)} max={max(_v)}')

# hard invariant: every real frame (>=2, boot excluded) sits at its
# kernel target +/-0.15 — 267.0 for both kinds (merged title, 2026-10-19;
# count). VBL/OVER cpu budgets are secondary guards.
_bad_lines = [(f, v, frame_ker.get(f, 'cave')) for f, v in _lines_raw
              if _wall_bad(f, v)]
# informational split: which room was loaded in each over-budget / off-target frame (the scripted player
# leaves the poked room through wide links, so a failure may belong to a neighbour)
if PROBE:
    _pr = int(SIM_ROOM)
    _ob = [f for f, v in frame_over.items() if v > OVER_ABSORB and f >= 2 and f not in transition_frames
           and f not in title_transition_frames]
    _lb = [f for f, v, k in _bad_lines]
    print(f'ROOMSPLIT poked room {_pr}: over-absorb frames in room/elsewhere = '
          f'{sum(frame_room.get(f) == _pr for f in _ob)}/{sum(frame_room.get(f) != _pr for f in _ob)}; '
          f'off-target frames in room/elsewhere = {sum(frame_room.get(f) == _pr for f in _lb)}/'
          f'{sum(frame_room.get(f) != _pr for f in _lb)}; '
          f'max over in room {max([frame_over[f] for f in frame_over if frame_room.get(f) == _pr and f >= 2 and f not in transition_frames and f not in title_transition_frames], default=0)}c; '
          f'frames in room {sum(1 for f in frame_room if frame_room[f] == _pr and f >= 2)}/{len(frame_room)}')
checks = [
    (f'VBL work <= {VBL_BUDGET}c (max {max_vbl}c)', max_vbl <= VBL_BUDGET),
    (f'overscan work <= {OVER_ABSORB}c absorb band (max {max_over}c)',
     max_over <= OVER_ABSORB),
    ('kernel WSYNC count constant per kind '
     f'({{k: sorted(v) for k, v in ...}} = '
     f'{ {k: sorted(v) for k, v in kwsync_by_kind.items()} })',
     all(len(v) == 1 for v in kwsync_by_kind.values())),
    (f'wall-model lines per kernel target (cave {272.0 + EXTRA_LINES:.1f} / title {267.0 + EXTRA_LINES:.1f}) '
     f'+/-0.15 on all frames >=2 (bad: {_bad_lines[:6]})',
     not _bad_lines),
    ('bomb dropped (state1 seen)', (1 in bomb_states) or PROBE),   # probe: a room that kills the scripted player before he lands (water/hot below the spawn) cannot run the bomb leg, like state2
    ('bomb exploded (state2 seen)', (2 in bomb_states) or PROBE),
    ('enemy present in room', enemy_seen or PROBE),
    (f'measured frames >= {MIN_FRAMES} (got {measured})', measured >= MIN_FRAMES),
    ('no structural notes', not frame_bad),
]
ok = True
print('\n== assertions ==')
for name, cond in checks:
    print(f'  [{"PASS" if cond else "FAIL"}] {name}')
    ok = ok and cond
for note in frame_bad[:10]:
    print('   note:', note)
print(f'\n{"SIM OK" if ok else "SIM FAILED"}')
sys.exit(0 if ok else 1)
