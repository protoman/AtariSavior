    processor 6502
    include "colors.inc"            ; NC_xx colour bytes for this TV (tools/gen_colors.py)
    include "banks.inc"             ; BK_* bank selectors by role (docs/agents/banks.md)
    IFNCONST ROOMS_B
ROOMS_B = 0                     ; 1 when bank5.asm assembles this file as the room bank B (levels past LEVEL_SPLIT)
    ENDIF
; ==============================================================================
; Bank2 stub — selects bank0, jumps to GameStart
; ==============================================================================
    seg code
    org $F000

FetchPtr = $E5                   ; must match kernel.asm (operand baked in;
                                 ; moved S3.2 from $E0 — frees $E0 for
                                 ; rect4.h in the uniform rect cache)
WSYNC   = $02                 ; TIA — values must match kernel.asm (equ-sync)
NUSIZ0  = $04
NUSIZ1  = $05
COLUP0  = $06
COLUP1  = $07
COLUBK  = $09                ; kernel line 41
REFP0   = $0B                ; kernel line 43
COLOR_PLAYER = NC_48               ; must match kernel.asm
RESP0   = $10
RESP1   = $11
HMP0    = $20                   ; TIA — for the SetObjectXPos_t2 title copy
HMP1    = $21
RESM0   = $12
RESM1   = $13
GRP0    = $1B
GRP1    = $1C
ENAM0   = $1D
ENAM1   = $1E
ENABL   = $1F
CTRLPF  = $0A
VDELP0  = $25
VDELP1  = $26
SWCHA   = $0280                 ; joystick port (room-entry input refresh)
Temp = $88
RoomX = $80                      ; PHMOverlay visible_left math (Phase 4)
PlayerDir = $82
LineCount = $84                  ; OverlayTramp gate — packed byte copied
                                 ; from $8F at bank1 HUD entry each frame
RoomPF0Lo = $99                 ; TilePF0 pointer INSIDE EnterRoomB2 only.
RoomPF0Hi = $9A                 ; After the 9-byte PF copy + meta read, entry
                                 ; OVERWRITES both with the room's MetaA/MetaB:
                                 ; no other code needs the pointer (all meta
                                 ; readers use the staged pair below), so the
                                 ; bytes carry the meta for the whole visit.
RoomMetaA = $99                 ; staged MetaA (band mask/m1 col/side/door-L)
RoomMetaB = $9A                 ; staged MetaB (ball col/hot/door-R+shutter b7)
LevelPFDataLo = $9F             ; level block base = RoomShapes column (kernel
LevelPFDataHi = $A0             ;   decl; C2: shape idx | band | extras)
LevelRoomN = $A1                ; rooms in the level (kernel decl, C4 2026-10-20)
LevelConnSpare = $A2            ; C1 2026-10-20: exit-scan target byte (the
                                ;   byte was freed when LevelConnHi died;
                                ;   exit handlers are cold path, single frame).
                                ;   C2 2026-10-20: also the first-record sum
                                ;   in EnterRoomB2 (scan already returned).
RoomBandColor = $BC             ; band-color cache (kernel EQU, S3.1)
BandTab = $CF                   ; N=4 band gate bytes ($CF-$D2) — staged in
                                 ; bank3, read by kernel .Row in bank0
CollisionX = $8B
CollisionCellX = $8C             ; max text column
CollisionCellY = $8D             ; top tile row
CollisionEndX = $8E              ; min text column
CollisionEndY = $8F              ; bottom tile row
RectCount = $92
EnemyDataLo = $B1                ; record base — restaged before every exit
EnemyDataHi = $B2
BombPacked = $B5                 ; b3-6 WallMask (destroyed rect skip)
BombX = $F6                      ; hand-copy kernel EQU — title: 68 = no bomb,
                                 ;   140 = armed (TitleKernel P1 SOXP reads it)
BombTimer = $F7                  ; hand-copy kernel EQU — title fuse/explode
EnemyIndex = $B9                 ; slot save around the col swap + rect walk
                                 ; (LevelStartRoom hand-copy retired 2026-10-20:
                                 ;   its readers OvM1Block/OvShutBand moved to
                                 ;   bank0, which reads the byte natively)
EnemyDeadMask = $BA              ; b0-2 enemy kills; b3 = ball strip
                                 ; destroyed (bank1 StripBlastCheck); b4 = M1
                                 ; strip destroyed (M1StripBlast) — check_equ_sync
                                 ; pairs this with kernel's decl)
EnemyRamX = $BD
LaserState = $C0                  ; b5-2 = RoomDarkMask rooms 4-7 (BCFDarkRun)
EnemyRamD = $C1                  ; dir bits: 1 = right, 0 = left
EnemyRamP = $C2                  ; free-running frame clock
EnemyClk = $D7                   ; enemy clock (speed multiplier, kernel.asm)
EnemyPass       = $DA           ; passes left this frame (kernel.asm EnemyPass)
INTIM           = $0284
MOTH_MIN_INTIM  = 18            ; TIM64T units (64c) of overscan the moth walk needs left
EnemySpd = $D8                   ; half-units per frame = 2 + Level / 5
RoomExits = $DB                  ; b1 = NO room to the west, b0 = NO room to the east
                                 ;   (set by SetRoomExits at every room entry; bank1's bomb
                                 ;   reads it: no opening where nothing is connected)
EnemyRamY = $E2                  ; live Y (refreshed this overscan — after
                                 ; the bank1 HUD score-ptr stomp; S3.4)
TILE_COLUMNS = 20
RoomY = $81                    ; player Y — LaserHitTest vertical window
PF0Buf = $C3                   ; PF render buffers rows 0-3 (N=4 stride 4:
                                ; $C3-$CE); cell map read here; must match kernel.asm
PlayerDir = $82                ; must match kernel.asm — S6 LWC tip direction
EnemyCount = $B3               ; LaserHitTest loop bound
EnemyDeadMask = $BA            ; LaserHitTest dead bits (written on kill)
; Grp0Ptr/Grp0PtrHi/SWCHA/PlayerSprite*/PlayerWalk* EQUs retired 2026-10-20:
; their only reader (PickPlayerFrame) moved to bank0 and uses the real labels.
LAMP = 5                       ; enemy type: editor lamp — kernel LAMP must match
RAFT = 7                       ; enemy type: moving raft — kernel ENEMY_RAFT
SNAKE = 2                      ; enemy type: kernel ENEMY_SNAKE (load-dir invert)
; --- BuildColupF (S5.1, moved from bank0) — addresses must match kernel.asm ---
TILE_ROWS = 4                     ; playable color bands (rows 0-3 of ColupfBuf)
RoomRectsLo = $90                 ; hot/solid rect stream — read directly here
RoomRectsHi = $91
RoomNo      = $98
LevelWallColor = $AA              ; stripe rows 0+2
LevelWallColor2 = $AB              ; stripe row 1
TickCounter = $AD                 ; 60-frame game timer — hot-pulse phase bit 4
ColupfBuf   = $D3                 ; 4-byte COLUPF image (rows 0-3, N=4)
COLOR_BOMBS = NC_46                ; kernel COLOR_BOMBS — fuse bomb color
COLOR_CAVE_BG = NC_00
COLOR_DARK_PF = NC_04             ; dark-room fuse walls
COLOR_HOT_Y = NC_1C               ; kernel COLOR_BLINK_Y
COLOR_HOT_R = NC_44               ; kernel COLOR_BLINK_R
; --- TallyEntry (level-bonus tally) — hand-copies, check_equ_sync guarded ---
TallyTicks = $F2                ; countdown, 50-pt units (kernel EQU)
DropTarget = $8A                ; $FE = tally sentinel (hand-copy kernel byte)
BarLevel = $AE                  ; time bonus input (120 = full)
PlayerBombs = $F0               ; 50 pts each unspent
PlayerLives = $AC               ; 100 pts each remaining
JetPower = $96                  ; cleared at arm (no thrust flutter)
LaserX = $83                  ; travelling beam X (kernel decl; arm resets to 0)
BombSnd = $F1                   ; coin hold — bank1 UpdateBombSound decs it
AUDC0 = $15                     ; TIA — coin tone regs (any bank may write)
AUDF0 = $17
AUDV0 = $19
; --- LoadLevelB2 / bank2 map labels — hand-copies, check_equ_sync guarded ---
; (The SelectActiveObject hand-copies left with the body, A1 2026-10-20.)
LevelMinerRoom = $A4             ; room index; b7 = miner faces right
MinerX = $A5
MinerY = $A6
LevelStartRoom = $A7             ; b7 = KeyHeld (loaded with the level entry)
; --- LoadLevelB2 (MOVED here, C2 2026-10-20) — hand-copies, check_equ_sync ---
Level = $A3                      ; current level index (kernel decl $A3)

; ==============================================================================
; A/B ROOM-BANK ROUTER (banks plan layout v3, docs/agents/banks.md). Two identical room banks: A (bank2) holds
; levels 1..LEVEL_SPLIT, B (bank5, this file assembled with ROOMS_B = 1) the rest. Every bank0 pad that reaches
; level data keeps `sta BK_ROOMS` (= A); A's slot at pad+3 is `jmp Stub_x`. The stub tests RoomExits b7
; ("this level is in B", set by B's LoadLevelB2 / SetRoomExits, cleared by A's) with flags only - A/X/Y are
; untouched - and either jumps to the body here or `sta BK_ROOMS_B`, after which the fetch 10 bytes on comes
; from B, which holds `jmp body` at the same address. A and B are byte-identical EXCEPT the stub zones and
; the generated data windows.
; ==============================================================================
    MAC RSTUB                   ; {1} = stub name, {2} = body
Stub_{1}:
    IF ROOMS_B
    .ds 10, 0
    jmp {2}
    ELSE
    bit RoomExits
    bmi *+5
    jmp {2}
    sta BK_ROOMS_B
    .ds 3, 0
    ENDIF
    ENDM
LevelStartX = $A8                ; level start x (kernel constant 39 = cell 4)
LevelStartY = $A9                ; level start y (kernel constant 24)
Hover = $9C                      ; respawn hover flag — cleared on stage entry
LevelShowTimer = $F2             ; LV001 banner countdown (kernel $F2)
BOMBS_MAX = 5                    ; kernel constant
LV_SHOW_FRAMES = 120             ; kernel constant (banner frames)
; --- room-exit handlers (MOVED here, C3 2026-10-20) — hand-copies, equ-sync --
PLAYER_MIN_X = 4                 ; kernel EQU (sprite flush with the left edge)
PLAYER_MAX_X = 159               ; kernel EQU (horizontal logical clamp)
PLAYER_MIN_Y = 0
PLAYER_MAX_Y = 122               ; kernel EQU (CAVE_LINES - PLAYER_SPRITE_H)
; --- StageSlot1 (MOVED here, 2026-10-22) — hand-copies, check_equ_sync ------
FlickerFrame = $B4               ; slot-0 rotation index (PinSlot0 writes it)
ObjBase = $B6                    ; live GRP1 design offset (PinSlot0 tests it)
ObjBase1 = $EA                   ; slot-1 trio, staged every VBL in THIS bank now
ObjTop1 = $EB
ObjX1 = $EC
ObjHeight1 = $9E                 ; slot 1's draw window (= kernel ObjHeight1,
                                 ;   staged here, copied by Slot1Hook)
