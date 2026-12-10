; ==============================================================================
; SCOREBOARD SCREENS (bank3). Entered from bank4 (SkService ops 9 and 10, see bank4.asm):
;   X = 0  the scoreboard (BoardBuf already loaded): 5 rows "ABC012345 07" (name, score, stage), 6 s or FIRE
;   X = 1  GAME OVER name entry: "GAME OVER", "SCORE 012345", 3 letters picked with the stick
; Both run their OWN frame loop (VSYNC, VBLANK, kernel, overscan = 262 lines) and return
; through bank4 (`sta BK_SAVE` at $F9C8, `jmp BoardBack` at $F9CB). Stack: 4 bytes at most.
;
; Text kernel: the 12-column row kernel of github.com/dadecoza/atari2600-text-kernel (MIT,
; (c) 2023 Johannes le Roux; original author unknown), see tools/proto_board12/README.md:
; NUSIZ %110 on both players (3 copies, 32 px apart) + a mid-scanline HMOVE shift, so each
; scanline shows half of the 12 columns. Glyph rows are doubled (2 scanlines per pixel row)
; and the parity never flips, so nothing flickers (the variant the user chose in Stella).
; Font: board_font.inc (tools/gen_board_font.py), 16 bytes per glyph, page aligned.
; ==============================================================================
    include "board_zp.inc"

; ---- static text rows (12 glyph indexes each) ---------------------------------------
    org $F34E
TextTab:
    include "board_text.inc"
TX_HIGH     = TxtHigh - TextTab
TX_GAMEOVER = TxtGameOver - TextTab
TX_SCORE    = TxtScore - TextTab
TX_ENTER    = TxtEnter - TextTab

; ------------------------------------------------------------------------------------------------
; Entry from bank4 (X = screen). Own frame loop; leaves through `sta BK_SAVE`.
; ------------------------------------------------------------------------------------------------
BoardMain:
    stx BScreen
    lda #0
    sta AUDV0
    sta AUDV1
    sta BFlag
    sta BDone
    sta BSel
    sta BCounter
    sta BSnd
    sta BPrev
    sta PF0
    sta PF1
    sta PF2
    sta COLUBK
    sta CTRLPF
    sta ENAM0
    sta ENAM1
    sta ENABL
    sta REFP0
    sta REFP1
    sta GRP0
    sta GRP1
    lda #<BOARD_FRAMES
    sta BTimerLo
    lda #>BOARD_FRAMES
    sta BTimerHi
    lda BScreen
    cmp #2
    bne .BmTimerOk
    lda #180                    ; the GAME OVER screen stays 3 seconds (user 2026-12-09)
    sta BTimerLo
    lda #0
    sta BTimerHi
.BmTimerOk:
    ldx #2
.BmName:
    lda #0
    sta NameBuf,x               ; the name starts as AAA
    dex
    bpl .BmName
    lda INPT4
    and #$80
    sta BFirePrev               ; a fire already held does not count
    lda #1
    sta VDELP0
    sta VDELP1
    lda #%110
    sta NUSIZ0
    sta NUSIZ1
.BmWait:
    lda INTIM                   ; the caller's overscan: finish it, then own the frames
    bne .BmWait
    jmp BoardFrameLoop

