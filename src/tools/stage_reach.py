#!/usr/bin/env python3
"""Stage FINISHABILITY check - can the player reach the miner of every level?

User report 2026-10-25: "level 8 looks impossible to finish" (and 9, 15, 18 -
no route at all). The playfield is MIRRORED, so a room is two chambers (the
left half and its mirror) that only join where the centre seam is open across
a whole band. Exits keep the side: a westward move lands in the neighbour's
RIGHT chamber, an eastward one in its LEFT, and a vertical link keeps the
chamber. The per-room connectivity check only ever sees one half, so a level
whose rooms all wall the centre splits into parallel universes and the miner
is unreachable.

Model (kept in step with DataSerializer.cpp AnalyseReach - the generator runs
the same search and repairs a failing level; this is the independent guard):
  * 20-column full map, air = model cell 0 (hot/solid = wall); a 3-row model is
    padded with the open band 2 like convert_room.band_map();
  * a SOLID async patch (M1 left strip -> full col c, ball right strip ->
    full col 10+c) costs one bomb to cross; door/phase/crunch cells are gated
    at run time and count as passable;
  * vertical links need the same full column open on both sides, side links
    the same band (1 or 2) open on the edge column (0 <-> 19);
  * the drop-in is the START room, band 0, display col 8 (full col 4);
  * the water band counts as passable (channel rooms ferry on a raft);
  * a SPIDER (type 0) hangs at a fixed x and bobs 24 px down: every cell a
    colliding player can occupy (lit span [EX-13, EX+6] +-2 px, over the bands
    the bob sweeps) is a hazard the route must not need (user report
    2026-10-25: level 8 room 3, "the only way I can continue is dying by the
    enemy below the path"). Costed like a wall: a route through one is a
    failure.
Rule (user 2026-12-08, replaces the 2026-10-21 "one bomb, the start block" rule): the cheapest
route to the miner needs EXACTLY bombs_rule(level) = 1 + (level - 1) // 5 bombs (a layout that cannot hold
that many mandatory walls is listed in KNOWN_CAP with what it does hold). Every thin wall has solid
ground on both sides (3 outer columns, 2 centre columns, no hole). Items (extra miners, packs) may stand
past the mandatory walls: the player bombs them. The carry is 5 bombs; a route that asks for more
needs bomb packs (+2) in the bomb-free region.

  stage_reach.py [stage.json]        report; exit 1 on any failing level
"""
import heapq
import json
import sys

SOLID_WALL = 1


DANGER = 1000
BOMB_CARRY = 5                 # BOMBS_MAX: the player starts a level with 5
PACK_BOMBS = 2
# Levels whose layout cannot hold the rule's walls (DataSerializer.cpp, PlanGates: one wall per lobby side,
# lobbies only on side links): level -> the bombs the generator really places.
KNOWN_CAP = {31: 6}


def bombs_rule(level):
    return 1 + (level - 1) // 5


def bombs_expected(level):
    return KNOWN_CAP.get(level, bombs_rule(level))


def enemy_x_px(col):
    c4 = int(round(col)) * 4
    return c4 + (4 if c4 < 11 else 7)


