; ==============================================================================
; TVC256k++ EMULATOR HOST BRIDGE & MENU (Z80)
; ==============================================================================
; Ez a kod a TVC I/O ROM-jaban fut ($C000-$DFFF).
; Bekapcsolaskor a TVC OS automatikusan meghivja az init rutint ($C00B).
;
; Indulaskor megjelenik a TVC Menu a TVC sajat kepernyojen:
;   "TVC256k++ Multi-Emulator"
;   "1: Sinclair ZX Spectrum 48K"
;   "2: Return to TVC BASIC"
;
; Gombnyomasra:
;   '1' -> Bekapcsolja a 16-szin grafikus overlay-t es inditja a Spectrumot
;   '2' -> Visszater a TVC BASIC promptba (overlay kikapcsolva marad, ext_handler elerheto)
;
; Spectrum kozben ALT+ESC kilep vissza a TVC menube!
; A BASIC-bol az "EXT EMU" ujra megnyitja a menut!
; ==============================================================================

	org $C000

; TVC Extension ROM Fejlec (MOPS)
header:
	db "MOPS"                   ; TVC Extension ROM azonosito
	db 6, "EMU256"             ; Kartya nev (6 karakter, $C004-$C00A)
	dw ext_handler              ; $C00B: EXT parancskezelo
	db 1                        ; Funkciok szama (1: init funkcio a slot regisztraciohoz)
	dw init                     ; Funkcio 0: Init rutin

; Konstansok
REG_SYS_COMMAND             equ $00
REG_SCREEN_VIDEOMODE        equ $A0
REG_EMU_COMMAND             equ $D0     ; 0: Stop, 1: Run ZX Spectrum, 2: Reset
REG_EMU_KBD_ROW             equ $D1     ; TVC matrix sor index (0..9)
REG_EMU_KBD_DATA            equ $D2     ; TVC matrix sor adat

; TVC OS Hivasok (RST 30h)
F_EDCHOUT                   equ $21     ; Karakter kiiras (C regiszter)
F_EDCPOS                    equ $23     ; Kurzor pozicionalas (B=sor, C=oszlop)
F_EDCFIX                    equ $24     ; Kurzor fixalas / ki-be kapcsolasa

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

	; Biztositjuk, hogy az overlay ki legyen kapcsolva (videoMode = 0)
	ld c, a
	ld a, REG_SCREEN_VIDEOMODE
	out (c), a
	inc c
	xor a                      ; Mode 0: TVC nativ kepernyo latszik
	out (c), a
	dec c

	; Megjelenitjuk a TVC menut
	call show_menu
	ret

ext_handler:
	; EXT parancs a BASIC-bol (pl. EXT EMU vagy EXT 0)
	call show_menu
	ret

; ------------------------------------------------------------------------------
; TVC SZÖVEGES MENÜ
; ------------------------------------------------------------------------------
show_menu:
	ld hl, msg_menu
	call print_string

.menu_loop:
	; Billentyuzet vizsgalat: 1-es gomb (Sor 1, Bit 1)
	; TVC Matrix Sor 1: 1, 2, 3, 4, 5, 6, 7, 8
	; Port $03 = sor kivalasztas, Port $58 = beolvasas
	ld a, 1
	out ($03), a
	in a, ($58)
	cpl
	bit 1, a                   ; '1' gomb lenyomva?
	jr nz, start_spectrum

	bit 2, a                   ; '2' gomb lenyomva?
	jr nz, exit_to_basic

	; Varakozas kicsit
	ld b, 255
.wait:
	djnz .wait
	jr .menu_loop

exit_to_basic:
	ld hl, msg_exit
	call print_string
	ret

; ------------------------------------------------------------------------------
; SPECTRUM EMULATOR INDITASA & OVERLAY BEKAPCSOLASA
; ------------------------------------------------------------------------------
start_spectrum:
	di
	ld sp, $7FFF

	; 1. Overlay bekapcsolasa a TVC256k++ kartyan (videomode 3 = 16 szin overlay)
	ld a, (card_base_port)
	ld c, a
	ld a, REG_SCREEN_VIDEOMODE
	out (c), a
	inc c
	ld a, 3                     ; Mode 3: 256x240 16-szin grafika overlay
	out (c), a
	dec c

	; 2. Emulacio inditasa az RP2350-en
	ld a, REG_EMU_COMMAND
	out (c), a
	inc c
	ld a, 1                     ; 1 = RUN ZX SPECTRUM
	out (c), a
	dec c

	; 3. Billentyuzet-figyelo fohurok
bridge_loop:
	; Figyeljuk az ALT + ESC kombinaciot a menube valo visszatereshez
	; ALT: Sor 9, Bit 5
	; ESC: Sor 0, Bit 0
	ld a, 9
	out ($03), a
	in a, ($58)
	cpl
	bit 5, a                   ; ALT lenyomva?
	jr z, .no_menu_break

	ld a, 0
	out ($03), a
	in a, ($58)
	cpl
	bit 0, a                   ; ESC lenyomva?
	jr z, .no_menu_break

	; ALT+ESC eseten visszaterunk a TVC menube:
	; Overlay kikapcsolasa (Mode 0)
	ld a, (card_base_port)
	ld c, a
	ld a, REG_SCREEN_VIDEOMODE
	out (c), a
	inc c
	xor a
	out (c), a
	dec c
	ei
	call show_menu
	ret

.no_menu_break:
	; A TVC billentyuzetmatrix 10 soranak atadasa az RP2350-nek
	ld b, 10
	ld e, 0                     ; Sor szamlalo

.scan_row:
	ld a, e
	out ($03), a
	in a, ($58)
	cpl                         ; Negaljuk, hogy a lenyomott gomb legyen 1-es bit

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

	; Rovid kesleltetes (~10-15 ms)
	ld h, 12
.delay_outer:
	ld b, 0
.delay_inner:
	djnz .delay_inner
	dec h
	jr nz, .delay_outer

	jp bridge_loop

; ------------------------------------------------------------------------------
; SZÖVEG KIÍRÓ SEGÉDRUTIN (RST 30h / F_EDCHOUT)
; ------------------------------------------------------------------------------
print_string:
	ld a, (hl)
	or a
	ret z
	ld c, a
	push hl
	rst $30
	db F_EDCHOUT
	pop hl
	inc hl
	jr print_string

; ------------------------------------------------------------------------------
; ADATOK & SZÖVEGEK
; ------------------------------------------------------------------------------
card_base_port:
	db $40

msg_menu:
	db 12                       ; CLS kód a TVC-n
	db "\r\n ========================================\r\n"
	db "   TVC256k++ MULTI-EMULATOR  v0.1.2\r\n"
	db " ========================================\r\n\r\n"
	db "  [1] Sinclair ZX Spectrum 48K\r\n"
	db "  [2] Return to TVC BASIC\r\n\r\n"
	db "  Valassz egy szamot (1-2): ", 0

msg_exit:
	db "\r\n\r\n  Visszateres a TVC BASIC-be...\r\n\r\n", 0

	ds ($C000 + $3000 - $), $FF   ; Kipotoljuk 12 kB-ra a ROM-ot
