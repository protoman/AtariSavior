# Generator redesign: plan the items first, then build the rooms (2026-12-08)

User decision (2026-12-08): "The generator should define entries and exits, put items,
and just then build the models to hold everything."

## Why

Today the order is: layout -> shape bits -> shape library -> fill rooms -> items on top
(gates, miners, cells, packs, doors, keys, moths, snakes). Every item is a search for a room
the already-fixed shapes happen to allow, and every candidate costs a full reachability
analysis (`AnalyseReach`), which is why a run takes minutes. Measured causes of the
failures (levels 6-32, 435 rejected gate cells in the debug run):

| Cause | Share |
|---|---|
| room's left (M1) strip slot already taken (edge plug / another strip) | 41 % |
| route cell in the centre columns (0, 8, 9, 17-19), no strip possible there | 35 % |
| no roof / no ground at the strip column (user rule: walls above AND below) | 24 % |

plus: 4 pickup latch slots per level (room & 3), phase / crunch in the way, rooms with two
objects, door rooms (no cell / key inside), no ground in the strip's own band.

## Hard limits (do not plan past these)

* Room model index is 7 bits: **128 shapes** per stage (`kShapeBudget` 126). Spare ROM for
  the shape window is ~1-1.3 KB, so the limit is the format, not the bytes.
* One M1 strip and one ball strip per room. The edge plug (M1 cell 0 / ball cell 9 with no
  neighbour) takes the strip slot of its side.
* Pickup latch: `LevelStartRoom` b3-0, bit = RoomNo & 3: at most 4 power cells per level.
  Bomb packs use no latch (they show again while the player holds <= 2 bombs).
* <= 2 objects per room, <= 1 per tile row; a door room holds one enemy and no pickup.
* Item priority (user): thin wall > pack / cell / door / key > phase / crunch.

## New order

1. **Layout** (unchanged): room grid, walk, start, goal.
2. **Links**: for each vertical / horizontal link decide the entry and exit columns
   (offset-exit rooms: top flavour != bottom flavour; at most ONE straight-through room per
   vertical stack, the rest differ in count or position).
3. **Item plan** per level, on the planned route, before any shape exists:
   * gate rooms: kBombsRequired(level) rooms on the cheapest route, plus one wall on every
     alternate route; each gets (strip side, column, band 1);
   * cell rooms: by time budget, each with a distinct slot (room & 3);
   * door + key rooms, pack rooms (free-reach region), extra miners.
   Each planned room records its **requirements** (a small bit set): walled roof + ground
   at the gate column, strip side free of the edge plug, one free object slot, no
   phase / crunch, door room flag.
4. **Shape bits** per room = link shape + the requirements of its items. Rooms without
   items keep today's variety (archetypes, hot, profiles). Phase / crunch go last into the
   rooms the plan left free.
5. **Library**: build the shapes, dedupe, check the 128 cap. A fitting gate-room family is a
   small set (strip column x side), so reuse is high; if the cap is hit, drop optional
   variety first (archetypes), never an item.
6. **Fill**: enemies, lamps, decoration into what is left.
7. **One verification pass** with `AnalyseReach` (bombs on the cheapest route ==
   kBombsRequired, packs reachable, cells cover the route, key reachable with the doors
   closed). Failures are reported, the stage is still written (`SAVIOR_GEN_FORCE` behaviour
   becomes the default) and the user decides the fix.

## Staging (each stage keeps the generator working)

* Stage A: the item plan as a data structure + requirement bits, wired only for the thin-wall
  gates (the part that fails today). Old passes stay for everything else.
* Stage B: cells / packs / door / key move into the plan.
* Stage C: phase / crunch become leftovers; delete the repair loop that fights the plan.
* Each stage: `tools/test_generator.py` pins first (red), then the code.

## Not done yet / open

* Offset exits and wall-above-and-below are in the current generator; the item plan reuses them.
* The "only one same-in-sequence vertical path" rule is stated but has no check yet.
* ROM: pack no-latch behaviour built, no ROM sim test yet (model on `tools/test_power_cell.py`).

## Terms and status (2026-12-08)

- **Mandatory wall** = a thin wall the plan puts on a cut of the level so the cheapest route must bomb it
  (was "gate" in the code). **Non-mandatory wall** = any other thin wall (was "decorative block").
- **Ground rule (user):** EVERY thin wall has solid ground on both sides: 3 free columns on the outer
  side, 2 on the centre side, no hole (`ThinWallOk`, and the same test in `AnalyseReach`).
- Mandatory walls live only in side lobbies (plain vertical exits, strip at cell 4/5) of a room that is
  entered from the side, or of a dead-end drop room. Vertical pockets are off (the exit holes sit beside them).
- The layout salt search (`LevelLayout`) prefers a layout that holds the rule's bomb count AND leaves a
  corridor room for the phase wall; the level's required bombs are capped by what the plan holds
  (`g_bombCap`, `kBombsRequired`).
- Items (cells, packs, extra miners) are placed with `g_reachBombs` = the level's bombs, so they may stand
  past a mandatory wall. Creatures that block a mandatory wall are removed before items are placed.

## Status 2026-12-09 (real bomb planner on)

- Levels 1-5: the start room's top lobby is cells 2-4 only (`SHAPE_LOWTOP`), so cell 5 is roofed and the real planner
  puts its one mandatory wall there (ground on both sides).
- Hazard clean-up (creature zones in the route) now runs BEFORE `PlanBombGates` (level 10 had no route).
- A crunch room above a planned gate room becomes an ordinary room when its widened floor would reshape the lobby
  (thin walls beat crunch).
