; In bank3's free run below the cave prologue pad (2026-12-10): board_stubs.inc is full since the
; scoreboard shows the stage.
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

; The name is done: pack the stage reached (Level+1 = 1-32) into the spare b7-5 of the first two name bytes
; (low 3 bits, then high 3 bits), so the scoreboard entry carries it with no change to the SaveKey format.
BoardNameDone:
    lda Level
    clc
    adc #1
    tax
    asl
    asl
    asl
    asl
    asl
    ora NameBuf
    sta NameBuf
    txa
    and #$38
    asl
    asl
    ora NameBuf+1
    sta NameBuf+1
    lda #1
    sta BDone
    rts
