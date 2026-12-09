#!/usr/bin/env python3
"""E2 (2026-10-20): the 20-level stage generator (`savior_editor --generate-stage`).

Level n has n rooms with a floor of 2 (2,2,3,..,20 = 211 rooms), built from a
SHARED SHAPE LIBRARY keyed by the carved exits AND the room's hazard role, so
the whole stage costs a handful of model shapes and the
C7 level-data windows still fit.

Gates (all on the GENERATED file in a temp dir — the live stage is never read
for content and never written):

  * shape: canonical wrapped `{"stage": {...}}`, 20 levels, level n has n rooms,
    211 rooms total;
  * model library: <= 128 shapes (7-bit format cap, LAYOUT 8), ids 0..n-1 contiguous, EVERY model referenced
    by at least one room (the converter only emits referenced ones);
  * positions: unique per level, inside the 15x15 C1 grid, no nibble 15;
  * LAYOUT (the tear rule): connections are DERIVED FROM ADJACENCY at run time,
    so for every adjacent pair the carved opening must agree on BOTH sides —
    a one-sided carve drops the player inside the neighbour's wall. Asserted
    per pair for north/south/west/east; the mirrored playfield makes west and
    east ONE cell (row 1, col 0), so a horizontal pair is passable only when
    both rooms cut it. The passable graph must be the serpentine: every room
    reachable, exactly (rooms - 1) passages;
  * start room: the kernel drops the player in at RoomX 39 (lit span px 32-39), Y 24 = display col 8 =
    CELL 4 of the top band with collision bypassed, so that cell must be air;
  * object caps: enemies + lamps + miner <= 2 per room, <= 1 element per tile
    row (the editor's kMaxRoomElements / ElementInRow rules);
  * object PLACEMENT (user rules 2026-10-21): every enemy and lamp sits on an
    AIR cell — the SNAKE is the one exception (it patrols out of a wall) and
    must have open air on the side its dir names. A lamp hangs in a gap next
    to a real wall (the screen edge / mirror seam does not count);
  * determinism: two runs are byte-identical;
  * hot start rooms: the spawn drops down cell 4, and convert promotes every
    row-1 wall of a hot model to a hot cell — so row-1 cell 4 must be AIR
    (HotDrop) or the player lands on a hot wall at the drop-in (2026-10-21);
  * convert: `convert_level.py --stage` into a temp `generated/` — the bank2
    level-table spill and BOTH bank3 windows (extras, shapes) must report at
    least SLACK_FLOOR bytes free.

Run: /home/iuri/python3/bin/python3 tools/test_generator.py
"""
import json
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))

import convert_level as C            # noqa: E402  (rows_from_json / load_stage)
import test_editor_roundtrip as ER   # noqa: E402  (editor build + PY constant)
import stage_reach as SR           # noqa: E402  (route_segments: power-cell guard)

LEVELS = 32
ROOM_CAP = 23                            # rooms per level stop growing at 23 (the two room banks hold ~4.0 KB; exact packing, banks plan 2026-11-15)
ROOMS = 2 + sum(min(n, ROOM_CAP) for n in range(2, LEVELS + 1))   # 484 (level 1 has 2 rooms too)
GRID_SPAN = 15                          # C1: nibble 15 is the no-room sentinel
MAX_SHAPES = 128  # format cap: 7-bit shape index (LAYOUT 8, 2026-10-24)
SHAPE_BUDGET = 128     # the format cap; the REAL limit is the bank3 shapes
                       # window (SLACK_FLOOR below), measured every run
SLACK_FLOOR = 64  # B that must stay free in each bank3 window
MAX_OBJECTS = 2                         # editor kMaxRoomElements / verify_build
START_CELL = 4                          # LevelStartX 32 px / 8 px per cell


def generate(binary: Path, out: Path) -> str:
    r = subprocess.run([str(binary), "--generate-stage", str(out)],
                       capture_output=True, text=True, timeout=600)
    if r.returncode != 0:
        sys.exit(f"FAIL: --generate-stage rc={r.returncode}\n"
                 f"{r.stdout[-800:]}{r.stderr[-800:]}")
    return (r.stdout or "").strip()


def edge_cells(rows, direction: str) -> set[int]:
    """Open cells on an edge.

    Vertical links are either the centre pair (8,9) or the TWO-GAP scheme
    (cells 3 and 6, levels 5/9/13/17). The next room must repeat the SAME
    cells, or a drop lands inside a wall (2026-10-20 route-choice rule).
    Horizontal is ONE column (col 0) across the WALKABLE bands — bands 1..2
    of a 4-row model, band 1 only for a legacy 3-row plan — mirrored on
    both sides.
    """
    if direction == "north":
        return {x for x in range(10) if rows[0][x] == "."}
    if direction == "south":
        return {x for x in range(10) if rows[-1][x] == "."}
    # N=4: a 4-row model's side opening spans bands 1..2, so a west/east exit
    # can be taken from either walkable band. A 3-row model (legacy plan) keeps
    # the single band-1 opening (its row 2 is the floor).
    horiz = (1, 2) if len(rows) >= 4 else (1,)
    return {0} if any(rows[b][0] == "." for b in horiz if b < len(rows))         else set()


def edge_open(rows, direction: str) -> bool:
    return bool(edge_cells(rows, direction))


def open_side_bands(rows) -> set[int]:
    """The walkable bands whose col-0 cell is open: where a player can leave the
    room sideways. The exit fires at the screen edge in ANY of these bands, so
    the neighbour must be open in exactly the same ones (user report 2026-11-17:
    level 32, a 2-band channel room next to 1-band corridors dropped the player
    inside the wall)."""
    horiz = (1, 2) if len(rows) >= 4 else (1,)
    return {b for b in horiz if b < len(rows) and rows[b][0] == "."}


# Structural walls: hot, phase, door and hcrunch are GATED (they open at run
# time), so only rock/solid/void block a path for this check.
STRUCTURAL_WALLS = set("#H")   # rock + hot; P/C are gated (open at run time)


def entries_connected(rows) -> bool:
    """Every carved edge opening must reach the others through open cells.

    PF walls span a whole colour band, so a band-1 wall that does not line up
    with the vertical corridor makes a room impassable (user reports
    2026-10-21: level 13 rooms 11-13 unreachable; level 13 room 4 door
    unreachable). Rooms with fewer than two edge sides are dead ends/goals.

    Height-agnostic (N=4, 2026-10-24): the south edge is the LAST row, whatever
    the model height — a generated 4-row model's inserted AIR band is ordinary
    open space for the flood fill.
    """
    last = len(rows) - 1
    edges = []
    for x in range(10):
        if rows[0][x] not in STRUCTURAL_WALLS:
            edges.append((0, x))
        if rows[last][x] not in STRUCTURAL_WALLS:
            edges.append((last, x))
    for b in ((1, 2) if len(rows) >= 4 else (1,)):
        if b < len(rows) and rows[b][0] not in STRUCTURAL_WALLS:
            edges.append((b, 0))
    sides = set()
    for y, _x in edges:
        sides.add("N" if y == 0 else "S" if y == last else "H")
    if len(sides) < 2:
        return True
    horiz = tuple(b for b in ((1, 2) if len(rows) >= 4 else (1,))
                  if b < len(rows))
    entries = [e for e in edges if e[0] == 0 or e[0] in horiz]   # N + H in
    exits = [e for e in edges if e[0] == last or e[0] in horiz]  # S + H out
    for start in entries:
        seen = {start}
        stack = [start]
        while stack:
            y, x = stack.pop()
            for dy, dx in ((1, 0), (-1, 0), (0, 1), (0, -1)):
                ny, nx = y + dy, x + dx
                if (0 <= ny <= last and 0 <= nx < 10 and (ny, nx) not in seen
                        and rows[ny][nx] not in STRUCTURAL_WALLS):
                    seen.add((ny, nx))
                    stack.append((ny, nx))
        if not any(t in seen for t in exits):
            return False
    return True


