; Scoreboard screens: the two bank-switch stubs of the bank3 half (bank4 has the other halves at the
; same addresses; bank4 is the SaveKey bank that runs the board ops). Entering: bank4 `sta BK_GAMEPLAY`
; at $FF40, this bank's `jmp BoardMain` is fetched at $FF43. Leaving: `sta BK_SAVE` at $FF48,
; bank4's `jmp BoardBack` is fetched at $FF4B.
    .ds $FF43 - *, 0
    jmp BoardMain
    .ds $FF48 - *, 0
BoardLeave:
    sta BK_SAVE
