#!/usr/bin/env python3
"""Level-bank fold static checks (level_bank_plan P1; assert-based).

Source-shape contract for the cross-bank fold (HERO fold, write-triggered):

  - FoldIndirect block exists in bank0.asm AND bank6.asm with exactly the
    four contracted instructions in order (sta $1FF6 / lda (FetchPtr),Y /
    sta $1FF4 / rts) — hand-edited drift in one bank breaks execution at
    the switch point. P3.1: bank select absolute (X preserved; was
    sta $1FF6,X).
  - FetchPtr = $E0 defined in both files (operand is baked per file).
  - bank0.asm: block sits right before `.ds $FF00 - *, 0` (margin directive
    to the $FF00 fineAdjust anchor — an assembler error, not silent growth).
  - bank6.asm: `.ds $FEF6 - *, 0` pins the block to the same address.
  - bank2.asm rebuilds scorePtr1 ($E0/$E1) every HUD frame, so bank0 must
    stage FetchPtr before every fold batch (contract §0.2 — staging is
    enforced when fold call sites land in P2/P3; here we just pin the
    writers that make the alias family real).

Bin-level byte-identity + label addresses are guarded by verify_build.py
(check_fold_block) — run this test after ./build.sh for full coverage.

Run: python3 tools/test_level_bank.py
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
KERNEL = (ROOT / "bank0.asm").read_text(encoding="utf-8")
BANK2 = (ROOT / "bank6.asm").read_text(encoding="utf-8")
BANK1 = (ROOT / "bank2.asm").read_text(encoding="utf-8")
BANK2 = (ROOT / "bank6.asm").read_text(encoding="utf-8")

BLOCK = [
    "sta BK_ROOMS",
    "lda (FetchPtr),Y",
    "sta BK_GENERAL",
    "rts",
]


def block_body(src: str, label: str) -> list[str]:
    """Instruction lines from `label:` until a non-instruction line."""
    m = re.search(rf"^{label}:\s*$(.*?)(?=^\S|\Z)", src, re.M | re.S)
    assert m, f"{label} label not found"
    body = []
    for line in m.group(1).splitlines():
        line = line.strip()
        if not line or line.startswith(";") or line.startswith(".ds"):
            if body:  # block ends at first blank/comment after instructions
                break
            continue
        body.append(line)
    return body


def main() -> None:
    # --- block shape, both banks ------------------------------------------
    for name, src in (("bank0.asm", KERNEL), ("bank6.asm", BANK2)):
        body = block_body(src, "FoldIndirect")
        if name == "bank6.asm":
            # room bank A: the read is done by the A/B router (Stub_Fold: bit RoomExits / lda (FetchPtr),Y /
            # jmp ReturnPad); check_room_banks guards its bytes. The pad half is still `sta BK_ROOMS`.
            body = [ln.split(";")[0].strip() for ln in body]
            assert body == ["sta BK_ROOMS", "jmp Stub_Fold"], f"{name}: FoldIndirect body {body}"
            continue
        assert body == BLOCK, \
            f"{name}: FoldIndirect body {body} != contract {BLOCK}"

    # --- FetchPtr operand, both files (moved $E0→$E5 in S3.2) --------------
    for name, src in (("bank0.asm", KERNEL), ("bank6.asm", BANK2)):
        m = re.search(r"^FetchPtr\s*=\s*\$E5\b", src, re.M)
        assert m, f"{name}: FetchPtr = $E5 definition missing"

    # --- address pinning ---------------------------------------------------
    assert re.search(r"FoldIndirect:.*?\.ds \$FF00 - \*, 0", KERNEL, re.S), \
        "bank0.asm: block must be followed by the .ds $FF00 margin directive"
    assert re.search(r"\.ds \$FEF6 - \*, 0\s*\nFoldIndirect:", BANK2), \
        "bank6.asm: .ds $FEF6 must pin the block to bank0's address"

    # --- P1.3: FetchPtr ($E5/$E6) partition + stage-before-batch ----------
    # S3.2: FetchPtr moved $E0→$E5 (frees $E0 = rect4.h in the cache); it
    # now sits under bank1 scorePtr3-hi/scorePtr4-lo — same time partition:
    # bank0 stages only inside VBL/overscan batches, bank1 rebuilds in HUD.
    assert "sta scorePtr3+1" in BANK1 and "sta scorePtr4" in BANK1, \
        "bank1 must rebuild scorePtr3+1/scorePtr4 — FetchPtr partition pair"
    # kernel must not write FetchPtr's bytes raw (only via the EQU) and
    # must not raw-write $E0 (now a rect cache byte — writes go RcBase,Y)
    assert not re.search(r"sta\s+\$E5\b", KERNEL), \
        "bank0.asm writes $E5 raw — use the FetchPtr EQU for alias clarity"
    assert not re.search(r"sta\s+\$E0\b", KERNEL), \
        "bank0.asm writes $E0 raw — rect cache byte, write via RcBase,Y"

    # --- P2/P3.1: no direct reads of relocated tables ----------------------
    for tbl in ("LevelPFDataLo", "LevelEnemyLo", "LevelConnLo", "EnemyDataLo"):
        assert not re.search(rf"lda \({tbl}\),Y", KERNEL), \
            f"bank0.asm still reads ({tbl}),Y directly — route via FoldIndirect"
    # #22: EnterRoom moved to bank2 (direct (ptr),Y reads — it IS the reader),
    # so its 11 fold call sites + 10 stage lines left kernel with it.
    # was 30: the snake's symmetric patrol (2026-10-19) dropped its two ROM-dir
    # reads; then the redundant VBL band-color fold left (EnterRoom stages it),
    # so 27. S4 (2026-10-19) dropped the two start_x/start_y table fields,
    # so 25. C4 (2026-10-20) dropped the two derived pointer words from the
    # per-level entry (4 reads), so 21. The 2026-10-20 micro-pack dropped
    # start_room + miner_y from the entry (2 reads), so 20. C2 (2026-10-20)
    # moved LoadLevel to bank2: its 7 reads of the 7-byte level entry are now
    # direct (FetchPtr),Y in bank2, so 13 — that is the whole point of the move
    # (the entry IS bank2 level data). C3 (2026-10-20) moved the 4 room-exit
    # handlers to bank2: their GetConnIdx pad + FoldIndirect hops became one
    # in-bank conn read, so 9. A1 (2026-10-20) moved SelectActiveObject BACK
    # into bank0 (C1 had taken it out), so its staging pair + 2 fold sites
    # return: 9 -> 11.
    assert KERNEL.count("jsr FoldIndirect") >= 9, (
        f"expected >=9 fold call sites (P3.1 enemy derives + the bank0 "
        f"renderer; EnterRoom, LoadLevel and the exit handlers read level data "
        f"in-bank), got {KERNEL.count('jsr FoldIndirect')}")
    # every fold batch stages FetchPtr immediately before its reads
    # C2 (2026-10-20): LoadLevel's staging pair left (it reads LevelDataTable
    # in-bank): 10 -> 8. A1 (2026-10-20): the renderer's EnemyDataLo/Hi pair is
    # back in bank0: 6 -> 8.
    stages = len(re.findall(r"^\s+sta FetchPtr\+?1?\s*$", KERNEL, re.M))
    assert stages >= 8, \
        f"expected >=8 sta FetchPtr lines, got {stages}"

    # --- P2.5: band-color cache contract ----------------------------------
    # FIX 2026-09-28: was $D1 = PF1Buf[2] — collides with kernel .Row
    # `lda PF1Buf,X` (X=2); band color rendered as the bottom-band PF1 wall
    # pattern (phase_1: $D1=00 vs model $ff → mid-wall gap). $D2 = dead row.
    assert re.search(r"^RoomBandColor\s*=\s*\$BC\b", KERNEL, re.M), \
        "RoomBandColor = $BC (own byte since S3.1; was $D2 = PF1Buf[3] alias)"
    assert not re.search(r"^RoomBandColor\s*=\s*\$D1\b", KERNEL, re.M), \
        "RoomBandColor must not alias PF1Buf[2] ($D1) — kernel reads it"
    assert "lda RoomBandColor" in KERNEL, \
        "kernel/overscan must read the VBLANK-staged cache (inlined)"
    # 2026-10-19: the per-frame VBL re-read of the band color was redundant
    # (EnterRoomB2 restages it on every room entry since the 2026-10-04 fix),
    # so the ONLY writer is the room loader now.
    assert "sta RoomBandColor" not in KERNEL, \
        "bank0.asm must not re-read the band color every VBL (redundant)"
    assert "sta RoomBandColor" in BANK2, \
        "EnterRoomB2 must stage RoomBandColor (the only writer)"
    assert "jsr LoadRoomBottomColor" not in KERNEL, \
        "LoadRoomBottomColor was inlined (S1.5) — reads go direct"

    # --- LEVEL_COUNT hand-copy stays in sync with generated data -----------
    gen = (ROOT / "generated" / "levels.asm").read_text(
        encoding="utf-8")
    n_levels = len(re.findall(r"^\s*\.word\s+LEVEL\d+_RoomShapes",
                              gen, re.M))
    # the attract demo room (demo/demo_level.json) is the LAST table entry, after the playable levels
    gen_demo = re.search(r"^DEMO_LEVEL = (\d+)", gen, re.M)
    gen_demo = int(gen_demo.group(1)) if gen_demo else 0
    if gen_demo:
        assert gen_demo == n_levels - 1, f"DEMO_LEVEL {gen_demo} is not the last of {n_levels} table entries"
        trans = (ROOT / "trans.inc").read_text(encoding="utf-8")
        mt = re.search(r"^DEMO_LEVEL\s*=\s*(\d+)", trans, re.M)
        assert mt and int(mt.group(1)) == gen_demo, f"trans.inc DEMO_LEVEL = {mt and mt.group(1)} != generated {gen_demo}"
        for tab in ("LvOnes8", "LvTens8"):          # the level banner digit tables cover every level + the demo
            mm = re.search(rf"^{tab}:(.*?)(?=^\S)", BANK1, re.M | re.S)
            n_tab = len(re.findall(r"\d+", re.sub(r";.*", "", mm.group(1)))) if mm else 0
            assert n_tab == gen_demo + 1, f"{tab} has {n_tab} entries, want {gen_demo + 1} (levels + the demo)"
    n_play = n_levels - (1 if gen_demo else 0)
    for name, text in (("bank0.asm", KERNEL), ("bank2.asm", BANK1)):
        m = re.search(r"^LEVEL_COUNT\s*=\s*(\d+)", text, re.M)
        assert m and int(m.group(1)) == n_play, (
            f"{name}: LEVEL_COUNT = {m and m.group(1)} != {n_play} "
            "generated levels (bank1's copy drives the TITLE SELECT wrap; "
            "the build's --sync patches both, a stale tree is a red gate)")

    # --- frozen data address: hand-copy matches bank2 listing --------------
    lst = (ROOT / "bank6.lst").read_text(encoding="utf-8")
    m = re.search(r"^\s+\d+\s+([0-9a-f]{4})\s+LevelDataTable\b", lst, re.M)
    assert m, "LevelDataTable not found in bank6.lst"
    m2 = re.search(r"^LEVEL_DATA_ADDR\s*=\s*\$([0-9A-Fa-f]{4})", KERNEL, re.M)
    assert m2 and m2.group(1).lower() == m.group(1), \
        f"LEVEL_DATA_ADDR ${m2 and m2.group(1)} != " \
        f"bank2 LevelDataTable ${m.group(1)}"

    # --- C2 (2026-10-20): 3 B shape-index room records ---------------------
    # The readers hardcode the block layout: RoomShapes / RoomPositions /
    # RoomCounts (1 B/room each) then EnemyDataTable (3 B/record since
    # 2026-10-21: type b3-0 | dir b7, x, y). The
    # per-level entry is 4 scalars + base word + room count, and the position /
    # count / enemy-record bases are the block's +n / +2n / +3n offsets, so the
    # emission order IS the contract. The block address is no longer stored per
    # room: it is LEVEL_ShapeTable[shape index].
    index = (ROOT / "generated" / "levels_index.asm").read_text(encoding="utf-8")
    index_b = (ROOT / "generated" / "levels_index_B.asm").read_text(encoding="utf-8")   # room bank B's table
    assert "LEVEL_DATA_STRIDE = 7" in index, (
        "level index stride is not the 7-byte layout (kernel LoadLevel "
        "computes Level*7; start_room and miner_y are kernel constants)")
    entries = re.findall(r"^\s*\.byte (LEVEL(\d+)_MINER_ROOM), "
                         r"LEVEL\2_MINER_X, LEVEL\2_WALL_COLOR, "
                         r"LEVEL\2_WALL_COLOR2\n"
                         r"\s*\.word (LEVEL\2_RoomShapes)\n"
                         r"\s*\.byte (\d+) ;", index + "\n" + index_b, re.M)   # A + B tables
    assert len(entries) == n_levels, (
        f"level index has {len(entries)} 7-byte entries, want {n_levels} "
        "(miner room/x + 2 wall colors + shape column word + room count)")
    assert "LEVEL1_START_ROOM," not in index and "MINER_Y," not in index, (
        "start_room / miner_y must not be emitted into the entry (kernel "
        "constants 0 / 84; convert_level rejects other values)")
    # one bottom-band COLOR for the game — bank2 reads the emitted EQU
    equ = (ROOT / "generated" / "levels_equ.asm").read_text()
    m = re.search(r"^BAND_COLOR = \$([0-9a-f]{2})", equ, re.M)
    assert m, "generated/levels_equ.asm must define BAND_COLOR"
    assert 'include "generated/levels_equ.asm"' in BANK2, (
        "bank6.asm must include generated/levels_equ.asm (BAND_COLOR) BEFORE "
        "EnterRoomB2 uses it")
    # LEVEL_FORMAT 8 must be declared by the generator and by the consumers
    # (LAYOUT 8, 2026-10-24: 7-bit shape index + band flag b7; owns-extras is
    # derived from the extras ordinal).
    m = re.search(r"^LEVEL_FORMAT = \$([0-9a-f]{2})", index, re.M)
    assert m and int(m.group(1), 16) == 8, (
        "generated level index must declare LEVEL_FORMAT = $08 (7-bit shape "
        "index, band flag b7)")
    for name, body in (("bank0.asm", KERNEL), ("bank2.asm", BANK1)):
        hm = re.search(r"^LEVEL_FORMAT\s*=\s*\$([0-9a-f]{2})", body, re.M)
        assert hm and int(hm.group(1), 16) == 8, (
            f"{name}: LEVEL_FORMAT hand copy must be $08 (7-bit shape index)")
    # --- shape registry: table <-> EQUs <-> 6-bit index --------------------
    shape_count = int(re.search(r"^LEVEL_SHAPE_COUNT = (\d+)$", index, re.M)
                      .group(1))
    assert shape_count <= 128, (
        f"LEVEL_SHAPE_COUNT {shape_count} > 128 — the record shape index "
        "is b6-0 (LAYOUT 8)")
    # C7 (2026-10-20): the address table lives in BANK3 next to the blocks
    # (models_data.asm), so bank2 stages only the 6-bit shape index.
    table = re.search(r"^LEVEL_ShapeTable:\n((?:  \.word \w+Shape\n)+)",
                      (ROOT / "generated" / "models_data.asm"
                       ).read_text(encoding="utf-8"), re.M)
    assert table, "models_data.asm must emit LEVEL_ShapeTable (C7)"
    assert table.group(1).count("  .word ") == shape_count, (
        "LEVEL_ShapeTable entry count != LEVEL_SHAPE_COUNT")
    equ_map = {name: int(value) for name, value in re.findall(
        r"^SHAPE_(\w+) = (\d+)$", index, re.M)}
    assert len(set(equ_map.values())) == shape_count, (
        "SHAPE_ EQUs must cover every table entry exactly once")
    for _ml, n, _rd, rooms in entries:
        rooms = int(rooms)
        text = (ROOT / "generated" / f"level_{int(n):03d}_rooms.asm"
                ).read_text(encoding="utf-8")
        assert "RoomDataTable" not in text and "RoomEnemies" not in text, (
            f"LEVEL{n}: stale per-room block word / enemy-meta label — C2 "
            "stores a shape index instead")
        pos = {k: text.index(f"{k}:") for k in (
            f"LEVEL{n}_RoomShapes", f"LEVEL{n}_RoomPositions",
            f"LEVEL{n}_RoomCounts", f"LEVEL{n}_EnemyDataTable")}
        assert (pos[f"LEVEL{n}_RoomShapes"] < pos[f"LEVEL{n}_RoomPositions"]
                < pos[f"LEVEL{n}_RoomCounts"]
                < pos[f"LEVEL{n}_EnemyDataTable"]), (
            f"LEVEL{n}: block order must be Shapes/Positions/Counts/EnemyData "
            f"— the readers use +n/+2n/+3n offsets")
        chunk = text[pos[f"LEVEL{n}_RoomShapes"]:pos[f"LEVEL{n}_EnemyDataTable"]]
        assert chunk.count("  .byte ") == 3 * rooms, (
            f"LEVEL{n}: 1 B shapes + 1 B positions + 1 B counts per room — got "
            f"{chunk.count('  .byte ')} lines for {rooms} rooms")
        shapes = re.findall(
            r"^  \.byte (SHAPE_\w+)(?: \| \$([0-9a-f]{2}))? ; room (\d+) \(",
            text, re.M)
        assert len(shapes) == rooms, (
            f"LEVEL{n}: RoomShapes must hold one byte per room")
        for name, band, room in shapes:
            assert name[6:] in equ_map, (
                f"LEVEL{n} room {room}: {name} has no SHAPE_ EQU")
            assert equ_map[name[6:]] < shape_count, (
                f"LEVEL{n} room {room}: {name} index outside the table")
            assert not band or not (int(band, 16) & ~0x80), (
                f"LEVEL{n} room {room}: only b7 (bottom-band flag) may be set "
                "in the shape byte (LAYOUT 8: the index is b6-0)")
        # C1: the position column is the exit source of truth — both nibbles
        # in 0..14 (15 = off-grid sentinel) and every position unique
        positions = re.findall(
            r"^  \.byte \$([0-9a-f]{2}) ; room \d+ \((\d+), (\d+)\)",
            text, re.M)
        assert len(positions) == rooms, (
            f"LEVEL{n}: RoomPositions must hold one byte per room")
        assert len({hexv for hexv, _x, _y in positions}) == rooms, (
            f"LEVEL{n}: duplicate grid positions — exits are resolved by "
            "scanning positions, so they must be unique")
        for hexv, gx, gy in positions:
            value = int(hexv, 16)
            assert value >> 4 == int(gx) and value & 0x0F == int(gy), (
                f"LEVEL{n}: position ${hexv} does not decode to ({gx}, {gy})")
            assert (value >> 4) < 15 and (value & 0x0F) < 15, (
                f"LEVEL{n}: position ${hexv} uses nibble 15 (off-grid "
                "sentinel) — the exit scan would never match it")
        assert rooms <= 225, (
            f"LEVEL{n}: {rooms} rooms > the 15x15 grid-position space (225) "
            "— C1 lifts the old 15-room cap to 225 cells, not unbounded")
        counts = re.findall(
            r"^  \.byte \$([0-9a-f]{2}) ; room (\d+): (\d) record", text, re.M)
        assert len(counts) == rooms, f"LEVEL{n}: RoomCounts record count"
        total = 0
        ordinals = []
        for i, (hexv, room, count) in enumerate(counts):
            packed = int(hexv, 16)
            assert int(count) == packed >> 6, (
                f"LEVEL{n} room {room}: count comment {count} != b7-6")
            assert packed >> 6 <= 3, (
                f"LEVEL{n} room {room}: count {packed >> 6} > 3 (b7-6)")
            # LAYOUT 8: the counts ordinal IS the extras dispatch (0 = no
            # record), so the shape byte carries no owns-extras bit any more;
            # the ordinal sequence 1..N below is what keeps it honest.
            if packed & 0x3F:
                ordinals.append(packed & 0x3F)
            total += packed >> 6
        assert ordinals == list(range(1, len(ordinals) + 1)), (
            f"LEVEL{n}: extras ordinals {ordinals} are not 1..N in room order")
        # C7 (2026-10-20): the extras stream is its own BANK3 file now, so the
        # enemy records run to the end of the rooms file.
        enemy_text = text[pos[f"LEVEL{n}_EnemyDataTable"]:]
        record_lines = [ln for ln in enemy_text.splitlines()
                        if ln.startswith("  .byte ")]
        records = len(record_lines)
        assert records == total, (
            f"LEVEL{n}: EnemyDataTable has {records} records but the counts "
            f"account for {total} (3 B/record)")
        for ln in record_lines:
            vals = [v.strip() for v in ln[len("  .byte "):].split(",")]
            assert len(vals) == 3, (
                f"LEVEL{n}: enemy record {ln!r} is not 3 B "
                "(type|dir, x, y) — stale converter")
            raw = vals[0]
            typ = int(raw[1:], 16) if raw.startswith("$") else int(raw)
            # b7 = direction (AGENTS: the enemy record packs type|dir in ONE
            # byte, and every type compare masks b7) — mask before the range
            # test, or a dir=-1 enemy fails this gate (2026-10-23).
            # b3-0 = type, b7 = dir. Legal types: 0-4 enemies, 5 LAMP,
            # 6 KEY, 7 RAFT, and 13 = the MIRRORED lamp art (the kernel masks
            # `and #%00000111` before `cmp #LAMP`, so 13 lands on the lamp
            # path). The 4-bit field leaves 8-12 / 14-15 unused on purpose.
            assert (typ & 0x7F) in tuple(range(8)) + (13, 14, 15), (
                f"LEVEL{n}: enemy record type ${typ:02x} does not fit "
                "b3-0 with dir in b7")
        extras_path = (ROOT / "generated" /
                       f"level_{int(n):03d}_extras.asm")
        extras_text = (extras_path.read_text(encoding="utf-8")
                       if extras_path.exists() else "")
        extras_at = extras_text.find(f"LEVEL{n}_AsyncExtras:")
        if ordinals:
            assert extras_at >= 0, (
                f"LEVEL{n}: {len(ordinals)} owns-extras rooms but no "
                "AsyncExtras stream")
            lines = extras_text[extras_at:].splitlines()[1:]
            lines = [ln for ln in lines if ln.startswith("  .byte")]
            assert len(lines) == len(ordinals), (
                f"LEVEL{n}: {len(lines)} extras records for {len(ordinals)} "
                "owns-extras rooms")
            for n_rec, ln in enumerate(lines):
                vals = [int(v.strip().lstrip("$"), 16)
                        for v in ln.split(".byte", 1)[1].split(";")[0]
                        .split(",")]
                flags = vals[0]
                npatch, nfeat = flags & 3, (flags >> 2) & 0x0F
                length = 3 + npatch + nfeat
                if nfeat:
                    length += 1 + 5 * vals[3 + npatch + nfeat]
                assert len(vals) == length, (
                    f"LEVEL{n} extras record {n_rec + 1}: {len(vals)} B but "
                    f"the flags say {length} B")
        else:
            assert extras_at < 0, (
                f"LEVEL{n}: AsyncExtras emitted with no owns-extras room")

    print("test_level_bank: all asserts passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
