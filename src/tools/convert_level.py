#!/usr/bin/env python3
"""Convert a level editor JSON (cereal format) into HERO-style room data.

The editor stores rooms with a `room_x`/`room_y` grid position; connections
are derived from adjacency on that grid (up/down/left/right = neighbours one
cell away). Outputs:

  - rooms/level_XXX_room_YYY.txt       one canonical text grid per room
  - generated/level_XXX_room_YYY.asm   per-room PF/map data (via convert_room)
  - generated/level_XXX_rooms.asm      per-level tables + LEVEL{n}_* constants

With `--levels LEVELS.asm a.json b.json ...` it also emits a single index:
  - generated/levels_data.asm          includes every level's per-room data
  - generated/levels.asm               includes every level's tables, LEVEL_COUNT,
                                       and the per-level LevelDataTable the game
                                       reads to start a level / place the miner.

With `--stage STAGE.json OUTDIR [ROOMS_DIR]` the same outputs are produced from
ONE unified stage file (`{"stage": {"models": [...], "levels": [...]}}`; the
bare form is accepted too) whose `models` list replaces models/models.json and
whose `levels` array is the play order (level number = ordinal). E1 2026-10-20.

Rooms in the JSON keep their order as the game's room index (0-based). Symbols
are prefixed per level (LEVEL{n}_*, L{n}R{room}) so several levels can coexist
in one ROM without collisions. The level number comes from the input file name
(level_002.json -> 2), falling back to the JSON `level_id` field.
"""

from pathlib import Path
import json
import os
import re
import sys

import convert_room

WIDTH = 10                  # D7: logical cells per half (was 20 pre-D7)
# Playable color bands per room (the bottom 48 scanlines render as HUD).
HEIGHT = 3                  # LEGACY authored rows (padded to SHAPE_ROWS)
MODEL_ROWS = (3, 4)         # authored row counts a model may carry: 3 = the
                            # pre-N=4 grid (migrated as [r0, r1, AIR, r2]),
                            # 4 = one row per drawn band (editor 2026-10-24)
SHAPE_ROWS = MODEL_ROWS[-1]  # bands the kernel draws (rows in a 4-row model)
# C1 (2026-10-20): 2 = grid-position connections (1 B/room, exits derived).
# C2 (2026-10-20): 3 = shape-index room records. The per-room block word is
# gone: a room stores a 6-bit SHAPE INDEX (one byte column), the grid position
# and the enemy count; the block address comes from LEVEL_ShapeTable and the
# first enemy record is derived by summing the earlier rooms' counts.
# C5 (2026-10-20): 4 = async EXTRAS stream. A room record's b7 (owns-extras)
# + the count byte's extras index select a variable-length record in the
# level's extras stream (after the enemy records): flags, MetaA/MetaB,
# 1 B/patch, 1 B/feature, then [feature rooms] the room's FEATURE-record
# stream. That retired the per-room blocks and the `TilePF0+9/+10` meta
# contract: a room points at its shared model SHAPE and the loader (bank2
# ExtrasLoad) applies the patches/features and stages MetaA/MetaB.
# C3 (2026-10-20): 5 = ROW DICTIONARY. A shape block stores 3 one-byte
# row-pool indices (band 0/1/2) instead of the 9 raw PF bytes; the pool (3 B
# per DISTINCT row) is emitted once per game in models_data.asm as
# `RowPoolPF0/1/2` + `LEVEL_ROW_COUNT`.
# C11 (2026-10-21): 6 = PF-DERIVED HOT. The shape block is EXACTLY the 3 row
# indices — the hot count byte and the 5 B/record hot stream are gone (hot
# cells ARE the solid row-1 PF cells of a hot shape), band 1's index b7 carries
# `mid_band_type`, and the extras record stream keeps FEATURE records only
# (M1/hot records are derived). `HotOverlapBody` sweeps the expanded PF row 1.
LEVEL_FORMAT = 8
# New tile values (ai_new_tiles plan Phase 1). LOCKED_DOOR lives ONLY in
# asym_patches (side 0 = async ball strip, MetaB b7); the three grid tiles
# paint model cells and emit b7 feature records in the hot record stream.
LOCKED_DOOR = 9
PHASE = 10
VCRUNCH = 11                # RETIRED 2026-10-19 (vertical crunch removed)
HCRUNCH = 12
RAFT = 6                    # RAFT **tile**: a static row-2 platform
POWER_CELL = 14             # power cell: KEY|8, refills the timer (once per level)
EXTRA_MINER = 15            # extra miner to rescue (record type 15, up to 2 per level)
RAFT_ENTITY = 7             # RAFT **entity** (enemies[] type 7): the moving,
                            # rideable raft (plans/raft_moving_plan.md)
LAMP_ENTITY = 5             # wall lamp: the drawn art (bracket on its LEFT)
LAMP_MIRROR = 13            # wall lamp, MIRRORED design (bracket on its right).
                            # b3-0 carries the type, so 8-15 are free; the kernel
                            # maps both to `cmp #LAMP` with `and #%00000111`.
MAGMA_FALL = 7
FEATURE_TILES = (PHASE, HCRUNCH)
FEATURE_NAME = {PHASE: "phase", HCRUNCH: "hcrunch"}
VCRUNCH_REMOVED = "tile 11 (VCRUNCH) removed; use PHASE 10"
# Byte that renders the editor default (56,104,144 = hue A, luma 2) under the
# emulator-aware encoding in nearest_byte: (hue << 4) | (luma << 1) = 0xA4.
LEVEL_WALL_COLOR_DEFAULT = 0xA4

# Atari 2600 TIA NTSC 128-color chart, hue-major: [hue][luma] = (r, g, b).
# MUST match src/tools/editor/src/AtariPalette.cpp kPalette exactly (same RGB values
# are used by the editor's color picker so round-tripping is stable).
# NOTE: the ROM byte is NOT the classic (luma<<4)|hue; see nearest_byte for the
# emulator-aware encoding that makes the editor pick display correctly.
kPalette = [
    # hue 0  grey
    [(0x00, 0x00, 0x00), (0x40, 0x40, 0x40), (0x6c, 0x6c, 0x6c), (0x90, 0x90, 0x90),
     (0xb0, 0xb0, 0xb0), (0xc8, 0xc8, 0xc8), (0xdc, 0xdc, 0xdc), (0xec, 0xec, 0xec)],
    # hue 1  gold
    [(0x44, 0x44, 0x00), (0x64, 0x64, 0x10), (0x84, 0x84, 0x24), (0xa0, 0xa0, 0x34),
     (0xb8, 0xb8, 0x40), (0xd0, 0xd0, 0x50), (0xe8, 0xe8, 0x5c), (0xfc, 0xfc, 0x68)],
    # hue 2  orange
    [(0x70, 0x28, 0x00), (0x84, 0x44, 0x14), (0x98, 0x5c, 0x28), (0xac, 0x78, 0x3c),
     (0xbc, 0x8c, 0x4c), (0xcc, 0xa0, 0x5c), (0xdc, 0xb4, 0x68), (0xe8, 0xcc, 0x7c)],
    # hue 3  red-orange
    [(0x84, 0x18, 0x00), (0x98, 0x34, 0x18), (0xac, 0x50, 0x30), (0xc0, 0x68, 0x48),
     (0xd0, 0x80, 0x5c), (0xe0, 0x94, 0x70), (0xec, 0xa8, 0x80), (0xfc, 0xbc, 0x94)],
    # hue 4  red
    [(0x88, 0x00, 0x00), (0x9c, 0x20, 0x20), (0xb0, 0x3c, 0x3c), (0xc0, 0x58, 0x58),
     (0xd0, 0x70, 0x70), (0xe0, 0x88, 0x88), (0xec, 0xa0, 0xa0), (0xfc, 0xb4, 0xb4)],
    # hue 5  magenta
    [(0x78, 0x00, 0x5c), (0x8c, 0x20, 0x74), (0xa0, 0x3c, 0x88), (0xb0, 0x58, 0x9c),
     (0xc0, 0x70, 0xb0), (0xd0, 0x84, 0xc0), (0xdc, 0x9c, 0xd0), (0xec, 0xb0, 0xe0)],
    # hue 6  purple
    [(0x48, 0x00, 0x78), (0x60, 0x20, 0x90), (0x78, 0x3c, 0xa4), (0x8c, 0x58, 0xb8),
     (0xa0, 0x70, 0xcc), (0xb4, 0x84, 0xdc), (0xc4, 0x9c, 0xec), (0xd4, 0xb0, 0xfc)],
    # hue 7  blue-violet
    [(0x14, 0x00, 0x84), (0x30, 0x20, 0x98), (0x4c, 0x3c, 0xac), (0x68, 0x58, 0xc0),
     (0x7c, 0x70, 0xd0), (0x94, 0x88, 0xe0), (0xa8, 0xa0, 0xec), (0xbc, 0xb4, 0xfc)],
    # hue 8  blue
    [(0x00, 0x00, 0x88), (0x1c, 0x20, 0x9c), (0x38, 0x40, 0xb0), (0x50, 0x5c, 0xc0),
     (0x68, 0x74, 0xd0), (0x7c, 0x8c, 0xe0), (0x90, 0xa4, 0xec), (0xa4, 0xb8, 0xfc)],
    # hue 9  light blue
    [(0x00, 0x18, 0x7c), (0x1c, 0x38, 0x90), (0x38, 0x54, 0xa8), (0x50, 0x70, 0xbc),
     (0x68, 0x88, 0xcc), (0x7c, 0x9c, 0xdc), (0x90, 0xb4, 0xec), (0xa4, 0xc8, 0xfc)],
    # hue A  sky blue
    [(0x00, 0x2c, 0x5c), (0x1c, 0x4c, 0x78), (0x38, 0x68, 0x90), (0x50, 0x84, 0xac),
     (0x68, 0x9c, 0xc0), (0x7c, 0xb4, 0xd4), (0x90, 0xcc, 0xe8), (0xa4, 0xe0, 0xfc)],
    # hue B  teal
    [(0x00, 0x40, 0x2c), (0x1c, 0x5c, 0x48), (0x38, 0x7c, 0x64), (0x50, 0x9c, 0x80),
     (0x68, 0xb4, 0x94), (0x7c, 0xd0, 0xac), (0x90, 0xe4, 0xc0), (0xa4, 0xfc, 0xd4)],
    # hue C  green
    [(0x00, 0x3c, 0x00), (0x20, 0x5c, 0x20), (0x40, 0x7c, 0x40), (0x5c, 0x9c, 0x5c),
     (0x74, 0xb4, 0x74), (0x8c, 0xd0, 0x8c), (0xa4, 0xe4, 0xa4), (0xb8, 0xfc, 0xb8)],
    # hue D  yellow-green
    [(0x14, 0x38, 0x00), (0x34, 0x5c, 0x1c), (0x50, 0x7c, 0x38), (0x6c, 0x98, 0x50),
     (0x84, 0xb4, 0x68), (0x9c, 0xcc, 0x7c), (0xb4, 0xe4, 0x90), (0xc8, 0xfc, 0xa4)],
    # hue E  olive
    [(0x2c, 0x30, 0x00), (0x4c, 0x50, 0x1c), (0x68, 0x70, 0x34), (0x84, 0x8c, 0x4c),
     (0x9c, 0xa8, 0x64), (0xb4, 0xc0, 0x78), (0xcc, 0xd4, 0x88), (0xe0, 0xec, 0x9c)],
    # hue F  brown
    [(0x44, 0x28, 0x00), (0x64, 0x48, 0x18), (0x84, 0x68, 0x30), (0xa0, 0x84, 0x44),
     (0xb8, 0x9c, 0x5c), (0xd0, 0xb4, 0x6c), (0xfc, 0xe0, 0x8c), (0xff, 0xee, 0x94)],
]


def _tv_palette():
    """The palette the level colours are matched against: NTSC (the editor's) or,
    for the PAL / PAL60 builds (TV=pal|pal60), Stella's PAL palette."""
    import os
    if os.environ.get("TV", "ntsc") in ("pal", "pal60"):
        sys.path.insert(0, str(Path(__file__).resolve().parent))
        from pal_palette import kPalettePAL
        return kPalettePAL
    return kPalette


DOOR_COLOR_BYTE = 0x1C   # the locked-door stripe (bank0 COLUP1 staging): bright yellow


def door_like_color(byte: int) -> bool:
    """True when a wall / band colour byte could be mistaken for the door stripe.

    User 2026-11-17: a yellow band made it impossible to tell the locked door from the
    wall. Rule: the whole TIA yellow hue (1), and any colour within 90 (RGB distance, the
    converter's own palette) of the door's yellow - that also catches the gold/orange and
    olive neighbours at high luma.
    """
    pal = _tv_palette()
    dr, dg, db = pal[DOOR_COLOR_BYTE >> 4][(DOOR_COLOR_BYTE & 15) >> 1]
    r, g, b = pal[byte >> 4][(byte & 15) >> 1]
    return (byte >> 4) == 1 or ((r - dr) ** 2 + (g - dg) ** 2 + (b - db) ** 2) < 90 ** 2


def nearest_byte(r: int, g: int, b: int) -> int:
    """Emulator-aware TIA color byte closest to an RGB triple.

    Stella 7.0 with TV filtering OFF (tv.filter=0) indexes its 256-entry
    palette directly by the 8-bit byte, and that palette is stored hue-major
    with (color, 0) pairs. So the displayed color equals kPalette[hue][luma]
    only when the ROM byte is (hue << 4) | (luma << 1). The classic
    (luma << 4) | hue instead displays (byte>>4) as the hue and
    ((byte&0xf)>>1) as the luma, scrambling colors (picked blue -> orange).
    Verified empirically on the local Stella with tools/palette_test.asm.
    Picking cell (hue, luma) in the editor now renders that same classic
    chart color in the emulator (WYSIWYG).
    """
    palette = _tv_palette()
    if palette is not kPalette:
        # PAL: aim at the colour the NTSC build SHOWS for this pick. The editor's own
        # RGB is lighter and flatter than that, and matching it made PAL look washed out.
        from ntsc_palette import kPaletteNTSC
        n = _nearest_in(kPalette, r, g, b)
        r, g, b = kPaletteNTSC[n >> 4][(n & 15) >> 1]
    return _nearest_in(palette, r, g, b)


def _nearest_in(palette, r: int, g: int, b: int) -> int:
    """The colour byte of the palette cell closest to an RGB triple."""
    best_byte = 0
    best_dist = None
    for hue in range(16):
        for luma in range(8):
            pr, pg, pb = palette[hue][luma]
            dr, dg, db = r - pr, g - pg, b - pb
            dist = dr * dr + dg * dg + db * db
            if best_dist is None or dist < best_dist:
                best_dist = dist
                best_byte = (hue << 4) | (luma << 1)
    return best_byte


def tile_to_char(value: int) -> str:
    """Editor tiles: AIR open, everything else solid #.

    Legacy HOT_ROCK_WALL (8) coerces to a normal wall: hot is no longer a
    per-cell tile but the model's mid_band_type selector (row 1 only, see
    rows_from_json). LOCKED_DOOR (9) renders solid (the async strip IS a
    wall stripe). Feature tiles map to their own grid chars (P/V/C — solid
    for PF and rects, scanned by convert_room.lines for feature records).
    """
    if value == 0:
        return "."
    if value == LOCKED_DOOR:
        return "#"
    if value == PHASE:
        return "P"
    if value == VCRUNCH:
        raise ValueError(VCRUNCH_REMOVED)
    if value == HCRUNCH:
        return "C"
    return "#"