def _grid(model, room, sides=(True, True)):
    """sides = (west room exists, east room exists): the EDGE plug strip (left M1 at
    col 0, right ball at col 9) on a side with no room behind it cannot be bombed
    (bank1 gate, 2026-10-26), so it is a WALL. Interior strips stay bombable."""
    w, t = model["width"], list(model["tiles"])
    h = len(t) // w
    rows = list(range(h))
    if h == 3:                       # band_map: [r0, r1, AIR, r2]
        rows = [0, 1, -1, 2]
    air = [[rows[b] < 0 or t[rows[b] * w + (f if f < 10 else 19 - f)] == 0
            for f in range(20)] for b in range(len(rows))]
    bomb = set()
    for p in room.get("asym_patches") or []:
        if len(p) < 3 or p[2] != SOLID_WALL:
            continue
        band = p[0] + (1 if h == 3 and p[0] >= 2 else 0)
        side = p[3] if len(p) > 3 else 0
        col = p[1] if side == 1 else 10 + p[1]
        edge = p[1] == (0 if side == 1 else 9)    # the dead-side PLUG cell
        if edge and not sides[0 if side == 1 else 1]:
            air[band][col] = False               # unbreakable: left needs the west
            continue                             # room, right the east room
        bomb.add((band, col))
    danger = set()
    nb = len(rows)
    for e in room.get("enemies") or []:
        if e.get("type") != 0:
            continue
        ex = enemy_x_px(e["x"])
        top = int(round(e["y"] * 12))
        up = 24 if int(e.get("dir", 1)) < 0 else 0   # dir left sweeps UP first
        b0 = max(0, min(nb - 1, (top - up) // 36))
        b1 = max(0, min(nb - 1, (top + 24 - up + 14) // 36))
        for b in range(b0, b1 + 1):
            for f in range(max(0, (ex - 15) // 8), min(19, (ex + 8) // 8) + 1):
                danger.add((b, f))
    return air, bomb, danger


def _free_reach(level, grids, at, opened=()):
    """Cells reachable with no bomb and no spider zone (every strip is a wall, except the `opened`
    (room, band, col) strips, which are already bombable and so passable)."""
    rooms = level["rooms"]
    s = min(max(level["start_room"], 0), len(rooms) - 1)
    sf = next((f for f in (4, 3, 5, 2, 6, 7, 8, 9) if grids[s][0][0][f]), 4)
    seen = {(s, 0, sf)}
    stack = [(s, 0, sf)]
    while stack:
        ri, b, f = stack.pop()
        air = grids[ri][0]
        r = rooms[ri]
        outs = [(ri, b + 1, f), (ri, b - 1, f), (ri, b, f + 1), (ri, b, f - 1)]
        if b == len(air) - 1 and (r["room_x"], r["room_y"] + 1) in at:
            outs.append((at[(r["room_x"], r["room_y"] + 1)], 0, f))
        if b == 0 and (r["room_x"], r["room_y"] - 1) in at:
            o = at[(r["room_x"], r["room_y"] - 1)]
            outs.append((o, len(grids[o][0]) - 1, f))
        if b in (1, 2):
            if f == 19 and (r["room_x"] + 1, r["room_y"]) in at:
                outs.append((at[(r["room_x"] + 1, r["room_y"])], b, 0))
            if f == 0 and (r["room_x"] - 1, r["room_y"]) in at:
                outs.append((at[(r["room_x"] - 1, r["room_y"])], b, 19))
        for nr, nb, nf in outs:
            ga, gb, gd = grids[nr]
            if not (0 <= nb < len(ga) and 0 <= nf < 20 and ga[nb][nf]):
                continue
            if ((nb, nf) in gb and (nr, nb, nf) not in opened) or (nb, nf) in gd or (nr, nb, nf) in seen:
                continue
            seen.add((nr, nb, nf))
            stack.append((nr, nb, nf))
    return seen


def _ground_both_sides(air, b, c):
    """User rule 2026-12-08: a thin wall at full column c (M1 strip c < 10, ball strip c >= 10) has
    ground in ITS OWN band on both sides: 3 columns on the outer side, 2 on the centre side."""
    out = -1 if c < 10 else 1
    if b + 1 >= len(air):
        return False

    def stand(f):
        return 0 <= f < 20 and air[b][f] and not air[b + 1][f]
    return (all(stand(c + out * d) for d in (1, 2, 3))
            and all(stand(c - out * d) for d in (1, 2)))


def level_grids(level, models, at=None):
    """-> (grids, dead_rooms). The blast window is centred 7 px LEFT of the player
    (BombX = RoomX, visible left = BombX - 7, +-2 display columns): a left (M1) strip at cell l
    is bombed from l+1 / l+2 (centre side) or from l-1 (outer side, playbot-verified in the ROM; the 3
    ground columns behind are the retreat); a right (ball) strip at full column F from F-1 / F-2 or F+1. The player stands in the strip's OWN
    band, on ground, in a cell reachable with every NOT-YET-bombable strip a wall: a strip behind
    another bombable strip is bombable too (fixpoint, as DataSerializer.cpp AnalyseReach).
    Strips nobody can bomb become WALLS and their rooms are reported."""
    rooms = level["rooms"]
    if at is None:
        at = {(r["room_x"], r["room_y"]): i for i, r in enumerate(rooms)}
    grids = [_grid(models[r["model_id"]], r,
                   ((r["room_x"] - 1, r["room_y"]) in at,
                    (r["room_x"] + 1, r["room_y"]) in at)) for r in rooms]
    strips = [(ri, b, c) for ri, (air, bomb, _d) in enumerate(grids) for (b, c) in sorted(bomb)]
    accepted = set()
    changed = True
    while changed:
        changed = False
        # bombable strips so far are OPEN: the flood passes through them
        for (ri, b, c) in accepted:
            grids[ri][0][b][c] = True
        seen = _free_reach(level, grids, at, accepted)
        for (ri, b, c) in strips:
            if (ri, b, c) in accepted:
                continue
            air = grids[ri][0]
            if not _ground_both_sides(air, b, c):
                continue
            for d in (-1, 1, 2):     # outer side: the adjacent column (ROM-verified), centre side 1-2
                f = c + d if c < 10 else c - d
                if 0 <= f < 20 and b + 1 < len(air) and air[b][f] and not air[b + 1][f] and (ri, b, f) in seen:
                    accepted.add((ri, b, c))
                    changed = True
                    break
    dead = []
    for (ri, b, c) in strips:
        if (ri, b, c) not in accepted:
            grids[ri][0][b][c] = False
            grids[ri][1].discard((b, c))
            dead.append(ri)
    for (ri, b, c) in accepted:
        grids[ri][0][b][c] = True
    return grids, sorted(set(dead))


def analyse(level, models):
    """-> (bombs or None, [rooms whose patch the cheapest route crosses],
    [rooms whose spider zone it crosses])."""
    rooms = level["rooms"]
    at = {(r["room_x"], r["room_y"]): i for i, r in enumerate(rooms)}
    grids, _dead = level_grids(level, models, at)
    s = min(max(level["start_room"], 0), len(rooms) - 1)
    goal = min(max(level["miner_room"], 0), len(rooms) - 1)
    sf = next((f for f in (4, 3, 5, 2, 6, 7, 8, 9) if grids[s][0][0][f]), 4)
    start = (s, 0, sf)
    best = {start: 0}
    parent = {}
    pq = [(0, start)]
    while pq:
        cost, node = heapq.heappop(pq)
        if best.get(node, 1 << 30) < cost:
            continue
        ri, b, f = node
        if ri == goal:
            crossed, hazard, cur = [], [], node
            while cur is not None:
                cr, cb, cf = cur
                if (cb, cf) in grids[cr][1]:
                    crossed.append(cr)
                if (cb, cf) in grids[cr][2]:
                    hazard.append(cr)
                cur = parent.get(cur)
            return cost % DANGER, crossed, hazard
        air = grids[ri][0]
        r = rooms[ri]
        outs = [(ri, b + 1, f), (ri, b - 1, f), (ri, b, f + 1), (ri, b, f - 1)]
        if b == len(air) - 1 and (r["room_x"], r["room_y"] + 1) in at:
            outs.append((at[(r["room_x"], r["room_y"] + 1)], 0, f))
        if b == 0 and (r["room_x"], r["room_y"] - 1) in at:
            o = at[(r["room_x"], r["room_y"] - 1)]
            outs.append((o, len(grids[o][0]) - 1, f))
        if b in (1, 2):
            if f == 19 and (r["room_x"] + 1, r["room_y"]) in at:
                outs.append((at[(r["room_x"] + 1, r["room_y"])], b, 0))
            if f == 0 and (r["room_x"] - 1, r["room_y"]) in at:
                outs.append((at[(r["room_x"] - 1, r["room_y"])], b, 19))
        for nr, nb, nf in outs:
            ga, gb, gd = grids[nr]
            if not (0 <= nb < len(ga) and 0 <= nf < 20 and ga[nb][nf]):
                continue
            c = (cost + (1 if (nb, nf) in gb else 0)
                 + (DANGER if (nb, nf) in gd else 0))
            nn = (nr, nb, nf)
            if best.get(nn, 1 << 30) > c:
                best[nn] = c
                parent[nn] = node
                heapq.heappush(pq, (c, nn))
    return None, [], []


# --- play-time model (power cells, 2026-10-26) --------------------------------
# The bar is 120 steps of 60 frames. Nothing here can play a level, so the model
# ESTIMATES: one full-map column = 8 px at 1 px/frame, one band ~30 frames, a
# human needs ~3x the ideal time plus ~4 s of look-around per room entered.
# Constants are kept in step with DataSerializer.cpp (kRoute*/kCell*): tune both.
ROUTE_HUMAN = 3
ROUTE_H = 8 * ROUTE_HUMAN
ROUTE_V = 30 * ROUTE_HUMAN
ROUTE_ROOM = 240
CELL_BUDGET = 90 * 60            # no stretch between refills may pass 90 s
BAR_FRAMES = 120 * 60
POWER_CELL = 14
CELLS_FORCED = True
EXTRA_MINER = 15


def extra_miner_nodes(level, models):
    """-> [(room, band, full col)] stand cells of the EXTRA miners (record type
    15): they stand on the floor band's top like the level's own miner."""
    out = []
    for i, r in enumerate(level["rooms"]):
        m = models[r["model_id"]]
        bands = len(m["tiles"]) // m["width"]
        bands = 4 if bands == 3 else bands
        for e in r.get("enemies") or []:
            if e.get("type") == EXTRA_MINER:
                vis = int(round(e["x"])) * 4          # visible left edge (px)
                band = min(bands - 1, int(round(e["y"] * 12)) // 36)
                out.append((i, band, min(19, (vis + 3) // 8)))
    return out


def reach_cells(level, models, max_bombs=0):
    """Every (room, band, col) reachable with at most `max_bombs` bombs and no spider zone."""
    rooms = level["rooms"]
    at = {(r["room_x"], r["room_y"]): i for i, r in enumerate(rooms)}
    grids, _dead = level_grids(level, models, at)
    s = min(max(level["start_room"], 0), len(rooms) - 1)
    sf = next((f for f in (4, 3, 5, 2, 6, 7, 8, 9) if grids[s][0][0][f]), 4)
    best = {(s, 0, sf): 0}
    pq = [(0, (s, 0, sf))]
    while pq:
        cost, node = heapq.heappop(pq)
        if best.get(node, 1 << 30) < cost:
            continue
        ri, b, f = node
        air = grids[ri][0]
        r = rooms[ri]
        outs = [(ri, b + 1, f), (ri, b - 1, f), (ri, b, f + 1), (ri, b, f - 1)]
        if b == len(air) - 1 and (r["room_x"], r["room_y"] + 1) in at:
            outs.append((at[(r["room_x"], r["room_y"] + 1)], 0, f))
        if b == 0 and (r["room_x"], r["room_y"] - 1) in at:
            o = at[(r["room_x"], r["room_y"] - 1)]
            outs.append((o, len(grids[o][0]) - 1, f))
        if b in (1, 2):
            if f == 19 and (r["room_x"] + 1, r["room_y"]) in at:
                outs.append((at[(r["room_x"] + 1, r["room_y"])], b, 0))
            if f == 0 and (r["room_x"] - 1, r["room_y"]) in at:
                outs.append((at[(r["room_x"] - 1, r["room_y"])], b, 19))
        for nr, nb, nf in outs:
            ga, gb, gd = grids[nr]
            if not (0 <= nb < len(ga) and 0 <= nf < 20 and ga[nb][nf]) or (nb, nf) in gd:
                continue
            c = cost + (1 if (nb, nf) in gb else 0)
            nn = (nr, nb, nf)
            if c <= max_bombs and best.get(nn, 1 << 30) > c:
                best[nn] = c
                heapq.heappush(pq, (c, nn))
    return set(best)


def route_segments(level, models):
    """-> (total_estimate, longest_stretch) in frames, or None when the level
    cannot be finished. The route must visit EVERY extra miner and then reach the
    level's own miner; it is the cheapest in ESTIMATED TIME where a power cell
    the route steps on resets the 'since last refill' clock (a cell is always
    worth taking). longest_stretch is the worst gap between refills on the best
    route; the generator guarantees longest_stretch <= CELL_BUDGET."""
    rooms = level["rooms"]
    at = {(r["room_x"], r["room_y"]): i for i, r in enumerate(rooms)}
    grids, _dead = level_grids(level, models, at)
    cells = {}
    for i, r in enumerate(rooms):
        h = len(grids[i][0])
        for e in r.get("enemies") or []:
            if e.get("type") == POWER_CELL and float(e.get("dir", 0)) >= 0:   # a pack (dir < 0) is bombs, not time
                f = int(round(e["x"])) // 2
                u = 12 // max(1, len(models[r["model_id"]]["tiles"])
                              // models[r["model_id"]]["width"])
                b = min(h - 1, int(e["y"]) // max(1, u))
                cells[(i, b, f)] = True
    extras = {n: k for k, n in enumerate(extra_miner_nodes(level, models))}
    full = (1 << len(extras)) - 1
    cell_ix = {c: k for k, c in enumerate(sorted(cells))}
    s = min(max(level["start_room"], 0), len(rooms) - 1)
    goal = min(max(level["miner_room"], 0), len(rooms) - 1)
    sf = next((f for f in (4, 3, 5, 2, 6, 7, 8, 9) if grids[s][0][0][f]), 4)
    # label-correcting search on (node, miners taken, cells used) -> (worst
    # stretch so far, current stretch, total). A power cell refills ONCE per
    # level (the kernel latches it), and taking one is optional (a player may
    # keep it for later), so stepping on an unused cell branches into "take"
    # and "leave". Minimise the worst stretch first (it is what the timer
    # cares about), then the current stretch, then the total.
    start = (s, 0, sf, 0, 0)
    # Pareto sets per node: a label (worst, stretch, total) is only dropped when
    # another one is <= in all three (a lower worst with a longer current
    # stretch can still lose later, e.g. a cell kept for the return pass).
    best = {start: {(0, 0, 0)}}
    stack = [(0, 0, 0, start)]
    while stack:
        worst, total, stretch, node = heapq.heappop(stack)
        if (worst, stretch, total) not in best[node]:
            continue                    # stale entry
        ri, b, f, got, used = node
        air = grids[ri][0]
        r = rooms[ri]
        outs = [(ri, b + 1, f, ROUTE_V), (ri, b - 1, f, ROUTE_V),
                (ri, b, f + 1, ROUTE_H), (ri, b, f - 1, ROUTE_H)]
        if b == len(air) - 1 and (r["room_x"], r["room_y"] + 1) in at:
            outs.append((at[(r["room_x"], r["room_y"] + 1)], 0, f, ROUTE_ROOM))
        if b == 0 and (r["room_x"], r["room_y"] - 1) in at:
            o = at[(r["room_x"], r["room_y"] - 1)]
            outs.append((o, len(grids[o][0]) - 1, f, ROUTE_ROOM))
        if b in (1, 2):
            if f == 19 and (r["room_x"] + 1, r["room_y"]) in at:
                outs.append((at[(r["room_x"] + 1, r["room_y"])], b, 0, ROUTE_ROOM))
            if f == 0 and (r["room_x"] - 1, r["room_y"]) in at:
                outs.append((at[(r["room_x"] - 1, r["room_y"])], b, 19, ROUTE_ROOM))
        for nr, nb, nf, w in outs:
            ga, gb, gd = grids[nr]
            if not (0 <= nb < len(ga) and 0 <= nf < 20 and ga[nb][nf]):
                continue
            if (nb, nf) in gd:
                continue
            w += 600 if (nb, nf) in gb else 0
            nw, ns, nt = max(worst, stretch + w), stretch + w, total + w
            ng = got | (1 << extras[(nr, nb, nf)] if (nr, nb, nf) in extras else 0)
            opts = [(nw, ns, nt, used)]
            ci = cell_ix.get((nr, nb, nf))
            if ci is not None and not used >> ci & 1:
                forced = (nw, 0, nt, used | 1 << ci)
                # CELLS_FORCED: touching a cell takes it (the player cannot
                # decline a pickup on the cell he walks through)
                opts = [forced] if CELLS_FORCED else opts + [forced]
            for ow, os_, ot, ou in opts:
                nn = (nr, nb, nf, ng, ou)
                lab = (ow, os_, ot)
                have = best.setdefault(nn, set())
                if any(h[0] <= ow and h[1] <= os_ and h[2] <= ot for h in have):
                    continue
                have.difference_update(
                    [h for h in have if ow <= h[0] and os_ <= h[1] and ot <= h[2]])
                have.add(lab)
                heapq.heappush(stack, (ow, ot, os_, nn))
    reached = [v for k, vs in best.items() if k[0] == goal and k[3] == full
               for v in vs]
    if not reached:
        return None
    w, _cur, t = min(reached)
    return t, w


def return_trip_traps(level, models):
    """-> [(room number, full col)] of bomb strips the player cannot bomb back out of.

    A strip is bombed from its CENTRE side; the rooms behind it can be a dead end, so
    the return trip bombs it from the OUTER side, which needs 3 free columns (plant the
    bomb and get clear of the blast). Fine when another route (other strips counted as
    open) reaches the outer side. User report 2026-12-08, level 7 room 1: a strip at
    full column 18 left 1 column, a toll of one life."""
    rooms = level["rooms"]
    at = {(r["room_x"], r["room_y"]): i for i, r in enumerate(rooms)}
    grids, _dead = level_grids(level, models, at)
    live = {(ri, b, c) for ri, g in enumerate(grids) for (b, c) in g[1]}
    out = []
    for ri, b, c in sorted(live):
        side = next((p[3] if len(p) > 3 else 0 for p in rooms[ri].get("asym_patches") or []
                     if len(p) > 2 and p[2] == SOLID_WALL
                     and (p[1] if (p[3] if len(p) > 3 else 0) == 1 else 10 + p[1]) == c), 0)
        free = c if side == 1 else 19 - c
        if free >= 3:
            continue
        # flood from the start with every OTHER strip open and this one a wall
        s = min(max(level["start_room"], 0), len(rooms) - 1)
        sf = next((f for f in (4, 3, 5, 2, 6, 7, 8, 9) if grids[s][0][0][f]), 4)
        seen, stack = {(s, 0, sf)}, [(s, 0, sf)]
        while stack:
            r_, b_, f_ = stack.pop()
            air = grids[r_][0]
            rm = rooms[r_]
            outs = [(r_, b_ + 1, f_), (r_, b_ - 1, f_), (r_, b_, f_ + 1), (r_, b_, f_ - 1)]
            if b_ == len(air) - 1 and (rm["room_x"], rm["room_y"] + 1) in at:
                outs.append((at[(rm["room_x"], rm["room_y"] + 1)], 0, f_))
            if b_ == 0 and (rm["room_x"], rm["room_y"] - 1) in at:
                o = at[(rm["room_x"], rm["room_y"] - 1)]
                outs.append((o, len(grids[o][0]) - 1, f_))
            if b_ in (1, 2):
                if f_ == 19 and (rm["room_x"] + 1, rm["room_y"]) in at:
                    outs.append((at[(rm["room_x"] + 1, rm["room_y"])], b_, 0))
                if f_ == 0 and (rm["room_x"] - 1, rm["room_y"]) in at:
                    outs.append((at[(rm["room_x"] - 1, rm["room_y"])], b_, 19))
            for nr, nb, nf in outs:
                ga, gb, gd = grids[nr]
                if not (0 <= nb < len(ga) and 0 <= nf < 20 and ga[nb][nf]):
                    continue
                if (nb, nf) in gd or (nr, nb, nf) in seen:
                    continue
                if (nb, nf) in gb and ((nr, nb, nf) == (ri, b, c) or (nr, nb, nf) not in live):
                    continue
                seen.add((nr, nb, nf))
                stack.append((nr, nb, nf))
        outer = [c - d if side == 1 else c + d for d in (1, 2, 3)]
        if not any((ri, bb, f) in seen for f in outer if 0 <= f < 20
                   for bb in range(len(grids[ri][0]))):
            out.append((ri + 1, c))
    return out


def pack_nodes(level, models):
    """-> [(room, band, full col)] of the BOMB PACKS (a power-cell record with dir < 0)."""
    out = []
    for i, r in enumerate(level["rooms"]):
        m = models[r["model_id"]]
        bands = len(m["tiles"]) // m["width"]
        bands = 4 if bands == 3 else bands
        for e in r.get("enemies") or []:
            if e.get("type") == POWER_CELL and float(e.get("dir", 0)) < 0:
                u = 12 // max(1, bands)
                out.append((i, min(bands - 1, int(e["y"]) // max(1, u)), int(round(e["x"])) // 2))
    return out


def bomb_demand(level, models, with_supply=False):
    """The bombs a whole play needs: start -> key -> extra miners (cheapest order) -> the miner, counting
    every strip crossing (a blown strip closes again when the player re-enters the room). None = a leg has
    no route. The supply is BOMB_CARRY + PACK_BOMBS per bomb pack."""
    import itertools
    rooms = level["rooms"]
    at = {(r["room_x"], r["room_y"]): i for i, r in enumerate(rooms)}
    grids, _dead = level_grids(level, models, at)
    extras = extra_miner_nodes(level, models)
    key = None
    for i, r in enumerate(rooms):
        for e in r.get("enemies") or []:
            if e.get("type") == 6:
                key = (i, min(3, int(round(e["y"] * 12)) // 36), min(19, (int(round(e["x"])) * 4 + 3) // 8))
    goal = (level["miner_room"], min(3, int(level["miner_y"] * 12) // 36), min(19, int(level["miner_x"])))

    def costs(src, tgts, full=False):
        best = {src: 0}
        par = {}
        pq = [(0, src)]
        while pq:
            c, n = heapq.heappop(pq)
            if best[n] < c:
                continue
            ri, b, f = n
            air = grids[ri][0]
            r = rooms[ri]
            outs = [(ri, b + 1, f), (ri, b - 1, f), (ri, b, f + 1), (ri, b, f - 1)]
            if b == len(air) - 1 and (r["room_x"], r["room_y"] + 1) in at:
                outs.append((at[(r["room_x"], r["room_y"] + 1)], 0, f))
            if b == 0 and (r["room_x"], r["room_y"] - 1) in at:
                o = at[(r["room_x"], r["room_y"] - 1)]
                outs.append((o, len(grids[o][0]) - 1, f))
            if b in (1, 2):
                if f == 19 and (r["room_x"] + 1, r["room_y"]) in at:
                    outs.append((at[(r["room_x"] + 1, r["room_y"])], b, 0))
                if f == 0 and (r["room_x"] - 1, r["room_y"]) in at:
                    outs.append((at[(r["room_x"] - 1, r["room_y"])], b, 19))
            for nr, nb, nf in outs:
                ga, gb, gd = grids[nr]
                if not (0 <= nb < len(ga) and 0 <= nf < 20 and ga[nb][nf]) or (nb, nf) in gd:
                    continue
                cc = c + (1 if (nb, nf) in gb else 0)
                if best.get((nr, nb, nf), 99) > cc:
                    best[(nr, nb, nf)] = cc
                    par[(nr, nb, nf)] = n
                    heapq.heappush(pq, (cc, (nr, nb, nf)))
        if full:
            return best, par
        return {t: best.get(t) for t in tgts}

    def route_cells(a, b):
        """The cells of a cheapest a -> b path (strips counted), a first."""
        best, par = costs(a, (), True)
        if b not in best:
            return None
        out = [b]
        while out[-1] != a:
            out.append(par[out[-1]])
        return out[::-1]

    s = level["start_room"]
    start = (s, 0, next((f for f in (4, 3, 5, 2, 6, 7, 8, 9) if grids[s][0][0][f]), 4))
    packs = pack_nodes(level, models)
    nodes = [start] + list(extras) + [goal] + ([key] if key else []) + list(packs)
    cm = {a: costs(a, nodes) for a in nodes}
    bestt = None
    bestseq = None
    for perm in itertools.permutations(extras):
        seq = [start] + ([key] if key else []) + list(perm) + [goal]
        tot = 0
        for a, b in zip(seq, seq[1:]):
            v = cm[a][b]
            if v is None:
                tot = None
                break
            tot += v
        if tot is not None and (bestt is None or tot < bestt):
            bestt, bestseq = tot, seq
    if not with_supply:
        return bestt
    # A pack shows only while the player holds <= 2 bombs when the room loads (bank6 EBLCellCheck), so it is
    # fetched from the point where the carry has run down, and every strip on the way there and back costs a bomb.
    supply = BOMB_CARRY
    if bestseq is not None:
        # walk the cheapest play cell by cell: the cells where the player holds <= 2 bombs are where a pack
        # can be taken; a strip on the pack's way there and back costs a bomb again
        spent, dry_cells = 0, []
        for a, b in zip(bestseq, bestseq[1:]):
            cells = route_cells(a, b) or []
            for u, v in zip(cells, cells[1:]):
                if v in grids[v[0]][2]:
                    continue
                if (v[1], v[2]) in grids[v[0]][1]:
                    spent += 1
            for v in cells:
                if spent >= BOMB_CARRY - 2:
                    dry_cells.append(v)
        for p in packs:
            dist, _par = costs(p, (), True)
            ds = [dist[v] for v in dry_cells if v in dist]
            if ds:
                supply += max(0, PACK_BOMBS - 2 * min(ds))
    return bestt, supply


def problems(stage):
    """stage = the parsed JSON's ['stage'] dict -> list of failure strings."""
    models = {m["id"]: m for m in stage["models"]}
    out = []
    for n_, lv in enumerate(stage["levels"], start=1):
        n = n_
        bombs, crossed, hazard = analyse(lv, models)
        traps = return_trip_traps(lv, models)
        if traps:
            out.append(f"level {n}: bomb strip(s) {traps} (room, full col) are a toll: the "
                       "far side is a dead end with under 3 free columns to bomb back")
            continue
        if bombs is None:
            out.append(f"level {n}: the miner is unreachable")
        elif hazard:
            where = sorted({lv["rooms"][c]["room_id"] + 1 for c in hazard})
            out.append(f"level {n}: the only route passes a spider's column "
                       f"in room(s) {where}")
        elif bombs != bombs_expected(n):
            where = sorted({lv["rooms"][c]["room_id"] + 1 for c in crossed})
            out.append(f"level {n}: the cheapest route needs {bombs} bomb(s) in room(s) {where}, "
                       f"the rule asks for exactly {bombs_expected(n)}")
        else:
            reach = reach_cells(lv, models, bombs)
            lost = [n for n in extra_miner_nodes(lv, models) if n not in reach]
            if lost:
                where = sorted({lv["rooms"][n[0]]["room_id"] + 1 for n in lost})
                out.append(f"level {n_}: extra miner(s) in room(s) {where} cannot "
                           f"be reached with {bombs} bomb(s) or without a spider zone")
                continue
            # packs: the supply (carry + 2 per pack) covers every bombable strip, or the level has the
            # three packs the planner stops at; every pack stands where no bomb is needed
            packs = pack_nodes(lv, models)
            strips = sum(len(g[1]) for g in level_grids(lv, models)[0])
            if BOMB_CARRY + PACK_BOMBS * len(packs) < strips and len(packs) < 3:
                out.append(f"level {n}: {strips} bombable strips but only {len(packs)} bomb pack(s)")
                continue
            # a route that asks for more than the carry needs packs the player can reach with the bombs he has
            early = reach_cells(lv, models, BOMB_CARRY)
            need = max(0, bombs - BOMB_CARRY + PACK_BOMBS - 1) // PACK_BOMBS
            have = sum(1 for p in packs if p in early)
            if have < need:
                out.append(f"level {n}: the route needs {bombs} bombs (carry {BOMB_CARRY}) but only {have} of "
                           f"the {need} bomb pack(s) it needs are reachable with {BOMB_CARRY} bombs")
                continue
            demand, supply = bomb_demand(lv, models, True)
            if demand is not None and demand > supply:
                out.append(f"level {n}: a whole play (key, extra miners, miner; a blown strip closes again) needs "
                           f"{demand} bombs but the player has {supply} (carry {BOMB_CARRY} + {len(packs)} pack(s), each +{PACK_BOMBS} less the strips of its detour from where the carry runs down)")
                continue
            seg = route_segments(lv, models)
            if seg is None:
                out.append(f"level {n}: no route visits every miner")
            elif seg[1] > CELL_BUDGET:
                out.append(f"level {n}: an estimated {seg[1] / 60:.0f} s "
                           f"between timer refills (budget "
                           f"{CELL_BUDGET // 60} s of the {BAR_FRAMES // 60} s "
                           "bar) - the route needs a power cell")
    return out


def thin_wall_problems(stage):
    """USER RULE 2026-12-08: EVERY thin wall has solid ground on both sides (3 outer, 2 centre columns,
    no hole) so it can be bombed from both sides with room to get away. The dead-side PLUG (edge cell
    with no room behind it) is an indestructible marker, not a wall."""
    models = {m["id"]: m for m in stage["models"]}
    out = []
    for n, lv in enumerate(stage["levels"], start=1):
        at = {(r["room_x"], r["room_y"]): i for i, r in enumerate(lv["rooms"])}
        for ri, r in enumerate(lv["rooms"]):
            air, _bomb, _d = _grid(models[r["model_id"]], r)
            for p in r.get("asym_patches") or []:
                if len(p) < 3 or p[2] != SOLID_WALL:
                    continue
                side = p[3] if len(p) > 3 else 0
                col = p[1] if side == 1 else 10 + p[1]
                edge = p[1] == (0 if side == 1 else 9)
                has_room = ((r["room_x"] - 1, r["room_y"]) in at) if side == 1 else ((r["room_x"] + 1, r["room_y"]) in at)
                if edge and not has_room:
                    continue
                band = p[0] + (1 if len(air) == 4 and len(models[r["model_id"]]["tiles"]) // models[r["model_id"]]["width"] == 3 and p[0] >= 2 else 0)
                if not _ground_both_sides(air, band, col):
                    out.append(f"level {n} room {ri + 1}: thin wall at full column {col} (band {band}) "
                               "has no solid ground on both sides")
    return out


if __name__ == "__main__":
    path = sys.argv[1] if len(sys.argv) > 1 else "rooms/stage.json"
    bad = problems(json.load(open(path))["stage"])
    for b in bad:
        print("stage_reach: " + b)
    print(f"stage_reach: {'FAIL' if bad else 'OK'} ({path})")
    sys.exit(1 if bad else 0)
