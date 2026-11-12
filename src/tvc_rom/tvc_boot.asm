; ==============================================================================
; TVC256k++ EMULATOR HOST BRIDGE (Z80)
; ==============================================================================
; Ez a kod a TVC I/O ROM-jaban automatikusan lefut bekapcsolaskor (MOPS header).
; Feladata:
; 1. Felismeri a TVC256k++ kartyat.
; 2. Bekapcsolja a grafikai overlay-t (256x240 @ 16 szin, Mode 3).
; 3. Elinditja az RP2350 emulaciot.
; 4. Folyamatosan beolvassa a TVC fizikai billentyuzetet (Port $03 / $58),
;    es atadja az RP2350-nek a slot I/O porton ($D1/$D2).
; ==============================================================================

	org $C000

; TVC Extension ROM Fejlec
header:
	db "MOPS"                   ; TVC Extension ROM azonosito
	db 6, "EMU256"             ; Kartya nev (6 karakter, $C004-$C00A)
	dw init                     ; $C00B: Init rutin cime
	db 0                        ; Funkciok szama (0)

; Konstansok
REG_SYS_COMMAND             equ $00
REG_SCREEN_VIDEOMODE        equ $A0
REG_EMU_COMMAND             equ $D0     ; Emulacio vezerles (1: Run, 2: Reset, 3: Menu)
REG_EMU_KBD_ROW             equ $D1     ; TVC matrix sor index (0..9)
REG_EMU_KBD_DATA            equ $D2     ; TVC matrix sor adat

init:
	; IX tartalmazza a TVC altal kiosztott kartya-munkateruletet ($40, $70, $A0, $D0)
	push ix
	pop hl
	ld a, l
	sub $10
	and $C0
	rrca
	rrca
	add a, $10                 ; $10, $20, $30, vagy $40 a kartya valodi I/O portja
	ld (card_base_port), a

	; Automatikus azonnali inditas az emulatorba
	di
	ld sp, $7FFF

ext_start:
	; 1. Overlay bekapcsolasa a TVC256k++ kartyan (videomode 3 = 16 szin overlay)
	ld a, (card_base_port)
	ld c, a
	ld a, REG_SCREEN_VIDEOMODE
	out (c), a
	inc c
	ld a, 3                     ; Mode 3: 256x240 16-szin grafika
	out (c), a
	dec c

	; 2. Emulacio inditasa (parancs 1 = RUN ZX SPECTRUM)
	ld a, REG_EMU_COMMAND
	out (c), a
	inc c
	ld a, 1                     ; 1 = START SPECTRUM
	out (c), a
	dec c

	; 3. Billentyuzet-figyelo fohurok
bridge_loop:
	; A TVC billentyuzetmatrix 10 sorbol all ($00 - $09)
	ld b, 10
	ld e, 0                     ; Sor szamlalo

.scan_row:
	; TVC matrix olvasasa: Port $03 kivalasztja a sort, Port $58 beolvassa az oszlopokat
	ld a, e
	out ($03), a
	in a, ($58)
	cpl                         ; Negaljuk, hogy a lenyomott gomb legyen 1-es bit

	; Elkuldjuk a kartyanak: Sor index ($D1), Adat ($D2)
	push bc
	push af

	ld a, (card_base_port)
	ld c, a
	ld a, REG_EMU_KBD_ROW
	out (c), a
	inc c
	ld a, e
	out (c), a
	dec c

	ld a, REG_EMU_KBD_DATA
	out (c), a
	inc c
	pop af
	out (c), a
	dec c

	pop bc
	inc e
	djnz .scan_row

	; Rovid kesleltetes (~10-15 ms) a kovetkezo billentyuzet lekerdezesig
	ld h, 12
.delay_outer:
	ld b, 0
.delay_inner:
	djnz .delay_inner
	dec h
	jr nz, .delay_outer

	jp bridge_loop

card_base_port:
	db $40

	ds ($C000 + $3000 - $), $FF   ; Kipotoljuk 12 kB-ra
