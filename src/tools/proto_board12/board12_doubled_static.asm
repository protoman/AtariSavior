       PROCESSOR 6502
       INCLUDE "vcs.h"
       INCLUDE "macro.h"
       SEG.U Variables
       ORG $80
Counter ds 2
Line ds 1
Char1Ptr ds 2
Char2Ptr ds 2
Char3Ptr ds 2
Char4Ptr ds 2
Char5Ptr ds 2
Char6Ptr ds 2
Char7Ptr ds 2
Char8Ptr ds 2
Char9Ptr ds 2
Char10Ptr ds 2
Char11Ptr ds 2
Char12Ptr ds 2
Temp ds 1
       SEG Bank0
       ORG $F000
Start
       CLEAN_START
       LDA #$EE
       STA COLUP0
       STA COLUP1
       LDA #$90
       STA COLUBK
Frame
       LDA #%00000111
VS     STA WSYNC
       STA VSYNC
       LSR
       BCS VS
       LDA #(36*76)>>6
       STA TIM64T
       NOP
       NOP
       LDA #1
       STA VDELP0
       STA VDELP1
       LDA #%110
       STA NUSIZ0
       STA NUSIZ1
       LDA #$15
       LDX #0
       JSR PositionASpriteSubroutine
       LDA #$25
       LDX #1
       JSR PositionASpriteSubroutine
WV     LDA INTIM
       BNE WV
       STA WSYNC
       STA VBLANK
       LDA #(191*76)>>6
       STA TIM64T
       LDA #0
       STA Line
RowLoop
       LDX #0
       LDY Line
SP     LDA #>Font
       STA Temp
       LDA Text,Y
       LSR
       LSR
       LSR
       LSR
       CLC
       ADC Temp
       STA Temp
       LDA Text,Y
       AND #15
.lo    ASL
       ASL
       ASL
       ASL
       STA Char1Ptr,X
       LDA Temp
       STA Char1Ptr+1,X
       INX
       INX
       INY
       CPX #24
       BNE SP
       JSR DrawLineOfTextSubroutine
       LDA Line
       CLC
       ADC #12
       STA Line
       CMP #12*4
       BNE RowLoop
WK     LDA INTIM
       BNE WK
       LDA #2
       STA WSYNC
       STA VBLANK
       LDA #34
       STA TIM64T
WO     LDA INTIM
       BNE WO
       JMP Frame
       ALIGN 256
PositionASpriteSubroutine 
       SEC
       STA HMCLR
       STA WSYNC            ; begin line 1
DivideLoop
       SBC #15
       BCS DivideLoop       ; +4/5	 4/ 9.../54
       EOR #7			; +2	 6/11.../56
       ASL
       ASL
       ASL
       ASL			;+8    14/19.../64
       STA.wx HMP0,X		;+5	19/24.../69
       STA RESP0,X     	;+4    23/28/33/38/43/48/53/58/63/68/73
       STA WSYNC      	;+3    0      begin line 2
       STA HMOVE       	;+3
Ret
       RTS                  ;+6    9
;-------------------------------------------------------------------------
DrawLineOfTextSubroutine
LF303
       STA    HMCLR   
       STA    WSYNC   
       SLEEP 36		;+36	36
       LDX    #$90
       LDY    #14    		;+4	40
       LDA    Counter
       AND    #1    		;+5	45
       BEQ    SpritesLeft	;+2	47
       JMP    SpritesRight	;+3	50
LF327 
       STA    GRP1    	;+3	 9
       LDA    (Char5Ptr),Y 
       STA    GRP0    	;+8	17
       LDA    (Char7Ptr),Y 	;+5	22
       STX    HMP0    
       STX    HMP1    	;+6	28
       STA    GRP1    	;+3	31
       LDA    (Char9Ptr),Y 
       STA    GRP0    	;+8	39
       LDA    (Char11Ptr),Y 
       STA    GRP1    	;+8	47
       STA    GRP0    	;+3	50
