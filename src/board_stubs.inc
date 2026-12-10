; Scoreboard screens: BuildRow lives here (the rest is in board.inc; the stubs in board_tail.inc).

; ---- BuildRow (does not fit with the rest) ----
    .ds $F9CE - *, 0
; BRow -> RowBuf + BColor. C=1: a blank gap row (no text).
BoardBuildRow:
    ldx #11
    lda #37                     ; start from a row of spaces
.BbClr:
    sta RowBuf,x
    dex
    bpl .BbClr
    lda #NC_0E
    sta BColor
    ldx BRow
    lda BScreen
    bne .BbName
    ; ---- the scoreboard: title, gap, 5 entries
    cpx #0
    bne .BbEnt
    lda #NC_1C
    sta BColor
    ldx #TX_HIGH
    jmp .BbText
.BbEnt:
    cpx #1
    bne .BbE2
    jmp .BbGap
.BbE2:
    dex
    dex                         ; X = entry 0-4
    stx BTmp
    txa
    asl
    clc
    adc BTmp
    asl
    tax                         ; X = 6 * entry
    ldy #11
    lda #37
.BbBl:
    sta RowBuf,y
    dey
    bpl .BbBl
    lda BTmp
    clc
    adc #1
    sta RowBuf                  ; the rank digit 1-5
    lda BoardBuf+2,x
    clc
    adc #10
    sta RowBuf+2
    lda BoardBuf+3,x
    clc
    adc #10
    sta RowBuf+3
    lda BoardBuf+4,x
    clc
    adc #10
    sta RowBuf+4
    lda BoardBuf+5,x
    ldy #6
    jsr BoardPutBcd
    lda BoardBuf+6,x
    ldy #8
    jsr BoardPutBcd
    lda BoardBuf+7,x
    ldy #10
    jsr BoardPutBcd
    clc
    rts
    ; ---- name entry: GAME OVER, gap, SCORE n, gap, ENTER NAME, letters, cursor
.BbName:
    cpx #0
    bne .BbN2
    lda #NC_44
    sta BColor
    ldx #TX_GAMEOVER
    jmp .BbText
.BbN2:
    cpx #2
    bne .BbN4
    ldx #TX_SCORE
    jsr BoardCopyText
    lda ScoreTh
    ldy #6
    jsr BoardPutBcd
    lda ScoreHu
    ldy #8
    jsr BoardPutBcd
    lda ScoreTe
    ldy #10
    jsr BoardPutBcd
    clc
    rts
.BbN4:
    lda BScreen
    cmp #2
    bne .BbN4a
    jmp .BbGap                  ; the GAME OVER screen has only GAME OVER and SCORE
.BbN4a:
    cpx #4
    bne .BbN5
    lda #NC_1C
    sta BColor
    ldx #TX_ENTER
    jmp .BbText
.BbN5:
    cpx #5
    bne .BbN6
    ldx #0
.BbLet:                         ; slot k -> column 4 + 2k; the active one blinks
    lda NameBuf,x
    clc
    adc #10
    sta BTmp
    cpx BSel
    bne .BbPut
    lda BCounter
    and #$10
    beq .BbPut
    lda #37
    sta BTmp                    ; blink: a space
.BbPut:
    txa
    asl
    tay
    lda BTmp
    sta RowBuf+4,y
    inx
    cpx #3
    bne .BbLet
    clc
    rts
.BbN6:
    cpx #6
    beq .BbN6b
    jmp .BbGap
.BbN6b:
    lda BSel
    asl
    tax
    lda #36                     ; '-' under the active letter
    sta RowBuf+4,x
    clc
    rts
.BbText:
    jsr BoardCopyText
    clc
    rts
.BbGap:
    ldx #11
    lda #37
.BbGp:
    sta RowBuf,x
    dex
    bpl .BbGp
    sec
    rts

; Sound of the screens (user 2026-12-09): the name entry plays the new-high-score jingle (JingleTab, 4 frames
; a note, rising), GAME OVER the sad tune (SadTab, 32 frames a note with a 4-frame gap, falling). Tables: board.inc.
BoardSound:
    lda BScreen
    beq .BsRts                  ; the scoreboard is silent
    ldx BSnd
    cmp #2
    beq .BsSad
    cpx #40
    bcs .BsOff                  ; 10 notes, then silence
    txa
    lsr
    lsr
    tay
    lda JingleTab,y
    ldy #8
    bne .BsPlay
.BsSad:
    txa
    and #$1F
    cmp #28
    ldy #8
    bcc .BsNote
    ldy #0                      ; the gap between two notes
.BsNote:
    txa
    lsr
    lsr
    lsr
    lsr
    lsr
    tax
    lda SadTab,x
.BsPlay:
    sta AUDF0
    lda #12
    sta AUDC0
    sty AUDV0
    inc BSnd
.BsRts:
    rts
.BsOff:
    lda #0
    sta AUDV0
    rts