; ---- the font: 3 pages, page aligned (the kernel's (ptr),Y must not cross a page) ------
    org $F400
    include "board_font.inc"

; ---- the frame loop sits in the unused tail of the font's 3rd page ----
    org $F660
BoardFrameLoop:
    lda #2
    sta WSYNC
    sta VSYNC
    sta WSYNC
    sta WSYNC
    sta WSYNC                   ; (3 lines of VSYNC after the first sync line)
    lda #0
    sta VSYNC
    lda #2
    sta VBLANK
    lda #43
    sta TIM64T
    lda #$15
    ldx #0
    jsr BoardPosition
    lda #$25
    ldx #1
    jsr BoardPosition
.BmVb:
    lda INTIM
    bne .BmVb
    sta WSYNC
    sta VBLANK                  ; A = 0: picture on
    lda #228
    sta TIM64T                  ; 192 lines
    lda BScreen                 ; the scoreboard has 6 text rows: building them takes most of the 192 lines, so
    beq .BmNoTop                ;   no top margin and a short blank row there (it ran 277-290 lines: the
    ldy #8                      ;   picture slid and blinked, user 2026-12-10)
.BmTop:
    sta WSYNC
    dey
    bne .BmTop
.BmNoTop:
    lda #0
    sta BRow
.BmRow:
    jsr BoardBuildRow
    bcs .BmGap
    jsr BoardSetPtrs
    lda BColor
    sta COLUP0
    sta COLUP1
    jsr BoardDrawRow
    jmp .BmNext
.BmGap:
    ldy #14
    lda BScreen
    bne .BmG
    ldy #2
.BmG:
    sta WSYNC
    dey
    bne .BmG
.BmNext:
    inc BRow
    lda BRow
    cmp #BOARD_ROWS
    bne .BmRow
.BmEnd:
    lda INTIM
    bne .BmEnd
    lda #2
    sta WSYNC
    sta VBLANK
    lda #34
    sta TIM64T                  ; 30 lines of overscan
    jsr BoardLogic
.BmOver:
    lda INTIM
    bne .BmOver
    lda BDone
    bne .BmLeave
    jmp BoardFrameLoop
.BmLeave:
    lda #0
    sta AUDV0                   ; the jingle must not leak into the game
    sta GRP0
    sta GRP1
    sta VDELP0
    sta VDELP1
    sta NUSIZ0
    sta NUSIZ1
    jmp BoardLeave              ; the `sta BK_SAVE` stub at $F9C8 (board_stubs.inc)


; ---- code -------------------------------------------------------------------------------
    org $F700
; HERO-style positioning (verbatim from the text kernel): A = $15 / $25 puts P0 / P1 16 px apart.
BoardPosition:
    sec
    sta HMCLR
    sta WSYNC
.BpDiv:
    sbc #15
    bcs .BpDiv
    eor #7
    asl
    asl
    asl
    asl
    sta.wx HMP0,X
    sta RESP0,X
    sta WSYNC
    sta HMOVE
    rts

; One text row: 14 scanlines, 12 columns (the kernel of the text kernel repo, cycle-exact).
; Entered after the row's pointers are set; every path ends with GRP0/GRP1 cleared.
BoardDrawRow:
    sta HMCLR
    sta WSYNC
    REPEAT 18
    nop
    REPEND                      ; +36
    ldx #$90
    ldy #14                     ; +4  40
    lda BFlag
    and #1                      ; +5  45
    beq .BdLeft                 ; +2  47
    jmp .BdRight                ; +3  50
.BdA:
    sta GRP1                    ; +3   9
    lda (BPtr+8),y              ; Char5
    sta GRP0                    ; +8  17
    lda (BPtr+12),y             ; Char7   +5 22
    stx HMP0
    stx HMP1                    ; +6  28
    sta GRP1                    ; +3  31
    lda (BPtr+16),y             ; Char9
    sta GRP0                    ; +8  39
    lda (BPtr+20),y             ; Char11
    sta GRP1                    ; +8  47
    sta GRP0                    ; +3  50
.BdRight:
    dey
    beq .BdEndR                 ; +4  54
    lda (BPtr+2),y              ; Char2
    lsr
    sta GRP0                    ; +10 64
    lda (BPtr+6),y              ; Char4
    lsr
    sta.w GRP1                  ; +11 75
    sta HMOVE                   ; +3   2   sprites moved right
    lda (BPtr+10),y             ; Char6
    lsr
    sta GRP0                    ; +10 12
    lda (BPtr+18),y             ; Char10
    lsr
    sta BTmp                    ; +10 22
    lda (BPtr+14),y             ; Char8
    lsr
    sta GRP1                    ; +10 32
    lda BTmp
    sta GRP0                    ; +6  38
    lda (BPtr+22),y             ; Char12
    lsr
    sta GRP1                    ; +10 48
.BdLeft:
    sta GRP0                    ; +3  51
    lda #$70
    sta HMP0
    sta HMP1                    ; +8  59
    dey
    beq .BdEndL                 ; +4  63
    lda (BPtr+0),y              ; Char1
    sta GRP0                    ; +8  71
    lda (BPtr+4),y              ; Char3   +5 76
    sta HMOVE                   ; +3   3   sprites moved left
    jmp .BdA                    ; +3   6
.BdEndR:
    stx HMP0
    stx HMP1
    sta WSYNC
    sta HMOVE
    beq .BdClear                ; always taken (A = 0 here: HMOVE does not touch Z; Y = 0)
.BdEndL:
    sta WSYNC
    nop
    nop
    nop
.BdClear:
    lda #0
    sta GRP0
    sta GRP1
    sta GRP0
    rts

; RowBuf (12 glyph indexes) -> the 12 pointers (page = idx>>4, low = idx<<4)
BoardSetPtrs:
    ldx #0
    ldy #0
.BsLoop:
    lda RowBuf,y
    lsr
    lsr
    lsr
    lsr
    clc
    adc #>BoardFont
    sta BPtr+1,x
    lda RowBuf,y
    asl
    asl
    asl
    asl
    sta BPtr,x
    inx
    inx
    iny
    cpy #12
    bne .BsLoop
    rts

; A = packed BCD, Y = RowBuf index: two digits (preserves X)
BoardPutBcd:
    sta BTmp2
    lsr
    lsr
    lsr
    lsr
    sta RowBuf,y
    lda BTmp2
    and #$0F
    sta RowBuf+1,y
    rts

; X = text offset -> RowBuf (12 glyphs)
BoardCopyText:
    ldy #0
.BcLoop:
    lda TextTab,x
    sta RowBuf,y
    inx
    iny
    cpy #12
    bne .BcLoop
    rts

; overscan work: the countdown / the stick. BDone := 1 to leave.
BoardLogic:
    inc BCounter
    jsr BoardSound              ; (board_stubs.inc: the jingle / the sad tune)
    lda INPT4
    and #$80                    ; D7: 0 = pressed
    tax
    lda BFirePrev
    stx BFirePrev
    cpx #0
    bne .BlNoFire               ; not pressed now
    cmp #0
    beq .BlNoFire               ; was pressed already: only a fresh press counts
    lda BScreen
    beq .BlLeave                ; scoreboard: FIRE leaves
    cmp #1
    bne .BlNoFire               ; GAME OVER: FIRE does nothing, the 3 seconds run
    jmp .BlNext                 ; name entry: FIRE accepts the letter
.BlNoFire:
    lda BScreen
    cmp #1
    beq .BlStick
    lda BTimerLo                ; the scoreboard: 16-bit countdown
    bne .BlDec
    lda BTimerHi
    beq .BlLeave
    dec BTimerHi
.BlDec:
    dec BTimerLo
    rts
.BlLeave:
    lda #1
    sta BDone
    rts
.BlStick:
    lda SWCHA
    eor #$FF
    and #$F0                    ; pressed: D7 right, D6 left, D5 down, D4 up
    sta BTmp
    cmp BPrev
    beq .BlHeld
    sta BPrev
    ldx #14
    stx BRepeat                 ; first repeat after 14 frames
    jmp .BlAct
.BlHeld:
    cmp #0
    beq .BlRts
    dec BRepeat
    bne .BlRts
    ldx #4
    stx BRepeat
.BlAct:
    lda BTmp
    beq .BlRts
    ldx BSel
    and #$10
    bne .BlUp
    lda BTmp
    and #$20
    bne .BlDown
    lda BTmp
    and #$80
    bne .BlNext
    lda BTmp
    and #$40
    beq .BlRts
    cpx #0                      ; LEFT: back one slot
    beq .BlRts
    dec BSel
.BlRts:
    rts
.BlUp:
    lda NameBuf,x
    clc
    adc #1
    cmp #26
    bcc .BlSet
    lda #0
    beq .BlSet
.BlDown:
    lda NameBuf,x
    sec
    sbc #1
    bcs .BlSet
    lda #25
.BlSet:
    sta NameBuf,x
    rts
.BlNext:                        ; next slot; after the third the name is done
    inc BSel
    lda BSel
    cmp #3
    bcc .BlRts
    jmp BoardNameDone           ; (board_sound.inc: packs the stage into the name, BDone = 1)

; New-high-score jingle: AUDF per 4-frame step, pitch rising (smaller = higher).
JingleTab:
    .byte 23,19,15,12,15,12,9,12,9,6
; GAME OVER tune: AUDF per 32-frame note, falling = sad.
SadTab:
    .byte 11,13,15,17,21,25