def load_models(models_path: Path) -> dict:
    """models/models.json -> {id: model}; {} when missing/invalid."""
    if not models_path.exists():
        return {}
    try:
        models_data = json.loads(models_path.read_text())
        models_list = models_data.get("models_file", models_data).get("models", [])
        return {m["id"]: m for m in models_list}
    except (OSError, ValueError, KeyError):
        return {}


def room_who(room: dict, level_n: int | None = None) -> str:
    """Human identity for an error message (async lives on the ROOM now).

    1-BASED room numbers, like the editor shows them, and the level when the
    caller knows it: "level 4 room 4 (model 2)". A 0-based "room 3" in an error
    message is how the user got sent to the wrong room (2026-10-23)."""
    rid = room.get("room_id")
    room_s = f"room {rid + 1}" if isinstance(rid, int) else "room ?"
    lvl = f"level {level_n} " if level_n is not None else ""
    return f"{lvl}{room_s} (model {room.get('model_id', '?')})"


def room_patches(room: dict) -> list:
    """Room-level async strips — relocated from ModelData 2026-10-17 so one
    model shape can be reused by rooms with different async walls."""
    patches = room.get("asym_patches") or []
    if not isinstance(patches, list):
        raise ValueError(f"{room_who(room)}: asym_patches must be a list")
    return patches


def room_feature_cells(room: dict) -> list[tuple[int, int, int]]:
    """Room-level P/V/C cells: [[row, col, tile], ...] -> [(row, col, tile)].

    Feature tiles are no longer model grid tiles: the model keeps the SHAPE
    (a feature cell's model tile migrates to SOLID_WALL, same PF byte) and the
    room supplies the behaviour cells. One special kind per room, row 1 only
    (user rules R1/R2, 2026-10-14)."""
    who = room_who(room)
    out: list[tuple[int, int, int]] = []
    seen: set[tuple[int, int]] = set()
    for cell in room.get("feature_cells") or []:
        if not (isinstance(cell, (list, tuple)) and len(cell) == 3
                and all(isinstance(v, int) for v in cell)):
            raise ValueError(
                f"{who}: feature cell {cell!r} must be [row, col, tile]")
        row, col, tile = cell
        if tile == VCRUNCH:
            raise ValueError(f"{who}: {VCRUNCH_REMOVED}")
        if tile not in FEATURE_TILES:
            raise ValueError(
                f"{who}: feature tile {tile} is not a feature tile "
                f"({FEATURE_NAME} — 10/12)")
        if not 0 <= row < SHAPE_ROWS:
            raise ValueError(
                f"{who}: feature row {row} out of 0..{SHAPE_ROWS - 1}")
        if not 0 <= col < WIDTH:
            raise ValueError(
                f"{who}: feature col {col} out of 0..{WIDTH - 1} (D7 grid)")
        # phase: the middle band (row 1). hcrunch: row 1 (band 2) or row 2
        # (band 3) - the generator picks it from how the player first enters.
        if row != 1 and not (tile == HCRUNCH and row == 2):
            raise ValueError(
                f"{who}: {FEATURE_NAME[tile]} at row {row} — special features "
                "live on the middle band (row 1); a hcrunch may use row 2 too")
        if (row, col) in seen:
            raise ValueError(f"{who}: duplicate feature cell (row {row}, col {col})")
        seen.add((row, col))
        out.append((row, col, tile))
    # NOTE: the "one special kind per room" rule is NOT enforced here — the
    # per-cell list is also used to probe mixed grids. convert_room.lines()
    # (special_kinds) and verify_build's room loop own that gate.
    return out


def room_door_flag(room: dict) -> bool:
    """True when the ROOM carries a LOCKED_DOOR async strip (was MetaB b7)."""
    return any(
        len(p) >= 3 and p[2] == LOCKED_DOOR
        and (p[3] if len(p) == 4 else 0) == 0
        for p in room_patches(room)
    )


def room_m1_door_flag(room: dict) -> bool:
    """True when the ROOM carries a LOCKED_DOOR door (MetaA b3).

    Since Phase 5 (2026-10-17) BOTH halves use the M1 strip: a side-1 door is
    the left door, a side-0 door is authored as the right door (MetaA b0=1).
    """
    return any(
        len(p) >= 3 and p[2] == LOCKED_DOOR
        for p in room_patches(room)
    )


def async_kinds(room: dict) -> list[str]:
    """Special-feature kinds present in a ROOM's async: door first, then
    phase/hcrunch by tile id."""
    kinds: list[str] = []
    if room_door_flag(room):
        kinds.append("door")
    for t in sorted({c[2] for c in room_feature_cells(room)}):
        if t in FEATURE_NAME:
            kinds.append(FEATURE_NAME[t])
    return kinds


def rows_from_json(room: dict, models_by_id: dict = None) -> list[str]:
    # If room has model_id and models are available, look up tiles from model
    model = None
    if models_by_id and "model_id" in room:
        model = models_by_id.get(room["model_id"])
        if model:
            tiles = model.get("tiles", [])
            width = model.get("width", WIDTH)
        else:
            tiles = room.get("tiles", [])
            width = room.get("width", WIDTH)
    else:
        tiles = room.get("tiles", [])
        width = room.get("width", WIDTH)
    if width != WIDTH:
        raise ValueError(f"room {room.get('room_id')}: width {width} != {WIDTH}")
    if len(tiles) % WIDTH or len(tiles) // WIDTH not in MODEL_ROWS:
        raise ValueError(
            f"room {room.get('room_id')}: expected {WIDTH} columns x one of "
            f"{MODEL_ROWS} rows of tiles, got {len(tiles)}")
    n_rows = len(tiles) // WIDTH
    # mid_band_type (0/absent = Rock Solid, 1 = Hot): the selector is
    # authoritative for row 1 — every non-AIR cell there becomes 'H'.
    # Rows 0/2 never get hot; a legacy tile 8 there coerces to '#'.
    # Phase is FORBIDDEN on the hot band (rule 2026-10-12: hot and
    # blinking are mutually exclusive). Hcrunch is allowed on hot: its cells
    # keep the 'C' char (the band's other cells are H).
    hot = bool((model if model else room).get("mid_band_type", 0))
    who = room_who(room)
    feats = {(r, c): t for r, c, t in room_feature_cells(room)}
    if feats and hot and any(t == PHASE for t in feats.values()):
        raise ValueError(
            f"{who}: phase on the hot middle band — hot and blinking are "
            "mutually exclusive (turn the hot flag off)")
    rows = []
    for y in range(n_rows):
        line = []
        for x in range(WIDTH):
            t = tiles[y * WIDTH + x]
            if t == LOCKED_DOOR:
                raise ValueError(
                    f"{who}: tile 9 LOCKED_DOOR belongs in asym_patches "
                    "(async strip), not the grid")
            if t in FEATURE_TILES:
                raise ValueError(
                    f"{who}: model grid carries feature tile "
                    f"{FEATURE_NAME[t]} — features live on the ROOM now "
                    "(room.feature_cells); migrate with "
                    "tools/migrate_async_to_rooms.py")
            if (y, x) in feats:
                line.append(tile_to_char(feats[(y, x)]))
            elif y == 1 and hot and t != 0:
                line.append("H")
            else:
                line.append(tile_to_char(t))
        rows.append("".join(line))
    return rows


def resolve_asym_patches(model: dict, room: dict,
                         left_rows: list[str], who: str | None = None
                         ) -> tuple[list[str] | None, int, int, bool, bool] | None:
    """D3 asym_patches -> (right rows|None, ball x, m1 x), or None (no patches).

    Right rows are in right_col order (col 0 = center-adjacent); they start
    as the mirror of the left rows and get the patches applied on top.
    None (first element) = no right-side patches at all (the right half
    stays the plain mirror — no ball asymmetry, no Right* block emitted).

    ball x (D6, Phase 2): one SetObjectXPos arg for the whole cave frame.
    Calibrated object model (kernel S6b): arg A draws clocks [A-7, A];
    right_col c occupies clocks [80+8c, 87+8c] (2 display cols x 4 clks,
    right half starts at 80) -> A = 87 + 8c (c=0..9 -> 87..159).

    m1 x (D6, Phase A): left cell l occupies clocks [8l, 8l+7] ->
    SetObjectXPos arg A = 7 + 8l (0 = no M1 patch). ENAM1 is a whole-cave
    latch (PositionBallM1), so per-band visibility comes from the WALL-HIDE
    guard below, not a band gate.

    Patch formats (JSON arrays of ints — the editor round-trips them):
      [row, col, tile]            right side (ball) — legacy, unchanged
      [row, col, tile, side]      side 0 = right (ball), 1 = left (M1)

    D6/D6+M1 envelope (fail loudly):
      - row in bands 0..2, col in 0..9 (D7 grid), side in {0, 1};
      - TWO patches max (2 blocks: stacked on two bands, or a pair on one
        band); duplicate (row, col, side) rejected;
      - ONE column per side: all right patches share one right_col (single
        ball x), all left patches share one left cell (single M1 x); the
        two sides may use different columns (case 3: side-by-side blocks);
        same side + same band + two different x is physically impossible
        (one ball/M1, one x each) and falls out of this rule;
      - ball patches additive-only (target open where the mirror cell is
        wall — the ball can only ADD paint); a run wider than 1 cell needs
        >1 column, so the single-column rule rejects it too;
      - M1 patches must PAINT (tile solid — M1 only adds color) and pass
        the wall-hide guard: because ENAM1 latches the whole cave, the M1
        cell must be wall (#/H) in every band WITHOUT an M1 patch (PF
        priority hides the parked M1 there) and open in every band WITH
        one (a wall cell would hide the patch it claims to show).
        Ball mask and M1 mask may differ.
    """
    patches = room_patches(room)
    if not patches:
        return None
    mid = model.get("id")
    who = who or room_who(room)
    if len(patches) > 2:
        raise ValueError(
            f"{who}: {len(patches)} asym patches — envelope allows "
            f"TWO blocks max (stacked on two bands, or a pair on one band)")
    right_cols: set[int] = set()
    left_cols: set[int] = set()
    left_patch_rows: set[int] = set()
    seen: set[tuple[int, int, int]] = set()
    has_right = False
    m1_door_right = False
    n_rows = len(left_rows)
    right = ["".join(left_rows[y][WIDTH - 1 - k] for k in range(WIDTH))
             for y in range(n_rows)]
    for p in patches:
        if not (isinstance(p, (list, tuple)) and len(p) in (3, 4)
                and all(isinstance(v, int) for v in p)):
            raise ValueError(
                f"{who}: asym patch {p!r} must be [row, col, tile] or "
                f"[row, col, tile, side] (side 0 = right/ball, 1 = left/M1)")
        side = p[3] if len(p) == 4 else 0
        if side not in (0, 1):
            raise ValueError(
                f"{who}: patch {p!r} side {side} not in 0 (right/ball) "
                f"1 (left/M1)")
        row, col, tile = p[0], p[1], p[2]
        if (row, col, side) in seen:
            raise ValueError(
                f"{who}: duplicate asym patch (row {row}, col {col}, "
                f"side {side}) — the same cell twice is one block")
        seen.add((row, col, side))
        if tile in FEATURE_TILES:
            raise ValueError(
                f"{who}: tile {tile} is a grid tile — feature tiles "
                "(phase/hcrunch) cannot be asym patches")
        if tile == LOCKED_DOOR:
            # A door has to lead somewhere: the cells either side of it (in
            # DISPLAY space) must be open, or it is a door inside a wall.
            # side 0 paints display column WIDTH+col, whose cells map back to
            # left column WIDTH-1-col; side 1 paints left column col.
            dcol = (WIDTH - 1 - col) if side == 0 else col
            for nb, side_name in ((dcol - 1, "left"), (dcol + 1, "right")):
                if not 0 <= nb < WIDTH:
                    continue          # room edge / mirror seam: out of scope
                if left_rows[row][nb] in "#H":
                    raise ValueError(
                        f"{who}: LOCKED_DOOR at row {row} col {col} has a "
                        f"WALL on its {side_name} (left col {nb}) — the door "
                        f"leads nowhere. Open that cell or move the door.")
            if row != 1:
                raise ValueError(
                    f"{who}: LOCKED_DOOR patch at row {row} — the "
                    "door lives on the middle band (row 1)")
            if model.get("mid_band_type"):
                raise ValueError(
                    f"{who}: LOCKED_DOOR on the hot middle band — "
                    "turn the hot flag off (door and hot are mutually "
                    "exclusive)")
        if not 0 <= row < len(left_rows):
            raise ValueError(
                f"{who}: patch row {row} out of 0..{len(left_rows) - 1}")
        if not 0 <= col < WIDTH:
            raise ValueError(
                f"{who}: patch col {col} out of 0..{WIDTH - 1} (D7 grid)")
        char = tile_to_char(tile)
        if side == 0 and tile == LOCKED_DOOR:
            # Phase 5: a RIGHT-half door is drawn by the M1 strip (yellow
            # COLUP1, OvM1Block collision, key touch-unlock), positioned on
            # the right by MetaA b0=1 (bank2 StageBandTab M1OffTab). No ball.
            m1_door_right = True
            left_cols.add(col)
            left_patch_rows.add(row)
            continue
        if side == 1:
            # M1: paints wall-colored color over an OPEN left cell.
            if char not in "#H":
                raise ValueError(
                    f"{who}: M1 patch at row {row} col {col} must paint "
                    f"a wall tile (M1 only adds color, tile {tile!r} is open)")
            left_cols.add(col)
            left_patch_rows.add(row)
            continue
        mirror = left_rows[row][WIDTH - 1 - col]
        if char == "." and mirror in "#H":
            raise ValueError(
                f"{who}: subtractive patch at row {row} col {col} "
                f"(opens a cell whose mirror is wall — D6 is additive-only)")
        right_cols.add(col)
        has_right = True
        right[row] = right[row][:col] + char + right[row][col + 1:]
    if len(right_cols) > 1:
        raise ValueError(
            f"{who}: ball patches span columns {sorted(right_cols)} — "
            f"envelope allows exactly ONE column-x per side (single ball x; "
            f"a run wider than 1 cell needs >1 column and is rejected too)")
    side0_tiles = {p[2] for p in patches
                   if len(p) >= 3 and (p[3] if len(p) == 4 else 0) == 0}
    if LOCKED_DOOR in side0_tiles and len(side0_tiles) > 1:
        others = sorted(t for t in side0_tiles if t != LOCKED_DOOR)
        raise ValueError(
            f"{who}: side-0 patches mix LOCKED_DOOR with tile(s) "
            f"{others} — a door model's async patches must ALL be "
            "LOCKED_DOOR")
    side1_tiles = {p[2] for p in patches if len(p) >= 4 and p[3] == 1}
    if LOCKED_DOOR in side1_tiles and len(side1_tiles) > 1:
        others = sorted(t for t in side1_tiles if t != LOCKED_DOOR)
        raise ValueError(
            f"{who}: side-1 patches mix LOCKED_DOOR with tile(s) "
            f"{others} — a door model's M1 patches must ALL be LOCKED_DOOR")
    m1_door = (LOCKED_DOOR in side1_tiles) or m1_door_right
    if len(left_cols) > 1:
        raise ValueError(
            f"{who}: M1 patches span columns {sorted(left_cols)} — "
            f"envelope allows exactly ONE column-x per side (single M1 x)")
    m1_x = 0
    if left_cols:
        m1_col = next(iter(left_cols))
        # A right-half door's M1 bar sits at x = 87 + 8*col, i.e. DISPLAY
        # column WIDTH + col, whose playfield cell is the MIRROR of left column
        # WIDTH-1-col. That mirrored cell is the only one the strip can paint
        # (MetaA b0 selects the +79 offset, deterministically), so the
        # envelope test belongs on it alone. Checking {col, WIDTH-1-col} (the
        # pre-2026-10-23 rule) rejected legal placements: a door at col 6 on a
        # 10-cell half paints display col 16 = left col 3, yet the guard also
        # demanded left col 6 be wall-or-patched (user report).
        cols = ({WIDTH - 1 - m1_col} if m1_door_right else {m1_col})
        for b in range(len(left_rows)):
            for cc in sorted(cols):
                cell = left_rows[b][cc]
                if b in left_patch_rows and cell in "#H":
                    raise ValueError(
                        f"{who}: the async strip (col {cc}, band {b}) sits on "
                        f"a WALL cell, so the wall would hide the patch. Open "
                        f"that cell, or drop the patch for band {b} "
                        f"(wall-hide guard).")
                # a band-3 crunch (row 2) keeps its pair 0 solid at run time
                if (b not in left_patch_rows and cell not in "#H"
                        and not (cell == "C" and b == 2 and cc == 0)):
                    raise ValueError(
                        f"{who}: the async strip is ONE 1-px column painted "
                        f"across the whole cave (a single M1 line per frame), "
                        f"but band {b} col {cc} is open air and has no patch — "
                        f"it would show a stray line there. Fix: make band {b} "
                        f"col {cc} a wall, or add a patch for band {b} "
                        f"(wall-hide guard).")
        m1_x = 7 + 8 * m1_col
    ball_x = 87 + 8 * next(iter(right_cols)) if has_right else 0
    if has_right and model.get("mid_band_type"):
        # Ball patch cells on row 1 follow the middle-band selector too
        # (rows_from_json already promoted the mirrored base cells).
        right[1] = "".join("H" if c == "#" else c for c in right[1])
    return (right if has_right else None), ball_x, m1_x, m1_door, m1_door_right