KEY = 6                          ; enemy record type 6 = the phase-5 key
CELL = 14                        ; type 14 = the power cell (KEY|8)
MINER2 = 15                      ; type 15 = an extra miner to rescue
REFP1 = $0C                      ; TIA: GRP1 reflect (D3) - written per slot, see S1Fin
ObjRefs = $89                    ; b2 = slot 1's mirror flag (kernel.asm ObjRefs)
OBJ_WINDOW = 16                  ; kernel constant: the GRP1 draw window rows
                                 ;   (every design's art is sized to it)
OBJ_KEY = 0                      ; GRP1 design offsets (per-type heights,
OBJ_MOTH = 16                    ;   hand-copies of kernel.asm — the equ-sync
OBJ_SPIDER = 30                  ;   guard checks hex AND decimal values)
OBJ_LAMP = 45
OBJ_TENTACLE = 55
OBJ_BAT = 69
OBJ_SNAKE = 79
OBJ_MINER = 85
OBJ_BOMB = 101
OBJ_RAFT = 109
OBJ_LAMP_R = 111                 ; type 13 = the wall-mirrored lamp
OBJ_CELL = 12                    ; type 14 = the power cell (KEY block rows 12-15)

; C2 (2026-10-20): the level-data block labels (M<id>*, L<n>R<r>*) live in
; THIS bank now ($F307 slot include below), so the room tables resolve them
; natively — the generated/bank3_labels.asm EQU export is retired.
    include "generated/levels_equ.asm"   ; BAND_COLOR (0 bytes of ROM)

    ; --- 5-byte stub ---
    lda #0
    sta BK_GENERAL                       ; select bank0
    jmp $F005                       ; GameStart in bank0

    ; --- #22 EnterRoomB2 ($F010) -----------------------------------------------
    ; Body of bank0's EnterRoom (tramp at $FBD0: sta $1FF6 / jmp $F010).
    ; Reached with A = room index; returns via jmp ReturnPad (X = EnemyCount).
    ; Level data lives in THIS bank → direct (FetchPtr),Y reads, NO folds
    ; (same transcription as MothRoutine below). Saves ~1660c per room change.
    ; Must end before MothRoutine ($F110 since the meta staging) — overflow
    ; = Origin Reverse.
    .ds $F010 - *, 0
EnterRoomB2:
    sta RoomNo
    jsr SetRoomExits                ; RoomExits: which sides have a room (bomb gate)
    ldy RoomNo                      ; Y = room (C2: every column is 1 B/room)
    lda LevelPFDataLo
    sta FetchPtr
    lda LevelPFDataHi
    sta FetchPtr+1
    lda (FetchPtr),Y                ; RoomShapes: idx b6-0 | band b7
    sta RoomPF0Lo                   ; C7: staged for bank3's B3RoomBlocks (the
                                    ;   SHAPE ADDRESS TABLE lives in that bank,
                                    ;   so bank2 needs no bank3 label). Loader
                                    ;   scratch: overwritten with MetaA later.
    sta Temp
    ; band flag b7 → RoomBandColor (staged BEFORE the block reader — the
    ; reader never writes it, and this is the only writer in the game).
    ; LAYOUT 8 (2026-10-24): the index is 7 bits and the band flag moved to b7;
    ; the owns-extras bit is GONE (a room has a record iff its counts byte
    ; carries a nonzero extras ordinal, which is exactly what ExtrasLoad
    ; indexes with — b7 was redundant). (A still holds the byte.)
    and #$80
    beq .EBnoBand
    lda #BAND_COLOR