SpritesRight
       DEY            
       BEQ    LF37D   	;+4	54
       LDA    (Char2Ptr),Y 
       LSR            
       STA    GRP0    	;+10	64
       LDA    (Char4Ptr),Y 
       LSR            
       STA.w  $001C   	;+11	75	GRP1, I assume.
       STA    HMOVE   	;+3	 2	sprites moved right
       LDA    (Char6Ptr),Y 
       LSR            
       STA    GRP0    	;+10	12
       LDA    (Char10Ptr),Y 
       LSR            
       STA    Temp     	;+10	22
       LDA    (Char8Ptr),Y 
       LSR            
       STA    GRP1    	;+10	32
       LDA    Temp     
       STA    GRP0          ;+6	38
       LDA    (Char12Ptr),Y 
       LSR            
       STA    GRP1          ;+10	48
SpritesLeft
       STA    GRP0    	;+3	51
       LDA    #$70
       STA    HMP0    
       STA    HMP1          ;+8	59
       DEY            
       BEQ    LF387   	;+4	63
       LDA    (Char1Ptr),Y 
       STA    GRP0    	;+8	71
       LDA    (Char3Ptr),Y 	;+5	76
       STA    HMOVE   	;+3	 3	sprites moved left
       JMP    LF327   	;+3	 6
LF37D
       STX    HMP0    
       STX    HMP1    
       STA    WSYNC   
       STA    HMOVE   
       BEQ    LF38C   
LF387
       STA    WSYNC
       NOP
       NOP
       NOP 
LF38C
       LDA    #0    
       STA    GRP0    
       STA    GRP1    
       STA    GRP0    
       RTS            
       ALIGN 256