- `LevelLayout`: up to 12000 salts (`SAVIOR_SALTS` overrides), cached. A layout "meets the target" with enough
  mandatory walls, a hot room, free side-link rooms (phase / doors: 1, 2 from level 15, 3 from 21, 4 from 26) and a
  crunch host from level 14; among those the one with the fewest NEW room signatures wins (the shape library has
  126 slots and the crunch widening needs spare ones).
- Door keys are placed with bombs allowed on the way (`ReachBombScope`).
- Result: no FORCED problems; every level has its rule except 26, 27, 29 (5 of 6) and 31, 32 (5 of 7) — layout
  capacity. 40000 salts give 29 and 31 their sixth wall but cost the crunch (shape slots), so 12000 stays.

## Status 2026-12-09 (later)

- Cut choice is an exact search (largest set of non-clashing cuts, each link offering both lobby rooms); a lobby
  room can hold its west M1 wall and its east ball wall at once.
- Power cells try every order of the four latch slots (a late stretch no longer starves because early cells took
  the slots).
- Shape budget: ordinary rooms lose their rarest archetype until the plain masks leave 20 slots for crunch widening.
- Layout search also wants spare side-link rooms (phase, doors, a moth, a snake, a cell, a miner).
- Result: no FORCED problems; every level meets its bomb rule except level 31 (6 of 7).

## Status 2026-12-09 (validated)

- `rooms/stage.json` = clean generation (no FORCED), `tools/stage_reach.py` OK, `tools/test_generator.py` OK
  (byte-identical reruns), `./build.sh` + `verify_build` + `sim_bomb_fuse` OK.
- Layout retry (`g_layoutPick`): `LevelLayout` keeps the 24 best layouts per level; a level whose finished stage has
  a layout-bound problem (no cell host, too few enemy kinds, no door/key host) takes the next layout and the stage is
  rebuilt (levels 25 and 28 use it). The salt scan is two-pass (fast pass: only layouts that hold the rule's walls)
  and stops after 120 satisfying layouts.
- Power cells: the planner verifies each plan with a C++ port of `stage_reach.route_segments` (first-touch cells,
  `ReachResult::forcedWorst` <= 90 s), so the generator and the Python guard agree. Cell planning budget 85 s.
- Phase walls: never seal an enemy off (flood starts at column 0), keep bands 1-2 of the room clear, and a cell
  never stands beyond / in band 1 of a phase room. A level whose phase room has no roof/floor gets its wall moved
  to another corridor room (`lostPhase`).
- Density rule: a final pass puts a lamp next to a wall in a one-object room when a corridor level has no pair.
- Tests: key-before-door uses the level's bombs; bomb packs (`dir < 0`) carry no latch bit (test + converter);
  `test_bomb_reach` fixture follows the ground-on-both-sides rule.
- Stage C (done as far as it pays): a dead decorative wall is erased IN PLACE (`deadStrips` loop), so the stage is no
  longer rebuilt to drop walls; the generator prints `repair rebuilds: 0` and `tools/test_generator.py` pins it.
  The flatten / channel-demotion / spider-removal branches of the loop stay as rare safety nets (they never fire on
  the live stage).
- Stage B (partly): the layout search plus the per-level layout retry is the item plan: a level whose finished stage
  has no cell host, too few enemy kinds or no door/key host takes the next layout (`layout retries: N`, pinned <= 3;
  today levels 25 and 28). A pre-shape route model cannot predict the route time (measured 900-2200 frames per room
  against the shortest room path; `CellSlotsFeasible` was tried and removed: no fewer retries), so cells, packs, doors
  and keys are still placed on the finished route.
- ROM-verified (playbot, 2026-12-09): the blast window reaches a strip from the ADJACENT outer cell (d = 1), not from
  3 columns away (d = 2, 3 and 5 fail); the 3 free outer columns are the retreat. `stage_reach.level_grids`,
  `AnalyseReach` and the playbot use d = -1 now. The playbot crosses strips in both directions.
- ROM sim test for the bomb pack: `tools/test_power_cell.py` (+2 bombs, cap 5, raft ramp bits kept, no latch, no
  refill, EBLER keeps a pack alive).

## Playbot findings, 2026-12-09 (bomb packs)

- **A pack only shows while the player holds <= 2 bombs when the room loads** (`EBLCellCheck`, bank6): with 3+ it
  is loaded dead. The bot therefore spends down to 2 on the route first and fetches the pack from there
  (`Pilot.fetch_pack`, "spend down" branch in `play`).
- Packs far from the strip where the player runs dry make the detour cost a whole timer (level 27: ~60 s of
  walking, and every strip crossed on the way re-closes). `PlanBombPacks` now sorts the hosts by room-grid
  distance to the strip where the carry runs out (`crossed[carry-3+2*packs]`) instead of "nearest the start".
- Done: `stage_reach.bomb_demand(..., with_supply=True)` walks the cheapest play cell by cell, takes the cells where
  the player holds <= 2 bombs, and values each pack at 2 minus the strips of its round trip from the nearest such cell.

## State 2026-12-09 (night run end)

- Playbot (flies the real ROM): levels 1-31 reach the tally on the live stage; level 32 runs out of time (two
  pack detours between rooms 4 and 10 on top of 7 strips; only one of its two cells is reached in time). The
  open generator item is a bomb-pack/cell placement that accounts for the detour (see `bomb_demand` note above).
- ROM bug found by `tools/test_async_wall.py` on level 24 room 3: with KeyHeld, touching ANY left (M1) strip removed
  it (`OvM1Block` .OvM1unlock). Thin walls now stay solid; only a room whose MetaA b3 (door flag) is set unlocks.
  The test walks every strip a second time with the key in hand.
- `tools/test_attract.py` fails on the live stage (loop restart X 29, want 39; demo moves 17 px): the attract demo
  script is tuned to the stage-1 layout of an older stage. Not touched; it needs a demo script / start-X retune.
