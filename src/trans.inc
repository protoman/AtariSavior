; ------------------------------------------------------------------------------
; trans.inc - the blank room-transition frame (TransBody), the attract-mode script (DemoHook) and the
; version header. Moved from bank5 into bank4 (banks plan, 2026-11-14) so the last three banks are free for
; levels. Included by bank4.asm after the shape window; the pads that reach it (bank0 $FC58/$FC5E/$FC61)
; are served by bank4's twins at the same addresses.
; ------------------------------------------------------------------------------
VSYNC       = $00
TIM64T      = $0296
INTIM       = $0284
WSYNC       = $02
TF_LINES    = 54 + TV_CAVE_LINES - 272   ; scanlines after the 255-unit timer (tuned: 272 total on NTSC)
LevelConnSpare = $A2
DropTarget  = $8A
StepsLeft   = $97
PlayerLives = $AC
TickCounter = $AD
BarLevel    = $AE
ScoreTh     = $F3
ScoreHu     = $F4
ScoreTe     = $F5
BombX       = $F6
BombTimer   = $F7
StickA      = $DC
DemoOn      = $DD                    ; b7 = virtual FIRE, b6 = demo playing, b5-0 = the title's Level
Level       = $A3
DemoPos     = $DE
DemoDur     = $DF
AUDV0       = $19
AUDV1       = $1A
SWCHA       = $0280
SWCHB       = $0282
INPT4       = $0C
DEMO_LEVEL  = 32                     ; hand copy of generated DEMO_LEVEL: the demo's own room (demo/demo_level.json)
IDLE_FRAMES = 150                    ; x2 passes = 300 frames = 5 s of an untouched title
TransBody:
    lda LevelConnSpare
    bmi TBgo
    jmp DemoHook                ; the title or the demo (a plain frame never gets here:
                                ;   bank0's TailHook sends only pending/demo frames)
TBgo:
    sta WSYNC
    lda #2
    sta VSYNC
    sta WSYNC
    sta WSYNC
    sta WSYNC
    lda #0
    sta VSYNC
    lda #255
    sta TIM64T                  ; 255 * 64c = 214 lines, EnterRoom runs inside
    lda LevelConnSpare
    cmp #$A0
    beq .TBreload               ; attract mode: reload the stage (see DemoHook)
    asl                         ; N = b6: new stage (TallyWork), else a room exit
    bmi .TBlevel
    lda #$FC
    pha
    lda #$5D
    pha                         ; EnterRoom's rts -> $FC5E (bank0 pad 2)
    lda LevelConnSpare
    and #$7F                    ; A = target room
    jmp $FBD0                   ; EnterRoom tramp twin: sta $1FF6, bank2 jmp $F010
.TBlevel:
    lda DemoOn
    beq .TBlevelOk
    jmp DHabort                 ; the demo must never advance/save the stage
.TBlevelOk:
    lda #0
    sta LevelConnSpare          ; consumed (LoadLevel's chain would zero it too)
    lda #$FC
    pha
    lda #$60
    pha                         ; SaveKey's rts -> $FC61 (bank0 pad 3)
    lda #2                      ; SaveKey op 2 = CHECKPOINT (may RESTART the game)
    jmp $FC08                   ; twin of bank0's CallPad_SaveKey: sta $1FF8, bank4 jmp
.TBreload:
    lda #0
    sta LevelConnSpare
    sta AUDV0                   ; the title theme (or the demo's last sound) stops
    sta AUDV1
    beq TransAfterSave          ; A = 0: always taken
TransAfterSave:
    lda #$FC
    pha
    lda #$5D
    pha                         ; LoadLevel's final rts (DropArm) -> $FC5E
    jmp $FC20                   ; twin of bank0's LoadLevel: sta $1FF6, bank2 jmp LoadLevelB2
TransFinish:
.TBwait:
    lda INTIM
    bne .TBwait
    ldx #TF_LINES
.TBline:
    sta WSYNC
    dex
    bne .TBline
    jmp $FC58


; ==============================================================================
; DemoHook (attract mode, 2026-11) — runs at the END of every non-plain frame
; (title, drop-in, tally, demo), from TransBody. Entered with A != 0.
;   title idle  : 300 frames (5 s) with every title input released -> start the demo
;   demo        : play DemoScript through StickA/DemoOn (EOR-ed onto the real
;                 SWCHA/INPT4 reads), any real input -> back to the title
;   reload      : LevelConnSpare = $A0 makes TransBody run LoadLevel in a blank
;                 frame (like a room change); DropTarget decides the result:
;                 0 = the real drop-in (demo), $FF = the title preview.
; The demo is the REAL game on the selected stage (so the logo/credits band hook
; of the title is off by design); lives are topped up every frame, nothing saves.
; ==============================================================================
DemoHook:
    lda DemoOn
    bne .DHdemo
    lda DropTarget
    cmp #$FF
    bne .DHout                  ; drop-in fall / tally sentinel: not ours
    lda StepsLeft               ; title's last input sample (1 = released)
    and #$17
    cmp #$17
    bne .DHidleReset
    inc DemoDur
    lda DemoDur
    cmp #IDLE_FRAMES
    bcc .DHwait
    lda #0
    sta DemoDur
    inc DemoPos
    lda DemoPos
    cmp #2
    bcc .DHwait
    lda Level
    ora #$40
    sta DemoOn                  ; 5 s of nothing: play (remembering the title's stage)
    lda #DEMO_LEVEL
    sta Level                   ; the demo plays in its OWN room (level DEMO_LEVEL) whatever stage is selected
    bne DHreload                ; always taken (A = DEMO_LEVEL <> 0)
.DHidleReset:
    lda #0
    sta DemoDur
    sta DemoPos
.DHwait:                        ; a title frame ends with its overscan timer
    lda INTIM
    bne .DHwait
.DHout:
    jmp $FC58
.DHdemo:
    lda DropTarget
    cmp #$FF
    beq DHabort                 ; a console switch (REY) already sent us to the title:
                                ;   only the stage number and the preview are left to fix
    lda SWCHA
    and #$F0
    cmp #$F0
    bne DHabort                 ; stick moved
    lda INPT4
    bpl DHabort                 ; fire
    lda SWCHB
    and #3
    cmp #3
    bne DHabort                 ; SELECT / RESET
    lda #3
    sta PlayerLives             ; the demo never loses
    dec DemoDur
    bne .DHout                  ; mid-step: the virtual presses stay
    ldy DemoPos
    lda DemoScript,y            ; step = duration, presses (D7-D4 = R L D U, D0 = fire)
    beq DHend                   ; 0 = end of the script: the demo played once -> the title (+ the scoreboard)
    sta DemoDur
    lda DemoScript+1,y
    tax
    and #$F0
    sta StickA
    lda DemoOn
    and #$7F
    sta DemoOn
    txa
    lsr                         ; C = fire
    bcc .DHnoFire
    lda DemoOn
    ora #$80                    ; EOR-ed onto INPT4 D7: pressed
    sta DemoOn
.DHnoFire:
    iny
    iny
    sty DemoPos
    bne .DHout                  ; always taken (script < 256 B)
DHloop:
DHreload:
    lda DemoOn
    and #$7F
    sta DemoOn                  ; fire released
    lda #0
    sta StickA
    sta DemoPos
    sta DropTarget              ; 0 -> LoadLevel arms the real drop-in
    sta ScoreTh
    sta ScoreHu
    sta ScoreTe
    sta BombX                   ; the title melody's state byte
    lda #1
    sta DemoDur                 ; next frame fetches step 0
    lda #3
    sta PlayerLives
    lda #TICKS_PER_SEC
    sta TickCounter
    lda #120
    sta BarLevel
    bne DHpend
DHend:                          ; script finished: back to the title, showing the scoreboard first
    lda DemoOn
    and #$3F
    sta Level                   ; the title's stage (the screens trash the RAM, Level survives)
    lda #1
    sta BMode                   ; bank4 SkBoardLoad: load, show the scoreboard, then DHabortR (no key: at once)
    jmp SkBoardLoad
DHabort:                        ; back to the title (the REY exit's state)
    lda DemoOn
    and #$3F
    sta Level                   ; the stage the player had selected
DHabortR:
    lda #0
    sta DemoOn
    sta StickA
    sta DemoPos
    sta $F2                     ; LevelShowTimer: the DEMO label holds the banner flag: do not carry it onto the title
    sta DemoDur
    sta BombX
    sta BombTimer
    sta ScoreTh
    sta ScoreHu
    sta ScoreTe
    lda #%11101000              ; SELECT/RESET/UP/DOWN/FIRE count as held: no instant start
    sta StepsLeft
    lda #$FF
    sta DropTarget
DHpend:
    lda #$A0
    sta LevelConnSpare
    jmp TBgo

; The script: duration (frames), presses. Presses: $80 right, $40 left, $20 down
; (drops the bomb on its press edge, standing only), $10 up (jet), $01 fire (laser).
; The DEMO ROOM (demo/demo_level.json, level DEMO_LEVEL; user 2026-12-09: walk, blast a wall, fly, kill an
; enemy, return to the starting point): the player drops in at X=39 over a corridor, walks to the thin
; wall at the middle, drops a bomb, backs off and shoots/paces while the fuse burns (~186 frames), walks
; through the hole, kills the bat with the laser, jets back over the hole and up through the skylight to
; X=39, Y=0, facing right = the drop-in spot (a seamless loop). It is frame-exact: the room has ONE
; enemy and no randomness. tools/test_attract.py checks every beat.
DemoScript:
    .byte 120, $00             ; the drop-in (72 frames) + the fall to the floor (~44)
    .byte  16, $80             ; walk right to the thin wall
    .byte   3, $20             ; DOWN: bomb
    .byte   2, $00
    .byte  20, $40             ; back off to the left ...
    .byte  14, $41             ; ... firing the laser as we go
    .byte  20, $01             ; stand and shoot
    .byte  20, $80             ; pace right
    .byte  20, $40             ; and left again
    .byte  20, $01
    .byte  10, $80
    .byte  60, $00             ; wait for the blast (it goes off ~186 frames after the drop)
    .byte  30, $80             ; through the hole in the wall ...
    .byte  40, $80
    .byte  10, $81             ; ... laser on: the bat dies
    .byte   6, $01
    .byte  78, $50             ; jet up + left: back over the hole, under the ceiling
    .byte  16, $10             ; straight up through the skylight
    .byte   6, $90             ; up + right: ends at X=39, Y=0, facing right
    .byte  10, $00
    .byte   0                  ; end: restart the demo

