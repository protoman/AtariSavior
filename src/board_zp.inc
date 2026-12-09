; ==============================================================================
; Scoreboard screens (bank3 `board.inc`) + board ops (bank4): zero page and TIA names.
; The screens run MODAL (their own frame loop) from the game-start screen or the game
; over: only Level ($A3), PlayerLives ($AC) and the score ($F3-$F5) must survive; the
; caller reloads/restarts afterwards, so the rest of the RAM is scratch.
; (user 2026-12-09: "this should run only in the game-start screen ... plenty of RAM")
; ==============================================================================
BPtr        = $AD               ; 24 bytes $AD-$C4: Char1Ptr..Char12Ptr (lo,hi pairs)
BoardBuf    = $C5               ; 33 bytes $C5-$E5 (bank4 SkBoard* ops; see bank4.asm)
NameBuf     = $E6               ; 3 bytes $E6-$E8: the name being entered (letters 0-25)
RowBuf      = $80               ; 12 bytes $80-$8B: glyph indexes of the row being drawn
BTmp        = $8C
BTmp2       = $8D
BCounter    = $8E               ; frame counter
BFlag       = $8F               ; kernel parity flag: never changes (static = no flicker)
BScreen     = $90               ; 0 = scoreboard, 1 = name entry (GAME OVER)
BRow        = $91               ; row being drawn
BSel        = $92               ; name entry: slot 0-2
BPrev       = $93               ; previous stick sample (pressed bits)
BRepeat     = $94               ; auto-repeat countdown
BDone       = $95               ; 1 = leave the screen
BTimerLo    = $96               ; scoreboard: frames left (16 bit)
BTimerHi    = $98
BSnd        = $97               ; name entry jingle: frame counter
BFirePrev   = $99               ; previous INPT4 D7
BColor      = $9A               ; colour of the row being drawn

BMode       = $A4               ; 0 = plain op (9/10), 1 = op 11: scoreboard on the title, then put the title back
BOARD_ROWS  = 7                 ; rows per screen (skipped rows are blank gaps)
BOARD_FRAMES = 360              ; the scoreboard stays 6 s unless FIRE is pressed

    IFNCONST VSYNC
VSYNC   = $00
    ENDIF
    IFNCONST HMCLR
HMCLR   = $2B
    ENDIF
    IFNCONST INTIM
INTIM   = $0284
    ENDIF
    IFNCONST TIM64T
TIM64T  = $0296
    ENDIF
    IFNCONST AUDV0
AUDV0   = $19
AUDV1   = $1A
    ENDIF
    IFNCONST SWCHA
SWCHA   = $0280
    ENDIF
    IFNCONST INPT4
INPT4   = $0C
    ENDIF