Font
       .byte $00,$00,$00,$FC,$FC,$CC,$CC,$CC,$CC,$CC,$CC,$FC,$FC,$00,$00,$00
       .byte $00,$00,$00,$FC,$FC,$30,$30,$30,$30,$F0,$F0,$30,$30,$00,$00,$00
       .byte $00,$00,$00,$FC,$FC,$C0,$C0,$FC,$FC,$0C,$0C,$FC,$FC,$00,$00,$00
       .byte $00,$00,$00,$FC,$FC,$0C,$0C,$FC,$FC,$0C,$0C,$FC,$FC,$00,$00,$00
       .byte $00,$00,$00,$0C,$0C,$0C,$0C,$FC,$FC,$CC,$CC,$CC,$CC,$00,$00,$00
       .byte $00,$00,$00,$FC,$FC,$0C,$0C,$FC,$FC,$C0,$C0,$FC,$FC,$00,$00,$00
       .byte $00,$00,$00,$FC,$FC,$CC,$CC,$FC,$FC,$C0,$C0,$FC,$FC,$00,$00,$00
       .byte $00,$00,$00,$30,$30,$30,$30,$30,$30,$0C,$0C,$FC,$FC,$00,$00,$00
       .byte $00,$00,$00,$FC,$FC,$CC,$CC,$FC,$FC,$CC,$CC,$FC,$FC,$00,$00,$00
       .byte $00,$00,$00,$FC,$FC,$0C,$0C,$FC,$FC,$CC,$CC,$FC,$FC,$00,$00,$00
       .byte $00,$00,$00,$CC,$CC,$CC,$CC,$FC,$FC,$CC,$CC,$FC,$FC,$00,$00,$00
       .byte $00,$00,$00,$F0,$F0,$CC,$CC,$F0,$F0,$CC,$CC,$F0,$F0,$00,$00,$00
       .byte $00,$00,$00,$FC,$FC,$C0,$C0,$C0,$C0,$C0,$C0,$FC,$FC,$00,$00,$00
       .byte $00,$00,$00,$F0,$F0,$CC,$CC,$CC,$CC,$CC,$CC,$F0,$F0,$00,$00,$00
       .byte $00,$00,$00,$FC,$FC,$C0,$C0,$F0,$F0,$C0,$C0,$FC,$FC,$00,$00,$00
       .byte $00,$00,$00,$C0,$C0,$C0,$C0,$F0,$F0,$C0,$C0,$FC,$FC,$00,$00,$00
       .byte $00,$00,$00,$FC,$FC,$CC,$CC,$CC,$CC,$C0,$C0,$FC,$FC,$00,$00,$00
       .byte $00,$00,$00,$CC,$CC,$CC,$CC,$FC,$FC,$CC,$CC,$CC,$CC,$00,$00,$00
       .byte $00,$00,$00,$FC,$FC,$30,$30,$30,$30,$30,$30,$FC,$FC,$00,$00,$00
       .byte $00,$00,$00,$FC,$FC,$CC,$CC,$0C,$0C,$0C,$0C,$0C,$0C,$00,$00,$00
       .byte $00,$00,$00,$CC,$CC,$CC,$CC,$F0,$F0,$CC,$CC,$CC,$CC,$00,$00,$00
       .byte $00,$00,$00,$FC,$FC,$C0,$C0,$C0,$C0,$C0,$C0,$C0,$C0,$00,$00,$00
       .byte $00,$00,$00,$CC,$CC,$CC,$CC,$FC,$FC,$FC,$FC,$CC,$CC,$00,$00,$00
       .byte $00,$00,$00,$CC,$CC,$CC,$CC,$CC,$CC,$CC,$CC,$FC,$FC,$00,$00,$00
       .byte $00,$00,$00,$FC,$FC,$CC,$CC,$CC,$CC,$CC,$CC,$FC,$FC,$00,$00,$00
       .byte $00,$00,$00,$C0,$C0,$C0,$C0,$FC,$FC,$CC,$CC,$FC,$FC,$00,$00,$00
       .byte $00,$00,$00,$0C,$0C,$FC,$FC,$CC,$CC,$CC,$CC,$FC,$FC,$00,$00,$00
       .byte $00,$00,$00,$CC,$CC,$CC,$CC,$F0,$F0,$CC,$CC,$FC,$FC,$00,$00,$00
       .byte $00,$00,$00,$FC,$FC,$0C,$0C,$FC,$FC,$C0,$C0,$FC,$FC,$00,$00,$00
       .byte $00,$00,$00,$30,$30,$30,$30,$30,$30,$30,$30,$FC,$FC,$00,$00,$00
       .byte $00,$00,$00,$FC,$FC,$CC,$CC,$CC,$CC,$CC,$CC,$CC,$CC,$00,$00,$00
       .byte $00,$00,$00,$30,$30,$CC,$CC,$CC,$CC,$CC,$CC,$CC,$CC,$00,$00,$00
       .byte $00,$00,$00,$CC,$CC,$FC,$FC,$FC,$FC,$CC,$CC,$CC,$CC,$00,$00,$00
       .byte $00,$00,$00,$CC,$CC,$CC,$CC,$30,$30,$CC,$CC,$CC,$CC,$00,$00,$00
       .byte $00,$00,$00,$30,$30,$30,$30,$30,$30,$CC,$CC,$CC,$CC,$00,$00,$00
       .byte $00,$00,$00,$FC,$FC,$C0,$C0,$30,$30,$0C,$0C,$FC,$FC,$00,$00,$00
       .byte $00,$00,$00,$00,$00,$00,$00,$FC,$FC,$00,$00,$00,$00,$00,$00,$00
       .byte $00,$00,$00,$00,$00,$00,$00,$00,$00,$00,$00,$00,$00,$00,$00,$00
Text
       .byte 1,37,10,10,10,37,0,1,2,3,4,5
       .byte 2,37,11,24,11,37,0,0,0,3,0,0
       .byte 3,37,12,10,29,37,0,0,0,2,0,0
       .byte 4,37,13,24,16,37,0,0,0,1,0,0
       ORG $FFFC
       .word Start
       .word Start