.EBnoBand:
    sta RoomBandColor
    ; TilePF0 is no longer stored per room: bank3's block reader derives it
    ; as rects + 2 + 2*nrect from the rect list it already copies (C3).

    ; --- enemies (C2 2026-10-20): count column = base + 2n, records = base
    ; + 3n (n = LevelRoomN). The count byte is count<<6 | extras index; the
    ; FIRST RECORD INDEX is DERIVED by summing the counts of rooms 0..room-1
    ; (records stay contiguous in room order), so the old packed index byte
    ; and its 31-record/level cap are gone. The band COLOR is the global
    ; BAND_COLOR (one water color per game).
    ; LevelConnSpare is free here: it only carries the exit-scan target, and
    ; that scan has already returned when EnterRoomB2 is entered.
    ldy RoomNo                      ; Y = room (one byte per record)
    ; base + 2n = RoomCounts. 2n is computed FIRST: adding n twice to the
    ; low byte loses the first carry (the second `adc n` consumes it) and the
    ; high byte then misses that carry — level 14 of a 20-level stage read its
    ; counts from base+2n-0x100 and saw EnemyCount=0 (2026-10-20).
    lda LevelRoomN
    asl                             ; 2n (n <= 20 rooms -> <= 40, fits a byte)
    clc
    adc LevelPFDataLo
    sta FetchPtr
    lda LevelPFDataHi
    adc #0
    sta FetchPtr+1
    lda (FetchPtr),Y
    lsr
    lsr
    lsr
    lsr
    lsr
    lsr                             ; count = b7-6
    sta EnemyCount
    sty Temp                        ; room index (Temp free until EBLER)
    ldy #0
    tya                             ; (= lda #0)
    sta LevelConnSpare              ; running first-record index
.EBSumLoop:
    cpy Temp
    beq .EBSumDone
    lda (FetchPtr),Y
    lsr
    lsr
    lsr
    lsr
    lsr
    lsr                             ; each earlier room's count (0..3)
    clc
    adc LevelConnSpare
    sta LevelConnSpare
    iny
    jmp .EBSumLoop
.EBSumDone:
    lda FetchPtr
    clc
    adc LevelRoomN                  ; base + 3n = enemy records (1 B/room)
    sta EnemyDataLo
    lda FetchPtr+1
    adc #0
    sta EnemyDataHi
    lda LevelConnSpare
    asl                             ; 2*first (records are 3 B, 2026-10-21)
    clc
    adc LevelConnSpare              ; 3*first; C = carry out (not dropped)
    adc EnemyDataLo                 ; + record base (C saved for the high byte)
    sta EnemyDataLo
    lda EnemyDataHi
    adc #0
    sta EnemyDataHi
    lda #0                          ; (also the bomb reset seed below)
    sta EnemyDeadMask               ; no dead enemies in new room

    ; --- bomb reset: clear state/timer/sound (wall bits b3-6 die with it) ---
    sta BombPacked
    sta BombTimer
    sta BombSnd
    sta AUDV0

    ; (PF rebuild + room-meta staging moved to bank3 B3RoomBlocks — A3.)

    ; --- LoadEnemyRam: copy each ROM enemy's x,y,dir into the RAM shadow ---
    lda EnemyRamD
    and #$F0                        ; preserve RoomDarkMask bits 4-7
    sta EnemyRamD
    lda #$F0                        ; EnemyRamP clock seed (arbitrary phase)
    sta EnemyRamP
    lda EnemyDataLo
    sta FetchPtr
    lda EnemyDataHi
    sta FetchPtr+1
    ldx #0
EBLER_Loop:
    cpx EnemyCount
    bcs EBLER_Done
    ldy EnemyOffTable,X             ; Y = X*3 record offset
    lda (FetchPtr),Y                ; +0 = type (b3-0) | dir (b7: 1 = left)
    sta Temp                        ; Temp = raw record byte (free: EnterRoom)
    iny                             ; +1 = x
    lda (FetchPtr),Y
    sta EnemyRamX,X
    iny                             ; +2 = y
    lda (FetchPtr),Y
    sta EnemyRamY,X
    lda Temp
    and #$0F                        ; record type
    cmp #SNAKE
    bne EBLER_Dir
    lda Temp
    eor #$80                        ; SNAKE: the authored dir = where it will
                                    ; come OUT, so invert the live bit — the
                                    ; first move must be the retreat into its
                                    ; wall (user 2026-10-19). Nothing else
                                    ; reads the ROM dir: the patrol bounds are
                                    ; spawn ± SNAKE_PATROL.
    sta Temp
EBLER_Dir:
    lda Temp                        ; b7 = 1 -> left (sets N)
    bmi EBLER_Left
    lda EnemyBitTable,X             ; face right → set bit
    ora EnemyRamD
    sta EnemyRamD
    jmp EBLER_Next
EBLER_Left:
    lda EnemyBitTable,X             ; face left → clear bit
    eor #$FF
    and EnemyRamD
    sta EnemyRamD
EBLER_Next:
    jmp EBLCellCheck                ; (out of line: this half is pinned at MothRoutine)
EBLER_Done:
    ; --- C7 (2026-10-20): the joystick-shadow refresh (Temp = SWCHA>>4)
    ;     moved to bank3's ERLoadDone: the shape/PF/meta walkers that run
    ;     AFTER this point use Temp as scratch, and Temp is the byte bank0's
    ;     input block keeps reading for the rest of the frame.
    ; --- C7 (2026-10-20): the PF / meta / extras half runs in BANK3 (the
    ;     shape blocks, the row pool and the async extras streams live
    ;     there). It is LAST on purpose: bank3's chain ends in its own
    ;     ReturnPad, so there is no cross-bank return pad and no extra push.
    ;     The counts column is bank2 data — stage the room's 1-based extras
    ;     ordinal here, before the switch (0 = no record; bank3 dispatches on
    ;     it, so the shape byte needs no owns-extras bit).
    ; base + 2n = RoomCounts. 2n is computed FIRST: adding n twice to the
    ; low byte loses the first carry (the second `adc n` consumes it) and the
    ; high byte then misses that carry — level 14 of a 20-level stage read its
    ; counts from base+2n-0x100 and saw EnemyCount=0 (2026-10-20).
    lda LevelRoomN
    asl                             ; 2n (n <= 20 rooms -> <= 40, fits a byte)
    clc
    adc LevelPFDataLo
    sta FetchPtr
    lda LevelPFDataHi
    adc #0
    sta FetchPtr+1
    ldy RoomNo
    lda (FetchPtr),Y
    and #$3F                        ; extras ordinal (0 = none)
    sta LevelConnSpare              ; bank3 B3RoomBlocks/ExtrasLoad read this
    jmp ERBlocksPad                 ; $F450 `sta $1FF7` → bank3 $F453

    ; --- E4 moth body (bank2 free space $F008-$F9D8) -------------------------
    ; Entered from bank0 via the $FEF0 entry tramp (sta $1FF6 lands on the
    ; jmp below at $FEF3). Exits via `jmp MothExitPad` ($FC49): bank2 runs
    ; sta $1FF4, bank0 serves jmp UE_Next. Rules:
    ;   - NEVER jsr FoldIndirect or any bank0 routine (a fold from inside
    ;     bank2 would switch away mid-routine = frozen player).
    ;   - Enemy records ARE here (org $F9D9) — read directly, no fold needed.
    ;   - Keep the whole routine inline (no jsr): tramps are tail jmps so
    ;     the stack depth equals the UE body (+0 vs the $F8 guard).
    ;   - ZP (rect cache, EnemyRam*, EnemyDataLo/Hi) is RAM: bank-independent.
; MinerRefX - the extra miner's facing: scan the room's records for type 15 (they
; are in THIS bank). A = $08 when its dir bit (b7 = left) is set, else 0.
MinerRefX:
    ldx EnemyCount
.MRXl:
    dex
    bmi .MRX0
    ldy EnemyOffTable,X
    lda (EnemyDataLo),Y
    tay                         ; keep the raw record byte
    and #$0F
    cmp #MINER2
    bne .MRXl
    tya
    bpl .MRX0
    lda #$08
    rts
.MRX0:
    lda #0
    rts
    .ds $F110 - *, 0
MothRoutine:
    ; E4 Stage C: horizontal patrol (docs/e4_moth_plan.md). 1 px / 2 frames
    ; (EnemyRamP & 1), range = spawn ± 8 tiles (32 px), wall/range/wrap =
    ; flip dir + hold, clear = commit candidate. Row/col inputs feed a
    ; verbatim copy of PlayerHitsMap's P3.4 rect walk; HIT turns instead of
    ; returning C=1.
    ; In: X = slot, Y = record base, FetchPtr = record base (records are in
    ; THIS bank — direct (FetchPtr),Y reads, NO fold). NEVER jsr bank0
    ; (mid-bank2 fold = frozen player). Slot is saved to EnemyIndex because
    ; the col swap and walk both use X (E3 lesson). Every exit re-stages
    ; FetchPtr (the walk overwrites it with window bytes) then
    ; jmp MothExitPad (sta $1FF4 / jmp UE_Next in bank0).
    lda INTIM                 ; the moth walk is the heaviest enemy pass (~600c): it needs MOTH_MIN_INTIM
    bmi .MothLate             ;   units of overscan left (2026-11-13: at EnemySpd >= 3 it overran the
    cmp #MOTH_MIN_INTIM       ;   overscan - 304-line frames in level 20 room 13). A wrapped timer
    bcs .MothGate             ;   (>= $80) means the overscan is already over.
.MothLate:
    jmp MothExit
.MothGate:
    lda EnemyClk
    and #1
    beq .MothRun              ; branch-over-jmp (tail labels exceed ±127)
    jmp MothExit             ; ÷2 gate: 1 px / 2 frames
.MothRun:
    stx EnemyIndex             ; slot — turn/commit paths restore it
    lda EnemyRamD              ; live dir bit
    and MothBitTable,X
    bne .MothR
    lda EnemyRamX,X
    sec
    sbc #1
    jmp .MothChk
.MothR:
    lda EnemyRamX,X
    clc
    adc #1
.MothChk:
    cmp #160
    bcc .MothChk2             ; branch-over-jmp (tail labels exceed ±127)
    jmp .MothTurn             ; wrap (left edge) or off right edge -> turn.
.MothChk2:                    ; plan's mod-256 range test reads rel 208..255
                              ; as "in range" when spawn < 48 (tentacle family)
    sta Temp                   ; Temp = candidate X (free in overscan)
    iny                        ; Y = record+1 = ROM spawn X (bank2 local)
    lda (FetchPtr),Y
    sta CollisionX             ; range anchor (walk reuses CollisionX later)
    lda Temp
    sec
    sbc CollisionX             ; candidate - spawn (mod 256)
    cmp #33
    bcc .MothRangeOk           ; 0..32 = right half (8 tiles)
    cmp #224
    bcs .MothRangeOk           ; 224..255 = -32..-1 = left half -> in range
    jmp .MothTurn              ; 33..223 = out of spawn ± 8 tiles -> turn
.MothRangeOk:
    jmp MothGate               ; S6.5 col-change gate (body lives pre-$F9D9:
                               ; this region is pinned at $F25A)
MothDoWalk:
    ; rows: cell space = 48-line BANDS (LINES_PER_TILE=48, TILE_ROWS=3 — the
    ; kernel .Row runs x3 and PHM's YToRowTable = floor(line/48), rects rows
    ; 0-2). The old >>4 (= /16) gave rows 3-4 at the moth's Y 54-82 = BELOW
    ; every rect -> the walk never hit -> sprite committed into the visible
    ; right wall (rendered band 1 cols 38-39 = rect row 1 mirror). Convert
    ; with the same lsr/lsr/tay + /48 table idiom as PHM.
    ; GRP1 window = scanlines Y+1..Y+8 (ObjTop = Y+1 formula).
    lda EnemyRamY,X
    clc
    adc #1                     ; top line = Y+1
    lsr
    lsr                        ; A = line >> 2
    jsr BandRowFromLine
    sta CollisionCellY         ; top band row = floor((Y+1)/48)
    lda EnemyRamY,X
    clc
    adc #8                     ; bottom line = Y+8
    lsr
    lsr
    jsr BandRowFromLine
    sta CollisionEndY          ; bottom band row = floor((Y+8)/48)
    ; cols from VISIBLE left, not Temp: SetObjectXPos draws the sprite
    ; ~5/7 px LEFT of A (BombMarkWalls/PHM convention) — probing Temp let
    ; the moth sit ~7 px inside a wall before the probe saw it.
    sec
    lda Temp
    cmp #15
    bcs .Mvl7a
    sbc #4                     ; C=0 from cmp -> visible = Temp - 5
    jmp .MvlA
.Mvl7a:
    sbc #7                     ; C=1 -> Temp - 7
.MvlA:
    sta FetchPtr              ; Phase 4: raw vl px (overlay reuses it; walk
                              ; never touches FetchPtr, MothExit restages)
    lsr
    lsr                        ; first block = vl >> 2
    cmp #TILE_COLUMNS
    bcc .MothC1
    sta CollisionX
    lda #39
    sec
    sbc CollisionX
.MothC1:
    sta CollisionEndX          ; min text column
    lda FetchPtr               ; visible_left again (stashed above; was recomputed from Temp)
    clc
    adc #7                     ; last block = (visible_left + 7) >> 2
    lsr
    lsr
    cmp #TILE_COLUMNS
    bcc .MothC2
    sta CollisionX
    lda #39
    sec
    sbc CollisionX
.MothC2:
    sta CollisionCellX         ; max text column
    lda CollisionEndX          ; mirror reverses order -> ensure min <= max
    cmp CollisionCellX
    bcc .MothColsOk
    ldx CollisionCellX
    stx CollisionEndX
    sta CollisionCellX
.MothColsOk:

; --- Phase 4: patch-strip block (mirror-free, BEFORE the mirrored walk) ---
; The walk sees the strip as air (PF = mirror), so the candidate's RAW box
; (vl stashed in FetchPtr by the prologue) is tested against the strip px
; [BallX-7, BallX] (BallX = 87+8*rc, PHMOverlay envelope) x band mask on
; the moth's rows (OvHead/OvTail). Overlap -> turn; else mirrored walk runs
; unchanged (left-half walls still block). LineCount=0 → mask&bits=0 → skip.
    ldx CollisionCellY
    lda OvHead,X
    ldx CollisionEndY
    and OvTail,X
    and LineCount
    beq .MwSym                ; strip not painted in the moth's band rows
    lda LineCount
    and #$F0                  ; n = right_col+1 (high nibble)
    lsr                       ; 8n
    clc
    adc #79                   ; BallX = 79+8n = 87+8*rc
    sta CollisionX            ; walk re-inits CollisionX at .MwRow — free
    lda FetchPtr              ; raw vl (prologue stash)
    cmp CollisionX            ; vl vs BallX
    beq .MovT2
    bcc .MovT2
    bcs .MwSym                ; vl > BallX → box fully right of strip
.MovT2:
    lda CollisionX
    sec
    sbc #14                   ; BallX-14
    cmp FetchPtr              ; vs vl
    bcc .MothTurn             ; (BallX-14) < vl → overlap
    beq .MothTurn
.MwSym:
; --- Cell walk (cell_collision_plan 4.1): test the PF buffers directly ---
; Same walk as PlayerHitsMap 2.1: the prologue already mirrors cols to
; the left half (and swaps min/max after mirror), so no in-loop mirror.
; The rect cache is gone from THIS walker — bomb holes read as air for
; free. RectCount = running row, CollisionX = running col (walk temps
; before — same ZP, no new allocation). HIT -> jmp .MothTurn (flip dir,
; hold position); miss falls into .MothNoHit (commit candidate). No jsr
; (bank2 moth never jsrs; stack depth = old walk exactly).
    ldx CollisionEndX          ; X = min col
    lda CollisionEndY
    sec
    sbc CollisionCellY
    sta RectCount              ; 0 = one band row, 1 = two (the sprite is 8 lines, a band 36)
.MwCol:
    lda ColOff,X               ; PF0/PF1/PF2 group offset (0/4/8, N=4 stride 4)
    clc
    adc CollisionCellY
    tay                        ; Y = top-row cell byte; the next row is the next byte
    lda PF0Buf,Y
    and ColMask,X              ; bit for this source col
    bne .MwHit                 ; solid
    lda RectCount
    beq .MwNext                ; one row only
    lda PF0Buf+1,Y
    and ColMask,X
    bne .MwHit
.MwNext:
    cpx CollisionCellX         ; col == max?
    beq .MothNoHit
    inx
    bne .MwCol                 ; always (col never wraps to 0)
.MwHit:
    jmp .MothTurn           ; wall: flip dir, hold position (no commit)
.MothNoHit:
    ldx EnemyIndex            ; slot back (walk used X for the mask index)
    lda Temp
    sta EnemyRamX,X           ; clear -> commit candidate step
    jmp MothExit
.MothTurn:
    ldx EnemyIndex
    lda MothBitTable,X        ; flip dir bit, hold X (no commit)
    eor EnemyRamD
    sta EnemyRamD
MothExit:
    lda EnemyDataLo           ; restage record base (walk overwrote FetchPtr)
    sta FetchPtr
    lda EnemyDataHi
    sta FetchPtr+1
    jmp MothExitPad

; Slot-indexed dir bits (bank2-local copy — bank0's EnemyBitTable reads as
; level-data bytes at these addresses in this bank)
MothBitTable:
    .byte $01, $02, $04

; MothMaskBit deleted (cell_collision_plan 3.1): its only reader was
; LWC's destroyed-rect scan, retired with the cell walk. The moth walk is
; cell-based now (plan 4.1); rect.w b7 + kernel BombMaskBit died with
; ApplyBombWalls (plan 5.2) — bank1 BombMaskBit stays for the bomb walk
; + hot parent-mask AND.

; Band row from a scanline — replaces the old 48-byte MothRowTable copy
; (index = line>>2, value = floor(line/36), N=4). Same result, 24 B instead of
; 48 B, and four call sites share it instead of carrying the table.
; IN: A = scanline >> 2 (0..37; callers do the two lsr)  OUT: A = band row
BandRowFromLine:
    cmp #27
    bcs .BR3                ; 108..151 → band 3 (also clamps >143)
    cmp #18
    bcs .BR2                ; 72..107
    cmp #9
    bcs .BR1                ; 36..71
    lda #0                  ; 0..35
    rts
.BR1:
    lda #1
    rts
.BR2:
    lda #2
    rts
.BR3:
    lda #3
    rts

; ------------------------------------------------------------------------------
; LaserWallClamp $F25A (name+pin kept — sim_frame_budget beam_cols keys on
; the entry; redesign 2026-10-08): CONTACT wall test — tests ONLY the
; missile TIP cell (one display col x band rows RoomY+2..3) instead of
; walking the whole swept path. The sweep/phase machine is gone: bank0
; LaserInput now travels LaserX +/-4px/frame from the eye, capped at the
; old sweep extent (RoomX+20 / max(RoomX-20,0)) and resets on contact, so
; there is no path to clamp and CollisionX is never modified (old S6
; mid-wall tip clamp retired with the sweep).
; In (bank0 LaserInput .LaserGo): CollisionX = LaserX, drawn M0 = [A-7,A],
; PlayerDir live, RoomY live, PF0Buf = the render map (bomb holes = air),
; patch-strip marker = LineCount x OvHead/OvTail (LWpSetup, $F600).
; M1 patch strip: tip px in [M1X-7, M1X] (M1X = (RoomPF0Lo)+14) = solid
; A=2 — the mirror walk alone passes the cell (patch = open, envelope) and
; the beam used to sail through the async block; kill-aware (b4 skip).
;   right: tip px = A        left: tip px = A-7 (A < 7 -> off-screen ->
;     clear -> enemy loop, no wall)
; Results: solid -> A=2 wall contact via ReturnPad (caller resets the beam
; to the eye); clear -> jmp LaserClampDone = enemy loop (0/$50/1).
; Entered/exited via jmp from/to LaserHitTestBody — stack depth unchanged
; (SP guard: gameplay >= $F8; laser chain = 2 jsr from overscan = $FB).
; Clobbers A/X/Y/RectCount/FetchPtr + CollisionEndX (marker scratch only).
; ------------------------------------------------------------------------------
    .ds $F25A - *, 0            ; pin LWC entry (sim_frame_budget beam_cols
                                 ; gate + session ledgers key on $F25A)
LaserWallClamp:
    lda RoomY                   ; beam rows RoomY+4..5 (visor row) -> band
    clc                         ;   rows
    adc #4
    lsr
    lsr
    jsr BandRowFromLine
    sta CollisionCellY          ; top band row
    sta CollisionEndY           ; bottom row = same unless RoomY+5 starts a new
    lda RoomY                   ;   4-line group (RoomY&3 = 3) that also opens
    and #3                      ;   a band — then redo the lookup (saves ~28c
    cmp #3                      ;   on 3 frames of 4)
    bne .LWrowsDone
    lda RoomY
    clc
    adc #5
    lsr
    lsr
    jsr BandRowFromLine
    sta CollisionEndY           ; bottom band row
.LWrowsDone:
    ; --- tip col (display space): the ONLY cell the contact tests ---
    lda CollisionX              ; right: tip = A (caller keeps A <= 159)
    ldx PlayerDir
    beq .LWtipC
    sec
    sbc #7                      ; left: tip = A-7
    bcs .LWtipC
    jmp LaserClampDone          ; tip off screen left -> clear (enemy loop)
.LWtipC:
    sta RectCount               ; tip px scratch (mirror walk re-inits it)
    lda RoomMetaA               ; MetaA
    and #$F0                    ; m1_col+1 in the high nibble (0 = no M1 patch)
    beq .LWm1Skip
    lda EnemyDeadMask
    and #$10                    ; b4 = M1 strip destroyed -> transparent
    bne .LWm1Skip
    lda RoomMetaA               ; reload MetaA (dead test clobbered A)
    lsr
    and #$F8                    ; (m1_col+1) * 8
    sec
    sbc #1                      ; M1X
    sec
    sbc RectCount                ; M1X - tip
    bcc .LWm1Skip               ; tip > M1X: past the strip's right edge
    cmp #8
    bcc .LWm1Solid               ; tip in [M1X-7, M1X] = drawn strip px
.LWm1Skip:
    lda RectCount
    lsr
    lsr                         ; px -> col
    sta FetchPtr                ; display col (strip test + mirror walk)
    jmp LWpSetup                ; patch-strip first (out-of-line $F600):
                                ; tails to LWpSolid / LWpNotPatch
.LWm1Solid:
    lda #2                      ; M1 patch strip solid at the tip (A=2)
    jmp ReturnPad                   ; ReturnPad -> bank0 (contact resets eye)
LWpNotPatch:                    ; strip miss: mirror-test the ONE tip col
    lda FetchPtr
    cmp #20
    bcc .LWsrc                  ; left-half display col = source col
    lda #39
    sec
    sbc FetchPtr                ; right-half: mirrored source col 39-d
.LWsrc:
    tax                        ; X = source col 0-19
    lda CollisionCellY
    sta RectCount
.LWrow:
    lda RectCount
    clc
    adc ColOff,X
    tay
    lda PF0Buf,Y
    and ColMask,X
    bne LWpSolid                ; solid -> wall contact (A=2)
    lda RectCount
    cmp CollisionEndY
    beq .LWclear                ; bottom row tested -> tip col is clear
    inc RectCount
    bne .LWrow                  ; always (RectCount <= 2, never wraps to 0)
.LWclear:
    jmp LaserClampDone          ; back to the body (stack depth unchanged)
LWpSolid:                       ; global: strip/row walk solid -> CONTACT
    lda #2                      ; result: wall tip — caller resets to eye
    jmp ReturnPad                   ; ReturnPad -> bank0 LaserInput (A/Z kept)

; S6.5 col-change gate for MothRoutine (see entry at .MothRangeOk): walk
; result depends only on the (col,row) box. Moth rows are band-constant
; (Y sine +-6 inside spawn band, MothYDerive) and RAW candidate-col ==
; committed-col implies equal vl-cols (vl = f(Temp) deterministic; a raw
; mismatch at coarse edges only OVER-walks, never under-walks). Same-col
; candidate = the side the moth already arrived from = clear -> commit.
; Saves the prologue (~140c) + 5-rect loop (~340c) on every moth-run frame
; that stays in its column: measured +478c spikes inside UpdateEnemies.
MothGate:
    lda EnemyRamX,X
    lsr
    lsr                     ; committed raw col
    sta CollisionX           ; scratch (range anchor already consumed)
    lda Temp
    lsr
    lsr                     ; candidate raw col
    cmp CollisionX
    bne .MothGateWalk       ; new column -> must probe
    lda Temp
    sta EnemyRamX,X          ; same box -> arrival state was clear -> commit
    jmp MothExit
.MothGateWalk:
    jmp MothDoWalk

; ------------------------------------------------------------------------------
; TallyEntry MOVED to bank1 (repack chunk 3, 2026-10-20): ZP/TIA only,
; and the tally frame is the bank1 HUD frame anyway. The hard `org $F313`
; pin died with it; the region is fill.
; ------------------------------------------------------------------------------
; ------------------------------------------------------------------------------
; BCFDarkRun / BuildColupF / PhaseBlink / HotOverlapBody moved to
; bank3 (A3 2026-10-19 — they walk the level-data record stream, which now
; lives there).
; ------------------------------------------------------------------------------
; M1OffTab MOVED to bank0 with PHMOverlay (repack chunk 4); bank3 keeps its
; own twin for B3StageBand.
; OvHead/OvTail STAY here: the overlay cluster moved to bank0 (which has its
; own copy), but bank2's MothDoWalk patch test and LWC's .LWpSetup still read
; these band-edge masks in-bank (cross-bank reads are impossible, so the 6 B
; genuinely duplicate).
; Overlay band tables + the dead-bit table MOVED to the two data tails
; below (this region is pinned at $F307): N=4 needs 4 entries per overlay
; table (band 3 mirrors band 2), i.e. 8 B instead of 6.
EnemyOffTable:
    .byte 0,3,6

; --- Level data (frozen addresses — pointer values must match bank0's
;     original layout, level_bank_plan P2.1: $F9D9-$FB1E = 326B) ---
; ($F3C4 pin DELETED 2026-10-20, audit round 2: it was PickPlayerFrame's body
;  entry pin, retired with the repack chunk-1 move. Nothing ever sat between
;  it and the $F450 ERBlocks pad, so the gap is plain fill.)
; ------------------------------------------------------------------------------
; PickPlayerFrame MOVED to bank0 ($F9F5 region, repack chunk 1 2026-10-20).
; With it went the $FDE1 tramp mirror and the $F8DD/$FDE7 art twins: the body
; now reads bank0's PlayerSpriteA/B and PlayerWalkA/B while bank0 is active,
; so bank2 needs neither the duplicate art nor the hand-copied EQUs.
; ------------------------------------------------------------------------------

; ------------------------------------------------------------------------------
; StageBandTab MOVED to bank3 (chunk A2, 2026-10-19): B3StageBand at $F0A3.
; It reads only the room-entry staged meta (RoomMetaA/B), so it needs no
; bank2 read; bank2's cost is the 6-byte tail tramp in BCFDarkRun below.
; ------------------------------------------------------------------------------

; ------------------------------------------------------------------------------
; TitleSequence — RETIRED 2026-10-19 (merged title screen). The space is
; fill; the old cross-bank entry was bank0 TitleSequenceFold (jsr → $F4C4,

; the jmp bytes are mirrored in this bank); tail exits jmp $FBF8 (ReturnPad)
; so the bank0 jsr returns. Runs once per frame from TitleIntro. No jsr
; inside (fold depth must not nest). Guard: DropTarget == $FD.
;   0 fly right→140  1 drop→48  2 face left  3 arm bomb (fuse 180)
;   4 walk→76 (screen center)  5 wait explosion  6 walk→20 (home)
;   7 pause 240 → reset to 0 (loop)
; Fuse/explosion countdown is OWNED here — TitleTailAudio skips BombTick on
; titles, so no walls/score/lives side effects can leak into title state.
; BombY is never set: the band bottom-aligns the bomb to RoomY==48's sprite
; window (armed only while grounded), so there is no reader for it.
; ------------------------------------------------------------------------------
; --- C7 (2026-10-20): bank2 data slots (the shape half left for bank3) -----
; Every window below is an include-block terminated by its `.ds` pad, so a
; level-data overflow fails at a NAMED slot instead of DASM's cryptic
; `Origin Reverse-indexed`, and tools/verify_build.py --precheck prints the
; placement map before bank2 is even assembled.
;   $F307-$F44F  329 B   (was the shape-block slot — the shapes moved to bank3)
;   $F453-$F5FF  429 B   (was B3RoomBlocks/ExtrasLoad — moved to bank3 $F453)
;   $F700-$F853  340 B   (levels_index + room tables; the historical slot)
;   $F8B7-$F9D8  290 B   (was the HotOverlapBody cluster — moved to bank3)
;   $F9D9-$FBCF  503 B   (was PhaseBlink/BuildColupF/BCFDarkRun — bank3)
;   $FCB8-$FD86  207 B   (was B3StageBand — bank3)
;   $FF59-$FFE5  141 B   (was HOVFeatEntry — bank3)
; Only the level TABLES (room shape/position/count columns + the flat enemy
; records) live here; their walkers are EnterRoomB2 / the exits / LoadLevelB2 /
; moth / LWC / LHT / the bomb blast, all of which read them in-bank.
; ------------------------------------------------------------------------------
    .ds $F307 - *, 0
    IF ROOMS_B
    include "generated/spill_B_F307.asm"
    ELSE
    include "generated/spill_F307.asm"
    ENDIF
    .ds $F450 - *, 0            ; C7: the only cross-bank call in the room load
ERBlocksPad:
    sta BK_EXTRAS                   ; bank3 B3RoomBlocks MUST start at $F453 (the
                                ;   fetch at +3 comes from bank3) — guard:
                                ;   verify_build.check_bank3_entry
    .ds $F453 - *, 0            ; data slot START (never fetched in bank2)
    IF ROOMS_B
    include "generated/spill_B_F453.asm"
    ELSE
    include "generated/spill_F453.asm"
    ENDIF
    .ds $F600 - *, 0            ; Phase 4 LWC patch-strip setup+test (out-of-
                                ; line: the pre-TallyEntry fill is ~0B)
; ColOff/ColMask stay HERE (LWC .LWpSetup and the moth patrol read them; a
; cross-bank read is impossible) — 40 B in the $F854 fill.

    .ds $F600 - *, 0            ; Phase 4 LWC patch-strip setup+test (out-of-
                                 ; line: the pre-TallyEntry fill is ~0B)
LWpSetup:
    ; Marker = pL = 18+2*right_col (patch strip LEFT display col) when the
    ; strip is solid for SOME tested band row, else $FC (d-$FC >= 4 for all
    ; display cols — never matches the {0,1} strip test).
    ; Band-active = LineCount mask x OvHead[top] & OvTail[bottom] (same
    ; tables as PHMOverlay): an inactive band keeps the strip transparent.
    lda LineCount
    beq .LWpNone
    ldx CollisionCellY
    lda OvHead,X
    ldx CollisionEndY
    and OvTail,X
    and LineCount
    beq .LWpNone
    lda LineCount
    lsr
    lsr
    lsr
    lsr                         ; n = right_col+1
    asl                         ; 2n
    clc
    adc #18                     ; 18+2n = 20+2*(n-1) = pL
    jmp .LWpSet
.LWpNone:
    lda #$FC
.LWpSet:
    sta CollisionEndX           ; marker (c0 already consumed by LWC entry)
LWpTest:
    ; d - marker in {0,1} = display col pL or pL+1 → solid (the strip
    ; behaves like a real 2-col wall); borrow/none land >=2.
    lda FetchPtr
    sec
    sbc CollisionEndX
    cmp #2
    bcc .LWhit
    jmp LWpNotPatch             ; miss → mirror/row walk (LWC, same bank)
.LWhit:
    jmp LWpSolid                ; strip col → wall contact A=2 (LWC, same bank)

; OvM1Block MOVED to bank0 (repack chunk 4, 2026-10-20) with PHMOverlay
; and OvShutBand — it reads ZP + PF0Buf and bank0's ColOff/ColMask.

FooterPtr1 = $E0                 ; title-only pointer block; overwritten by HUD
FooterPtr2 = $E2
FooterPtr3 = $E4
FooterPtr4 = $E6
FooterPtr5 = $E8
FooterPtr6 = $EA

; ------------------------------------------------------------------------------
; TitleBandPrep — called by TitlePlayerBand at band entry (same-bank jsr).
; Sets Grp0Ptr frame (walk phases 4/6 alternate PlayerWalkA/B on EnemyRamP
; bit3, phases 2/3/5/7 static A, phases 0/1/8 jet flutter), REFP0 =
; PlayerDir<<3 (bit3 = mirror, kernel.asm:602), FooterPtr1 = bomb state (draw rows), COLUP1 = fuse color or
; COLUBK = explosion blink color (same (60-BombTimer)&3 table as the game's
; BombBlinkColors). Band tail restores COLUBK/REFP0 before the footer.
; Clobbers A/X/Y; rts (same-bank — NOT a fold; stack +2 during the call).
; ------------------------------------------------------------------------------
; ==============================================================================
; LoadLevelB2 — MOVED from bank0 (C2, 2026-10-20; was $F535-$F5B1 = 124 B).
; Entry: bank0 `jsr LoadLevel` ($FC20 `sta $1FF6`) -> the fetch at $FC23 is
; THIS bank's `jmp LoadLevelB2`. Tail: `jmp LF_TailSwap` ($FC26 = `sta $1FF4`
; here) -> bank0's `jmp LF_B0Tail`, which runs EnterRoom + the level-start
; placement + `jmp DropArm` in bank0. 0 extra jsr levels, 0 pushes: the stack
; depth of boot/RESET/title/tally (sim_bomb_fuse, test_tally) is unchanged.
; Why: the level index + tables ARE bank2 level data, so the 7 FoldIndirect
; reads (7 x 25c, 14 switches) are direct (FetchPtr),Y reads here.
; Entry layout (7 B stride): miner_room (b7 = faces right), miner_x, wall
; color, wall color 2, block base word (RoomShapes), room count n. The
; start room / start x / start y / miner y are kernel constants (0/32/24/84).
; ==============================================================================
    .ds $F632 - *, 0
    RSTUB Blast, BombEnemyBlastBody
    .ds $F640 - *, 0
LoadLevelB2:
    ; Stage leave/reload/advance: walls return + bombs refill to 5
    lda #0
    sta BombPacked              ; state + WallMask bits (D1-B: no $F2 mirror)
    sta BombTimer
    sta EnemyRamD               ; clear dir + RoomDarkMask (bits 4-7) — stay
    sta PlayerDir               ; face right on every stage entry (new stage,
                                ;  game-over restart = LoseLife->ReloadLevel->
                                ;  here; same-stage respawn keeps facing)
    sta Hover                   ; bugs.md #1: stage entry lands normally; the
                                ;   respawn hover is armed only by LoseLife
    lda LaserState
    and #%11000111              ; clear RoomDarkMask rooms 4-7 (LaserState b5-2)
    sta LaserState
    lda #BOMBS_MAX
    sta PlayerBombs
    lda DropTarget              ; #18: arm the LV001 banner unless this is the
    cmp #$FF                    ; title preview (HUD score shows level+1)
    beq .LLNoBanner
    lda #(LV_SHOW_FRAMES|$80)   ; bit7 = banner flag: decs down to $80; any
    sta LevelShowTimer          ; tally ARM (<=127) kills it instantly
.LLNoBanner:
    lda Level                   ; enemy speed multiplier (2026-10-26): EnemySpd =
    ldx #2                      ;   2 + Level / 5 half-units per frame (x1, x1.5 ...)
.LLspd:
    cmp #5
    bcc .LLspdDone
    sbc #5
    inx
    bne .LLspd
.LLspdDone:
    cpx #6                      ; cap at x2.5 (EnemySpd 5): the speed levels 16-20 already run
    bcc .LLspdCap               ;   with a proven frame budget; levels 21-32 stay there
    ldx #5
.LLspdCap:
    stx EnemySpd
    ; LevelDataTable is level data in THIS bank: pointer = LevelDataTable +
    ; Level*7 (no FetchPtr staging through a fold any more).
    lda Level
    asl                         ; *2
    asl                         ; *4
    asl                         ; *8
    sec
    sbc Level                   ; *7
    IF ROOMS_B
    sec                         ; B's LevelDataTable starts at level LEVEL_SPLIT + 1
    sbc #LEVEL_SPLIT*7
    nop                         ; (4 bytes, like A's four nops: A and B stay byte-identical past here)
    ENDIF
    IF ROOMS_B == 0
    nop                         ; (same length as B's 4-byte split correction: A and B stay
    nop                         ;  byte-identical past this point)
    nop
    nop
    ENDIF
    tay                         ; Y = Level * 7
    lda #<LevelDataTable
    sta FetchPtr
    lda #>LevelDataTable
    sta FetchPtr+1
    ldx #0                      ; callers' X contract (kept from the bank0 body)
    ; start room / start x/y are kernel constants now (0 / 39 / 24 px). RoomX is
    ; the RIGHT end of the 8-px lit span, so 39 puts him exactly on cell 4
    ; (px 32-39). It was 32 = px 25-32, which straddles cells 3 AND 4: a start
    ; room with a wall in cell 3 (level 13) dropped him inside it and he died on
    ; every spawn (found by tools/playbot.py, 2026-10-28).
    lda #39
    sta LevelStartX
    lda #24
    sta LevelStartY
    ; +0: miner room b4-0 | b6-5 = parity mask of the EXTRA miners (record
    ;      type 15, rooms of different parity) | b7 = faces right. The miners-
    ;      left bits live in LevelStartRoom b6-4: b4 = this miner, b5/b6 = the
    ;      extras; the whole byte is rewritten here, so the key (b7) and the
    ;      power-cell bits (b3-0) reset with the level too.
    lda (FetchPtr),Y
    pha
    and #$9F
    sta LevelMinerRoom
    pla
    and #$60
    ora #$10
    sta LevelStartRoom
    iny
    ; +1: miner x (miner y is the constant 96 px)
    ;     N=4: the floor lives in the BOTTOM band (top = line 108) and the
    ;     16 px art draws at MinerY+3, so 96 keeps the same 6 px overlap
    ;     the 12-row-era 84 had against the old floor at 96.
    lda (FetchPtr),Y
    sta MinerX
    lda #96
    sta MinerY
    iny
    ; +2..+3: wall colors
    lda (FetchPtr),Y
    sta LevelWallColor
    iny
    lda (FetchPtr),Y
    sta LevelWallColor2
    iny
    ; +4..+5: block base (RoomShapes; RoomPositions / RoomCounts / enemy
    ; records are its +n/+2n/+3n offsets, see EnterRoomB2 + the exit
    ; handlers below — C2 2026-10-20: 3 B/room, no block word)
    lda (FetchPtr),Y
    sta LevelPFDataLo
    iny
    lda (FetchPtr),Y
    sta LevelPFDataHi
    iny
    ; +6: room count n → EnterRoomB2 / ExitScanB2 (both in this bank) derive
    ; the RoomPositions / RoomCounts / enemy-record bases from it
    lda (FetchPtr),Y
    sta LevelRoomN
    IF ROOMS_B
    sec                         ; RoomExits b7 = 1: this level's data is in B (the stubs test it); b0/b1
    ror RoomExits               ;   are re-derived by SetRoomExits at the top of EnterRoomB2
    nop
    ELSE
    lsr RoomExits               ; b7 = 0: A (b0/b1 are re-derived by SetRoomExits). The old `lsr` + `asl` pair
    nop                         ;   put b7 straight back: after a B level (or the demo room) the next A level's
    nop                         ;   EnterRoom stub ran in B and loaded a garbage room (user 2026-12-09)
    ENDIF
    jmp LF_TailSwap             ; bank0: EnterRoom + placement + jmp DropArm
    RSTUB EnterRoom, EnterRoomB2
    RSTUB ExitDown, ExitDownB2
    RSTUB ExitUp, ExitUpB2
    RSTUB ExitLeft, ExitLeftB2

    .ds $F700 - *, 0
; --- Level-data spill 1 (bugs.md 27): fill gap $F767..$F800 (153B).
    ; levels_index first — it defines ROOM_NONE for the table includes.
    IF ROOMS_B
    include "generated/spill_B_F767.asm"
    ELSE
    include "generated/spill_F767.asm"
    ENDIF


; ------------------------------------------------------------------------------
; C1 (2026-10-20) evac window: $F8B7-$F9D8 (290 B) — B3RoomBlocks and the
; HotOverlapBody cluster land here next chunk. Nothing else may claim it.
; (Retired tenants of this area: FooterFont sprite/color data ends $F854; the
; two empty #27b spill slots $F864/$F901 were folded into the window above,
; and the A2 StageBandTab ping-pong died with A3's same-bank move.)
; ------------------------------------------------------------------------------
    .ds $F854 - *, 0            ; FooterFont ends $F854 (13-row) — sprite/color data

; ------------------------------------------------------------------------------
; C5 (2026-10-20): ColOff/ColMask moved here from the $F453 loader window
; (which needed the 40 B for B3RoomBlocks + ExtrasLoad). Both are read as
; `lda/and Table,X` (absolute,X) so their address is free.
; ------------------------------------------------------------------------------
ColOff:
    .byte 0,0,0,0, 4,4,4,4,4,4,4,4, 8,8,8,8,8,8,8,8
                                ; N=4: stride 4 → PF1/PF2 rows at +4/+8
ColMask:
    .byte $10,$20,$40,$80, $80,$40,$20,$10,$08,$04,$02,$01
    .byte $01,$02,$04,$08, $10,$20,$40,$80

; ------------------------------------------------------------------------------
; C7 (2026-10-20): the $F8B7 window — HotOverlapBody moved to bank3 (it walks
; the shape/extras stream, which lives there). Slot only.
; ------------------------------------------------------------------------------
    .ds $F87C - *, 0
Stub_LoadLevel:
    IF ROOMS_B
    .ds 12, 0
    jmp LoadLevelB2
    ELSE
    lda Level
    cmp #LEVEL_SPLIT
    bcs *+5
    jmp LoadLevelB2
    sta BK_ROOMS_B
    .ds 3, 0
    ENDIF
Stub_Fold:
    IF ROOMS_B
    .ds 12, 0
    lda (FetchPtr),Y
    jmp $FBF8
    ELSE
    bit RoomExits
    bmi *+7
    lda (FetchPtr),Y
    jmp $FBF8
    sta BK_ROOMS_B
    .ds 5, 0
    ENDIF
    RSTUB ExitRight, ExitRightB2
    RSTUB StageSlot1, StageSlot1B2
    .ds $F8B7 - *, 0
    IF ROOMS_B
    include "generated/spill_B_F8B7.asm"
    ELSE
    include "generated/spill_F8B7.asm"
    ENDIF

; ------------------------------------------------------------------------------
; C7 (2026-10-20): the $F9D9 window — PhaseBlink/PhRec/BuildColupF/BCFDarkRun
; (with BCFDarkMask/PhMaskTab) and the hcrunch prefix clock moved to bank3:
; they walk the shape/extras stream. Slot only.
; ------------------------------------------------------------------------------
    .ds $F9D9 - *, 0
    IF ROOMS_B
    include "generated/spill_B_F9D9.asm"
    ELSE
    include "generated/spill_F9D9.asm"
    ENDIF

; ==============================================================================
; StageSlot1 — the Phase 5 second-GRP1-slot stager, MOVED here from bank0's
; $F744 fill (2026-10-22: that fill is the Phase 4/6 workspace and this body
; was its largest tenant). Behaviour is IDENTICAL; only the call shape changed:
;   bank0 `jsr StageSlot1` -> pad $FBE5 `sta $1FF6` -> the fetch at $FBE8 comes
;   from THIS bank = `jmp StageSlot1B2`; every exit tail-jmps $FBF8 ReturnPad
;   (`sta $1FF4` + bank0's `rts`), so the caller's frame is popped exactly
;   once — 0 extra pushes, stack depth unchanged.
; The enemy record is a DIRECT (FetchPtr),Y read here (the level data lives in
; this bank): the two FoldIndirect hops and their bank switches are gone.
; PinSlot0 came along (its only caller) and ObjSpriteOffTable is a copy —
; bank0's ROM is not visible from here.
; Guards: verify_build.check_callpads pins both pad halves + the jmp operand;
; tools/test_slot1_hmove.py still covers Slot1Hook, which stays inline in
; bank0's .Row setup (it owns the in-band swap and its own HMOVE).
; ==============================================================================
    .ds $FAA0 - *, 0            ; slot end moved DOWN from $FBD0: the pad below
                                 ;   is the EnterRoom twin pin ($FBD0)
StageSlot1B2:
    lda #$FF
    sta ObjBase1                ; default: no second object
    lda DropTarget
    cmp #$FE
    bne .S1go
    jmp S1Fin               ; tally frame: miner only (stale EnemyRamY)
.S1go:
    ; --- scan the room's LIVE candidates (enemies + miner): min Y, max Y ---
    ; Slot 1 must NOT depend on SelectActiveObject's rotation: with the bomb
    ; taking 1 of 4 frames the frame length would alternate 267/269 (sim
    ; caught it, 2026-10-21). It depends only on the room's geometry.
    lda #$FF
    sta Temp                    ; min Y ($FF = no candidates)
    lda #0
    sta FetchPtr                ; max Y
    sta FetchPtr+1              ; max candidate index ($FF = the miner)
    ldx #0
.S1scan:
    cpx EnemyCount
    bcs .S1cand
    lda EnemyDeadMask
    and EnemyBitTable,X
    bne .S1snext
    lda EnemyRamY,X
    cmp Temp
    bcs .S1notMin
    sta Temp
.S1notMin:
    cmp FetchPtr
    bcc .S1snext
    sta FetchPtr
    stx FetchPtr+1
.S1snext:
    inx
    jmp .S1scan
.S1cand:
    lda LevelMinerRoom
    and #$7f
    cmp RoomNo
    bne .S1span
    lda MinerY
    clc
    adc #3                      ; same +3 draw offset as the slot-0 miner path
    cmp Temp
    bcs .S1minOk
    sta Temp
.S1minOk:
    cmp FetchPtr
    bcc .S1span
    sta FetchPtr
    lda #$FF
    sta FetchPtr+1              ; the miner owns the top slot
.S1span:
    lda Temp
    cmp #$FF
    beq .S1ret                  ; no candidates at all
    ; slot 1 exists only when the candidates span TWO bands: one per band is
    ; what removes the flicker. Same-band rooms keep the old rotation (a swap
    ; there would hide the other object forever).
    jsr .S1band
    sta EnemyIndex              ; band(min)
    lda FetchPtr
    jsr .S1band
    cmp EnemyIndex
    beq .S1ret                  ; all candidates in one band
    jsr PinSlot0                ; slot 0 = the OTHER candidate (no 1-of-2 flicker)
    ; --- stage the highest-band candidate as slot 1 ---
    ldx FetchPtr+1
    cpx #$FF
    beq .S1stageMiner
    ldy EnemyOffTable,X         ; Y = record offset
    lda EnemyDataLo
    sta FetchPtr
    lda EnemyDataHi
    sta FetchPtr+1
    txa
    pha                         ; keep the candidate index across the type read
    lda (FetchPtr),Y            ; A = type — DIRECT, the record is in THIS bank
    cmp #$80 | CELL             ; a cell with b7 set = the BOMB PACK: pseudo type 12
    bne .S1noPack
    lda #12
.S1noPack:
    and #%00011111              ; b3 keeps 13/14 (mirrored lamp, power cell); b7 = dir (the record packs type|dir): indexing
    tax                         ;   the tables with it read past their end, so
                                ;   slot 1 got ObjBase1/ObjHeight1 = 0 and the
                                ;   object never drew (2026-10-22 tentacle demo)
    cpx #KEY
    bne .S1stageEnemy
    lda LevelStartRoom          ; b7 = key already taken -> never reappears
    bmi .S1retPop
.S1stageEnemy:
    lda ObjSpriteOffTable,X
    sta ObjBase1
    lda ObjHeightTab,X          ; the type's draw window travels with the design
    sta ObjHeight1
    pla                         ; X = candidate index
    tax
    lda EnemyRamX,X
    sta ObjX1
    lda EnemyRamY,X
    sec
    sbc RoomY
    clc
    adc #1
    sta ObjTop1
    jmp S1Fin
.S1retPop:
    pla
.S1ret:
    jmp S1Fin
; (the miner stage + band helper sit AFTER the ret stub: the long `beq .S1ret` above must reach it)
.S1stageMiner:
    lda #OBJ_MINER
    sta ObjBase1
    lda #OBJ_WINDOW
    sta ObjHeight1
    lda MinerX
    sta ObjX1
    lda MinerY
    sec
    sbc RoomY
    clc
    adc #4                      ; (+3 draw offset, +1 as the enemy path)
    sta ObjTop1
    jmp S1Fin
.S1band:
    ldy #0
    cmp #36
    bcc .S1bRet
    iny
    cmp #72
    bcc .S1bRet
    iny
    cmp #108
    bcc .S1bRet
    iny                     ; N=4: band 3 (was unreachable with 3 bands)
.S1bRet:
    tya
    rts

; ------------------------------------------------------------------------------
; PinSlot0 — with TWO candidates spanning two bands, slot 1 owns the highest
; band, so slot 0 must be the OTHER one. Left to the rotation, the lower-band
; object (the miner) was drawn only on 1 of 2 frames = flicker (user 2026-10-22).
; SelectActiveObject does `inc FlickerFrame` then reduces it modulo the slot
; count, so writing (desired + count - 1) makes the next frame land on
; `desired` exactly. The bomb keeps its own 1-of-4 frames (skip while it is the
; drawn object). In: FetchPtr+1 = max-Y candidate index ($FF = the miner),
; Temp = its Y (unused here). Clobbers A.
; (MOVED here with StageSlot1 — its only caller; kernel.asm keeps a marker.)
; ------------------------------------------------------------------------------
PinSlot0:
    lda ObjBase
    cmp #OBJ_BOMB
    beq .PSout                  ; bomb frame: leave the bomb alone
    lda LevelMinerRoom
    and #$7f
    cmp RoomNo
    bne .PSnoMiner
    ; miner in this room: slot 1 = miner -> slot 0 = enemy 0 (frame index 1);
    ; slot 1 = an enemy -> slot 0 = the miner (frame index 0)
    lda FetchPtr+1
    cmp #$FF
    bne .PSdes0
    lda #1
    bne .PSadd
.PSdes0:
    lda #0
    beq .PSadd
.PSnoMiner:
    lda FetchPtr+1              ; two enemies: the other slot
    eor #$01
.PSadd:
    tax                         ; X = desired slot 0 (0/1)
    ldy #0
    lda LevelMinerRoom
    and #$7f
    cmp RoomNo
    bne .PSnm
    iny                         ; the miner is a slot too
.PSnm:
    tya
    clc
    adc EnemyCount              ; A = slot count
    cmp #3
    bcs .PSout                  ; 3+ candidates: the pin cannot name the middle
                                ;   one - leave the rotation alone
    inx                         ; count is 2 (two bands = two candidates): the
                                ;   entry `inc` + modulo lands on `desired` when
    stx FlickerFrame            ;   FlickerFrame = desired + count - 1 = desired + 1            ;   (the old guard tested desired + count - 1 >= 2,
                                ;   which refused desired = 1: a higher-band
                                ;   RECORD 0 left the lower object to the 1-of-2
                                ;   rotation = flicker, user 2026-10-26)
.PSout:
    rts

; ------------------------------------------------------------------------------
; Per-slot miner mirror (2026-10-26, tools/test_miner_facing.py). The art faces
; RIGHT; a miner that faces LEFT needs REFP1 D3. Slot 0's value is written by S1Fin
; at the end of StageSlot1B2 (the VBL value the frame starts with), slot 1's is left
; in ObjRefs b2 for Slot1Hook. MinerRef: A = $08 when the miner of THIS room faces
; left. The level's own miner: LevelMinerRoom b7 = faces RIGHT (clear = mirror). An
; extra miner (record type 15, at most one per room): record b7 = LEFT (set = mirror).
; ------------------------------------------------------------------------------
MinerRef:
    lda LevelMinerRoom
    and #$7f
    cmp RoomNo
    beq .MRown
    jmp MinerRefX               ; not the level miner's room: look for a type-15 record
.MRown:
    lda LevelMinerRoom
    bmi .MRright
    lda #$08
    rts
.MRright:
    lda #0
    rts

; ReturnPad ($FBF8) — bank2's live half is the `sta $1FF4` only: every body
; here tail-jmps `$FBF8`, the sta switches to bank0, and the `rts` at $FBFB is
; fetched from bank0 (so bank0's copy must keep `sta $1FF4 / rts`).
; ------------------------------------------------------------------------------
    .ds $FBD0 - *, 0            ; #22 EnterRoom tramp twin — byte-identical
                                 ;   with kernel.asm at $FBD0 (pin moved from
                                 ;   $FB84 2026-10-13, then $FBC0 2026-10-14:
                                 ;   model2 asym data +49B pushed the window —
                                 ;   growth past this pin fails the build)
    sta BK_ROOMS
    jmp Stub_EnterRoom           ; -> A/B room-bank router (body: EnterRoomB2 $F010) — fetched after bank0's sta
    .ds $FBD6 - *, 0            ; TitleSequenceFold twin (kernel.asm same
                                 ;   address — jmp operand fetched here after
                                 ;   bank0's sta $1FF6, so bytes must match)
; ------------------------------------------------------------------------------
; C3 (2026-10-20): room-exit pad halves. bank0's four `sta $1FF6` pads sit at
; $FBD9/$FBDC/$FBDF/$FBE2, so each post-switch fetch lands HERE at A+3:
;   $FBDC -> jmp ExitDownB2   $FBDF -> jmp ExitUpB2
;   $FBE2 -> jmp ExitLeftB2   $FBE5 -> jmp ExitRightB2
; $FBD9-$FBDB are dead (bank0's Down pad byte lives there).
; Guard: verify_build.check_callpads (CORRIDOR_PADS) resolves every operand
; from THIS listing; check_exit_handlers pins the bodies.
; ------------------------------------------------------------------------------
    .ds $FBD9 - *, 0
    .byte 0,0,0                 ; $FBD9-$FBDB — bank0 `sta $1FF6` is fetched there
    jmp Stub_ExitDown           ; $FBDC -> ExitDownB2 via the A/B router
    jmp Stub_ExitUp             ; $FBDF
    jmp Stub_ExitLeft           ; $FBE2
    jmp Stub_ExitRight          ; $FBE5
; ------------------------------------------------------------------------------
; StageSlot1 pad half (2026-10-22): bank0's `sta $1FF6` sits at $FBE5, so the
; post-switch fetch lands at $FBE8 = `jmp StageSlot1B2` (the body above).
; bank0's $FBE5-$FBE7 stay dead there (same split contract as the exit pads).
; ------------------------------------------------------------------------------
    .ds $FBE8 - *, 0
    jmp Stub_StageSlot1         ; $FBE8 -> StageSlot1B2
; ------------------------------------------------------------------------------
; CallPad_BuildColupF's bank2 image RETIRED 2026-10-20 (chunk 4): the corridor
; pads are split now, so bank0's `sta $1FF7` at $FC17 pairs with BANK3's `jmp`
; at $FC1A. Nothing in bank2 ever called this pad (verify_build.check_callpads
; rejects `jsr/jmp CallPad_*` outside kernel.asm), and after the split the
; twin here would be a broken image (its +3 lands on fill), so it is gone
; rather than left as a trap.
; ------------------------------------------------------------------------------
    .ds $FBEB - *, 0
    RSTUB Moth, MothRoutine
    .ds $FBF8 - *, 0
ReturnPad:
    sta BK_GENERAL                   ; the `rts` at $FBFB is served by bank0
    rts                         ; (dead byte here: kept, zero cost to change)

; ------------------------------------------------------------------------------
; C2 (2026-10-20): LoadLevel return halves (see LoadLevelB2 + kernel.asm $FC20).
;   $FC23 `jmp LoadLevelB2`  — fetched bank2-side after bank0's `sta $1FF6`
;                              at $FC20 (entry; bank0's $FC23-$FC25 are dead)
;   $FC26 `sta $1FF4`        — the body tail `jmp LF_TailSwap` lands here;
;                              the fetch at $FC29 comes from bank0, whose
;                              `jmp LF_B0Tail` is the live half
; Guard: verify_build.check_loadlevel_tramp asserts all 12 bytes + operands.
; ------------------------------------------------------------------------------
; Power-cell / extra-miner bit tables (twins of kernel.asm's; abs,Y reads so the
; address is free - they live in the hole after ReturnPad, EBLCellCheck's own
; window before the $FE96 pin is full).
CellBitTab:
    .byte 1,2,4,8
ExtraBitTab:
    .byte $20,$40
; SetRoomExits - which sides of THIS room have a neighbour (user 2026-10-26: a bomb
; must not open a side wall with no room behind it). RoomExits b1 = no room to the
; west, b0 = no room to the east: the carry of ExitFind (1 = none) is shifted in
; twice. Called at the top of EnterRoomB2 (RoomNo is set; FetchPtr is restaged there).
SetRoomExits:
    lda #0
    sta RoomExits
    ldx #2                      ; west
    jsr ExitFind
    rol RoomExits
    ldx #3                      ; east
    jsr ExitFind
    rol RoomExits
    lda RoomExits
SREb7:
    ora #ROOMS_B*$80             ; b7 = which room bank this code runs in (the A/B stubs read it; A 0, B 1)
    sta RoomExits
    rts
; (the $FC17 pad's +3 image at $FC1A is BANK3's; the bytes here are the LaserHit stub zone above)
    .ds $FC23 - *, 0
    jmp Stub_LoadLevel          ; $FC23 -> LoadLevelB2
LF_TailSwap:
    sta BK_GENERAL                   ; $FC26 — bank0 serves the `jmp LF_B0Tail`
                                ; $FC29-: bank0's jmp operand is fetched from bank0; these bytes never
                                ; run in bank2, so the slot-1 type tables below sit right here

; ------------------------------------------------------------------------------
; E4 moth exit tramp ($FC49-$FC4B) — byte-identical slice with kernel.asm's
; MothExitPad (guard: verify_build check_moth_tramp). bank2 executes
; `sta $1FF4`; the fetch at $FC4C comes from bank0 = `jmp UE_Next`
; (bank0's own label). This file's bytes from $FC4C never run.
; Pinned at $FC49 (NOT $FFF2): $FFF6-$FFF9 are F6 hotspot mirrors — a peek
; of those addresses calls checkSwitchBank in Stella and flips banks
; mid-instruction (see kernel.asm MothExitPad comment).
; ------------------------------------------------------------------------------
; (the two slot-1 type tables moved here from the $FBD0-pin window, which was
; full: abs,X reads, so the address is irrelevant)
; Enemy type -> ObjSprites design offset (copy of kernel.asm's table: bank0's
; ROM is not visible from here). Index = ENEMY_* type, stride 12.
; enemy TYPE -> draw window rows: byte-identical twin of kernel.asm's
; ObjHeightTab (the records are in this bank, so slot 1's window is staged here).
ObjHeightTab:
    .byte 15,         10
    .byte 6,          OBJ_WINDOW
    .byte 14,         10
    .byte 12,         2
    .byte 0,0,0,0,8,  10       ; 12 = BOMB PACK (cell with b7): the bomb's 8 rows
    .byte 4,          OBJ_WINDOW

ObjSpriteOffTable:
    .byte OBJ_SPIDER            ; 0
    .byte OBJ_BAT               ; 1
    .byte OBJ_SNAKE             ; 2
    .byte OBJ_TENTACLE          ; 3
    .byte OBJ_MOTH              ; 4
    .byte OBJ_LAMP              ; 5 (LAMP)
    .byte OBJ_KEY               ; 6 (KEY — offset-0 slot)
    .byte OBJ_RAFT              ; 7 (RAFT — own 2-row white plank)
    .byte 0, 0, 0, 0, OBJ_BOMB  ; 8-11 unused, 12 = BOMB PACK (cell with b7)
    .byte OBJ_LAMP_R            ; 13 (wall-mirrored lamp)
    .byte OBJ_CELL              ; 14 (power cell)
    .byte OBJ_MINER             ; 15 (extra miner)

    .ds $FC49 - *, 0
MothExitPad:
    sta BK_GENERAL

; ==============================================================================
; Room-exit handlers — MOVED from bank0 (C3, 2026-10-20; were $F4DB-$F535 = 90 B).
; C1 (2026-10-20): LEVEL_FORMAT 2 — there is NO connection table any more. Each
; room owns ONE grid-position byte (x<<4|y, normalised to the level origin) at
; level base + n (C2 2026-10-20: the 3 B record is three columns, so the
; position column still starts one block-of-n in), and an exit is resolved by
; stepping that byte by a direction delta ($FF up / $01 down / $F0 left /
; $10 right) and SCANNING the level's position column for a match (<= 20
; iterations, cold path = room load only).
;
; Why no boundary guard is needed: a nibble of 15 never occurs in a stored
; position (POSITION_SPAN = 15 in convert_level.py, nibble 15 = sentinel), and
; stepping off the grid always wraps the moved nibble to 15 — so an exit past
; the grid edge can never match a room. The old nibble-room-index pack capped a
; level at 15 rooms; this lifts it to 225 grid cells (20 rooms/level with room
; to spare) at 1 B/room instead of 2.
;
; Entry: bank0's `jsr ExitRoomXxx` pad ($FBD9-$FBE4, `sta $1FF6`) -> the `jmp`
; halves at $FBDC-$FBE5 above. Every exit path ends in a `jmp`:
;   * no exit      -> ReturnPad (bank0 `rts` pops the caller's jsr frame)
;   * room changed -> `jmp EnterRoomB2`, whose own `jmp ReturnPad` does the same
; The opposite-edge placement is written BEFORE EnterRoomB2 because EnterRoom
; never reads/writes RoomX/RoomY (verified in EnterRoomB2 + B3RoomBlocks), and
; Y is used for the constant so A keeps the ROOM INDEX EnterRoomB2 stores.
; Guard: verify_build.check_exit_handlers.
; ==============================================================================
    .ds $FC4F - *, 0
; Scan the level's position column for the target byte.
; In: A = target position, FetchPtr = level base + n. Out: A = room index,
; C = 0 found / 1 none. Clobbers A/Y only (X is the caller's direction).
ExitScanB2:
    sta LevelConnSpare
    ldy #0
.EScanLoop:
    lda (FetchPtr),Y
    cmp LevelConnSpare
    beq .EScanHit
    iny
    cpy LevelRoomN
    bne .EScanLoop
    sec                         ; ran off the end: no room at that position
    rts
.EScanHit:
    tya                         ; room index
    clc
    rts

; Shared body: X = direction (0 up, 1 down, 2 left, 3 right).
; Stages FetchPtr = level base + n (RoomPositions, C2 2026-10-20: the room
; record is 3 B spread over three columns, so the position column still starts
; one block-of-n in), reads this room's own position, steps it by the
; direction delta and scans (no jsr for the staging: one push fewer than the
; old LevelConnB2 helper).
ExitUpB2:
    ldx #0
    jmp ExitDirB2
ExitDownB2:
    ldx #1
    jmp ExitDirB2
ExitLeftB2:
    ldx #2
    jmp ExitDirB2
ExitRightB2:
    ldx #3                      ; (falls through: last stub)
ExitDirB2:
    ; ROOM CHANGE IS DEFERRED (2026-11): EnterRoom costs 1000-2000c, which
    ; pushed heavy rooms' overscan past its timer (extra scanlines = glitch).
    ; The exit only records the target (LevelConnSpare = room | $80, the
    ; "pending" flag) and moves the player to the opposite edge; the NEXT
    ; frame is a blank transition frame (bank5 TransBody) that runs EnterRoom
    ; with a whole frame to itself. bank0's EndInputCheck skips the rest of
    ; this overscan while the flag is set.
    bit LevelConnSpare
    bmi ExitPendingB2           ; a change is already pending this frame
    jsr ExitFind                ; C = 1: nobody there, else A = the room
    bcs ExitNoneB2              ; nobody there: stay here
    ora #$80
    sta LevelConnSpare          ; pending: target room | $80
    ldy ExitEdgeTab,X           ; the opposite edge of the axis we left by
    cpx #2
    bcc .EDvertical
    sty RoomX                   ; left/right (C = 1 here)
    bcs ExitPendingB2
.EDvertical:
    sty RoomY                   ; up/down (C = 0 here)
    bcc ExitPendingB2

; ExitFind - the neighbour in direction X (0 up, 1 down, 2 left, 3 right): C = 1
; none, else C = 0 and A = its room index. Shared by ExitDirB2 and SetRoomExits.
; The tail is a `jmp`, so the stack depth equals the old inline `jsr ExitScanB2`.
ExitFind:
    lda LevelPFDataLo
    clc
    adc LevelRoomN
    sta FetchPtr
    lda LevelPFDataHi
    adc #0
    sta FetchPtr+1
    ldy RoomNo
    lda (FetchPtr),Y            ; own position (x<<4|y)
    clc
    adc ExitDeltaTab,X          ; neighbour position (nibble 15 = off grid)
    jmp ExitScanB2

ExitDeltaTab:
    .byte $FF, $01, $F0, $10    ; up, down, left, right
ExitEdgeTab:
    .byte PLAYER_MAX_Y, PLAYER_MIN_Y, PLAYER_MAX_X, PLAYER_MIN_X

ExitNoneB2:
    lda #0
    sta LevelConnSpare          ; the failed scan left its target here: keep b7 clear
ExitPendingB2:
    jmp ReturnPad               ; no exit: stay here, back to the bank0 caller

; ------------------------------------------------------------------------------
; BuildColupF + HotOverlapBody moved to bank3 (A3 2026-10-19 — they walk the
; level-data record stream, which now lives there). The space below is fill;
; BombEnemyBlastBody stays PINNED at its original address so the bank0/bank2
; blast-tramp literals ($FDD8 twins) need no resync.
; ------------------------------------------------------------------------------
    ; ------------------------------------------------------------------
    ; C7 (2026-10-20): B3StageBand + M1OffTab moved to bank3 (it jsrs
    ; PhaseBlink). Slot only; BombEnemyBlastBody stays PINNED at $FD87.
    ; ------------------------------------------------------------------
    .ds $FCB8 - *, 0
    IF ROOMS_B
    include "generated/spill_B_FCB8.asm"
    ELSE
    include "generated/spill_FCB8.asm"
    ENDIF

    .ds $FD87 - *, 0
; BombEnemyBlast body — kill first live enemy |dcol| < 2 (any Y). Type check:
; LAMP (5) is NOT killable — the old inline loop set the dead bit on lamps too
; (lost lamp, no dark-room trigger, +50 score for nothing — bugs.md 3).
; Entered from bank0 stub (sta $1FF6 / jmp <here> — operand in kernel.asm,
; twin at $FDD8 below), 0 pushes; every exit `jmp $FBF8` ReturnPad.
; Out: A = 1 kill (caller awards +50 — pads cannot nest), 0 none (Z set).
; Clobbers A/X/Y. Level enemy records live in THIS bank, so the type read
; is a direct (EnemyDataLo),Y — no fold.
; Lives here (after .HOVdone) — NOT between TitleJetColors and the $F970
; pad: test_title_demo diffs that whole source span for $xx color literals.
; ------------------------------------------------------------------------------
BombEnemyBlastBody:
    lda EnemyCount
    beq .BEBnone
    lda BombX
    lsr
    lsr
    sta CollisionCellX          ; bomb screen col
    ldx #0                      ; X = slot (2026-10-22: was EnemyIndex — the
                                ;   abs loads/stores cost 9 B the lamp/raft
                                ;   dir-mask needed; the caller only reads A)
.BEBLoop:
    cpx EnemyCount
    bcs .BEBnone
    lda EnemyDeadMask
    and EnemyBitTable,X
    bne .BEBNext                ; already dead
    ldy EnemyOffTable,X         ; Y = X*3 = type offset (record: type|dir,x,y)
    lda (EnemyDataLo),Y
    and #%00000111              ; b7 = dir (2026-10-22): an unmasked compare
                                ;   let a dir=right lamp be destroyed
    cmp #LAMP
    beq .BEBNext                ; lamp: blast passes through (item 3 fix)
    cmp #RAFT
    beq .BEBNext                ; raft: a blast cannot destroy the platform the
                                ; player is riding across the water
    cmp #KEY
    beq .BEBNext                ; key / power cell (14 folds to 6): a pickup
    lda EnemyRamX,X             ; live X from RAM
    ; |dcol| < 2 (col = px/4) — ignore Y entirely
    lsr
    lsr
    sec
    sbc CollisionCellX
    bcs .BEBAbsCol
    eor #$ff
    clc
    adc #1
.BEBAbsCol:
    cmp #2
    bcs .BEBNext
    lda EnemyDeadMask
    ora EnemyBitTable,X
    sta EnemyDeadMask           ; kill (first overlapping enemy per blast)
    lda #1                      ; killed — bank0 caller awards +50
    jmp ReturnPad                   ; ReturnPad
.BEBNext:
    inx
    jmp .BEBLoop
.BEBnone:
    lda #0                      ; Z set for caller's beq
    jmp ReturnPad                   ; ReturnPad

; ------------------------------------------------------------------------------
; HOF entry tramp ($FE80-$FE85) — byte-identical with kernel.asm's copy
; (guard: verify_build check_moth_tramp). bank0 executes `sta $1FF6` at
; $FE80-$FE82; the fetch at $FE83 comes from THIS bank = `jmp $FCF0`. Neither
; bank runs its other half: bank0 is switched away at $FE82, bank2 never
; enters at $FE80. Pinned $FE80: the $FBF8-$FC48 pad window is full (5 B
; left, a stub needs 6 B) and $FE86-$FEEF is the only free hole before the
; moth tramp's $FEF0.
; ------------------------------------------------------------------------------
; ------------------------------------------------------------------------------
; BombEnemyBlast tramp mirror ($FDD8-$FDDD) — byte-identical with kernel.asm's
; copy at the same address (bomb-lamp fix 2026-10-07). bank0 executes `sta
; $1FF6` at $FDD8-$FDDA; the fetch at $FDDB comes from THIS bank = `jmp $FD87`
; (BombEnemyBlastBody). Neither bank runs its other half: bank0 is switched
; away at $FDDA, bank2 never enters at $FDD8 (the .HOVdone tail-jmps $FBF8
; before this pad). $FDE1 no longer pins anything (PickPlayerFrame's tramp
; mirror retired 2026-10-20).
; ------------------------------------------------------------------------------

    .ds $FDD8 - *, 0
    sta BK_ROOMS                ; sta $1FF6 in the old layout (twin)
    jmp Stub_Blast              ; (was jmp $FD87 BombEnemyBlastBody) — fetched post-switch

; S1Fin - every StageSlot1B2 exit lands here. Slot 0's REFP1 is written NOW (TIA
; writes work from any bank): the miner mirrors per MinerRef, every other object
; draws unmirrored. Slot 1's flag goes to ObjRefs b2 (Slot1Hook writes it at the
; band swap). One register, two objects: each slot gets its own value.
S1Fin:
    jsr MinerRef                ; A = $08 when the room's miner faces left
    tax
    ldy #0
    lda ObjBase
    cmp #OBJ_MINER
    bne .SFn0
    txa
    tay
.SFn0:
    sty REFP1                   ; slot 0
    lda #0
    ldy ObjBase1
    cpy #OBJ_MINER
    bne .SFn1
    txa
    lsr                         ; $08 -> $04: slot 1's flag in b2
.SFn1:
    sta ObjRefs
    jmp ReturnPad
; ($FDE1 pin DELETED 2026-10-20, audit round 2: PickPlayerFrame's tramp mirror
;  and the PlayerWalkA/B art twin moved to bank0 — nothing sits at $FDE1.)

    .ds $FE00 - *, 0            ; (was PHMOverlay's pin — the overlay
                                 ;   cluster moved to bank0 2026-10-20,
                                 ;   repack chunk 4)
; ------------------------------------------------------------------------------
; PHMOverlay / OvM1Block / OvShutBand / OvHead / OvTail / M1OffTab MOVED to
; bank0 (repack chunk 4, 2026-10-20): they read ZP + PF0Buf only, and bank0
; already owns ColOff/ColMask + the $FFEC HotOverlapFlag pad, so the per-miss
; bank switch disappears and the tables stop being duplicated.
; ------------------------------------------------------------------------------
; LaserTipEnemy (2026-10-20) — enemy covering the beam's TIP PIXEL, tested
; BEFORE the wall clamp. The clamp only looks at the tip CELL, so an enemy
; drawn over a solid cell (the snake's whole design: it retreats into its
; wall) lost to the wall and a visible hit did nothing (user report). A
; sprite overlaps the tip pixel iff eX-7 <= tip <= eX, i.e. eX in
; [tip, tip+7] — an enemy BEHIND the wall cannot match, because the tip px
; sits inside the solid cell and the next sprite starts past it. Also covers
; the air-tip case harmlessly (same kill the body loop would award).
; IN: CollisionX = tip arg (LaserX, unchanged), PlayerDir = facing.
; OUT: A=0 no tip enemy -> LaserWallClamp (normal wall/enemy order);
;      A=$50 kill / A=1 lamp -> ReturnPad (caller resets the beam).
; Clobbers A/X/Y/FetchPtr + RectCount (the wall clamp re-inits it anyway);
; Temp is NOT touched (the joystick shadow stays live for the caller).
LaserTipEnemy:
    ; ONE scan of the enemy list serves both tests (2026-11-17: the tip pass and
    ; the body pass each repeated the dead/vertical filter, ~210c per laser
    ; frame — the last overscan overruns in the moth+laser rooms). A live
    ; enemy in the beam rows whose span overlaps the body ([A-7,A] x [eX-7,eX])
    ; goes to LaserTipSpan out of line, which (a) acts at once if it also
    ; covers the tip pixel (tip beats wall) or (b) remembers the FIRST such
    ; target in ObjBase1 (slot, $FF = none) / ObjTop1 (result) for
    ; LaserClampDone, which runs only when the wall tip cell is clear.
    ; ObjBase1/ObjTop1 are VBLANK-staged kernel values: free scratch here.
    lda #$FF
    sta ObjBase1                ; no body candidate yet
    lda CollisionX
    ldx PlayerDir
    beq .LTEtip
    sec
    sbc #7                      ; left-facing tip = A-7 (drawn [A-7, A])
    bcs .LTEtip
    lda #$FF                    ; tip off screen left: no tip enemy ($FF never matches)
.LTEtip:
    sta RectCount               ; tip px (wall clamp re-inits RectCount)
    lda EnemyDataLo
    sta FetchPtr
    lda EnemyDataHi
    sta FetchPtr+1
    ldx #0
.LTEloop:
    cpx EnemyCount
    bcs .LTEdone
    lda EnemyDeadMask
    and EnemyBitTable,X
    bne LaserTipNext
    lda RoomY
    sec
    sbc EnemyRamY,X
    clc
    adc #5                      ; (RoomY-eY)+5 in [0..8] = eY in [RoomY-3, RoomY+5]
    cmp #9                      ; beam rows RoomY+4..5 vs enemy [Y, Y+7]
    bcs LaserTipNext
    lda EnemyRamX,X
    sec
    sbc CollisionX
    clc
    adc #7                      ; kill == drawn overlap: beam [A-7,A] x enemy
                                ; [eX-7,eX] -> (eX-A)+7 in [0..14]
    cmp #15
    bcs LaserTipNext
    jmp LaserTipSpan            ; overlaps the beam body (out of line)
LaserTipNext:
    inx
    bne .LTEloop
.LTEdone:
    jmp LaserWallClamp          ; no sprite on the tip pixel: wall test, then
                                ;   LaserClampDone acts on the remembered body hit


; EBLCellCheck - the per-record tail of EBLER_Loop (moved out of line, the room
; load half before MothRoutine's $F110 pin is full). Temp = the raw record byte.
;  * a power cell already collected this level stays gone: bit (RoomNo & 3) of
;    LevelStartRoom b3-0 is SET (kernel.asm CEH_KeyDisp);
;  * an extra miner (type 15) already rescued stays gone: its remaining bit
;    (b5/b6 by RoomNo parity) is CLEAR (kernel.asm CEHMiner).
; Power-cell taken bits (twin of kernel.asm's CellBitTab): bit (RoomNo & 3).
EBLCellCheck:
    lda Temp
    and #$0F
    cmp #CELL
    beq .EBLCell
    cmp #MINER2
    bne .EBLNoCell
    lda RoomNo
    and #1
    tay
    lda ExtraBitTab,Y
    and LevelStartRoom
    bne .EBLNoCell              ; still to rescue: alive
    beq .EBLDead
.EBLCell:
    lda Temp
    bmi .EBLPack                ; b7 = the BOMB PACK: no latch bit, it shows only while bombs <= 2
    lda RoomNo
    and #3
    tay
    lda CellBitTab,Y
    and LevelStartRoom
    beq .EBLNoCell
.EBLDead:
    lda EnemyDeadMask
    ora EnemyBitTable,X
    sta EnemyDeadMask
.EBLNoCell:
    inx
    jmp EBLER_Loop
.EBLPack:
    lda PlayerBombs             ; a pack restocks a low player: gone while he holds 3+ bombs
    and #7
    cmp #3
    bcc .EBLNoCell              ; 0-2 bombs: alive
    bcs .EBLDead

    .ds $FE96 - *, 0            ; S5.4 LHT tramp — byte-identical w/ kernel.asm
                                ; (shifted +$10 with kernel's tables)
LaserHitTest:
    sta BK_ROOMS                   ; dead in bank2 (entry arrives at $FE89)
    jmp Stub_LaserHit           ; -> LaserHitTestBody ($FF00)

; ------------------------------------------------------------------------------
; OvShutBand MOVED to bank0 (repack chunk 4, 2026-10-20) with PHMOverlay and
; OvM1Block. The $FE9C hole is fill again.
; ------------------------------------------------------------------------------

; ------------------------------------------------------------------------------
; FoldIndirect — byte-identical copy of kernel.asm's block (same $FEF6
; address). bank0 executes bytes 1-3 (`sta $1FF6`, absolute — P3.1 deviation,
; see kernel.asm) then fetches bytes 4-9
; here (data bank active); `sta $1FF4` switches back, rts fetched from bank0.
; Guard: verify_build compares bank0/bank2 regions byte-for-byte.
; ------------------------------------------------------------------------------
; ------------------------------------------------------------------------------
; E4 moth entry tramp — byte-identical with kernel.asm's $FEF0 copy
; (guard: verify_build check_moth_tramp). bank2's `sta $1FF6` half never
; runs (entry always arrives from bank0); the `jmp MothRoutine` half at
; $FEF3 runs after bank0's switch. Assembles to the same 6 bytes as
; kernel's `sta $1FF6 / jmp $F110` — operand drift fails the guard.
; ------------------------------------------------------------------------------
; C7 (2026-10-20): HOVHotPfGate moved to bank3 with the rest of the hot
; walk (it needs ColOff/ColMask and the PF buffers of that walk).
    .ds $FE9C - *, 0
    RSTUB LaserHit, LaserHitTestBody
    .ds $FEA9 - *, 0
    IF ROOMS_B
    include "generated/spill_B_FE9C.asm"
    ELSE
    include "generated/spill_FE9C.asm"
    ENDIF
    .ds $FEF0 - *, 0
UE_MothTramp:
    sta BK_ROOMS
    jmp Stub_Moth                ; -> MothRoutine via the A/B router
    .ds $FEF6 - *, 0
FoldIndirect:
    sta BK_ROOMS
    jmp Stub_Fold                ; A: the read happens in the router (RoomExits b7 picks A or B);
                                 ;   bank0's own `lda (FetchPtr),Y / sta BK_GENERAL / rts` is not fetched here

; ------------------------------------------------------------------------------
; LaserHitTestBody — MOVED from bank0 (S5.4, entry tramp $FE86 -> `jmp $FF00`).
; Contact-missile kill (redesign 2026-10-08): CollisionX = LaserX (cur M0
; arg, stored by LaserInput .LaserGo), drawn M0 = [A-7, A]. The body tests
; ONE tip cell for wall first, then the missile's OWN body box against each
; live enemy — no piercing: first contact wins and the caller resets the
; beam to the eye. Vertical: beam rows [RoomY+2, RoomY+3] vs enemy [Y,+7] ->
; (RoomY-Y)+3 in [0..8]. Horizontal (same convention as CheckEnemyHit):
; |eLo-lo| <= 7 via (d+7) in [0..14]; caller keeps arg in [0,159].
; Fold-free: enemy records are level data in THIS bank — stage once, direct
; `lda (FetchPtr),Y` for the type (was `jsr FoldIndirect`).
; RESULT PROTOCOL (pads cannot nest from a pad body — the kill/lamp/wall
; ACTIONS stay in bank0's LaserInput): every exit returns A + Z through
; ReturnPad (sta/rts preserve both): A=0 no contact (keep travelling) /
; #$50 kill (dead bit set here, caller scores + resets) / A=1 lamp (caller
; does CallPad_SetRoomDark + resets) / A=2 wall tip (caller resets, no
; score). First live enemy in span only (dead mask skips it next frame —
; no resurrection, no double score).
; Does NOT touch Temp (joystick still live at the call site).
; Order: LaserTipEnemy (2026-10-20) → LaserWallClamp ($F25A) → enemy loop.
; The tip-enemy pass only hits a sprite that COVERS the tip pixel (the snake
; lives inside its wall); then the wall tip cell (patch-strip + mirrored PF
; rows) — solid returns A=2 through ReturnPad (enemies behind the wall
; survive); clear ends `jmp LaserClampDone` (back here = enemy loop): stack
; depth unchanged.
; Clobbers A/X/Y/FetchPtr + CollisionCellY/CollisionEndY, RectCount,
; CollisionEndX (strip marker); MODIFIES NOTHING else (no clamp any more).
; ------------------------------------------------------------------------------
    .ds $FF00 - *, 0            ; pinned: bank0 tramp operand is literal $FF00
LaserHitTestBody:
    jmp LaserTipEnemy           ; tip-PIXEL enemy first (a sprite drawn over a
                                ; solid cell must win: snake), then the wall
                                ; clamp -> enemy loop via LaserClampDone
LaserClampDone:
    ; wall tip clear: act on the first body-span target LaserTipEnemy kept
    ldx ObjBase1
    bmi .LHTOut
    ldy ObjTop1
    jmp LaserAct
.LHTOut:
    lda #0                      ; result: miss (Z set for caller's beq)
    jmp ReturnPad
LaserTipSpan:
    ; X = slot, enemy overlaps the beam body. Target types only.
    ldy EnemyOffTable,X         ; type offset into the staged record
    lda (FetchPtr),Y            ; direct — enemy records are in THIS bank
    and #%00000111              ; type 13 = the wall-mirrored lamp: without
                                ;   the mask it read as an enemy and was killed
    cmp #LAMP
    beq .LTSlamp
    cmp #KEY
    bcc .LTSkill
    jmp LaserTipNext            ; 6/7 (keys, power cells 14->6, extra miners
                                ;   15->7, the raft) are not targets: the beam
                                ;   passes through them
.LTSkill:
    ldy #$50                    ; kill — caller adds #$50 score
    bne .LTStip                 ; always
.LTSlamp:
    ldy #1                      ; lamp — caller crashes it (dark room)
.LTStip:
    lda EnemyRamX,X
    sec
    sbc RectCount               ; eX - tip
    bcc .LTScand                ; eX < tip: sprite ends left of the tip
    cmp #8                      ; eX in [tip, tip+7]: sprite covers the tip px
    bcs .LTScand
LaserAct:                       ; X = slot, Y = result ($50 kill / 1 lamp)
    cpy #1
    beq .LTSret                 ; lamp: no dead mark
    lda EnemyDeadMask
    ora EnemyBitTable,X
    sta EnemyDeadMask
.LTSret:
    tya
    jmp ReturnPad               ; ReturnPad -> bank0 caller (A/Z preserved)
.LTScand:
    lda ObjBase1
    bpl .LTSkeep                ; first target only (dead mask hides it next frame)
    stx ObjBase1
    sty ObjTop1
.LTSkeep:
    jmp LaserTipNext


    ; Tally entry tramp slice RETIRED here (repack chunk 3, 2026-10-20): the
; body moved to bank1, so the $FFE6 twin lives in bank1 now. This bank's
; $FFE6-$FFEB bytes are fill.
    ; ------------------------------------------------------------------
    ; ------------------------------------------------------------------------------
; C7 (2026-10-20): HOVFeatEntry moved to bank3 with the hot walk it serves.
; $FF59-$FFE5 is a data slot now; $FFE6-$FFF1 stay fill ($FFF6-$FFF9 are F6
; hotspot mirrors — never code, never data).
; ------------------------------------------------------------------------------
    .ds $FF59 - *, 0
    IF ROOMS_B
    include "generated/spill_B_FF59.asm"
    ELSE
    include "generated/spill_FF59.asm"
    ENDIF
    .ds $FFE6 - *, 0

; Type-offset table (copy of kernel EnemyOffTable: enemy index * 3; 2026-10-21
; 3 B enemy records) and dead-bit table (copy of kernel EnemyBitTable).
; Moved here 2026-10-22: the pre-$FF59 block needed 4 B for the laser bodies'
; lamp masks. $FFE6-$FFF1 is safe for DATA (abs,X reads, X <= 3 never reaches
; the $FFF6-$FFF9 F6 hotspot mirrors).
OvHead:
    .byte 15,14,12,8            ; rows 0..3 -> mask bits >= row (N=4: the
                                ;   pack carries four gates, b3 = band 3)
OvTail:
    .byte 1,3,7,15              ; rows 0..3 -> mask bits <= row

EnemyBitTable:
    .byte $01, $02, $04, $08    ; slot-indexed dead/dir bits

    .ds $FFF2 - *, 0            ; $FFF2-$FFF9 stay fill (F6 hotspot mirrors)

    ; Pad to vectors at $FFFA ($FFF2-$FFF9 = fill — never code: $FFF6-$FFF9
    ; are F6 hotspot mirrors on peek, see MothExitPad at $FC49)
    .ds $FFFA - *, 0

    ; Interrupt vectors
    .word $F000                     ; NMI vector
    .word $F000                     ; RESET vector
    .word $F000                     ; IRQ vector