def model_specials(model: dict) -> list[str]:
    """Special-feature kinds still encoded on a MODEL — must be EMPTY since
    the async move (2026-10-17). Kept as the migration tripwire."""
    kinds: list[str] = []
    if model.get("asym_patches"):
        kinds.append("door/strip")
    for t in sorted(set(model.get("tiles") or [])):
        if t in FEATURE_NAME:
            kinds.append(FEATURE_NAME[t])
    return kinds


def check_model_objects(model: dict, who: str) -> None:
    """MODEL-level static rules + the async-migration tripwire.

    Async (asym strips + feature cells) lives on the ROOM since 2026-10-17, so
    a model carrying either key is stale data: the per-room rules (special
    alone, object caps) are enforced in check_rooms_against_models instead.
    Raft stays model-level (it is a static grid object, row 2 only)."""
    stale = model_specials(model)
    if stale:
        raise ValueError(
            f"{who}: model still carries async {stale} — async lives on the "
            "ROOM now (room.asym_patches / room.feature_cells); migrate with "
            "tools/migrate_async_to_rooms.py")
    w = int(model.get("width", WIDTH))
    tiles = model.get("tiles") or []
    h = (len(tiles) // w) if w else 0
    for i, t in enumerate(tiles):
        if t == RAFT and i // w != h - 1:
            raise ValueError(
                f"{who}: RAFT at row {i // w} — the raft lives on the "
                "bottom band (the water strip row)")


def units_per_band(model: dict | None) -> int:
    """Display rows (12 px each) per drawn band: 4 on a 3-row model, 3 on a
    4-row one. Object y is always in those 12-px display rows (0..11), so the
    band index is y // units — never y // 4 once a model carries four bands.
    """
    if not model:
        return 4
    w = int(model.get("width", WIDTH)) or WIDTH
    h = (len(model.get("tiles") or []) // w) or 3
    return max(1, 12 // h)


BAND_RULE_HARD = True    # the generator's final separation pass keeps the live
                         # stage clean (2026-10-25), so a same-band room is a
                         # build error now, not a warning — but only for the
                         # SHIPPED stage: `--stage` sets OBJECT_BANDS_STRICT.
                         # Frozen/test fixtures are deliberately synthetic
                         # (one enemy + the miner in one band, to drive
                         # collision tests) and keep the warning.
OBJECT_BANDS_STRICT = False
# Synthetic test stages (tools/test_stage_json.py builds one from the frozen
# fixtures) legitimately park two objects in one band to drive collision tests.
# SAVIOR_OBJECT_BANDS=warn keeps the warning form for them; the shipped stage
# never sets it, so build.sh stays strict.
_OBJECT_BANDS_DEFAULT_STRICT = os.environ.get("SAVIOR_OBJECT_BANDS") != "warn"
_BAND_WARNED: set[str] = set()   # one line per room (the pass runs twice)


def check_rooms_against_models(rooms: list[dict], models_by_id: dict,
                               who_prefix: str,
                               miner_room: int = -1,
                               miner_y: float | None = None,
                               room_miner_x: float | None = None) -> None:
    """Per-room object rules against the room's model special (2026-10-14).

    hcrunch rooms: no objects at all. Door rooms: at most one
    enemy, and never a key/lamp/miner. Raft models need water rooms
    (bottom_band). Tentacles live in the water on the bottom band.
    """
    if not models_by_id:
        return
    for index, room in enumerate(rooms):
        model = models_by_id.get(room.get("model_id"))
        if model is None:
            continue
        who = f"{who_prefix} room {index + 1} (model {model['id']})"
        kinds = async_kinds(room)
        enemies = room.get("enemies") or []
        lamps = room.get("lamps") or []
        miner = miner_room == index
        if "hcrunch" in kinds:
            if enemies or lamps or miner:
                raise ValueError(
                    f"{who}: hcrunch room has objects (enemies/lamps/miner) "
                    "— the crunch band needs the sprite slot")
        if "door" in kinds:
            if len(enemies) > 1:
                raise ValueError(
                    f"{who}: door room has {len(enemies)} enemies — at "
                    "most ONE enemy per door room")
            if any(int(e.get("type", 0)) in (6, POWER_CELL, EXTRA_MINER)
                   for e in enemies):
                raise ValueError(
                    f"{who}: door room has a KEY/power-cell enemy — door "
                    "rooms allow a single non-key enemy only")
            if lamps or miner:
                raise ValueError(
                    f"{who}: door room has a lamp/miner — door rooms allow "
                    "a single enemy only")
        # --- MINER SEAT (user rule 2026-10-24, level 5 room 5) ---------------
        # The playfield has PRIORITY over sprites (CTRLPF D2), so the miner is
        # invisible wherever the PF cell he occupies is SOLID. His y (96 px on a
        # 4-band room) is the FLOOR BAND's top edge minus 12, i.e. the LAST 12
        # lines of the band ABOVE the floor — so the cell under him must be
        # solid (he stands) and the cell he OCCUPIES must be air (he shows).
        # 2026-10-24: the generator put him inside band 2's slab; every check
        # only compared miner_y to a CONSTANT, never to the PF it lands on.
        if miner and miner_y is not None:
            rows = rows_from_json(room, models_by_id)
            unit = units_per_band(model)
            band = int(float(miner_y)) // unit
            cell = int(float(room_miner_x if room_miner_x is not None else 0))
            for c in (cell, cell + 1):
                if not (0 <= band < len(rows) and 0 <= c < len(rows[band])):
                    continue
                if rows[band][c] in "#H":
                    raise ValueError(
                        f"{who}: the miner is drawn inside a WALL (band {band}, "
                        f"cell {c} is '{rows[band][c]}') — the playfield has "
                        "priority over sprites, so he is invisible. Carve a "
                        "niche in that cell above his rock")
            below = band + 1
            if (below < len(rows) and 0 <= cell < len(rows[below])
                    and rows[below][cell] not in "#H"):
                raise ValueError(
                    f"{who}: the miner has no floor under him (band {below}, "
                    f"cell {cell} is '{rows[below][cell]}') — he must stand on "
                    "a solid cell, not swim/fly")
        # --- EXTRA MINERS (record type 15, 2026-10-26) ------------------------
        # Same seat rule as the level's own miner: the playfield has priority
        # over sprites, so the cells he occupies must be air and the cell under
        # his feet solid. The kernel draws a record's sprite from y * 12 px; he stands
        # with his feet on the ground: top = band edge - 12 px (see below).
        extras_here = [e for e in enemies if int(e.get("type", 0)) == EXTRA_MINER]
        if extras_here:
            if len(extras_here) > 1 or miner:
                raise ValueError(
                    f"{who}: an extra miner shares the room with "
                    f"{'the level miner' if miner else 'another extra miner'} - "
                    "one rescue per room")
            rows = rows_from_json(room, models_by_id)
            e = extras_here[0]
            ypx = px(float(e.get("y", 0)), 12)
            # He stands with his feet ON the ground: his 9 art rows (2026-10-26,
            # no feet) end on the band's last line, so his top is 9 px above the
            # band edge - 27 / 63 / 99 px for bands 0 / 1 / 2 (stage y 2.25 / 5.25 /
            # 8.25; the editor snaps to these). +-3 px is accepted, which also
            # keeps data placed with the old 12-row art loading.
            band = next((b for b in range(3) if abs(ypx - (36 * (b + 1) - 9)) <= 3),
                        None)
            if band is None:
                raise ValueError(
                    f"{who}: extra miner at y={e.get('y')} ({ypx} px) - he stands "
                    "with his feet on the ground: y 2.25, 5.25 or 8.25 (top 27, 63 or 99 px)"
                    "; place him again with the editor brush, which snaps him")
            x_px = px(float(e.get("x", 0)), 4)
            cols = {min(19, x_px // 8), min(19, (x_px + 7) // 8)}
            mid = min(19, (x_px + 3) // 8)

            def _cell(f):               # full-map column -> model cell (mirror)
                return f if f < 10 else 19 - f
            for f in sorted(cols):
                c = _cell(f)
                if (0 <= band < len(rows) and 0 <= c < len(rows[band])
                        and rows[band][c] in "#H"):
                    raise ValueError(
                        f"{who}: the extra miner is drawn inside a WALL (band "
                        f"{band}, cell {c} is '{rows[band][c]}') - he is "
                        "invisible there; carve a niche above his rock")
            below = band + 1
            c = _cell(mid)
            if (below < len(rows) and 0 <= c < len(rows[below])
                    and rows[below][c] not in "#H"):
                raise ValueError(
                    f"{who}: the extra miner has no floor under him (band "
                    f"{below}, cell {c} is '{rows[below][c]}') - he must stand "
                    "on a solid cell")
        # --- one object per 48-line BAND, the miner included -----------------
        # The kernel has ONE GRP1: StageSlot1 pairs two objects only when they
        # are in different bands (tools/test_slot1_pair.py). Two objects on the
        # same scanlines keep the 30 Hz rotation, which reads as flicker.
        # Tile row -> px = row*12, band = px//48 = row//4.
        seated = [(f"enemy {i}", float(e.get("y", 0)))
                  for i, e in enumerate(enemies)]
        seated += [(f"lamp {i}", float(l.get("y", 0)))
                   for i, l in enumerate(lamps)]
        if miner and miner_y is not None:
            seated.append(("the miner", float(miner_y)))
        bands: dict[int, list[str]] = {}
        for what, tile in seated:
            bands.setdefault(int(tile) // units_per_band(model), []).append(what)
        for band, whats in sorted(bands.items()):
            if len(whats) > 1:
                msg = (f"{who}: {len(whats)} objects in band {band} "
                       f"({', '.join(whats)}) — one GRP1 cannot draw them on "
                       "the same scanlines; move one into another band "
                       "(the miner counts as an occupant)")
                if BAND_RULE_HARD and OBJECT_BANDS_STRICT:
                    raise ValueError(msg)
                if msg not in _BAND_WARNED:
                    _BAND_WARNED.add(msg)
                    print(f"WARN: {msg}")
        # --- no two objects on one display COLUMN (user rule 2026-10-25) -----
        # Different bands CAN be paired by StageSlot1, but objects move inside
        # their band (moth/bat/snake patrol rows), so a shared column means they
        # periodically land on the same scanlines: the pairing drops for that
        # frame and the 30 Hz rotation returns — the "lots of flicker" report
        # (level 5 room 2, both enemies at column 19). Keep >= 3 columns apart.
        unit = units_per_band(model)
        placed = [(f"enemy {i}", float(e.get("x", 0)), float(e.get("y", 0)))
                  for i, e in enumerate(enemies)]
        placed += [(f"lamp {i}", float(l.get("x", 0)), float(l.get("y", 0)))
                   for i, l in enumerate(lamps)]
        for a in range(len(placed)):
            for b in range(a + 1, len(placed)):
                na, xa, ya = placed[a]
                nb, xb, yb = placed[b]
                if int(ya) // unit == int(yb) // unit:
                    continue            # the band rule above owns that case
                if abs(int(round(xa)) - int(round(xb))) >= 3:
                    continue
                msg = (f"{who}: {na} and {nb} share display column "
                       f"{int(round(xa))} — one GRP1, and objects move inside "
                       "their band, so they will end up on the same scanlines "
                       "(30 Hz rotation = flicker). Keep them >= 3 columns "
                       "apart")
                if OBJECT_BANDS_STRICT:
                    raise ValueError(msg)
                if msg not in _BAND_WARNED:
                    _BAND_WARNED.add(msg)
                    print(f"WARN: {msg}")
        tiles = model.get("tiles") or []
        if any(t == RAFT for t in tiles) and not room.get("bottom_band"):
            raise ValueError(
                f"{who}: model has RAFT tiles but the room is not water "
                "(bottom_band=false)")
        bottom_rows = None
        for e in enemies:
            etype = int(e.get("type", 0))
            if etype not in (3, RAFT_ENTITY):   # TENTACLE / RAFT
                continue
            what = "tentacle" if etype == 3 else "raft"
            if not room.get("bottom_band"):
                raise ValueError(
                    f"{who}: {what} in a room without the bottom band — "
                    f"{what}s live in the water")
            row = int(float(e.get("y", 0))) // units_per_band(model)
            _w = int(model.get("width", WIDTH)) or WIDTH
            _mbot = (len(model.get("tiles") or []) // _w) - 1
            if row != _mbot:
                raise ValueError(
                    f"{who}: {what} at display row {e.get('y')} — {what}s "
                    f"live on the bottom band (model row {_mbot})")
            if etype != RAFT_ENTITY:
                continue
            # The moving raft floats on OPEN water: its spawn cell must be
            # water (an open model cell), never a ledge/wall, so it can start
            # patrolling immediately (user rule: "placed only above water").
            if bottom_rows is None:
                bottom_rows = rows_from_json(room, models_by_id)
            ex = float(e.get("x", 0))
            if not 0 <= ex <= 39:
                raise ValueError(f"{who}: raft x={e.get('x')} out of 0..39")
            dcol = int(ex)
            cell = dcol // 2 if dcol < 20 else (39 - dcol) // 2
            if bottom_rows[-1][cell] != ".":
                raise ValueError(
                    f"{who}: raft at display col {dcol} sits on "
                    f"{bottom_rows[-1][cell]!r} — the raft floats on OPEN "
                    "water (paint the cell as air)")


# C1 (2026-10-20) — grid-position connections (LEVEL_FORMAT = 2).
# A room stores ONE byte: (x - level_min_x) << 4 | (y - level_min_y), each
# nibble 0..14. Nibble 15 is the "no room" sentinel and is never emitted, so
# the runtime exit scan can step a neighbour position with plain byte
# arithmetic: a wrap at a grid edge (x-1 at x=0, y+1 at y=14, ...) always
# lands in a nibble-15 byte, which no room owns -> "no exit", with no guard
# code. Per-axis span 15 (225 cells), i.e. up to 20 rooms/level with room to
# spare (the old nibble-room-index pack capped a level at 15 ROOMS).
POSITION_SPAN = 15


def position_bytes(rooms: list[dict]) -> list[int]:
    """Per-room `(x<<4|y)` grid-position byte, normalised to the level origin.

    Connections are NOT stored any more: they are the JSON's room_x/room_y
    adjacency, resolved at run time by scanning this column (bank2
    ExitScanB2, cold path). Normalising per level keeps adjacency while
    letting a level sit anywhere in the editor grid (level 4 uses room_x=-1).
    """
    xs = [int(room.get("room_x", 0)) for room in rooms]
    ys = [int(room.get("room_y", 0)) for room in rooms]
    if not rooms:
        raise ValueError("level has no rooms")
    min_x, min_y = min(xs), min(ys)
    span_x, span_y = max(xs) - min_x, max(ys) - min_y
    if span_x >= POSITION_SPAN or span_y >= POSITION_SPAN:
        raise ValueError(
            f"level spans {span_x + 1} columns x {span_y + 1} rows — the "
            f"grid-position byte supports {POSITION_SPAN} x {POSITION_SPAN} "
            "cells (nibble 15 is the no-room sentinel); move the rooms closer")
    result: list[int] = []
    owner: dict[int, int] = {}
    for index, room in enumerate(rooms):
        pos = ((int(room.get("room_x", 0)) - min_x) << 4) | (
            int(room.get("room_y", 0)) - min_y)
        if pos in owner:
            raise ValueError(
                f"rooms {owner[pos]} and {index} share grid position "
                f"({room.get('room_x')}, {room.get('room_y')}) — exits are "
                "resolved by scanning positions, so positions must be unique")
        owner[pos] = index
        result.append(pos)
    return result


def extra_miner_mask(rooms: list, level_n: int, miner_room: int) -> int:
    """Parity mask of the level's EXTRA miners (record type 15) -> LevelDataTable
    +0 b6-5. The kernel keeps "miners still to rescue" in LevelStartRoom b6-4: b4
    = the level's own miner, b5/b6 = the extras by room parity (RoomNo & 1). So
    at most two extras, in rooms of different parity, and the room numbers must
    fit b4-0 (the mask took b6-5 of the byte).
    """
    if miner_room >= 32 or len(rooms) > 32:
        raise ValueError(
            f"level {level_n}: miner room {miner_room} / {len(rooms)} rooms - "
            "the level entry keeps the miner room in 5 bits (max 32 rooms)")
    mask = 0
    seen: dict[int, int] = {}
    for index, room in enumerate(rooms):
        for enemy in room.get("enemies") or []:
            if int(enemy.get("type", 0)) != EXTRA_MINER:
                continue
            bit = index & 1
            if bit in seen:
                raise ValueError(
                    f"level {level_n}: extra miners in rooms {seen[bit]} and "
                    f"{index} share parity {bit} (they would share one "
                    "'rescued' bit) - move one to a room of the other parity, "
                    "and at most two extras per level")
            seen[bit] = index
            mask |= 1 << bit
    return mask


def px(value, per_tile: int) -> int:
    """Tile-coordinate float -> game pixel byte (x: 8 px/tile, y: 12 px/tile)."""
    return int(round(float(value) * per_tile))


def enemy_x_px(column: float) -> int:
    """Full-stage display column (0..39) -> requested sprite X (game pixels).

    SetObjectXPos pins the sprite's requested X, but the TIA coarse/fine grid
    renders its visible LEFT edge with an offset: 4 px below X=15 and 7 px from
    X=15 up (the same offsets PlayerHitsMap compensates for). Without a
    correction every enemy square shows one playfield block (4 px) further left
    than the editor column it was placed on. Request X = target + offset so the
    visible square lands exactly on the chosen column (4 px per block).
    """
    target = px(column, 4)
    return target + 4 if target < 11 else target + 7


def spider_sweep_free(y_rows: float, rows: list, col: int) -> bool:
    """True when the spider's 24 px sweep has a wall-free column on at least one side
    (same rule as the editor's SpiderSweepFreeIn)."""
    top = px(y_rows, 12)
    band_px = 144 // len(rows)

    def blocked(lo: int, hi: int) -> bool:
        if lo < 0 or hi > 143:
            return True
        for b in range(lo // band_px, min(hi // band_px, len(rows) - 1) + 1):
            for c in (col, col + 1):
                c = max(0, min(39, c))
                f = c // 2
                cell = f if f < 10 else 19 - f
                if 0 <= cell < len(rows[b]) and rows[b][cell] in "#H":
                    return True
        return False

    return not blocked(top, top + 24 + 14) or not blocked(top - 24, top + 14)


def spider_forced_dir(y_rows: float, rows: list | None = None,
                      col: int = 0) -> int:
    """+1 / -1 when a spider at this y (12-px rows) must sweep down / up, else 0.

    A direction is blocked when its swept extent leaves the 144-px cave (sweep
    24 px, 15-row sprite) or, given the room's band `rows` ('#'/'H' = wall) and
    the spider's display column, touches a wall cell above/below it (the 8 px
    sprite covers col and col+1). Exactly one blocked direction forces the other.
    Same rule as the editor's SpiderForcedDirIn (LevelData.hpp).
    """
    top = px(y_rows, 12)

    def blocked(lo: int, hi: int) -> bool:
        if lo < 0 or hi > 143:
            return True
        if not rows:
            return False
        band_px = 144 // len(rows)
        for b in range(lo // band_px, min(hi // band_px, len(rows) - 1) + 1):
            for c in (col, col + 1):
                c = max(0, min(39, c))
                f = c // 2
                cell = f if f < 10 else 19 - f
                if 0 <= cell < len(rows[b]) and rows[b][cell] in "#H":
                    return True
        return False

    can_down = not blocked(top, top + 24 + 14)
    can_up = not blocked(top - 24, top + 14)
    if can_down and not can_up:
        return 1
    if can_up and not can_down:
        return -1
    return 0


def moth_forced_dir(y_rows: float, rows: list | None, col: int) -> int:
    """+1 / -1 when a moth's FIRST leg must go right / left, else 0.

    The moth patrols spawn +-8 columns (32 px) and turns at walls and the
    screen edge; a side is blocked when a wall (in the bands its 14-row sprite
    and +-6 px bob touch) or the screen edge lies in that range. Exactly one
    blocked side forces the other. Same rule as the editor's MothForcedDirIn.
    """
    top = px(y_rows, 12)

    def wall_at(c: int) -> bool:
        if c < 0 or c > 39:
            return True
        if not rows:
            return False
        band_px = 144 // len(rows)
        lo = max(0, min(143, top - 6)) // band_px
        hi = max(0, min(143, top + 13 + 6)) // band_px
        f = c // 2
        cell = f if f < 10 else 19 - f
        return any(0 <= cell < len(rows[b]) and rows[b][cell] in "#H"
                   for b in range(lo, min(hi, len(rows) - 1) + 1))

    right = any(wall_at(col + 1 + k) for k in range(1, 9))
    left = any(wall_at(col - k) for k in range(1, 9))
    if left and not right:
        return 1
    if right and not left:
        return -1
    return 0


def level_number_from_path(path: Path) -> int:
    """Level number from the input file name (level_002.json -> 2), else 0."""
    match = re.search(r"level_(\d+)", path.stem, re.IGNORECASE)
    return int(match.group(1)) if match else 0


# --- C5 (2026-10-20): async extras records ---------------------------------
# Feature kind nibble in the 1 B/feature entries (the record class byte in the
# extras FEATURE record stream is $80 phase / $82 hcrunch; the extras byte
# uses compact kinds).
EXTRAS_PHASE = 1
EXTRAS_HCRUNCH = 2


def _parse_hot_line(line: str) -> list[int]:
    """`  .byte $08, 4, 1, 2, 1  ; note` -> [8, 4, 1, 2, 1]."""
    payload = line.split(".byte", 1)[1].split(";")[0]
    return [int(v.strip().lstrip("$"), 16) for v in payload.split(",")]


def room_extras(room: dict, model: dict, rows: list[str],
                who: str) -> tuple[bytes, int]:
    """Build one C5 extras record for an async room: (bytes, n_features).

    Layout: flags, MetaA, MetaB, 1 B/patch, 1 B/feature, then [features] the
    room's FEATURE-record stream (count + 5 B records).
    The meta pair is the retired `TilePF0+9/+10` payload; the patch list is
    the live geometry the loader derives the MetaA band mask from (asserted
    here so the two encodings cannot drift).

    C11 (2026-10-21): the record stream holds FEATURE records only ($80 phase
    / $82 hcrunch) — the shape's static hot cells and the M1 block cell are
    no longer copied here. Hot collision is derived from the PF row 1 the
    loader expands (a feature room's phase/hcrunch cells MOVE PF bits every
    VBL, so the live PF is the correct source), and the M1 block cell is
    re-derived from the patch list at load (`RoomM1Hot`).
    """
    res = resolve_asym_patches(model, room, rows, who)
    asym, ball_x, m1_x, m1_door, m1_right = (
        res if res else (None, 0, 0, False, False))
    hot = bool(model.get("mid_band_type"))
    # N=4 (2026-10-24): compare the DRAWN bands, so the gate mask has one bit
    # per band and band 3 gets its own (MetaB b4) instead of the old mirror.
    bands = convert_room.band_map(len(rows))
    meta_a, meta_b = convert_room.meta_bytes(
        convert_room.pad_rows(rows),
        asym_rows=convert_room.pad_rows(asym) if asym else None,
        asym_ball_x=ball_x, asym_m1_x=m1_x,
        hot=hot, door=False, m1_door=m1_door, m1_right=m1_right, source=who)
    patch_bytes: list[int] = []
    derived_mask = 0
    for patch in room_patches(room):
        row, col = patch[0], patch[1]
        side = patch[3] if len(patch) == 4 else 0
        # The stored row IS the drawn band: ExtrasLoad stages gates straight
        # from it, and the loader/kernel have no idea how many rows the model
        # authors (a 3-row grid's row 2 lives in band 3, band 2 is AIR).
        band = bands[row]
        patch_bytes.append((band << 6) | (side << 4) | col)
        # The ball band gate is for BALL strips only. A side-0 LOCKED_DOOR is
        # drawn by M1 (m1_right) and paints no ball, so it must not contribute
        # to the mask (2026-10-23: a right-side door tripped this check).
        if side == 0 and patch[2] != LOCKED_DOOR:
            derived_mask |= 1 << band   # ball band gate (MetaA b0-2/b3=MetaB b4)
    # MetaA bit 0 is the ball gate for a plain strip, but m1_right for a door
    # ("door band mask is $02 -> b0 free"), so mask it out when m1_right is set.
    packed_mask = ((meta_a & 0x07) | (0x08 if meta_b & 0x10 else 0))
    meta_mask = (packed_mask & 0x06) if m1_right else packed_mask
    if meta_mask != derived_mask:
        raise ValueError(
            f"{who}: band gate mask ${meta_mask:02x} != the side-0 patch "
            f"bands ${derived_mask:02x} — the extras patch list and the packed "
            "meta drifted")
    feats = room_feature_cells(room)
    feature_bytes: list[int] = []
    if feats:
        kinds = {t for _r, _c, t in feats}
        if len(kinds) != 1:
            raise ValueError(
                f"{who}: mixed special features {sorted(kinds)} — special "
                "features are alone per room")
        kind = kinds.pop()
        if room_door_flag(room):
            raise ValueError(
                f"{who}: door and feature cells in one room (door XOR "
                "phase XOR hcrunch)")
        if kind == HCRUNCH:
            cols = sorted(c for _r, c, _t in feats)
            rows_ = {r for r, _c, _t in feats}
            if len(rows_) != 1:
                raise ValueError(
                    f"{who}: hcrunch cells on rows {sorted(rows_)} — one row")
            # b4 = the crunch is on row 2 (band 3); clear = row 1 (band 2)
            feature_bytes.append((EXTRAS_HCRUNCH << 6)
                                 | (0x10 if rows_ == {2} else 0) | cols[-1])
        else:
            for _r, col, _t in sorted(feats, key=lambda f: f[1]):
                feature_bytes.append((EXTRAS_PHASE << 6) | col)
    if len(patch_bytes) > 3:
        raise ValueError(f"{who}: {len(patch_bytes)} extras patches > 3 "
                         "(flags b1-0)")
    if len(feature_bytes) > 15:
        raise ValueError(f"{who}: {len(feature_bytes)} feature bytes > 15 "
                         "(flags b5-2)")
    out = bytearray([len(patch_bytes) | (len(feature_bytes) << 2),
                     meta_a, meta_b])
    out += bytes(patch_bytes)
    out += bytes(feature_bytes)
    if feature_bytes:
        _hot_lines, feat_lines = convert_room.hot_records(
            rows, hot_m1=(), hot=hot, door=False, source=who)
        records = [_parse_hot_line(line) for line in feat_lines]
        out.append(len(records))
        for record in records:
            out += bytes(record)
    return bytes(out), len(feature_bytes)


def extras_record_lines(record: bytes, n_features: int, note: str) -> list[str]:
    """One `.byte` block for an extras record, with per-section comments."""
    flags = record[0]
    n_patch = flags & 0x03
    comment = (f"  ; {note}: {n_patch} patch(es), {n_features} feature(s)"
               f", MetaA ${record[1]:02x} MetaB ${record[2]:02x}")
    return [f"  .byte " + ", ".join(f"${b:02x}" for b in record) + comment]


def write_tables(level: dict, rooms: list[dict], positions: list[int],
                 output: Path, level_n: int, models_by_id: dict = None) -> None:
    prefix = f"LEVEL{level_n}"
    # Two wall colors: bands 0 and 2 use color 1; band 1 uses color 2.
    wall = nearest_byte(
        int(level.get('wall_r', 56)),
        int(level.get('wall_g', 104)),
        int(level.get('wall_b', 144)))
    wall2 = nearest_byte(
        int(level.get('wall2_r', 40)),
        int(level.get('wall2_g', 130)),
        int(level.get('wall2_b', 90)))
    miner_room = int(level.get("miner_room", 0))
    if int(level.get("miner_dir", -1)) > 0:
        miner_room |= 0x80  # kernel uses bit 7 as miner-facing-right flag
    extra_mask = extra_miner_mask(rooms, level_n, miner_room & 0x7F)
    # Power cells latch bit (room index & 3) of LevelStartRoom (kernel
    # CEH_KeyDisp): two cells in rooms that agree mod 4 would share a bit, so
    # collecting one would delete the other. Hard-fail at convert time.
    _cell_bits: dict[int, int] = {}
    for _ri, _room in enumerate(rooms):
        if any(int(e.get("type", 0)) == POWER_CELL and int(e.get("dir", 1)) >= 0   # a pack (dir < 0) has no latch bit
               for e in (_room.get("enemies") or [])):
            if (_ri & 3) in _cell_bits:
                raise ValueError(
                    f"level {level_n}: power cells in rooms {_cell_bits[_ri & 3]}"
                    f" and {_ri} share taken-bit {_ri & 3} (room index mod 4) "
                    "- move one so the rooms differ mod 4")
            _cell_bits[_ri & 3] = _ri
    check_rooms_against_models(rooms, models_by_id,
                               f"level {level_n}",
                               int(level.get("miner_room", 0)) & 0x7F,
                               level.get("miner_y", 0),
                               level.get("miner_x", 0))
    lines = [
        f"; Generated from {level.get('name', 'level')} (level {level_n}). "
        "Do not edit by hand."
    ]
    # (d) 2026-10-20: start_room and miner_y left the per-level entry — the
    # kernel uses the constants 0 / 84 (start x/y did the same on 2026-10-19).
    # Hard-fail instead of silently dropping an authored value.
    if int(level.get("start_room", 0)) != 0:
        raise ValueError(
            f"level {level_n}: start_room = {level.get('start_room')} but the "
            "level entry no longer stores it (kernel constant 0)")
    # Miner Y = the goal rock's top row - 12 px, i.e. 84 px (7 rows) on a
    # 3-band room and 96 px (8 rows) on a 4-band one (its floor band sits
    # 36 px lower). The kernel draws from this value; the model height of the
    # miner's room decides which is legal (2026-10-24, four-band plans).
    _mroom = next((r for r in rooms
                   if int(r.get("room_id", 0)) == (miner_room & 0x7F)), None)
    _mmodel = models_by_id.get(int(_mroom.get("model_id", -1))) if _mroom else None
    _mh = 3
    if _mmodel:
        _mw = int(_mmodel.get("width", 10)) or 10
        _mh = (len(_mmodel.get("tiles") or []) // _mw) or 3
    _expect_miner_px = 84 if _mh <= 3 else 96
    if px(int(level.get("miner_y", 0)), 12) != _expect_miner_px:
        raise ValueError(
            f"level {level_n}: miner_y = {level.get('miner_y')} rows but the "
            f"level entry no longer stores it (kernel constant "
            f"{_expect_miner_px} px for a {_mh}-band room)")
    lines += [
        f"{prefix}_START_ROOM = {level.get('start_room', 0)}",
        f"{prefix}_WALL_COLOR = ${wall:02x}",
        f"{prefix}_WALL_COLOR2 = ${wall2:02x}",
        f"{prefix}_MINER_ROOM = {miner_room | (extra_mask << 5)}",
        f"{prefix}_MINER_X = {enemy_x_px(float(level.get('miner_x', 0)) * 2)}",
        f"{prefix}_MINER_Y = {px(level.get('miner_y', 0), 12)}",
        "",
    ]
    lines += [
        "; Room shape index (C2 2026-10-20): ONE byte per room =",
        ";   b5-0 SHAPE INDEX into LEVEL_ShapeTable (levels_index.asm)",
        ";   b6   bottom-band flag",
        ";   b7   owns-extras (C5): the room has a record in the level's",
        ";        AsyncExtras stream (selected by the counts byte's b5-0)",
        "; C5 (2026-10-20): an async room points at its SHARED MODEL shape;",
        "; the patches/features/meta come from the extras record, so there are",
        "; no per-room blocks any more. A room without a model is rejected",
        "; (the shape must be shared). C11 (2026-10-21): block = 3 row-pool",
        "; indices — the hot count/stream is gone (hot derives from PF row 1).",
        f"{prefix}_RoomShapes:",
    ]
    extras_index: dict[int, int] = {}
    extras_lines: list[str] = []
    for index, room in enumerate(rooms):
        model = models_by_id.get(room.get("model_id")) if models_by_id else None
        if model is None:
            raise ValueError(
                f"level {level_n} room {index}: no model_id — C5 needs a "
                "shared model shape for every room")
        shape = f"SHAPE_M{model['id']}"
        async_room = room_has_async(room)
        why = "async extras" if async_room else f"model {model['id']}"
        # LAYOUT 8 (2026-10-24): shape index b6-0 (128 shapes) and the
        # bottom-band flag b7. There is no owns-extras bit: a room carries an
        # extras record iff its counts byte has a nonzero ordinal.
        flags = 0x80 if _room_bottom_color(room) else 0
        value = f"{shape} | ${flags:02x}" if flags else shape
        lines.append(f"  .byte {value} ; room {index} ({why})")
        if not async_room:
            continue
        rows = rows_from_json(room, models_by_id)
        record, nfeat = room_extras(room, model, rows,
                                    f"level {level_n} room {index + 1}")
        extras_index[index] = len(extras_index) + 1
        extras_lines += extras_record_lines(record, nfeat,
                                            f"room {index + 1}")
    lines.append("")
    lines.append(
        "; Room grid positions (LEVEL_FORMAT 2, C1 2026-10-20): ONE byte/room,")
    lines.append(
        "; (x<<4 | y) normalised to the level origin. Exits are DERIVED at")
    lines.append(
        "; room load by scanning this column (bank2 ExitScanB2), so no")
    lines.append(
        "; connection bytes are stored: a nibble of 15 never occurs and marks")
    lines.append("; a neighbour outside the grid.")
    lines.append(f"{prefix}_RoomPositions:")
    for index, pos in enumerate(positions):
        lines.append(f"  .byte ${pos:02x} ; room {index} "
                     f"({pos >> 4}, {pos & 0x0F})")
    lines += _enemy_tables(prefix, rooms, extras_index, models_by_id)
    output.write_text("\n".join(lines) + "\n")

    # C7 (2026-10-20): the async EXTRAS stream is its OWN file now, because it
    # lives in BANK3 with the shapes and the walkers that read it every VBL
    # (a feature room's FEATURE-record stream sits inside the record — record
    # walkers and record data must share a bank, and a fold on the VBL path is
    # 25c/byte).
    # The space it used to take in the level's bank2 table block comes back to
    # the table slots, so net level data is unchanged.
    extras_path = output.with_name(
        output.name.replace("_rooms.asm", "_extras.asm"))
    if extras_lines:
        extras_head = [
            f"; Generated from {level.get('name', 'level')} (level {level_n}).",
            "; Do not edit by hand. C7 (2026-10-20): bank3 async EXTRAS stream —",
            "; one record per owns-extras room, in room order (the counts byte's",
            "; b5-0 is the 1-based ORDINAL). Record layout:",
            ";   +0 flags: n_patches b1-0 | n_features b5-2",
            ";   +1 MetaA  +2 MetaB  (the retired TilePF0+9/+10 pair — the",
            ";      loader stages it into $99/$9A)",
            ";   +3.. 1 B/patch: row b7-6 | side b4 | col b3-0 (tile = wall)",
            ";   ..   1 B/feature: kind b7-6 (1 = phase, 2 = hcrunch",
            ";        prefix end) | col b3-0",
            ";   ..   [n_features > 0] 1 B count + 5 B/FEATURE record — the",
            ";        live feature geometry ($80 phase cell / $82 hcrunch",
            ";        prefix). Static hot + the M1 block cell are derived by",
            ";        the loader (PF row 1 + the patch list) — C11.",
            f"{prefix}_AsyncExtras:",
        ] + extras_lines
    else:
        extras_head = [
            f"; Generated from {level.get('name', 'level')} (level {level_n}).",
            "; C7 (2026-10-20): no async rooms in this level — the label is a",
            "; ZERO so levels_extras.asm can index every level uniformly (the",
            "; loader never dereferences it: no room has b7 set).",
            f"{prefix}_AsyncExtras = 0",
        ]
    extras_path.write_text("\n".join(extras_head) + "\n")

    # C5 (2026-10-20): the per-room async blocks are RETIRED (the extras
    # stream above replaces them). Keep writing the *_blocks.asm file as a
    # comment-only stub so the include list / tooling keeps resolving.
    block_lines = [
        f"; Generated from {level.get('name', 'level')} (level {level_n}).",
        "; C5 (2026-10-20): per-room blocks RETIRED — async rooms point at",
        "; their shared model shape and carry an async-extras record instead.",
    ]
    blocks_path = output.with_name(
        output.name.replace("_rooms.asm", "_blocks.asm"))
    blocks_path.write_text("\n".join(block_lines) + "\n")


# Runtime ceiling for a room's enemies+lamps: EnemyRamX has only 3 slots —
# slot 3 would collide with LaserState at $C0 (docs/zp_layout_skill.md).
# The POLICY cap is 2 objects/room (editor kMaxRoomElements=2, verify_build
# enemies+lamps <=2); this slice only guards the hardware slot bound.
MAX_ENEMIES = 3
# Per-enemy byte layout in LEVEL{n}_EnemyDataTable (see _enemy_tables).
ENEMY_STRIDE = 3  # S4.1: 6 -> 4 (range_min/range_max dropped from ROM, dead:
                  # kernel skips them); 2026-10-21: 4 -> 3 (dir packed into
                  # type's b7: 1 = left). Layout = type|dir, x, y.


# A level with no bottom_band room still needs a BAND_COLOR equ for the
# generated index comment; the flag is never set, so the value is inert.
BAND_COLOR_FALLBACK = 1


def _room_bottom_color(room: dict) -> int:
    """Bottom-band TIA color byte for a room (0 = band off)."""
    if not room.get("bottom_band"):
        return 0
    color = nearest_byte(
        int(room.get("bottom_r", 0)),
        int(room.get("bottom_g", 0)),
        int(room.get("bottom_b", 0)))
    return color if color != 0 else 1  # never emit 0 when band is on


def lamp_x_px(col: float) -> int:
    """Display column -> requested sprite X with the art LEFT-ALIGNED in its cell.

    The lamp art is a full 8 px cell (2 display columns), so the sprite must
    start on a cell boundary; the editor may store any point inside the cell
    (a lamp centre is often an x.5 tile centre). The TIA draws the visible left
    edge 4 px below X=15 and 7 px from X=15 up (the same correction enemy_x_px
    documents), so the requested X is derived from the wanted left pixel.
    """
    left = (int(float(col) * 4) // 8) * 8
    return left + (7 if left + 7 >= 15 else 4)


def _lamp_type(room: dict, col: float, y: float, models_by_id: dict | None) -> int:
    """Which lamp DESIGN this placement uses (user 2026-10-22).

    The art carries its wall bracket on the LEFT, i.e. the lamp faces right.
    A lamp whose wall is on its right therefore needs the mirrored design,
    which is enemy TYPE 13 (the kernel maps 5 and 13 to the same lamp).

    The editor stores a lamp at the centre of its 8 px cell. Display columns
    are 4 px and the stage is mirrored (cols 20-39 map back to 19..0), so the
    logical cell is (col if col < 20 else 39 - col) // 2 — 10 cells per half.
    A screen edge counts as a wall.
    """
    model = models_by_id.get(room.get("model_id")) if models_by_id else None
    src = model or room
    tiles = src.get("tiles") or []
    width = int(src.get("width", WIDTH))
    if not width or len(tiles) % width or len(tiles) // width not in MODEL_ROWS:
        return LAMP_ENTITY              # no grid to read: keep the drawn art
    band = max(0, min(int(y) // units_per_band(model), len(tiles) // width - 1))
    logical = float(col) if float(col) < 20 else 39 - float(col)   # 39-col mirror
    cell = min(int(logical * 4) // 8, width - 1)   # 8 px cell, 4 px columns

    def solid(cell_index: int) -> bool:
        return tiles[band * width + cell_index] != 0

    # A screen edge and the mirror seam are OPEN: the playfield reflects at
    # cell width-1, so there is no solid cell beyond either -- a lamp there
    # would hang on nothing.
    left = solid(cell - 1) if cell > 0 else False
    right = solid(cell + 1) if cell < width - 1 else False
    if right and not left:
        return LAMP_MIRROR                        # wall on the right: mirror
    return LAMP_ENTITY


def _enemy_tables(prefix: str, rooms: list[dict],
                  extras_index: dict[int, int] | None = None,
                  models_by_id: dict | None = None) -> list[str]:
    """Emit the level's per-room enemy counts and its flat enemy table.

    Enemies are positioned in EDITOR stage coordinates: x is a full-stage
    display column (0..39 across both mirror halves, so the game screens can
    differ per side) and y is a room row (0..11). Column -> room pixel uses
    4 px/column (one playfield block), row -> scanline uses 12 px/row,
    matching the existing level/miner coordinate conversion. Lamp x is stored
    at the tile center and shifted left by half its 4px sprite width.

    LEVEL{n}_EnemyDataTable is a flat list of ENEMY_STRIDE-byte records:
    byte 0 = type (b3-0) | dir (b7: 1 = left, matching the old $FF dir byte),
    byte 1 = x, byte 2 = y (2026-10-21: 3 B; range_min/range_max dropped from
    ROM in S4.1 — nothing read them; the editor JSON still carries those).

    LEVEL{n}_RoomCounts has one byte per room (C2 2026-10-20):
    (count << 6 | extras index). The records stay contiguous in room order,
    so the FIRST record index is DERIVED at room load by summing the counts
    of the rooms before it (bank2 EnterRoomB2) — the old packed index field
    capped a level at 31 records and is gone. C5 (2026-10-20): the low six
    bits are the room's 1-based ORDINAL in the level's AsyncExtras stream
    (0 = no extras); the band flag lives in the shape column.
    """
    flat: list[tuple[int, int, int, int]] = []
    counts: list[int] = []
    extras_index = extras_index or {}
    # Lamp entries are merged into the enemy table as type 5 (kernel LAMP) or
    # 13 (the wall-mirrored design; see _lamp_type).
    LAMP_TYPE = LAMP_ENTITY
    for index, room in enumerate(rooms):
        entities = [e for e in (room.get("enemies") or [])]
        for lamp in (room.get("lamps") or []):
            entities.append({
                # 5 = drawn art, 13 = its mirror: chosen from the wall the lamp
                # hangs on, so no dir bit is needed (a b7-set lamp used to slip
                # past the raw `cmp #LAMP` guards in the laser bodies).
                "type": _lamp_type(room, lamp.get("x", 0), lamp.get("y", 0),
                                   models_by_id),
                "x": lamp.get("x", 0),
                "y": lamp.get("y", 0),
                "dir": 0,
            })
        entities = entities[:MAX_ENEMIES]
        counts.append(len(entities))
        for enemy in entities:
            type_ = int(enemy.get("type", 0))
            x = float(enemy.get("x", 0))
            if type_ in (LAMP_ENTITY, LAMP_MIRROR):
                # The art is a full 8 px cell: left-align it in the cell that
                # holds the authored x (a -0.5 column shift was correct for the
                # old 4 px lamp and put this one half inside the wall).
                flat_x = lamp_x_px(x)
            # The RAFT has no authored direction either: its dir bit lives in
            # EnemyRamD and only seeds the first patrol leg. Emitting b7 made
            # `cmp #RAFT` in the bomb blast miss, so a dir=right raft could be
            # destroyed by its own rider's bomb.
            direction = 0 if type_ == RAFT_ENTITY else int(enemy.get("dir", 1))
            if type_ == POWER_CELL:
                # a cell keeps b7 clear; a BOMB PACK is the same record with b7 set (dir < 0):
                # +2 bombs instead of a refilled bar (kernel CellPickup, drawn as the bomb)
                direction = -1 if direction < 0 else 0
            if type_ == 4:
                # MOTH: dir = its first horizontal leg; never first into a wall
                # or off the screen (user 2026-10-28)
                try:
                    _mrows = rows_from_json(room, models_by_id)
                except ValueError:
                    _mrows = None
                direction = (moth_forced_dir(float(enemy.get("y", 0)), _mrows,
                                             int(round(x))) or direction)
            if type_ == 0:
                # SPIDER: dir right = sweeps down first, left = up first (kernel
                # DeriveEnemyY). Near the cave edge the direction is forced.
                try:
                    _srows = rows_from_json(room, models_by_id)
                except ValueError:
                    _srows = None
                direction = (spider_forced_dir(float(enemy.get("y", 0)), _srows,
                                               int(round(x)))
                             or direction)   # an extra miner KEEPS his dir: record b7 = faces left (S1Fin mirrors him)
            flat.append((
                type_,
                flat_x if type_ in (LAMP_ENTITY, LAMP_MIRROR) else enemy_x_px(x),
                # An up-first SPIDER (dir left): the kernel always sweeps
                # spawn..spawn+24 (DeriveEnemyY, bank0 is frozen), so the record
                # is anchored 24 px higher; the sweep then covers y-24..y.
                px(float(enemy.get("y", 0)), 12)
                - (24 if type_ == 0 and direction < 0 else 0),
                direction,
            ))
    lines = [""]
    lines += [
        "; Per-room enemy count (C2 2026-10-20): ONE byte = count<<6 |",
        "; extras ordinal (C5: 1-based index into LEVELn_AsyncExtras, 0 =",
        "; none; the enemy record index is derived at room load).",
        f"{prefix}_RoomCounts:",
    ]
    for index, count in enumerate(counts):
        assert count <= 3, f"{prefix}: room {index} has {count} records (>3)"
        packed = (count << 6) | extras_index.get(index, 0)
        lines.append(
            f"  .byte ${packed:02x} ; room {index}: {count} record(s)"
            + (f", extras {extras_index[index]}"
               if index in extras_index else ""))
    lines += [
        "",
        f"; Enemy data: {len(flat)} enemy records across {len(rooms)} rooms, "
        f"{ENEMY_STRIDE} bytes each (type|dir, x, y).",
        f"{prefix}_EnemyDataTable:",
    ]
    for type_, x, y, dir_ in flat:
        assert 0 <= type_ <= 15, f"{prefix}: enemy type {type_} does not fit b3-0"
        packed = type_ | (0x80 if dir_ < 0 else 0)
        lines.append(f"  .byte ${packed:02x}, {x}, {y}")
    return lines


def emit_room_block(prefix: str, room: dict, model: dict, rows: list[str],
                    source: str, pool) -> list[str]:
    """One shared model SHAPE block (3 row-pool indices) for `prefix`.

    C5 (2026-10-20): the model block is the STATIC shape only — the
    MetaA/MetaB pair moved to the room extras stream, so `with_meta=False`.
    There are no per-room blocks any more (async rooms share the model shape
    and carry an extras record). C3 (2026-10-20): the 9 raw PF bytes became 3
    one-byte row-pool indices (`pool`, built once for the whole game).
    C11 (2026-10-21): the hot stream is gone too — the block is exactly the
    three indices (band 1's b7 = `mid_band_type`)."""
    if model is None:
        res = None
        hot = False
    else:
        res = resolve_asym_patches(model, room, rows, source)
        hot = bool(model.get("mid_band_type"))
    asym, ball_x, m1_x, m1_door, m1_right = (
        res if res else (None, 0, 0, False, False))
    return convert_room.lines(
        rows, prefix=prefix, source=source,
        asym_rows=asym, asym_ball_x=ball_x, asym_m1_x=m1_x,
        hot_m1=(),
        door=False,          # Phase 5: no ball doors — a side-0 door is the
                             # right M1 door (MetaA b0=1)
        m1_door=room_m1_door_flag(room),
        m1_right=m1_right,
        hot=hot,
        with_meta=False,
        pool=pool)


def room_has_async(room: dict) -> bool:
    """True when the ROOM owns a data block (async strips / feature cells).

    Those rooms can no longer share a model block: the meta lives at a fixed
    offset inside the (PF + meta + stream) block the room points at."""
    return bool(room.get("asym_patches") or room.get("feature_cells"))


# LAYOUT 8 (2026-10-24): the room record stores the shape index in b6-0 (the
# bottom-band flag moved to b7), so the game can address 128 distinct blocks.
# Fail loudly instead of emitting a truncated index — and note the real limit
# is the bank3 shapes window, which emit_spills capacity-checks.
MAX_SHAPES = 128


def _shape_stream(generated: Path, level_numbers: list[int] | None = None) -> list[str]:
    """Block labels in models_data.asm include order (= shape index).

    This order IS the contract: bank2's EnterRoomB2 reads
    `LEVEL_ShapeTable[index]`, and the converter numbers the table by walking
    the SAME files in the same order. C5 (2026-10-20): only the shared model
    shapes are emitted (the per-room block stream is retired, and its
    byte-identical dedupe pass with it).
    """
    pattern = re.compile(r"^(M\d+)Shape:")
    order: list[str] = []
    # C7: only THIS stage's block files — a stale file from another stage
    # (e.g. a leftover 210-room tree) must not contribute shape labels.
    if level_numbers is None:
        block_paths = sorted(
            generated.glob("level_[0-9][0-9][0-9]_blocks.asm"))
    else:
        block_paths = [generated / f"level_{n:03d}_blocks.asm"
                       for n in level_numbers]
    files = [generated / "models_data.asm"] + [
        p for p in block_paths if p.exists()]
    for path in files:
        for line in path.read_text(encoding="utf-8").splitlines():
            match = pattern.match(line.strip())
            if match:
                order.append(match.group(1))
    return order


def write_levels_index(output: Path, json_paths: list[Path]) -> None:
    """Emit models_data.asm + levels_data.asm (includes) + levels.asm (tables).

    Legacy per-level entry point (build.sh's `--levels`): models come from
    models/models.json next to the level files and the level number comes from
    the file name. The unified stage file uses `write_stage()` below, which
    feeds the SAME emitter with the stage's own `models` list.
    """
    models_by_id = load_models(json_paths[0].parent / "models" / "models.json")
    levels = []
    for path in json_paths:
        level = json.loads(path.read_text())
        if "level" in level:          # cereal wraps the level in an NVP
            level = level["level"]
        level_n = level_number_from_path(path) or int(level.get("level_id", 1))
        levels.append((level_n, level))
    _write_levels_index(output, levels, models_by_id)


def check_stage_connections(models_by_id: dict, levels: list[tuple[int, dict]]) -> None:
    """Adjacent rooms must share the SAME opening — or the player lands in a wall.

    The runtime exit is triggered by the player reaching the screen edge
    (`RoomX ==` min/max, and the vertical equivalent), NOT by testing the
    neighbour's wall. So a passage that exists on one side only drops the
    player inside a wall in the room he arrives in (user rule 2026-10-24).

    * horizontal pair (same y, x and x+1): both rooms' side opening must share
      at least one band in {1, 2} — the walkable bands. Band 0/3 side holes are
      structural, not passages.
    * vertical pair (same x, y and y+1): the upper room's LAST band and the
      lower room's band 0 must share at least one open column.
    """

    def rows_of(room: dict) -> list[str]:
        rows = rows_from_json(room, models_by_id)
        # A crunch room's band 1 is authored as crunch cells 0..9 (the loader
        # ORs them into the static PF), but the kernel prefix starts at PAIR 1:
        # pair 0 = cell 0 stays open at run time, so the side link is live.
        if len(rows) > 1:
            kind = {t for _, _, t in (room.get("feature_cells") or [])}
            if HCRUNCH in kind:
                cells = [f[1] for f in (room.get("feature_cells") or [])
                         if f[2] == HCRUNCH]
                crow = next(f[0] for f in (room.get("feature_cells") or [])
                            if f[2] == HCRUNCH)
                if 0 in cells and crow == 1:      # band 3 keeps pair 0 solid
                    rows[crow] = "." + rows[crow][1:]
        return rows

    for level_n, level in levels:
        pos = {(int(r.get("room_x", 0)), int(r.get("room_y", 0))): r
               for r in level.get("rooms") or []}
        for (x, y), room in pos.items():
            east = pos.get((x + 1, y))
            if east is not None:
                a = {b for b, row in enumerate(rows_of(room)) if row[0] == "."}
                b = {b for b, row in enumerate(rows_of(east)) if row[0] == "."}
                a &= {1, 2}
                b &= {1, 2}
                # EXACT match (user report 2026-11-17, level 32: a room open in
                # bands 1+2 beside rooms open in band 1 only): the exit fires at
                # the screen edge in ANY open band and never tests the
                # neighbour, so a band open on one side only lands the player
                # inside the wall of the room he enters.
                if a != b:
                    raise ValueError(
                        f"level {level_n}: rooms {room.get('room_id')} and "
                        f"{east.get('room_id')} are side by side but their "
                        f"side openings differ (bands {sorted(a)} vs "
                        f"{sorted(b)}) — the player leaving by the extra band "
                        "would arrive inside a wall; carve the SAME bands on "
                        "both sides")
            # NO OPENING WITHOUT A NEIGHBOUR (user rule 2026-10-24, screenshot
            # layout_invalid_exists.png). The playfield is reflected, so a side
            # link always opens BOTH edges; the end room of a horizontal run
            # therefore shows a dead aperture on its far side unless the model
            # is plugged there — a ball/M1 patch fills the cell with an
            # indestructible block (objects, not PF: no bomb can remove them).
            # Raw model rows (no crunch override): the crunch prefix only
            # frees PAIR 0 at run time, the model edge cell keeps its
            # static wall — that is exactly what decides whether there is
            # a visible opening on that side.
            rows_room = rows_from_json(room, models_by_id)
            open_bands = {b for b in (1, 2)
                          if b < len(rows_room) and rows_room[b][0] == "."}
            if open_bands:
                patches = room.get("asym_patches") or []
                for side_name, neighbour, col, side_id in (
                        ("west", pos.get((x - 1, y)), 0, 1),
                        ("east", pos.get((x + 1, y)), 9, 0)):
                    if neighbour is not None:
                        continue
                    # [row, col, tile] defaults to side 0 (right/ball).
                    plugged = {q[0] for q in patches if len(q) >= 3
                               and q[1] == col
                               and (q[3] if len(q) > 3 else 0) == side_id}
                    missing = sorted(open_bands - plugged)
                    if missing:
                        raise ValueError(
                            f"level {level_n}: room {room.get('room_id')} "
                            f"has a side opening on its {side_name} edge but "
                            f"no room that way and no plug (bands {missing}) "
                            "— plug the opening with a solid async patch "
                            f"(col {col}, side {side_id}), or wall that edge")
            south = pos.get((x, y + 1))
            if south is not None:
                # VERTICAL LANDING (user report 2026-10-24, screenshot
                # stuck_002.png): the player KEEPS HIS X through a vertical
                # link, so a shared open column is not enough — every column he
                # can fall through in the upper room must be open in the lower
                # room's ceiling, or he spawns inside it and StepDown refuses
                # until he walks out (the "stops falling on the next screen"
                # report). A water room never passes a down exit (CheckBandTouch
                # kills at RoomY >= 115, before PLAYER_MAX_Y), so its open floor
                # is exempt.
                up = {c for c, v in enumerate(rows_of(room)[-1]) if v == "."}
                dn = {c for c, v in enumerate(rows_of(south)[0]) if v == "."}
                if room.get("bottom_band"):
                    up = set()
                # ...and the other way round (a rising player keeps his X too):
                # a ceiling column open below must have the floor open above.
                missing = sorted(up ^ dn) if not room.get("bottom_band") \
                    else sorted(up - dn)
                if missing:
                    raise ValueError(
                        f"level {level_n}: rooms {room.get('room_id')} (above) "
                        f"and {south.get('room_id')} (below) are stacked, but "
                        f"the upper room's floor and the lower room's ceiling "
                        f"differ at columns {missing} "
                        f"(floor {sorted(up)}, ceiling {sorted(dn)}) — the "
                        "player keeps his X through the link, so he would land "
                        "inside a wall and stop falling; give both rooms the "
                        "SAME vertical aperture (plain 8/9 or the 2-gap 3/6)")


def write_stage(stage_path: Path, outdir: Path,
                rooms_dir: Path | None = None) -> None:
    """Convert a unified stage file (models + every level) — E1 2026-10-20.

    The stage file is `{"stage": {"models": [...], "levels": [...]}}`; the
    bare `{"models": ..., "levels": ...}` form is accepted too. Each level
    object is EXACTLY the payload of a legacy `level_00N.json` `level` NVP, so
    the emitted bytes are identical to the legacy per-level invocation for the
    same content (see tools/test_stage_json.py).

    The level number is the level's ORDINAL in `levels` (1-based, play order
    = LevelDataTable order). It cannot come from `level_id`: the project's
    files all carry level_id 1 (legacy naming came from the file name), and
    two stage levels may legitimately share a level_id. Ordinal + play order
    is the single stable rule for a file that has no file names.
    Writes the same per-room .txt mirrors and per-level .asm files as
    `convert_level.py LEVEL.json OUT_PREFIX ROOMS_DIR`, then the shared index.
    """
    models_by_id, raw_levels = load_stage(stage_path)
    rooms_dir = rooms_dir or stage_path.parent
    generated = outdir
    levels = []
    for level_n, level in enumerate(raw_levels, start=1):
        rooms = list(level["rooms"])
        rooms.sort(key=lambda r: r["room_id"])
        level = dict(level, rooms=rooms)
        levels.append((level_n, level))
    # Pair openings first: a half-carved link or a band mismatch drops the
    # player inside a wall on the room change (2026-10-24 user rule).
    check_stage_connections(models_by_id, levels)
    for level_n, level in levels:
        rooms = level["rooms"]
        for index, room in enumerate(rooms):
            rows = rows_from_json(room, models_by_id)
            txt = rooms_dir / f"level_{level_n:03d}_room_{index + 1:03d}.txt"
            txt.write_text("\n".join(rows) + "\n")
        connections = position_bytes(rooms)
        write_tables(level, rooms, connections,
                     generated / f"level_{level_n:03d}_rooms.asm",
                     level_n, models_by_id)
        (generated / f"level_{level_n:03d}_rooms_data.asm").write_text(
            "; All rooms use shared model data (models_data.asm).\n")
    _write_levels_index(generated / "levels.asm", levels, models_by_id)


def load_stage(stage_path: Path) -> tuple[dict, list[dict]]:
    """stage.json -> ({model_id: model}, [level, ...]).

    Accepts the canonical wrapped form and the bare form; a `level` NVP inside
    a level object (cereal's per-level write) is unwrapped for convenience.
    """
    data = json.loads(stage_path.read_text())
    stage = data.get("stage", data)
    models = stage.get("models")
    levels = stage.get("levels")
    if not isinstance(models, list) or not isinstance(levels, list):
        raise ValueError(
            f"{stage_path}: a stage file needs `models` and `levels` lists "
            "(optionally under a `stage` key)")
    models_by_id = {}
    for model in models:
        if not isinstance(model, dict) or "id" not in model:
            raise ValueError(f"{stage_path}: every model needs an `id`")
        models_by_id[model["id"]] = model
    unwrapped = []
    for level in levels:
        if not isinstance(level, dict):
            raise ValueError(f"{stage_path}: levels must be objects")
        unwrapped.append(level.get("level", level))
    return models_by_id, unwrapped


def _write_levels_index(output: Path, levels: list[tuple[int, dict]],
                        models_by_id: dict) -> None:
    """Emit models_data.asm + levels_data.asm (includes) + levels.asm (tables).

    The game reads LevelDataTable[Level] to start a level and place the miner.
    miner_room's high bit carries miner-facing-right; low 7 bits remain room id.
    The entry is 6 scalar bytes + the level block base word + the room count
    (stride 9, C4 2026-10-20; start_x/start_y dropped 2026-10-19 — they were
    the constants 32/24).

    models_data.asm holds each referenced model's PF/rect data ONCE, shared by
    every room (across all levels) whose RoomDataTable points at that model.
    `levels` is [(level_n, level dict)] in play order; `models_by_id` is the
    model registry (legacy project or the stage file's own list).
    """
    generated = output.parent
    data_lines = ["; Generated by convert_level.py --levels. Do not edit by hand.", ""]
    table_lines = ["; Generated by convert_level.py --levels. Do not edit by hand.", ""]
    referenced: set = set()
    for level_n, level in levels:
        for room in level["rooms"]:
            model = models_by_id.get(room.get("model_id"))
            if model is None:
                raise ValueError(
                    f"level {level_n}: a room has no model_id — C5 needs a "
                    "shared model shape for every room (per-room blocks are "
                    "retired)")
            # C5 (2026-10-20): EVERY referenced model needs its shape block
            # now — an async room points at the model shape too and carries
            # its patches/features/meta in the extras stream.
            referenced.add(model["id"])
        check_rooms_against_models(level.get("rooms") or [], models_by_id,
                                   f"level {level_n}",
                                   int(level.get("miner_room", 0)) & 0x7F,
                                   level.get("miner_y", 0),
                                   level.get("miner_x", 0))
        rel = generated.name
        data_lines.append(f'    include "{rel}/level_{level_n:03d}_rooms_data.asm"')
        table_lines.append(f'    include "{rel}/level_{level_n:03d}_rooms.asm"')
    data_lines.append("")

    # Shared model playfield + collision data, emitted once for all levels.
    # C3 (2026-10-20): one GLOBAL row pool for the whole game; every shape
    # block references it with 3 one-byte indices instead of 9 raw PF bytes.
    pool = convert_room.RowPool()
    model_lines = ["; Generated by convert_level.py --levels. Do not edit by hand."]
    for mid in sorted(referenced):
        model = models_by_id[mid]
        model_lines.append("")
        # A model block is the STATIC shape only (async lives on rooms now).
        # Its label set stays stable for every referenced model, so the frozen
        # test fixtures (tools/test_fixtures.py injects at M0/M2/M4) and any
        # hand-written reference keep resolving.
        left_rows = rows_from_json({"model_id": mid, "tiles": model.get("tiles"),
                                    "width": model.get("width", WIDTH)},
                                   models_by_id)
        check_model_objects(model, f"models.json model {mid}")
        model_lines += emit_room_block(
            f"M{mid}", {}, model, left_rows, f"models.json model {mid}", pool)
    model_lines += pool.lines()
    model_lines.append("")
    (generated / "models_data.asm").write_text("\n".join(model_lines) + "\n")
    # A3 (2026-10-19): models_data.asm is NOT a bank2 file any more — it is
    # included from bank3 (C7 2026-10-20: the shape half of the level-data
    # subsystem lives there). levels_data.asm is a legacy convenience list
    # (nothing includes it); keep the per-level room-data stubs so old tooling
    # keeps resolving.
    (generated / "levels_data.asm").write_text("\n".join(data_lines) + "\n")

    # --- C7 (2026-10-20): bank3 data include list -------------------------
    # models_data.asm (shape blocks + row pool + LEVEL_ShapeTable, appended
    # below once the shape order is known) and levels_extras.asm (the per-level
    # async extras streams + their base table). bank5.asm includes this file in
    # its $F010-$F44F data window; the fit is checked in emit_spills().
    extras_lines = [
        "; Generated by convert_level.py --levels. Do not edit by hand.",
        "; The per-level BASE table ExtrasLoad indexes by `Level` ($A3). The streams themselves (one file per",
        "; level) are placed first-fit into bank3's extras windows (spill_bank3*.asm, banks plan 2026-11-14).",
        "; Bank2 stages only the room's 1-based ordinal (LevelConnSpare): the counts column lives in bank2,",
        "; the records live in bank3.",
    ]
    ordered = sorted(levels, key=lambda item: item[0])
    extras_lines.append(f"LEVEL_EXTRAS_COUNT = {len(levels)}")
    # (DASM 2.20 segfaults on one .byte line with ~32 forward-referenced labels: 8 per line)
    for table, op in (("LevExtrasLo", "<"), ("LevExtrasHi", ">")):
        extras_lines.append(f"{table}:")
        for i in range(0, len(ordered), 8):
            extras_lines.append("  .byte " + ", ".join(
                f"{op}LEVEL{n}_AsyncExtras" for n, _l in ordered[i:i + 8]))
    extras_lines.append("")
    (generated / "levels_extras.asm").write_text("\n".join(extras_lines) + "\n")
    _place_extras(generated, [n for n, _l in ordered])

    # C12 (2026-10-21): the bank3 data window is SPLIT in two, because the
    # biggest shape library that fits one window is smaller than the shape
    # library the generator can use. The two halves are independent include
    # lists at different addresses — each walker only dereferences data in
    # ITS half, so the split costs nothing at run time:
    #   extras  -> $F010-$F44F (1 088 B): per-level async streams + base table
    #   shapes  -> $F5CC-$F8B6 (  747 B): shape blocks + row pool + shape table
    shapes_list = [
        "; Generated by convert_level.py --levels (C12 2026-10-21).",
        "; Include list for BANK3's $F5CC SHAPE window — see bank5.asm.",
        '    include "generated/models_data.asm"',
        "",
    ]
    (generated / "spill_bank3_shapes.asm").write_text(
        "\n".join(shapes_list) + "\n")

    # (a) 2026-10-20: one bottom-band COLOR for the whole game. The per-room
    # flag stays in the RoomShapes byte (b6, C2); the color is a constant
    # (bank6.asm carries the EQU, test_level_bank asserts it matches this).
    band_colors = {
        _room_bottom_color(room)
        for _n, level in levels for room in (level.get("rooms") or [])
    } - {0}
    if len(band_colors) > 1:
        raise ValueError(
            f"{len(band_colors)} distinct bottom-band colors "
            f"{sorted(hex(c) for c in band_colors)} — the room record keeps "
            "only the band FLAG (one color per game); unify the "
            "water color or extend the format")
    band_color = band_colors.pop() if band_colors else BAND_COLOR_FALLBACK
    # (a) 2026-10-20: the single water color, as an EARLY include (< $F010 in
    # bank2), so EnterRoomB2 can `lda #BAND_COLOR` without a hand-copy.
    (generated / "levels_equ.asm").write_text(
        "; Generated by convert_level.py --levels. Do not edit by hand.\n"
        "; One bottom-band color for the whole game: the room record keeps only\n"
        "; the per-room FLAG (convert_level rejects a second\n"
        "; color — extend the format first if that is ever needed).\n"
        f"BAND_COLOR = ${band_color:02x}\n")

    # --- C2 (2026-10-20): shape registry + address table -------------------
    # A room record holds a 6-bit SHAPE INDEX; the block address lives here.
    # The ordinal IS the emission order of models_data.asm (models sorted by
    # id). C5 (2026-10-20): only shared model shapes exist now, so every
    # ordinal is referenced directly (no dedupe aliases).
    shapes = _shape_stream(generated, [n for n, _l in levels])
    if len(shapes) > MAX_SHAPES:
        raise ValueError(
            f"{len(shapes)} distinct shape blocks > the {MAX_SHAPES} the 7-bit "
            "room-record shape index can address (LAYOUT 8) — share a model")
    shape_index = {name: i for i, name in enumerate(shapes)}
    equ_lines = [f"LEVEL_SHAPE_COUNT = {len(shapes)}"]
    for name in shapes:
        equ_lines.append(f"SHAPE_{name} = {shape_index[name]}")

    # C7 (2026-10-20): the shape ADDRESS table lives in BANK3 next to the
    # blocks (models_data.asm), so bank2's EnterRoomB2 stages only the shape
    # INDEX and needs no bank3 label, no symbol export and no second pass.
    # The ordinal contract is unchanged: SHAPE_<label> == row here.
    with (generated / "models_data.asm").open("a", encoding="utf-8") as fh:
        fh.write("\n; C7 (2026-10-20): shape ADDRESS table — bank3's B3RoomBlocks\n"
                 "; reads it in-bank; the 6-bit room-record index is the row.\n")
        fh.write(f"; LEVEL_SHAPE_COUNT = {len(shapes)} "
                 f"(6-bit index ceiling: {MAX_SHAPES})\n")
        fh.write("LEVEL_ShapeTable:\n")
        for name in shapes:
            fh.write(f"  .word {name}Shape\n")
        fh.write("\n")

    split = None            # set below (SAVIOR_ROOMS_SPLIT or the largest K whose levels fit room bank A)
    tail_lines = [
        "",
        f"LEVEL_FORMAT = ${LEVEL_FORMAT:02x}",
        "LEVEL_DATA_STRIDE = 7",
        f"LEVEL_COUNT = {sum(1 for _n, lv in levels if not lv.get('demo'))}",   # the playable levels
        "LEVEL_SPLIT = @SPLIT@   ; levels 1..LEVEL_SPLIT live in room bank A (bank2), the rest in B (bank5)",
        "",
        "; Per-level entry (stride 7, (d) 2026-10-20): miner room/x, both wall",
        "; colors, then the level's room-table base and its ROOM COUNT.",
        "; start x/y (32/24), start_room (0) and miner_y (84) are kernel",
        "; constants now — the converter rejects other values.",
        "; Inside a level block (n = ROOM COUNT, C2 2026-10-20; C5 extras):",
        ";   base + 0   RoomShapes     1 B/room (shape idx b5-0 | band b6 |",
        ";                               owns-extras b7; shape = the table below)",
        ";   base + n   RoomPositions  1 B/room (LEVEL_FORMAT 2: x<<4|y,",
        ";                               exits derived by scanning it)",
        ";   base + 2n  RoomCounts     1 B/room (count<<6 | extras ordinal)",
        ";   base + 3n  EnemyDataTable 3 B/record (type b3-0|dir b7, x, y;",
        ";                               first record index derived)",
        ";   ..         AsyncExtras    variable, one record per owns-extras room",
        ";                               (C5; after the enemy records — the",
        ";                               loader derives its base from the count",
        ";                               column sum). Flags/MetaA/MetaB,",
        ";                               1 B/patch, 1 B/feature, then the",
        ";                               FEATURE-record stream when the room",
        ";                               has feature cells (C11: no hot records).",
    ] + equ_lines + [
        "",
        "; Shape block (C11 2026-10-21): EXACTLY 3 row-pool indices (band",
        ";   0/1/2 -> RowPoolPF0/1/2 in models_data.asm; the loader expands",
        ";   them into PF0Buf). Band 1's b7 = mid_band_type (hot); hot death",
        ";   is derived from the expanded PF row 1. LEVEL_ROW_COUNT = rows.",
        "; ASYNC EXTRAS (C7 2026-10-20): the per-room records moved OUT of this",
        ";   block into generated/level_00N_extras.asm (bank3) — a feature",
        ";   room's record stream lives inside it and the VBL walkers read",
        ";   it in-bank, so record walkers and records share a bank. This bank",
        ";   keeps the counts byte's b5-0 ORDINAL and the 3 B/room columns.",
        f"; BAND_COLOR = ${band_color:02x} — the single bottom-band color (every",
        "; bottom_band room must resolve to it; bank6.asm carries the EQU and",
        "; test_level_bank asserts the pair).",
        "LevelDataTable:",
    ]
    if any(lv.get('demo') for _n, lv in levels):       # a stage without the demo room keeps its old bytes
        at = tail_lines.index("LEVEL_FORMAT = $%02x" % LEVEL_FORMAT) if ("LEVEL_FORMAT = $%02x" % LEVEL_FORMAT) in tail_lines else 1
        n_play = sum(1 for _n, lv in levels if not lv.get('demo'))
        tail_lines.insert(at + 3, f"DEMO_LEVEL = {n_play}   ; the attract demo room (demo/demo_level.json): the last LevelDataTable entry")
    head_lines = list(tail_lines)           # everything before the table entries (shared by A and B)

    def table_entries(group):
        out = []
        for level_n, level in group:
            prefix = f"LEVEL{level_n}"
            out += [
                f"  .byte {prefix}_MINER_ROOM, {prefix}_MINER_X, "
                f"{prefix}_WALL_COLOR, {prefix}_WALL_COLOR2",
                f"  .word {prefix}_RoomShapes",
                f"  .byte {len(level['rooms'])} ; {prefix} rooms",
            ]
        return out + [""]

    def write_for(k: int) -> None:
        sub = lambda lines: [ln.replace("@SPLIT@", str(k)) for ln in lines]
        levels_a, levels_b = levels[:k], levels[k:]
        ta = sub(head_lines) + table_entries(levels_a)
        tb = sub(head_lines) + table_entries(levels_b)
        output.write_text("\n".join(sub(table_lines) + sub(head_lines) + table_entries(levels)) + "\n")
        (generated / "levels_index.asm").write_text("\n".join([
            "; Generated by convert_level.py --levels. Do not edit by hand.",
            "; Tail only (EQUs + LevelDataTable of room bank A) — see bugs.md 27 spill layout."] + ta) + "\n")
        (generated / "levels_index_B.asm").write_text("\n".join([
            "; Generated by convert_level.py --levels. Do not edit by hand.",
            "; Room bank B: EQUs + the LevelDataTable of levels LEVEL_SPLIT+1..LEVEL_COUNT."] + tb) + "\n")
        emit_spills(generated, [n for n, _l in levels_a])
        emit_spills(generated, [n for n, _l in levels_b], index_name="levels_index_B.asm", prefix="spill_B_")

    forced = os.environ.get("SAVIOR_ROOMS_SPLIT")
    if forced is not None:
        k = int(forced)
        if not 0 <= k <= len(levels):
            raise ValueError(f"SAVIOR_ROOMS_SPLIT={k} outside 0..{len(levels)}")
        write_for(k)
    else:
        # banks plan v3: the largest K whose levels still fit room bank A; B takes the rest (and must fit too)
        last_err = None
        for k in range(len(levels), -1, -1):
            try:
                write_for(k)
                break
            except ValueError as error:
                last_err = error
        else:
            raise ValueError(f"the stage fits neither room bank A nor B: {last_err}")
        print(f"room banks: levels 1-{k} in A (bank2), "
              + (f"levels {k + 1}-{len(levels)} in B (bank5)" if k < len(levels) else "B (bank5) empty"))


def _place_extras(generated: Path, level_numbers: list[int]) -> None:
    """First-fit the per-level extras files (biggest first) into bank3's extras windows. Window 1 also holds
    levels_extras.asm (the base table). Writes generated/spill_bank3*.asm include lists; overflow = ValueError."""
    sizes = {n: _gen_data_size(generated / f"level_{n:03d}_extras.asm") for n in level_numbers}
    caps = {name: hi - lo for name, lo, hi in _BANK3_EXTRAS_WINDOWS}
    first = _BANK3_EXTRAS_WINDOWS[0][0]
    caps[first] -= _gen_data_size(generated / "levels_extras.asm")
    got = _pack_exact([(f"{n:03d}", sizes[n]) for n in level_numbers], caps)
    if got is None:
        raise ValueError(f"extras overflow: the level streams do not pack into the bank3 windows "
                         f"(slack {caps}) - total {sum(sizes.values())}B")
    placed = {name: sorted(int(k) for k in got[name]) for name, _lo, _hi in _BANK3_EXTRAS_WINDOWS}
    for name, _lo, _hi in _BANK3_EXTRAS_WINDOWS:
        lines = ["; Generated by convert_level.py --levels (banks plan 2026-11-14).",
                 f"; Include list for a bank3 EXTRAS window ({name}) - see _place_extras()."]
        if name == first:
            lines.append('    include "generated/levels_extras.asm"')
        for n in sorted(placed[name]):
            lines.append(f'    include "generated/level_{n:03d}_extras.asm"')
        (generated / name).write_text("\n".join(lines) + "\n")


def _gen_data_size(path: Path) -> int:
    """Bytes a generated pure-data .asm contributes (.byte=1, .word=2)."""
    n = 0
    for raw in path.read_text(encoding="utf-8").splitlines():
        line = raw.split(";")[0].strip()
        if line.startswith(".byte"):
            n += len([o for o in line[5:].split(",") if o.strip()])
        elif line.startswith(".word"):
            n += 2 * len([o for o in line[5:].split(",") if o.strip()])
    return n


# bank2 data-slot gaps (bugs.md 27/27b): (name, slot end).
# Starts come from _SPILL_ORG (the `.ds`/`org` pad that opens each window);
# tools/verify_build.py --precheck re-measures the REAL starts from bank6.lst
# after every build and fails on overflow — keep here in sync.
#
# C7 (2026-10-20): the shape half moved to bank3, so the six windows it used
# to occupy in bank2 are DATA SLOTS now. Order = first-fit preference; the
# biggest windows first so a large level file lands where it fits and the
# small tail slots absorb the index/odd sizes.
_SPILL_SLOTS = [
    ("spill_F9D9", 0xFAA0),   # 304 B (end moved down: StageSlot1 + windows)
    ("spill_F767", 0xF854),   # 340 B (levels_index + room tables; historical)
    ("spill_F453", 0xF600),   # 429 B
    ("spill_F307", 0xF450),   # 329 B
    ("spill_F8B7", 0xF9D9),   # 290 B
    ("spill_FCB8", 0xFD87),   # 207 B
    ("spill_FF59", 0xFFE6),   # 141 B
    ("spill_FE9C", 0xFEF0),   #  84 B
]

# C7 (2026-10-20): BANK3 carried ONE data window for the level-data subsystem.
# C12 (2026-10-21): it is SPLIT in two, because a single window caps the shape
# library below what the generator can use. Both halves are checked here; the
# `.ds` pads that open them live in bank5.asm.
_BANK3_EXTRAS_SLOT = (0xF010, 0xF450)   # async extras + base table (sized)
# banks plan 2026-11-14: 32 levels need ~2.2 KB of extras, so bank3 gets more windows (its old shape window and the
# free runs between the walkers); a level's stream may sit in any of them (ExtrasLoad reads LevExtrasLo/Hi).
_BANK3_EXTRAS_WINDOWS = (
    ("spill_bank3.asm", 0xF010, 0xF450),
    ("spill_bank3_2.asm", 0xF5A0, 0xF8B7),
    ("spill_bank3_3.asm", 0xFB76, 0xFBF8),
    ("spill_bank3_4.asm", 0xFC1D, 0xFCB8),
    ("spill_bank3_5.asm", 0xFD71, 0xFEC0),
)
_BANK3_SHAPES_SLOT = (0xF4C0, 0xFBD0)   # NOW IN BANK4 (the models' bank, 2026-11-14; bank7 until then): shape blocks + row pool + address table, below bank4's ReturnPad $FBF8
_BANK3_SLOTS = tuple(
    (name, "extras", (lo, hi)) for name, lo, hi in _BANK3_EXTRAS_WINDOWS) + (
    ("spill_bank3_shapes.asm", "shapes", _BANK3_SHAPES_SLOT),
)

# C7: the index file DEFINES LEVEL_FORMAT / LEVEL_DATA_STRIDE / the SHAPE_*
# EQUs, so it must be included before every room-table file (DASM needs the
# EQUs at the point of use). It therefore owns the FIRST window in bank2's
# source order ($F307) — the greedy pass places the room tables around it.
_INDEX_SLOT = "spill_F307"

_SPILL_ORG = {  # exact slot start (the pad that opens the window)
    "spill_F767": 0xF700,   # include sits after `.ds $F700 - *`
    "spill_F453": 0xF453,
    "spill_F307": 0xF307,
    "spill_F8B7": 0xF8B7,
    "spill_F9D9": 0xF9D9,
    "spill_FCB8": 0xFCB8,
    "spill_FF59": 0xFF59,
    "spill_FE9C": 0xFEA9,   # the first 13 B hold the LaserHit router stub (A/B room banks)
}


def _pack_exact(items: list[tuple[str, int]], caps: dict, limit: int = 400000):
    """Bin-pack `items` ((key, size) pairs) into the windows `caps` ({name: free bytes}); returns
    {name: [keys]} or None. Big-first first-fit is tried first (it is what the layout used to do and is
    stable), then a depth-first search over the same order with a node budget: at ~90% fill the window
    fragmentation, not the total, is what limits the rooms per level (banks plan 2026-11-15)."""
    names = list(caps)
    order = sorted(items, key=lambda kv: (-kv[1], kv[0]))
    free = dict(caps)
    placed = {n: [] for n in names}
    for key, sz in order:
        for n in names:
            if sz <= free[n]:
                free[n] -= sz
                placed[n].append(key)
                break
        else:
            break
    else:
        return placed
    free = dict(caps)
    placed = {n: [] for n in names}
    nodes = [0]

    def rec(i: int) -> bool:
        if i == len(order):
            return True
        nodes[0] += 1
        if nodes[0] > limit:
            return False
        key, sz = order[i]
        seen = set()
        for n in names:
            if sz <= free[n] and free[n] not in seen:
                seen.add(free[n])
                free[n] -= sz
                placed[n].append(key)
                if rec(i + 1):
                    return True
                placed[n].pop()
                free[n] += sz
        return False

    return placed if rec(0) else None


def emit_spills(generated: Path, level_numbers: list[int] | None = None,
                index_name: str = "levels_index.asm", prefix: str = "spill_") -> None:
    """bugs.md 27b: place level files into bank2's data slots and write
    generated/spill_*.asm include-lists — adding a level never touches
    bank6.asm. Greedy first-fit, big levels first; within a slot the
    index stays first (defines LEVEL_FORMAT) and rooms sort ASC (stable
    addresses per slot). Overflow here = precheck also fails after build.

    C7 (2026-10-20): the slot pool is the whole level-table window set (the
    shape half left for bank3), so 210 rooms fit with slack; the DATA stays in
    one bank with its readers (EnterRoomB2 / exits / LoadLevelB2 / moth /
    LWC / LHT / blast), which is the invariant the split is built on.
    """
    idx = f"generated/{index_name}"
    if level_numbers is None:
        rooms = sorted(p.name for p in generated.glob("level_*_rooms.asm"))
    else:
        # C7: the exact set this stage emits (never a glob — a previous
        # stage's leftover files would be placed into the ROM and reference
        # shape labels that no longer exist).
        rooms = sorted(f"level_{n:03d}_rooms.asm" for n in level_numbers
                       if (generated / f"level_{n:03d}_rooms.asm").exists())
    sizes = {}
    for name in [Path(idx).name] + rooms:
        p = generated / Path(idx).name if name == Path(idx).name else generated / name
        sizes[name] = _gen_data_size(p)
    caps = {}
    for name, end in _SPILL_SLOTS:
        start = _SPILL_ORG[name]
        caps[name] = end - start
    order = [Path(idx).name] + sorted(rooms, reverse=True)  # big first
    idx_name = Path(idx).name
    if sizes[idx_name] > caps[_INDEX_SLOT]:
        raise ValueError(
            f"levels_index.asm ({sizes[idx_name]}B) does not fit the index slot "
            f"${_SPILL_ORG[_INDEX_SLOT]:04X} "
            f"({caps[_INDEX_SLOT]}B) — too many levels")
    caps[_INDEX_SLOT] -= sizes[idx_name]
    got = _pack_exact([(r, sizes[r]) for r in rooms], caps)
    if got is None:
        raise ValueError(
            f"spill overflow: the room tables ({sum(sizes[r] for r in rooms)}B in {len(rooms)} files) "
            f"do not pack into the bank2 slots (remaining caps: {caps}) — grow a gap or split a level")
    placed = got
    placed[_INDEX_SLOT] = [idx_name] + placed[_INDEX_SLOT]
    for name, files in placed.items():
        for f in files:
            if f != idx_name:
                caps[name] -= sizes[f]
    for name, files in placed.items():
        room_files = sorted(f for f in files if f != Path(idx).name)
        head = [Path(idx).name] if Path(idx).name in files else []
        lines = ["; Generated by convert_level.py --levels (bugs.md 27b)."
                 " Do not edit by hand.",
                 "; Include list for this bank2 gap — see emit_spills()."]
        for inc in head + room_files:
            lines.append(f'    include "generated/{inc}"')
        (generated / f"{prefix}{name[len('spill_'):]}.asm").write_text("\n".join(lines) + "\n")
    total_used = sum(sizes.values())
    print(f"level tables (bank2): {total_used}B in {len(order)} files, "
          f"slot slack {sum(caps.values())}B")

    # --- BANK3 data windows fit (extras + shapes, C12 split) ---------------
    for name, kind, (start, end) in _BANK3_SLOTS:
        blocks = generated / name
        if not blocks.exists():
            continue
        used = 0
        for raw in _expand_includes(blocks, generated):
            used += _gen_data_size(raw)
        slack = end - start - used
        print(f"bank3 {kind}: {used}B of {end - start}B, "
              f"slack {slack}B (${start:04X}-${end - 1:04X})")
        if slack < 0:
            raise ValueError(
                f"bank3 {kind} overflow: {used}B > {end - start}B in "
                f"${start:04X}-${end - 1:04X} — grow the window (bank5.asm) "
                f"or trim a {'shape' if kind == 'shapes' else 'room'}")


def _expand_includes(list_path: Path, generated: Path,
                     depth: int = 0) -> list[Path]:
    """Flatten an include list (spill_bank3 -> levels_extras -> per-level)."""
    out: list[Path] = []
    text = list_path.read_text(encoding="utf-8")
    for raw in text.splitlines():
        mi = re.match(r'\s*include\s+"([^"]+)"', raw)
        if not mi:
            continue
        p = generated / Path(mi.group(1)).name
        if depth < 3 and p.exists() and 'include "' in p.read_text(
                encoding="utf-8"):
            out += _expand_includes(p, generated, depth + 1)
            if any(ln.split(";")[0].strip().startswith((".byte", ".word"))
                   for ln in p.read_text(encoding="utf-8").splitlines()):
                out.append(p)      # the include list ALSO carries data bytes
            continue
        out.append(p)
    return out



def main(argv: list[str]) -> int:
    if argv and argv[0] == "--stage":
        # E1 (2026-10-20): ONE stage file for models + every level.
        #   convert_level.py --stage STAGE.json OUTDIR [ROOMS_DIR]
        # Emits exactly what the legacy per-level invocation + --levels emit
        # for the same content; OUTDIR is the generated/ directory.
        if len(argv) not in (3, 4):
            print("usage: convert_level.py --stage STAGE.json OUTDIR [ROOMS_DIR]",
                  file=sys.stderr)
            return 2
        global OBJECT_BANDS_STRICT
        OBJECT_BANDS_STRICT = _OBJECT_BANDS_DEFAULT_STRICT
        # the shipped stage: object separation is a BUILD ERROR
        # (user rule 2026-10-25); fixtures opt out via SAVIOR_OBJECT_BANDS=warn
        stage_path = Path(argv[1])
        outdir = Path(argv[2])
        rooms_dir = Path(argv[3]) if len(argv) > 3 else None
        try:
            write_stage(stage_path, outdir, rooms_dir)
        except (OSError, ValueError, KeyError) as error:
            print(error, file=sys.stderr)
            return 1
        print(f"wrote stage -> {outdir} (from {stage_path})")
        return 0

    if argv and argv[0] == "--levels":
        if len(argv) < 3:
            print("usage: convert_level.py --levels OUTPUT_INDEX_ASM LEVEL.json...",
                  file=sys.stderr)
            return 2
        output = Path(argv[1])
        try:
            write_levels_index(output, [Path(arg) for arg in argv[2:]])
        except (OSError, ValueError) as error:
            print(error, file=sys.stderr)
            return 1
        print(f"wrote levels index -> {output}")
        return 0

    if len(argv) not in (2, 3):
        print("usage: convert_level.py INPUT.json OUTPUT_ASM_PREFIX [ROOMS_DIR]",
              file=sys.stderr)
        return 2
    json_path = Path(argv[0])
    out_prefix = Path(argv[1])
    rooms_dir = Path(argv[2]) if len(argv) > 2 else json_path.parent
    generated_dir = out_prefix.parent

    try:
        level = json.loads(json_path.read_text())
        if "level" in level:          # cereal wraps the level in an NVP
            level = level["level"]
        rooms = level["rooms"]
        rooms.sort(key=lambda r: r["room_id"])
    except (OSError, ValueError, KeyError) as error:
        print(f"failed to parse {json_path}: {error}", file=sys.stderr)
        return 1

    # Load models from models/models.json relative to the level file
    models_by_id = load_models(json_path.parent / "models" / "models.json")

    level_n = level_number_from_path(json_path) or int(level.get("level_id", 1))
    try:
        for index, room in enumerate(rooms):
            rows = rows_from_json(room, models_by_id)
            txt = rooms_dir / f"level_{level_n:03d}_room_{index + 1:03d}.txt"
            txt.write_text("\n".join(rows) + "\n")

        connections = position_bytes(rooms)
        tables = Path(str(out_prefix) + "_rooms.asm")
        write_tables(level, rooms, connections, tables, level_n, models_by_id)

        # Rooms with a model AND no async share the M<id>* symbols in
        # models_data.asm. Every other room's block is emitted into the level's
        # table file by write_tables() (see there).
        data_include = generated_dir / f"level_{level_n:03d}_rooms_data.asm"
        data_include.write_text(
            "; All rooms use shared model data (models_data.asm).\n")

        print(f"wrote {len(rooms)} room grids and tables -> {tables}")
    except (OSError, ValueError) as error:
        print(error, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
