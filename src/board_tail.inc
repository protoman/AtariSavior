; Scoreboard screens: the two bank-switch stubs of the bank3 half (bank4 has the other halves at the
; same addresses; bank4 is the SaveKey bank that runs the board ops). Entering: bank4 `sta BK_GAMEPLAY`
; at $FF00, this bank's `jmp BoardMain` is fetched at $FF03. Leaving: `sta BK_SAVE` at $FF08,
; bank4's `jmp BoardBack` is fetched at $FF0B.
    .ds $FF03 - *, 0
    jmp BoardMain
    .ds $FF08 - *, 0
BoardLeave:
    sta BK_SAVE