def key_before_door_problem(level: dict, shapes: dict, level_n: int = 1) -> str:
    """The key must sit in a cell the player reaches with EVERY door closed (a door is a
    wall until the key is held), and the miner must still be reachable with the doors open
    (stage_reach counts a door as passable)."""
    import copy
    closed = copy.deepcopy(level)
    for r in closed["rooms"]:
        for p in r.get("asym_patches") or []:
            if len(p) >= 3 and p[2] == 9:
                p[2] = 1
    at = {(r["room_x"], r["room_y"]): i for i, r in enumerate(closed["rooms"])}
    # the key may stand past the level's mandatory walls: the player carries the bombs it asks for
    free = SR.reach_cells(closed, shapes, max_bombs=SR.bombs_expected(level_n))
    for i, r in enumerate(level["rooms"]):
        for e in r.get("enemies") or []:
            if e.get("type") != 6:
                continue
            m = shapes[r["model_id"]]
            bands = len(m["tiles"]) // m["width"]
            band = min(bands - 1, int(round(e["y"] * 12)) // 36)
            cell = min(19, (int(round(e["x"])) * 4 + 3) // 8)
            if (i, band, cell) not in free:
                return (f"the key (room {i + 1}, band {band}, cell {cell}) is behind a locked "
                        "door: unreachable before the key is held")
    return ""


# ---- the stage AUDIT (mirror of DataSerializer.cpp AuditStage): NOTHING may be unused ----
AUDIT_RULES = [   # (name, first level it may START, exactly?)
    ("moth", 1, True), ("bat", 2, False), ("snake", 4, True), ("lamp", 4, False),
    ("water", 4, False), ("spider", 5, False), ("hot", 5, False), ("phase", 6, False),
    ("tentacle", 7, False), ("extra miner", 7, False), ("pillar", 7, False),
    ("power cell", 9, False), ("raft", 11, False), ("hcrunch", 14, False),
    ("door", 15, True), ("key", 15, True),
]
ENEMY_NAMES = {0: "spider", 1: "bat", 2: "snake", 3: "tentacle", 4: "moth"}


def audit_stage(levels: list, shapes: dict) -> list:
    """-> problems. Every element is used, starts at its level (the dated ones EXACTLY), and
    each level has >= 2 enemy types from level 4, >= 3 from 8, >= 4 from 12."""
    first: dict[str, int] = {}
    problems = []
    for n, level in enumerate(levels, start=1):
        kinds = set()
        for room in level["rooms"]:
            for e in room.get("enemies") or []:
                t = e.get("type")
                if t in ENEMY_NAMES:
                    kinds.add(ENEMY_NAMES[t])
                    first.setdefault(ENEMY_NAMES[t], n)
                elif t == 7:
                    first.setdefault("raft", n)
                elif t == 14:
                    first.setdefault("power cell", n)
                elif t == 15:
                    first.setdefault("extra miner", n)
                elif t == 6:
                    first.setdefault("key", n)
            if room.get("lamps"):
                first.setdefault("lamp", n)
            if room.get("bottom_band"):
                first.setdefault("water", n)
            if shapes[room["model_id"]].get("mid_band_type"):
                first.setdefault("hot", n)
            for c in room.get("feature_cells") or []:
                if c[2] == 10:
                    first.setdefault("phase", n)
                if c[2] == 12:
                    first.setdefault("hcrunch", n)
            for p in room.get("asym_patches") or []:
                if len(p) >= 3 and p[2] == 1:
                    first.setdefault("pillar", n)
                if len(p) >= 3 and p[2] == 9:
                    first.setdefault("door", n)
        need = 4 if n >= 12 else 3 if n >= 8 else 2 if n >= 4 else 0
        if len(kinds) < need:
            problems.append(f"level {n} has {len(kinds)} enemy types, needs {need}")
    for name, lvl, exact in AUDIT_RULES:
        if name not in first:
            problems.append(f"{name} is UNUSED")
        elif first[name] > lvl:
            problems.append(f"{name} starts at level {first[name]}, must be from {lvl}")
        elif exact and first[name] < lvl:
            problems.append(f"{name} starts at level {first[name]}, must START at {lvl}")
    return problems


def main() -> int:
    binary = ER.ensure_editor()

    with tempfile.TemporaryDirectory(prefix="savior_gen_") as td:
        tmp = Path(td)
        stage_a = tmp / "stage_a.json"
        stage_b = tmp / "stage_b.json"
        gen_out = generate(binary, stage_a)
        print(gen_out)
        # Stage B (docs/agents/generator_items_first.md): a level whose finished stage has no host for a cell /
        # key / door or lacks an enemy kind is rebuilt on its next-best layout (g_layoutPick). Pinned: at most
        # 3 levels need it (a pre-shape route model cannot predict the real route time: measured 900-2200
        # frames per room against the shortest room path), and none may stay unresolved.
        retries = [ln for ln in gen_out.splitlines() if ln.startswith("layout retries:")]
        if not retries or int(retries[0].split(":")[1]) > 3:
            print(f"FAIL: {retries[0] if retries else 'no retry count'} - too many levels needed another layout")
            return 1
        generate(binary, stage_b)

        # --- determinism ---------------------------------------------------
        if stage_a.read_bytes() != stage_b.read_bytes():
            print("FAIL: two generator runs differ (not deterministic)")
            return 1

        raw = json.loads(stage_a.read_text())
        if "stage" not in raw:
            print("FAIL: stage file is not the canonical wrapped form")
            return 1
        stage = raw["stage"]
        models, levels = stage["models"], stage["levels"]

        # --- counts --------------------------------------------------------
        if len(levels) != LEVELS:
            print(f"FAIL: {len(levels)} levels, want {LEVELS}")
            return 1
        counts = [len(level["rooms"]) for level in levels]
        want_counts = [2] + [min(n, ROOM_CAP) for n in range(2, LEVELS + 1)]   # 2-room floor, capped at ROOM_CAP
        if counts != want_counts:
            print(f"FAIL: rooms per level {counts} != {want_counts}")
            return 1
        if sum(counts) != ROOMS:
            print(f"FAIL: {sum(counts)} rooms, want {ROOMS}")
            return 1

        # --- finishability (user report 2026-10-25: level 8 impossible) -----
        sys.path.insert(0, str(Path(__file__).resolve().parent))
        import stage_reach
        bad = stage_reach.problems(stage)
        if bad:
            print("FAIL: unfinishable levels:\n  " + "\n  ".join(bad))
            return 1

        # --- miners face / stand by the REAL entrance (user 2026-11-11; the
        # facing was asked for twice - never again a regression) -----------
        mshapes = {m["id"]: m for m in models}
        for li, lv in enumerate(levels, 1):
            rs = lv["rooms"]
            pos = {(r["room_x"], r["room_y"]) for r in rs}
            g = rs[lv["miner_room"]]
            nl = (g["room_x"] - 1, g["room_y"]) in pos
            nr = (g["room_x"] + 1, g["room_y"]) in pos
            if nl != nr:
                want_far = nl
                if (lv["miner_x"] > 8) != want_far:
                    print(f"FAIL: level {li}: the goal miner must stand on the side "
                          f"opposite the entrance (neighbour {'left' if nl else 'right'})")
                    return 1
            want_dir = -1 if lv["miner_x"] > 8 else 1
            if lv["miner_dir"] != want_dir:
                print(f"FAIL: level {li}: the goal miner must face the room "
                      f"(miner_x {lv['miner_x']}, miner_dir {lv['miner_dir']})")
                return 1
            for r in rs:
                for e in r["enemies"]:
                    if e["type"] != 15:
                        continue
                    l2 = (r["room_x"] - 1, r["room_y"]) in pos
                    r2 = (r["room_x"] + 1, r["room_y"]) in pos
                    wd = (-1 if l2 else 1) if l2 != r2 else (1 if e["x"] < 18 else -1)
                    if e["dir"] != wd:
                        print(f"FAIL: level {li} room {r['room_id'] + 1}: the extra "
                              f"miner must face the entrance (dir {e['dir']}, want {wd})")
                        return 1
                # a bat needs room to fly: its air run (mirrored 20 columns) >= 4
                if r["model_id"] in mshapes:
                    m = mshapes[r["model_id"]]
                    w, h = m["width"], len(m["tiles"]) // m["width"]
                    for e in r["enemies"]:
                        if e["type"] != 1:
                            continue
                        band = min(h - 1, int(e["y"]) // (12 // h))
                        row = m["tiles"][band * w:(band + 1) * w]
                        full = row + row[::-1]
                        c = int(round(e["x"])) // 2
                        if c >= w or full[c] != 0:
                            continue
                        lo = hi = c
                        while lo > 0 and full[lo - 1] == 0:
                            lo -= 1
                        while hi < 2 * w - 1 and full[hi + 1] == 0:
                            hi += 1
                        if hi - lo + 1 < 4:
                            print(f"FAIL: level {li} room {r['room_id'] + 1}: a bat in "
                                  f"a pocket ({hi - lo + 1} air cells) can never be met")
                            return 1

        # --- hcrunch needs a >= 4-tile gap above AND under (user 2026-10-25) -
        # The crush is survived only by leaving band 1; a short hole cannot
        # be lined up in time. Rule: every room with an hcrunch feature cell
        # (tile 12) has a CONTIGUOUS open run of >= 4 cells in its ceiling row
        # and in its floor row.
        def longest_run(cells):
            best = run = 0
            for v in cells:
                run = run + 1 if v == 0 else 0
                best = max(best, run)
            return best

        # --- the two band colours must contrast (user 2026-11-11) ------------
        # wall2 used to be wall lifted by 40: nearly the same hue. Now every level
        # pairs two DIFFERENT TIA hues (orange+blue, cyan+red, green+pink...).
        for level_n, level in enumerate(levels, start=1):
            a = C.nearest_byte(level["wall_r"], level["wall_g"], level["wall_b"])
            b = C.nearest_byte(level["wall2_r"], level["wall2_g"], level["wall2_b"])
            if (a >> 4) == (b >> 4) or abs(((a >> 1) & 7) - ((b >> 1) & 7)) > 3:
                print(f"FAIL: level {level_n} band colours ${a:02x}/${b:02x} do not contrast "
                      f"(same hue, or luma too far apart)")
                return 1

        # --- no wall / band colour looks like the locked door (user 2026-11-17) ---
        # The door stripe is TIA $1C yellow; a yellow band hid it.
        for level_n, level in enumerate(levels, start=1):
            for what, k in (("wall", "wall_"), ("band", "wall2_")):
                x = C.nearest_byte(level[k + "r"], level[k + "g"], level[k + "b"])
                if C.door_like_color(x):
                    print(f"FAIL: level {level_n} {what} colour ${x:02x} is too close to the "
                          f"locked-door yellow (${C.DOOR_COLOR_BYTE:02x})")
                    return 1

        # --- spiders sit on a whole cell (release 0.8 shot 003) -------------
        # An 8 px sprite on an ODD display column straddles two cells and is
        # drawn half inside the next wall; RelocateSpider used to try odd ones.
        for level_n, level in enumerate(levels, start=1):
            for room in level["rooms"]:
                for e in room.get("enemies") or []:
                    if e["type"] == 0 and int(round(e["x"])) % 2:
                        print(f"FAIL: level {level_n} room {room['room_id']} "
                              f"spider on odd column {e['x']}")
                        return 1

        by_id = {m["id"]: m for m in models}
        for level_n, level in enumerate(levels, start=1):
            for room in level["rooms"]:
                if not any(c[2] == 12 for c in room.get("feature_cells") or []):
                    continue
                tiles = by_id[room["model_id"]]["tiles"]
                # The crunch cells live on band 2 (row 1): its ceiling is band
                # 1 (row 0) and its FLOOR is band 3 (row 2). 2026-10-27: this
                # used tiles[-10:] = band 4, a leftover of the 3-row layout,
                # so a 2-cell gap under the crunch (levels 17/19, model 92)
                # passed while the generator checked the same wrong row.
                crow = next(c[0] for c in room["feature_cells"] if c[2] == 12)
                top = tiles[(crow - 1) * 10:crow * 10]
                bottom = tiles[(crow + 1) * 10:(crow + 2) * 10]
                if longest_run(top) < 4 or longest_run(bottom) < 4:
                    print(f"FAIL: level {level_n} room {room['room_id'] + 1} has a "
                          f"hcrunch on row {crow} but a short gap above/under it "
                          f"(above run {longest_run(top)}, under run "
                          f"{longest_run(bottom)}, need >= 4)")
                    return 1
                # --- band by FIRST ENTRY (user 2026-10-28) -------------------
                # He arrives falling (from the room above) -> band 3 (row 2);
                # arrives climbing (from below) -> band 2 (row 1); a room first
                # entered from the side never hosts a hcrunch.
                grid = {(r["room_x"], r["room_y"]): r for r in level["rooms"]}
                start = (level["rooms"][0]["room_x"], level["rooms"][0]["room_y"])
                dist = {start: 0}
                queue = [start]
                for cur in queue:
                    for dx, dy in ((0, -1), (0, 1), (-1, 0), (1, 0)):
                        nxt = (cur[0] + dx, cur[1] + dy)
                        if nxt in grid and nxt not in dist:
                            dist[nxt] = dist[cur] + 1
                            queue.append(nxt)
                me = (room["room_x"], room["room_y"])
                above, below = (me[0], me[1] - 1), (me[0], me[1] + 1)
                if dist.get(above, 99) == dist[me] - 1:
                    want = 2
                elif dist.get(below, 99) == dist[me] - 1:
                    want = 1
                else:
                    print(f"FAIL: level {level_n} room {room['room_id'] + 1} has a "
                          f"hcrunch but the player first enters it from the side")
                    return 1
                if crow != want:
                    print(f"FAIL: level {level_n} room {room['room_id'] + 1} "
                          f"hcrunch on row {crow}, want {want} (entered from "
                          f"{'above' if want == 2 else 'below'})")
                    return 1

        # --- phase walls are HORIZONTAL obstacles only (user 2026-10-27) -----
        # The player walks or flies left/right across a phase wall; it is never
        # a vertical obstacle (a blink is too short to fall/climb through).
        # Invariant: the phase cell (row 1 = band 2) has WALL directly above and
        # below it (bands 1 and 3), so no vertical route can reach it, and band
        # 2 is open from the side edge (cell 0) up to the cell, so a side entry
        # walks straight into it.
        for level_n, level in enumerate(levels, start=1):
            for room in level["rooms"]:
                for f in room.get("feature_cells") or []:
                    if f[2] != 10:
                        continue
                    t = by_id[room["model_id"]]["tiles"]
                    col = f[1]
                    where = f"level {level_n} room {room['room_id'] + 1}"
                    if t[col] == 0 or t[20 + col] == 0:
                        print(f"FAIL: {where} phase wall at cell {col} has "
                              f"open air above/below it (band 1 "
                              f"{'open' if t[col] == 0 else 'wall'}, band 3 "
                              f"{'open' if t[20 + col] == 0 else 'wall'}) — "
                              f"phase walls are horizontal obstacles only")
                        return 1
                    if any(t[10 + c] != 0 for c in range(col)):
                        print(f"FAIL: {where} phase wall at cell {col} is not "
                              f"reachable along band 2 from the side edge")
                        return 1

        # --- model library -------------------------------------------------
        ids = [m["id"] for m in models]
        if ids != list(range(len(models))):
            print(f"FAIL: model ids {ids} are not 0..n-1")
            return 1
        if not 0 < len(models) <= MAX_SHAPES:
            print(f"FAIL: {len(models)} shapes > the {MAX_SHAPES} format cap")
            return 1
        if len(models) > SHAPE_BUDGET:
            print(f"FAIL: {len(models)} shapes > the generator budget "
                  f"{SHAPE_BUDGET} — raise kShapeBudget only with a measured "
                  "window fit")
            return 1
        shapes = {m["id"]: m for m in models}
        # The generator audits itself (AuditStage); this is the independent guard, plus a
        # negative test: a stage without its moths / doors must FAIL the audit.
        audit = audit_stage(levels, shapes)
        if audit:
            print("FAIL: stage audit: " + "; ".join(audit))
            return 1
        import copy
        for victim, expect in ((4, "moth"), (6, "key"), (2, "snake")):
            broken = copy.deepcopy(levels)
            for lv in broken:
                for room in lv["rooms"]:
                    room["enemies"] = [e for e in room.get("enemies") or [] if e.get("type") != victim]
            if not any(expect in pr for pr in audit_stage(broken, shapes)):
                print(f"FAIL: the audit did not notice a stage without any {expect}")
                return 1
        referenced = set()

        # --- per level: positions, adjacency carve, objects -----------------
        for level_n, level in enumerate(levels, start=1):
            rooms = level["rooms"]
            if level.get("miner_room") != len(rooms) - 1:
                print(f"FAIL: level {level_n} miner_room "
                      f"{level.get('miner_room')} is not the last room")
                return 1
            if level.get("start_room") != 0:
                print(f"FAIL: level {level_n} start_room "
                      f"{level.get('start_room')} (kernel constant 0)")
                return 1
            # Miner Y = the goal rock top - 12 px: 84 px on a 3-band room,
            # 96 px on a 4-band one (its floor band sits 36 px lower).
            _mroom = next((r for r in rooms
                           if r["room_id"] == level.get("miner_room")), None)
            _mh = 3
            if _mroom is not None:
                _mh = len(C.rows_from_json(_mroom, shapes))
            _want = 84 if _mh <= 3 else 96
            if int(level.get("miner_y", -1) * 12) != _want:
                print(f"FAIL: level {level_n} miner_y {level.get('miner_y')} "
                      f"(a {_mh}-band room needs {_want // 12} rows = "
                      f"{_want} px)")
                return 1
            pos = {}
            for room in rooms:
                key = (int(room["room_x"]), int(room["room_y"]))
                if key in pos:
                    print(f"FAIL: level {level_n}: rooms {pos[key]} and "
                          f"{room['room_id']} share {key}")
                    return 1
                pos[key] = room["room_id"]
                if not (0 <= key[0] < GRID_SPAN and 0 <= key[1] < GRID_SPAN):
                    print(f"FAIL: level {level_n} room {room['room_id']} at "
                          f"{key} outside the {GRID_SPAN}x{GRID_SPAN} C1 grid")
                    return 1
                referenced.add(room["model_id"])
            span_x = max(k[0] for k in pos)
            span_y = max(k[1] for k in pos)
            if span_x >= GRID_SPAN or span_y >= GRID_SPAN:
                print(f"FAIL: level {level_n} spans {span_x + 1}x{span_y + 1}")
                return 1

            rows = {room["room_id"]: C.rows_from_json(room, shapes)
                    for room in rooms}
            # A crunch room's band 1 is authored solid 0..9 for the loader, but
            # the kernel prefix starts at pair 1: cell 0 is passable at run time.
            for room in rooms:
                cells = [f[1] for f in (room.get("feature_cells") or [])
                         if f[2] == 12]
                if 0 in cells and len(rows[room["room_id"]]) > 1:
                    r1 = rows[room["room_id"]][1]
                    rows[room["room_id"]][1] = "." + r1[1:]
            # pos: (x, y) -> room_id (the C1 scan order); where: the reverse.
            where = {v: k for k, v in pos.items()}

            # The start room must have AIR at the drop-in cell (LevelStartX/Y).
            start_rows = rows[0]
            if start_rows[0][START_CELL] != ".":
                print(f"FAIL: level {level_n} start room top band cell "
                      f"{START_CELL} is {start_rows[0][START_CELL]!r} — the "
                      "spawn drop would land inside the ceiling")
                return 1
            # He spawns at RoomY 24 (box 24-45): the drop COLUMN must be open in
            # band 1 too, or he is born inside the wall / on a hot wall (HotDrop).
            if start_rows[1][START_CELL] != ".":
                print(f"FAIL: level {level_n} start room has "
                      f"{start_rows[1][START_CELL]!r} at band-1 cell "
                      f"{START_CELL} — the player spawns inside it")
                return 1

            # User rule 2026-10-29: a water room has no entry or exit at its
            # bottom (flying up out of a room below arrives in the water).
            for (x, y), rid in pos.items():
                if rooms[rid].get("bottom_band") and (x, y + 1) in pos:
                    print(f"FAIL: level {level_n} room {rid + 1} has water at its "
                          f"bottom but room {pos[(x, y + 1)] + 1} joins it from below")
                    return 1

            # Adjacent pairs: the carve must agree on BOTH sides (tear rule).
            passages = 0
            for (x, y), rid in pos.items():
                here = rows[rid]
                for direction, other_pos in (("north", (x, y - 1)),
                                             ("south", (x, y + 1))):
                    mine = here
                    other = pos.get(other_pos)
                    if other is None:
                        # A WATER goal's row-2 air IS the surface, not an exit
                        # (the ROM's exit scan finds no room and the water kill
                        # fires first); every other room must be sealed south.
                        is_water = bool(rooms[rid].get("bottom_band"))
                        if (direction == "south" and edge_open(mine, "south")
                                and not is_water):
                            print(f"FAIL: level {level_n} room {rid} has a "
                                  "south opening with no room below")
                            return 1
                        continue
                    theirs = rows[other]
                    opposite = "south" if direction == "north" else "north"
                    # EXACT match (user report 2026-10-29, level 18 room 5): every hole
                    # in the lower room's ceiling must have a hole above it, or the
                    # player flies up into a wall with his head stuck in it.
                    if direction == "south" and (
                            edge_cells(mine, "south") != edge_cells(theirs, "north")):
                        print(f"FAIL: level {level_n} rooms {rid + 1} (floor "
                              f"{sorted(edge_cells(mine, 'south'))}) and {other + 1} "
                              f"(ceiling {sorted(edge_cells(theirs, 'north'))}) are "
                              "stacked with different vertical openings")
                        return 1
                    if edge_open(mine, direction) != edge_open(theirs, opposite):
                        print(f"FAIL: level {level_n} rooms {rid} and {other} "
                              f"disagree on the {direction} carve "
                              f"({direction}={edge_open(mine, direction)}, "
                              f"{opposite}={edge_open(theirs, opposite)}) — "
                              "one-sided carve tears the transition")
                        return 1
                    shared = (edge_cells(mine, direction)
                              & edge_cells(theirs, opposite))
                    if edge_open(mine, direction) and not shared:
                        print(f"FAIL: level {level_n} rooms {rid} and {other} "
                              f"open the {direction} edge on DIFFERENT cells "
                              f"({sorted(edge_cells(mine, direction))} vs "
                              f"{sorted(edge_cells(theirs, opposite))}) — the "
                              "player would drop into a wall")
                        return 1
                    # count each PASSAGE once (adjacent-but-walled pairs are
                    # legal and are not passages)
                    if direction == "south" and edge_open(mine, "south"):
                        passages += 1
                for other_pos, name in (((x - 1, y), "west"),
                                        ((x + 1, y), "east")):
                    other = pos.get(other_pos)
                    if other is None:
                        continue
                    # The mirrored playfield: cell 0 is BOTH edges, so a
                    # horizontal pair passes only when both rooms cut it.
                    if edge_open(here, "west") != edge_open(rows[other], "west"):
                        print(f"FAIL: level {level_n} rooms {rid} and {other} "
                              f"disagree on the {name} carve (mirrored cell 0)")
                        return 1
                    if open_side_bands(here) != open_side_bands(rows[other]):
                        print(f"FAIL: level {level_n} rooms {rid + 1} and "
                              f"{other + 1} open the {name} link in DIFFERENT "
                              f"bands ({sorted(open_side_bands(here))} vs "
                              f"{sorted(open_side_bands(rows[other]))}) — the player "
                              "leaving by the extra band lands inside a wall")
                        return 1
                    if name == "east" and edge_open(here, "west"):
                        passages += 1
            # Reachability through the passable openings (each vertical pair is
            # mutual by the check above; a horizontal pair passes only when
            # both sides cut cell 0).
            seen = {0}
            stack = [0]
            while stack:
                rid = stack.pop()
                x, y = where[rid]
                # (neighbour, my edge, the neighbour's facing edge). West and
                # east are the SAME mirrored cell, so a horizontal passage
                # needs cell 0 cut in both rooms.
                for other_pos, mine_e, other_e in (
                        ((x, y - 1), "north", "south"),
                        ((x, y + 1), "south", "north"),
                        ((x - 1, y), "west", "west"),
                        ((x + 1, y), "east", "west")):
                    other = pos.get(other_pos)
                    if other is None or other in seen:
                        continue
                    if edge_open(rows[rid], mine_e) and \
                            edge_open(rows[other], other_e):
                        seen.add(other)
                        stack.append(other)
            # LAYOUT RULE (user 2026-10-24): a passage exists for EVERY grid
            # adjacency — neither more nor fewer. The generator is no longer a
            # serpentine, so the count is not `rooms - 1`: a maze level with
            # ties has one passage per adjacent pair (loops included, which is
            # how the room before the miner can be approached two ways).
            adjacencies = 0
            for (ax, ay), aroom in pos.items():
                for dx, dy in ((1, 0), (0, 1)):
                    other = pos.get((ax + dx, ay + dy))
                    if other is None:
                        continue
                    mine = "east" if dx else "south"
                    theirs = "west" if dx else "north"
                    if (edge_open(rows[aroom], mine)
                            and edge_open(rows[other], theirs)):
                        adjacencies += 1
            if passages != adjacencies:
                print(f"FAIL: level {level_n} has {passages} passages for "
                      f"{len(rooms)} rooms, but {adjacencies} grid adjacencies "
                      "(the layout decides every passage)")
                return 1
            if len(seen) != len(rooms):
                print(f"FAIL: level {level_n} is not walkable — "
                      f"{len(seen)}/{len(rooms)} rooms reachable from the start")
                return 1

            # Miner stands on a solid block (user rule 2026-10-21): a person
            # to rescue does not float over water/air. miner_x is in CELL
            # units (converter: display col = x*2); MinerY = 84 px (band 1),
            # so the band-2 cell under him must be solid.
            miner_id = int(level["miner_room"]) & 0x7F
            miner_rows = rows[miner_id]
            miner_cell = int(round(float(level["miner_x"])))
            if not 0 <= miner_cell < 20:
                print(f"FAIL: level {level_n} miner_x {level['miner_x']} is "
                      "outside the 20-cell stage")
                return 1
            half_cell = (miner_cell if miner_cell < 10 else 19 - miner_cell)
            if miner_rows[-1][half_cell] == ".":
                print(f"FAIL: level {level_n} miner room {miner_id} has no "
                      f"block under the miner at cell {half_cell} "
                      f"({miner_rows[-1]!r})")
                return 1
            # ...and the player must be able to REACH him: his own cell is
            # air and an entry cell of the room floods to it.
            if miner_rows[1][half_cell] != ".":
                print(f"FAIL: level {level_n} miner sits in a wall at cell "
                      f"{half_cell} ({miner_rows[1]!r})")
                return 1
            seen = {(1, half_cell)}
            stack = [(1, half_cell)]
            while stack:
                my, mx = stack.pop()
                for dy, dx in ((1, 0), (-1, 0), (0, 1), (0, -1)):
                    ny, nx = my + dy, mx + dx
                    if (0 <= ny < 3 and 0 <= nx < 10
                            and (ny, nx) not in seen
                            and miner_rows[ny][nx] not in STRUCTURAL_WALLS):
                        seen.add((ny, nx))
                        stack.append((ny, nx))
            edges = [(0, x) for x in range(10)
                     if miner_rows[0][x] not in STRUCTURAL_WALLS]
            edges += [(2, x) for x in range(10)
                      if miner_rows[-1][x] not in STRUCTURAL_WALLS]
            if miner_rows[1][0] not in STRUCTURAL_WALLS:
                edges.append((1, 0))
            if not any(e in seen for e in edges):
                print(f"FAIL: level {level_n} miner room {miner_id} has no "
                      "entry cell connected to the miner")
                return 1
            # A SIDE entry must put the miner on the OPPOSITE side (user rule
            # 2026-10-21). The entrance is the goal's REAL neighbour on the grid,
            # not the room listed before it (user 2026-11-11, level 7).
            if len(rooms) > 1:
                goal = rooms[-1]
                gp = {(int(r["room_x"]), int(r["room_y"])) for r in rooms}
                wl = (int(goal["room_x"]) - 1, int(goal["room_y"])) in gp
                wr = (int(goal["room_x"]) + 1, int(goal["room_y"])) in gp
                if wl != wr:
                    want_right = wl
                    if (miner_cell >= 10) != want_right:
                        print(f"FAIL: level {level_n} miner entered from "
                              f"{'west' if wl else 'east'} but sits "
                              f"at cell {miner_cell} (same side)")
                        return 1

            # NO STRAIGHT VERTICAL FALL (user rule 2026-10-21): from level 6
            # every through-room must change its exit COUNT or WIDTH between
            # the top and the bottom (links alternate narrow/wide). A room
            # with a horizontal exit is exempt — its route already turns.
            if level_n >= 6:
                for room in rooms:
                    r2 = rows[room["room_id"]]
                    nset = {x for x in range(10)
                            if r2[0][x] not in STRUCTURAL_WALLS}
                    sset = {x for x in range(10)
                            if r2[-1][x] not in STRUCTURAL_WALLS}  # floor band
                    if (nset and sset and nset == sset
                            and all(r2[b][0] in STRUCTURAL_WALLS
                                    for b in ((1, 2) if len(r2) >= 4 else (1,))
                                    if b < len(r2))):
                        print(f"FAIL: level {level_n} room "
                              f"{room['room_id']} is a straight vertical fall "
                              f"(top and bottom both open {sorted(nset)})")
                        return 1

            # NO OBJECT ON THE ARRIVAL COLUMNS (user report 2026-10-24, level 6
            # room 2: "on the next screen he stops falling"). A vertical link
            # drops the player at the aperture columns with NO input yet, so an
            # enemy parked there overlaps him on the frame the room loads and
            # CheckEnemyHit costs a life before he can move — the respawn hover
            # then holds him at the top, which reads as "stuck".
            for room in rooms:
                r2 = rows[room["room_id"]]
                aper = set()
                for x in range(10):
                    if r2[0][x] not in STRUCTURAL_WALLS:
                        aper.update((2 * x, 2 * x + 1))
                if not aper:
                    continue
                # Enemies only: a LAMP is a collectible, harmless to touch.
                rows_per_band = max(1, 12 // max(1, len(r2)))
                # SIDE links: the player keeps his Y through a horizontal link,
                # so a side-aperture band with an enemy on that edge column is
                # the same instant kill (guard: the live stage has none).
                west_nbr = (int(room["room_x"]) - 1, int(room["room_y"])) in pos
                east_nbr = (int(room["room_x"]) + 1, int(room["room_y"])) in pos
                side_bands = {b for b in range(1, len(r2) - 1)
                              if r2[b][0] not in STRUCTURAL_WALLS}
                for obj in (room.get("enemies") or []):
                    if obj.get("type") in (6, 14):
                        continue          # a key / power cell is a pickup, not a hazard
                    band = int(float(obj.get("y", 0))) // rows_per_band
                    col = int(round(float(obj.get("x", 0))))
                    # band 0 is the vertical arrival; from band 1 on he lands
                    # and can react — unless it is a SIDE edge cell.
                    if band == 0:
                        bad = any(abs(col - c) <= 1 for c in aper)
                    else:
                        bad = band in side_bands and (
                            (west_nbr and col <= 1) or (east_nbr and col >= 18))
                    if bad:
                        print(f"FAIL: level {level_n} room {room['room_id']} "
                              f"puts an enemy on arrival column {col} "
                              f"(band {band}; vertical aperture {sorted(aper)}, "
                              f"side bands {sorted(side_bands)}) — the player "
                              "enters there and dies on contact")
                        return 1

            # Connectivity + gate alignment (user reports 2026-10-21).
            for room in rooms:
                rrows = rows[room["room_id"]]
                if not entries_connected(rrows):
                    print(f"FAIL: level {level_n} room {room['room_id']} "
                          "does not connect its carved entries — a band-1 "
                          f"wall is off the corridor {rrows}")
                    return 1
                # A locked DOOR is a sideways DOORWAY (2026-11-13; the old vertical-corridor
                # gate could not be built with an M1 strip): band 1 is air at its column,
                # every other band is wall there, and the room has a side neighbour.
                for patch in room.get("asym_patches") or []:
                    if len(patch) < 3 or patch[2] != 9:
                        continue
                    col = int(patch[1])
                    if level_n < 15:
                        print(f"FAIL: level {level_n} room {room['room_id']} has a locked "
                              "door before level 15")
                        return 1
                    if int(patch[3] if len(patch) > 3 else 0) != 1:
                        print(f"FAIL: level {level_n} room {room['room_id']} door is not "
                              "an M1 (left) strip")
                        return 1
                    if rrows[1][col] != "." or any(rrows[b][col] == "."
                                                   for b in range(len(rrows)) if b != 1):
                        print(f"FAIL: level {level_n} room {room['room_id']} door at cell "
                              f"{col} is not a doorway (band 1 open, other bands wall): {rrows}")
                        return 1
                    west = (int(room["room_x"]) - 1, int(room["room_y"])) in pos
                    east = (int(room["room_x"]) + 1, int(room["room_y"])) in pos
                    if not (west or east):
                        print(f"FAIL: level {level_n} room {room['room_id']} door has no "
                              "side neighbour: it gates nothing")
                        return 1

            # Objects: the editor caps (2 per room, 1 per tile row).
            for room in rooms:
                enemies = room.get("enemies") or []
                lamps = room.get("lamps") or []
                miner = 1 if level["miner_room"] == room["room_id"] else 0
                if len(enemies) + len(lamps) + miner > MAX_OBJECTS:
                    print(f"FAIL: level {level_n} room {room['room_id']}: "
                          f"{len(enemies)} enemies + {len(lamps)} lamps + "
                          f"{miner} miner > {MAX_OBJECTS}")
                    return 1
                used_rows = [int(e["y"]) for e in enemies]
                used_rows += [int(lamp["y"]) for lamp in lamps]
                if miner:
                    used_rows.append(int(level["miner_y"]))
                if len(used_rows) != len(set(used_rows)):
                    print(f"FAIL: level {level_n} room {room['room_id']}: "
                          f"two elements on one row {used_rows}")
                    return 1
                band_rows = rows[room["room_id"]]
                # y is in 12-px display rows: a band spans 12/height of them
                units = 12 // len(band_rows)
                for enemy in enemies:
                    if not (0 <= float(enemy["x"]) <= 39
                            and 0 <= float(enemy["y"]) <= 12 - 1):
                        print(f"FAIL: level {level_n} room "
                              f"{room['room_id']}: enemy at "
                              f"({enemy['x']}, {enemy['y']})")
                        return 1
                # Placement: air cells only (snake = wall patroller).
                for enemy in enemies:
                    cell = int(float(enemy["x"])) // 2
                    if int(enemy["type"]) == 15:
                        # an extra miner stands anywhere in a cell run: every
                        # 8 px cell his sprite covers must be air (the
                        # converter's seat rule checks the same)
                        xpx = int(float(enemy["x"])) * 4   # visible left edge
                        cell = min(19, xpx // 8)
                        if (min(19, (xpx + 7) // 8)) != cell:
                            other = min(19, (xpx + 7) // 8)
                            other = other if other < 10 else 19 - other
                            if band_rows[int(float(enemy["y"])) // units][other] != ".":
                                print(f"FAIL: level {level_n} room "
                                      f"{room['room_id']}: extra miner overlaps "
                                      f"a wall cell {other}")
                                return 1
                    if cell >= 10:                   # right chamber = the mirror
                        cell = 19 - cell
                    band = int(float(enemy["y"])) // units
                    here = band_rows[band][cell]
                    if int(enemy["type"]) == 2:      # SNAKE lives in the wall
                        d = -1 if int(enemy.get("dir", 1)) < 0 else 1
                        face = cell + d
                        face_ch = (band_rows[band][face]
                                   if 0 <= face < 10 else ".")
                        if here != "." and face_ch != ".":
                            print(f"FAIL: level {level_n} room "
                                  f"{room['room_id']}: snake at cell {cell} "
                                  f"has walls on BOTH sides (faces {d:+d})")
                            return 1
                    elif here != ".":
                        print(f"FAIL: level {level_n} room {room['room_id']}: "
                              f"enemy type {enemy['type']} at cell {cell}/"
                              f"band {band} is inside a wall ({here!r})")
                        return 1
                    # an 8 px sprite on an ODD 4 px column straddles two cells
                    # (user 2026-10-28, level 14 room 8: a bat half in the wall)
                    if int(enemy["type"]) not in (2, 7, 6, 15) \
                            and int(round(float(enemy["x"]))) % 2:
                        print(f"FAIL: level {level_n} room {room['room_id']}: "
                              f"enemy type {enemy['type']} on odd column "
                              f"{enemy['x']} straddles two cells")
                        return 1
                    # BAT row (user 2026-11-06, level 20 room 11): never the LAST row of
                    # its band - there it sits on the floor, under the player's beam,
                    # and nobody can shoot it. And never on a vertical opening (level 17
                    # room 4: the bat sat in the floor gap the player enters through).
                    if int(enemy["type"]) == 1:
                        brow = int(float(enemy["y"])) % units
                        if brow == units - 1 and units > 1:
                            print(f"FAIL: level {level_n} room {room['room_id']}: bat at "
                                  f"y={enemy['y']} sits on its band's floor (row "
                                  f"{brow + 1}/{units}) - the beam cannot hit it")
                            return 1
                        gaps = []
                        for grow in (0, len(band_rows) - 1):
                            air = [c for c in range(10) if band_rows[grow][c] == "."]
                            if len(air) <= 4:
                                gaps += air
                        if any(abs(g - cell) <= 1 for g in gaps):
                            print(f"FAIL: level {level_n} room {room['room_id']}: bat at "
                                  f"cell {cell} is on/next to an exit gap {sorted(set(gaps))}")
                            return 1
                    # a spider needs a wall-free sweep up OR down (level 20 room 3)
                    if int(enemy["type"]) == 0 and not C.spider_sweep_free(
                            float(enemy["y"]), band_rows, int(round(float(enemy["x"])))):
                        print(f"FAIL: level {level_n} room {room['room_id']}: spider at "
                              f"x={enemy['x']} y={enemy['y']} has rock above AND below "
                              "(its sweep runs through a wall)")
                        return 1
                    # a spider sweeps 24 px (right = down first, left = up
                    # first): near the cave edge the direction must point
                    # inward so the 15-row sprite never leaves the 144 px cave
                    if int(enemy["type"]) == 0:
                        top = int(round(float(enemy["y"]) * 12))
                        d = int(enemy.get("dir", 1))
                        forced = C.spider_forced_dir(
                            float(enemy["y"]), band_rows,
                            int(round(float(enemy["x"]))))
                        if forced and (d >= 0) != (forced > 0):
                            print(f"FAIL: level {level_n} room "
                                  f"{room['room_id']}: spider at y="
                                  f"{enemy['y']} ({top} px) faces dir {d} and "
                                  "its sweep leaves the screen")
                            return 1
                    if int(enemy["type"]) == 7:        # raft (user 2026-10-28)
                        rcell = int(float(enemy["x"])) // 2
                        shafts = [c for c in range(1, len(band_rows[0]))
                                  if all(r[c] == "." for r in band_rows)]
                        above = [c for c in range(1, len(band_rows[0]))
                                 if band_rows[-1][c] == "."
                                 and band_rows[-2][c] == "."]
                        want = (shafts or above or [rcell])[0]
                        if int(round(float(enemy["y"]) * 12)) != 131 \
                                or band_rows[-1][rcell] != "." \
                                or rcell != want:
                            print(f"FAIL: level {level_n} room "
                                  f"{room['room_id']}: raft at x={enemy['x']} "
                                  f"y={enemy['y']} must float on the water "
                                  f"surface (y px 131) under the drop shaft "
                                  f"(cell {want})")
                            return 1
                    if int(enemy["type"]) == 4:        # moth: first leg
                        forced = C.moth_forced_dir(
                            float(enemy["y"]), band_rows,
                            int(round(float(enemy["x"]))))
                        d = int(enemy.get("dir", 1))
                        if forced and (d >= 0) != (forced > 0):
                            print(f"FAIL: level {level_n} room "
                                  f"{room['room_id']}: moth at x={enemy['x']} "
                                  f"faces dir {d} into a wall / the screen edge")
                            return 1
                for lamp in room.get("lamps") or []:
                    cell = int(float(lamp["x"])) // 2
                    band = int(float(lamp["y"])) // units
                    if band_rows[band][cell] != ".":
                        print(f"FAIL: level {level_n} room {room['room_id']}: "
                              f"lamp at cell {cell}/band {band} is inside a "
                              "wall")
                        return 1
                    left = band_rows[band][cell - 1] if cell > 0 else "."
                    right = (band_rows[band][cell + 1]
                             if cell < 9 else ".")
                    if left == "." and right == ".":
                        print(f"FAIL: level {level_n} room {room['room_id']}: "
                              f"lamp at cell {cell}/band {band} floats in a "
                              "gap with no wall beside it")
                        return 1
                # User rules 2026-11-10 (level 3 room 2: a bat inside the miner's
                # niche, a hot band that was a plain red tunnel):
                #  (a) an enemy / lamp stands on air the player can REACH from the
                #      room's openings (no object in a sealed hole);
                #  (b) a vertical through room (ceiling AND floor opening, no side
                #      exit, no feature cells) never has all four bands the same
                #      width and never the same ceiling / floor width;
                #  (c) its hot band (when hot) is a BARRIER: the open cells of the
                #      hot band differ from the ceiling's and from the floor's.
                nb = len(band_rows)
                seen = set()
                stack = [(0, c) for c in range(10) if band_rows[0][c] == "."]
                stack += [(nb - 1, c) for c in range(10) if band_rows[nb - 1][c] == "."]
                stack += [(b, 0) for b in range(nb) if band_rows[b][0] == "."]
                seen.update(stack)
                while stack:
                    by, bx = stack.pop()
                    for dy, dx in ((1, 0), (-1, 0), (0, 1), (0, -1)):
                        ny, nx = by + dy, bx + dx
                        if 0 <= ny < nb and 0 <= nx < 10 and (ny, nx) not in seen \
                                and band_rows[ny][nx] == ".":
                            seen.add((ny, nx))
                            stack.append((ny, nx))
                for enemy in enemies:
                    if int(enemy["type"]) in (2, 7, 6, 15):
                        continue
                    ecell = int(float(enemy["x"])) // 2
                    ecell = ecell if ecell < 10 else 19 - ecell
                    eband = int(float(enemy["y"])) // units
                    if band_rows[eband][ecell] == "." and (eband, ecell) not in seen:
                        print(f"FAIL: level {level_n} room {room['room_id']}: enemy "
                              f"type {enemy['type']} at cell {ecell}/band {eband} "
                              "sits in sealed air the player never reaches")
                        return 1
                for lamp in lamps:
                    lcell = int(float(lamp["x"])) // 2
                    lcell = lcell if lcell < 10 else 19 - lcell
                    lband = int(float(lamp["y"])) // units
                    if band_rows[lband][lcell] == "." and (lband, lcell) not in seen:
                        print(f"FAIL: level {level_n} room {room['room_id']}: lamp "
                              f"at cell {lcell}/band {lband} is in sealed air")
                        return 1
                # (d) PASSABLE (user report 2026-11-10, level 14 room 9: a channel room
                #     whose side entry was sealed - the old connectivity guard counted
                #     the entry cell as its own exit). On the 20-column mirrored map,
                #     every live side of a room with >= 2 live sides must reach another
                #     live side. Gated cells (phase / crunch) count as open.
                # (e0) HOT = NO SIDE EXIT (user 2026-11-16). The side aisle and the corridor span
                #      are cut through band 1, which erased the hot walls of 120 of the 130 hot
                #      rooms (a HotSplit kept 1.0 of its 7 hot cells, 23 rooms none). A hot room
                #      (not the channel, whose hot ceiling is its own design) has no neighbour to
                #      its left or right and keeps its barrier: >= 5 hot cells in band 1.
                _model = shapes[room["model_id"]]
                if int(_model.get("mid_band_type", 0)) == 1 and "Channel" not in _model.get("name", ""):
                    _gx, _gy = int(room["room_x"]), int(room["room_y"])
                    if (_gx - 1, _gy) in pos or (_gx + 1, _gy) in pos:
                        print(f"FAIL: level {level_n} room {room['room_id'] + 1} is a hot room "
                              "with a side exit (a hot room has none)")
                        return 1
                    _hot = sum(1 for _c in range(10) if band_rows[1][_c] != ".")
                    if _hot < 5:
                        print(f"FAIL: level {level_n} room {room['room_id'] + 1} is a hot room "
                              f"with only {_hot} hot cells in band 1 (its barrier was cut away)")
                        return 1
                # (e) HOT RUN-OUT (user 2026-11-10, level 14 room 9): a hot band entered
                #     from a side needs 2 open cells before its first wall, or the
                #     inertia carries the player into it.
                if int(shapes[room["model_id"]].get("mid_band_type", 0)) == 1 and nb >= 2:
                    gx0, gy0 = int(room["room_x"]), int(room["room_y"])
                    hot_row = band_rows[1]
                    for dx_, cols in ((-1, (0, 1)), (1, (0, 1))):
                        if (gx0 + dx_, gy0) in pos and hot_row[cols[0]] == ".":
                            if hot_row[cols[1]] != ".":
                                print(f"FAIL: level {level_n} room {room['room_id']}: "
                                      "hot wall right at the side entry (needs 2 open "
                                      "cells to stop)")
                                return 1
                # (f) RAFT RUN-OUT (user 2026-11-10): leaving the raft at the water's edge
                #     the player flies up from the first water column; the hot row above
                #     needs TWO open columns there (cells w0 and w0+1), or he hits it.
                if (room.get("bottom_band") and nb >= 3
                        and int(shapes[room["model_id"]].get("mid_band_type", 0)) == 1):
                    last_row = band_rows[-1]
                    w0 = next((c for c in range(10) if last_row[c] == "."), None)
                    hot_row = band_rows[1]
                    if w0 is not None and hot_row[0] == "." \
                            and any(r.get("type") == 7 for r in room.get("enemies") or []):
                        need = w0 + 2
                        if any(hot_row[c] != "." for c in range(need)):
                            print(f"FAIL: level {level_n} room {room['room_id']}: the raft's "
                                  f"edge column {w0} has less than 2 free columns under "
                                  "the hot wall")
                            return 1
                def passable(ch):
                    return ch not in STRUCTURAL_WALLS
                gx, gy = int(room["room_x"]), int(room["room_y"])
                sides = {}
                if (gx - 1, gy) in pos:
                    sides["W"] = {(b, 0) for b in (1, 2) if b < nb}
                if (gx + 1, gy) in pos:
                    sides["E"] = {(b, 19) for b in (1, 2) if b < nb}
                if (gx, gy - 1) in pos:
                    sides["N"] = {(0, c) for c in range(20)}
                if (gx, gy + 1) in pos:
                    sides["S"] = {(nb - 1, c) for c in range(20)}
                def cell_ok(b, f):
                    return passable(band_rows[b][f if f < 10 else 19 - f])
                if len(sides) >= 2:
                    for sname, cells in sides.items():
                        starts = [c for c in cells if cell_ok(*c)]
                        if not starts:
                            continue
                        seen2 = set(starts)
                        st2 = list(starts)
                        while st2:
                            by, bx = st2.pop()
                            for dy, dx in ((1, 0), (-1, 0), (0, 1), (0, -1)):
                                ny, nx = by + dy, bx + dx
                                if 0 <= ny < nb and 0 <= nx < 20 \
                                        and (ny, nx) not in seen2 and cell_ok(ny, nx):
                                    seen2.add((ny, nx))
                                    st2.append((ny, nx))
                        others = set()
                        for o, ocells in sides.items():
                            if o != sname:
                                others |= {c for c in ocells if cell_ok(*c)}
                        if others and not (seen2 & others):
                            print(f"FAIL: level {level_n} room {room['room_id']}: "
                                  f"the {sname} entry reaches no other exit "
                                  f"{sorted(sides)} - the room cannot be crossed")
                            return 1
                top_air = {c for c in range(1, 10) if band_rows[0][c] == "."}
                bot_air = {c for c in range(1, 10) if band_rows[-1][c] == "."}
                if (nb == 4 and top_air and bot_air and band_rows[1][0] != "."
                        and band_rows[2][0] != "."
                        and not room.get("feature_cells")
                        and not room.get("bottom_band")
                        and not any(p[0] == 1 and len(p) > 2 and p[2] == 5
                                    for p in (room.get("asym_patches") or []))
                        and room["room_id"] != 0):
                    widths = [sum(1 for c in range(1, 10) if band_rows[b][c] == ".")
                              for b in range(4)]
                    if len(set(widths)) == 1:
                        print(f"FAIL: level {level_n} room {room['room_id']}: "
                              f"vertical room with four equal band widths {widths}")
                        return 1
                    if len(top_air) == len(bot_air):
                        print(f"FAIL: level {level_n} room {room['room_id']}: "
                              f"ceiling gap {sorted(top_air)} and floor gap "
                              f"{sorted(bot_air)} have the same width")
                        return 1
                    if shapes[room["model_id"]].get("mid_band_type"):
                        hot_air = {c for c in range(1, 10)
                                   if band_rows[1][c] == "."}
                        if hot_air == top_air or hot_air == bot_air:
                            print(f"FAIL: level {level_n} room {room['room_id']}: "
                                  f"hot band gap {sorted(hot_air)} is just the "
                                  "ceiling/floor tunnel painted red")
                            return 1
                # Async is one of three generated specials, all row 1:
                # LOCKED_DOOR (gate), PHASE (blinking gate), HCRUNCH (10-cell
                # prefix). A hcrunch room must be object-free (convert rule).
                patches = room.get("asym_patches") or []
                if len(patches) > 2:
                    print(f"FAIL: level {level_n} room {room['room_id']} "
                          f"has {len(patches)} patches (convert cap 2)")
                    return 1
                # A DEAD-SIDE PLUG (user rule 2026-10-24) is the one legal
                # row-2 patch: the reflected H aperture spans bands 1 AND 2, so
                # the plug for a side with no room needs one patch per band, at
                # the same column and side as its row-1 partner.
                plug_cols = {(p[1], p[3] if len(p) > 3 else 0)
                             for p in patches if p[0] == 1}
                for patch in patches:
                    is_plug = (patch[0] == 2
                               and (patch[1],
                                    patch[3] if len(patch) > 3 else 0)
                               in plug_cols)
                    if (len(patch) < 3 or (patch[0] != 1 and not is_plug)
                            or patch[2] not in (1, 9)):
                        print(f"FAIL: level {level_n} room {room['room_id']} "
                              f"has unexpected async {patch} (only a row-1 "
                                  "solid block, LOCKED_DOOR or a dead-side "
                                  "plug on rows 1-2)")
                        return 1
                feats = room.get("feature_cells") or []
                kinds = {c[2] for c in feats}
                if len(kinds) > 1:
                    print(f"FAIL: level {level_n} room {room['room_id']} "
                          f"mixes feature kinds {sorted(kinds)}")
                    return 1
                for cell in feats:
                    if len(cell) != 3 or cell[0] not in ((1, 2) if cell[2] == 12 else (1,)):
                        print(f"FAIL: level {level_n} room {room['room_id']} "
                              f"feature {cell} is not on row 1 (hcrunch: 1 or 2)")
                        return 1
                if 12 in kinds:
                    objs = (len(room.get("enemies") or [])
                            + len(room.get("lamps") or []))
                    if objs:
                        print(f"FAIL: level {level_n} hcrunch room "
                              f"{room['room_id']} has {objs} objects")
                        return 1

        if referenced != set(shapes):
            print(f"FAIL: models {sorted(set(shapes) - referenced)} are never "
                  "referenced (the converter would not emit them)")
            return 1

        # --- feature progression (2026-10-20: HERO-style variety) ----------
        # Every level must add/keep challenges: hot bands from 5, a water goal
        # from 4 (raft, then tentacle from 7), a keyed gate from 6, two-object
        # rooms from 9. A gate room is limited to ONE non-key enemy (convert).
        short_levels: list[int] = []
        for level_n, level in enumerate(levels, start=1):
            rooms = level["rooms"]
            hot = water = doors = keys = tents = rafts = two_obj = 0
            phases = hcrunches = blocks = two_blocks = 0
            for room in rooms:
                model = shapes[room["model_id"]]
                if model.get("mid_band_type"):
                    hot += 1
                if room.get("bottom_band"):
                    water += 1
                feats = {c[2] for c in room.get("feature_cells") or []}
                phases += 10 in feats
                hcrunches += 12 in feats
                door_patches = [p for p in room.get("asym_patches") or []
                                if len(p) >= 3 and p[2] == 9]
                block_patches = [p for p in room.get("asym_patches") or []
                                 if len(p) >= 3 and p[2] == 1]
                doors += bool(door_patches)
                if door_patches or 10 in feats:
                    # Gate/phase = band 1: no enemy in band 1 itself, and the
                    # generator keeps band 2 empty too (user 2026-10-26).
                    for e in room.get("enemies") or []:
                        if e.get("type") in (6, 14):
                            continue
                        band = int(e.get("y")) * len(rows[room["room_id"]]) // 12
                        if band in (1, 2):
                            print(f"FAIL: level {level_n} room "
                                  f"{room['room_id']} gate/phase room has an "
                                  f"enemy in band {band}")
                            return 1
                # One object per COLUMN, whatever the band (user 2026-10-26).
                cols = [round(e.get("x")) for e in room.get("enemies") or []]
                cols += [round(x.get("x")) for x in room.get("lamps") or []]
                if len(set(cols)) != len(cols):
                    print(f"FAIL: level {level_n} room {room['room_id']} "
                          f"has two objects on one column {sorted(cols)}")
                    return 1
                blocks += bool(block_patches)
                two_blocks += len(block_patches) >= 2
                if door_patches:
                    objs = (len(room.get("enemies") or [])
                            + len(room.get("lamps") or []))
                    if objs > 1:
                        print(f"FAIL: level {level_n} door room has {objs} objects")
                        return 1
                for e in room.get("enemies") or []:
                    kind = e.get("type")
                    keys += kind == 6
                    tents += kind == 3
                    rafts += kind == 7
                objs = (len(room.get("enemies") or [])
                        + len(room.get("lamps") or []))
                two_obj += objs >= 2
            # --- power cells (2026-10-26): the timer is 120 s; the estimated
            # stretch between refills must stay inside the budget, cells live in
            # rooms that differ mod 4 (the kernel latches bit room&3), never in
            # the start/goal room, door rooms or hcrunch rooms.
            seg = SR.route_segments(level, shapes)
            if seg is None:
                print(f"FAIL: level {level_n} has no route (route_segments)")
                return 1
            if seg[1] > SR.CELL_BUDGET:
                print(f"FAIL: level {level_n}: {seg[1] / 60:.0f} s between "
                      f"refills (> {SR.CELL_BUDGET // 60} s) - needs a power "
                      "cell on its route")
                return 1
            cell_rooms = [i for i, r in enumerate(rooms)
                          if any(e.get("type") == 14 and float(e.get("dir", 0)) >= 0   # dir -1 = a bomb pack: no latch bit
                                 for e in r.get("enemies") or [])]
            if len({i & 3 for i in cell_rooms}) != len(cell_rooms):
                print(f"FAIL: level {level_n}: power cells in rooms "
                      f"{cell_rooms} share a taken-bit (room index mod 4)")
                return 1
            for i in cell_rooms:
                r = rooms[i]
                kinds = {c[2] for c in r.get("feature_cells") or []}
                doors = [p for p in r.get("asym_patches") or []
                         if len(p) >= 3 and p[2] == 9]
                if (i in (level["start_room"], level["miner_room"])
                        or 12 in kinds or doors):
                    print(f"FAIL: level {level_n} room {i}: a power cell in a "
                          "start/goal/hcrunch/door room")
                    return 1
            # --- extra miners (2026-10-26): ramp 1/2/3 miners = 0/1/2 extras at
            # levels 1-6 / 7-13 / 14-20 (the generator places fewer only when no
            # room can host one); rooms of different parity, never in the
            # start/goal/door/hcrunch/phase rooms, at most one per room.
            extra_rooms = [i for i, r in enumerate(rooms)
                           if any(e.get("type") == 15
                                  for e in r.get("enemies") or [])]
            ramp = 0 if level_n < 7 else (1 if level_n < 14 else 2)
            if len(extra_rooms) > ramp:
                print(f"FAIL: level {level_n}: {len(extra_rooms)} extra miner(s), "
                      f"the ramp allows {ramp}")
                return 1
            if len(extra_rooms) < ramp:
                short_levels.append(level_n)
            if level_n == len(levels) and len(short_levels) > 4:
                print(f"FAIL: levels {short_levels} carry fewer extra miners than "
                      "the ramp (no host room); at most 4 levels may fall short")
                return 1
            if len({i & 1 for i in extra_rooms}) != len(extra_rooms):
                print(f"FAIL: level {level_n}: extra miners in rooms {extra_rooms} "
                      "share a parity (one rescued-bit each)")
                return 1
            for i in extra_rooms:
                r = rooms[i]
                n15 = sum(1 for e in r.get("enemies") or [] if e.get("type") == 15)
                kinds = {c[2] for c in r.get("feature_cells") or []}
                doors = [p for p in r.get("asym_patches") or []
                         if len(p) >= 3 and p[2] == 9]
                if (n15 != 1 or i in (level["start_room"], level["miner_room"])
                        or kinds or doors):
                    print(f"FAIL: level {level_n} room {i}: bad extra-miner host "
                          "(start/goal/door/feature room or two in one room)")
                    return 1
            if level_n <= 6 and cell_rooms:
                print(f"FAIL: level {level_n}: short level carries a power cell")
                return 1
            if level_n >= 5 and hot == 0:
                print(f"FAIL: level {level_n} has no hot room")
                return 1
            # user rule 2026-11-10: hot walls only from level 5
            if level_n < 5 and hot:
                print(f"FAIL: level {level_n} has {hot} hot room(s) below level 5")
                return 1
            if level_n >= 4 and (water < 1
                                 or not rooms[-1].get("bottom_band")):
                print(f"FAIL: level {level_n} last room is not a water goal "
                      f"(water={water})")
                return 1
            # The water goal carries the TENTACLE guard, never a RAFT (user
            # rule 2026-10-24: with a jetpack an open-water goal is always
            # flyable, so a ferry there is decoration — the raft only earns its
            # slot in a CHANNEL room, where the hot ceiling forces a low
            # crossing).
            goal_hazards = [e.get("type") for e in rooms[-1].get("enemies") or []
                            if e.get("type") in (3, 7)]
            if level_n >= 4 and 7 in goal_hazards:
                print(f"FAIL: level {level_n} water goal has a RAFT — the "
                      "ferry is useless in open water (flyable with the jet)")
                return 1
            if level_n >= 4 and len(goal_hazards) > 1:
                print(f"FAIL: level {level_n} water goal has several guards "
                      f"({goal_hazards})")
                return 1
            # Locked doors + the key start at level 15 (user 2026-11-13), at least one
            # door and exactly one key per level from there; before it neither exists.
            if level_n < 15 and any(
                    (len(p) >= 3 and p[2] == 9) for rm in rooms
                    for p in rm.get("asym_patches") or []) or (level_n < 15 and keys):
                print(f"FAIL: level {level_n} has locked doors/keys before level 15")
                return 1
            if level_n >= 15:
                door_total = sum(1 for rm in rooms for p in rm.get("asym_patches") or []
                                 if len(p) >= 3 and p[2] == 9)
                key_total = sum(1 for rm in rooms for e in rm.get("enemies") or []
                                if e.get("type") == 6)
                if not door_total or key_total != 1:
                    print(f"FAIL: level {level_n} needs >= 1 locked door and exactly one "
                          f"key (doors={door_total}, keys={key_total})")
                    return 1
                cells_total = sum(1 for rm in rooms for e in rm.get("enemies") or [] if e.get("type") == 14 and float(e.get("dir", 0)) >= 0)
                if level_n >= 21 and (door_total < 2 or cells_total < 2):
                    print(f"FAIL: level {level_n}: the extra levels need >= 2 doors and >= 2 power cells "
                          f"(doors={door_total}, cells={cells_total}; user 2026-11-13)")
                    return 1
                bad = key_before_door_problem(level, shapes, level_n)
                if bad:
                    print(f"FAIL: level {level_n}: {bad}")
                    return 1
            if level_n >= 7 and tents == 0:
                print(f"FAIL: level {level_n} has no tentacle")
                return 1
            if level_n >= 5 and two_obj == 0:
                print(f"FAIL: level {level_n} has no two-object room")
                return 1
            # 2026-10-21 rules: clean spawn room; hot rooms carry no object in
            # the hot middle band (bands 0/2 only).
            start_room = rooms[0]
            if start_room.get("enemies") or start_room.get("lamps"):
                print(f"FAIL: level {level_n} start room has objects")
                return 1
            for room in rooms:
                if not shapes[room["model_id"]].get("mid_band_type"):
                    continue
                ys = [e.get("y") for e in room.get("enemies") or []]
                ys += [x.get("y") for x in room.get("lamps") or []]
                _u = 12 // len(rows[room["room_id"]])
                if any(int(float(y)) // _u == 1 for y in ys):
                    print(f"FAIL: level {level_n} room {room['room_id']} has "
                          "an object in a HOT middle band")
                    return 1
            if level_n >= 6 and phases == 0:
                print(f"FAIL: level {level_n} has no phase wall")
                return 1
            # A crunch room's band 1 is one solid feature prefix, so it cannot
            # also carry a side link (the link would be a feature cell, not
            # air). The maze decides the geometry, so a crunch band is required
            # only when the level actually HAS a legal host room: a vertical
            # passage and no side opening.
            # The crunch sweeps band 1 from pair 1 (pair 0 stays open so a
            # crunch room can carry a side link), so ANY room with a vertical
            # passage can host it.
            # (levels 21+ use the 7x7 maze: a room first entered from the side never hosts a crunch (user
            # 2026-10-28), a rule this host test does not model; the per-level demand is for levels 14-20)
            if 14 <= level_n <= 20 and hcrunches == 0:
                host = False
                for (hx, hy), hrid in pos.items():
                    if hrid == 0 or hrid == level.get("miner_room"):
                        continue
                    # 2026-10-25: a crunch needs a gap above AND under, so a
                    # host has a room on both sides, and the one under it is
                    # neither the water goal nor a channel (it takes a widened
                    # ceiling).
                    if (hx, hy - 1) in pos and (hx, hy + 1) in pos:
                        under = pos[(hx, hy + 1)]
                        if (under != level.get("miner_room")
                                and "Channel" not in shapes[
                                    level["rooms"][under]["model_id"]]["name"]
                                and "Channel" not in shapes[
                                    level["rooms"][hrid]["model_id"]]["name"]):
                            host = True
                            break
                if host:
                    print(f"FAIL: level {level_n} has a crunch host room but "
                          "no hcrunch band")
                    return 1
            if level_n >= 7 and blocks == 0:
                print(f"FAIL: level {level_n} has no async block room")
                return 1
            # Two-block async rooms are opportunistic: a pair needs BOTH
            # mirrored columns to satisfy the M1 wall-hide envelope, which many
            # shapes cannot offer. A single block per level is required; the
            # pair is a bonus when the shape allows it.
            if level_n >= 7 and blocks == 0:
                print(f"FAIL: level {level_n} has no async block room")
                return 1
            if level_n >= 11:
                # HERO-style crossing: hot ceiling + open water + raft.
                channels = [r for r in rooms
                            if shapes[r["model_id"]].get("mid_band_type")
                            and r.get("bottom_band")
                            and any(e.get("type") == 7
                                    for e in r.get("enemies") or [])]
                if not channels:
                    print(f"FAIL: level {level_n} has no water channel "
                          "(hot ceiling + raft)")
                    return 1

        # --- no two levels may be the same playable content ---------------
        # (user report 2026-10-20: levels 1 and 2 were identical — both are
        # 2-room levels, so the start enemy type/cell and the snake's patrol
        # direction now vary per level).
        sigs = []
        for level in levels:
            sig = []
            for room in level["rooms"]:
                sig.append((
                    room["model_id"],
                    tuple(sorted((e.get("type"), e.get("x"), e.get("y"))
                                 for e in room.get("enemies") or [])),
                    tuple(sorted((l.get("x"), l.get("y"))
                                 for l in room.get("lamps") or [])),
                    bool(room.get("bottom_band")),
                    tuple(tuple(p) for p in room.get("asym_patches") or []),
                    tuple(tuple(c) for c in room.get("feature_cells") or []),
                ))
            sigs.append(tuple(sig))
        if len(set(sigs)) != len(sigs):
            dup = [i + 1 for i in range(len(sigs))
                   if sigs.count(sigs[i]) > 1]
            print(f"FAIL: duplicate level content at levels {dup}")
            return 1
        if sigs[0] == sigs[1]:
            print("FAIL: levels 1 and 2 are identical")
            return 1

        # --- convert + capacity (the C7 windows) ---------------------------
        gen = tmp / "conv" / "generated"
        rooms_dir = tmp / "conv" / "rooms"
        gen.mkdir(parents=True)
        rooms_dir.mkdir(parents=True)
        r = subprocess.run([ER.PY, str(ROOT / "tools" / "convert_level.py"),
                            "--stage", str(stage_a), str(gen), str(rooms_dir)],
                           capture_output=True, text=True, timeout=300)
        if r.returncode != 0:
            print(f"FAIL: convert_level --stage failed:\n{r.stderr[-2000:]}")
            return 1
        tables_slack = extras_slack = shapes_slack = None
        for line in r.stdout.splitlines():
            if "level tables (bank2)" in line:
                tables_slack = int(re.search(r"slot slack (\d+)B", line).group(1))
            if "bank3 extras:" in line:
                extras_slack = int(re.search(r"slack (\d+)B", line).group(1))
            if "bank3 shapes:" in line:
                shapes_slack = int(re.search(r"slack (\d+)B", line).group(1))
        if tables_slack is None or extras_slack is None or shapes_slack is None:
            print(f"FAIL: no capacity report in the converter output:\n"
                  f"{r.stdout[-2000:]}")
            return 1
        if min(tables_slack, extras_slack, shapes_slack) < SLACK_FLOOR:
            print(f"FAIL: capacity — bank2 slack {tables_slack}B, bank3 "
                  f"extras slack {extras_slack}B, shapes slack "
                  f"{shapes_slack}B (floor {SLACK_FLOOR}B)")
            return 1
        index = (gen / "levels_index.asm").read_text()
        m = re.search(r"^LEVEL_COUNT = (\d+)$", index, re.M)
        if not m or int(m.group(1)) != LEVELS:
            print(f"FAIL: levels_index LEVEL_COUNT {m.group(1) if m else None}")
            return 1
        m = re.search(r"^LEVEL_SHAPE_COUNT = (\d+)$", index, re.M)
        if not m or int(m.group(1)) != len(models):
            print(f"FAIL: LEVEL_SHAPE_COUNT {m.group(1) if m else None} != "
                  f"{len(models)} models")
            return 1
        txts = list(rooms_dir.glob("level_*_room_*.txt"))
        if len(txts) != ROOMS:
            print(f"FAIL: {len(txts)} room .txt mirrors, want {ROOMS}")
            return 1

        print(f"test_generator: OK ({LEVELS} levels, {ROOMS} rooms, "
              f"{len(models)} shapes, byte-identical reruns, "
              f"bank2 slack {tables_slack}B, bank3 extras {extras_slack}B / "
              f"shapes {shapes_slack}B)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
