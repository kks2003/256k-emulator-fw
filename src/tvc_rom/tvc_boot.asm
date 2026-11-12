; ==============================================================================
; TVC256k++ MULTI-EMULATOR HOST BRIDGE & MENU (Z80)
; ==============================================================================
; Ez a kod a TVC I/O ROM-jaban fut ($C000-$DFFF).
; Bekapcsolaskor a TVC OS automatikusan meghivja az init rutint ($C00B).
;
; Az init rutin beallitja a kartya portjait es bejegyzi a TVC EXT vektorat.
; A TVC bekapcsolas utan a TVC BASIC promptba erkezik.
; A felhasznalo az "EXT n" (ahol n a slot 0..3) parancssal hozza elo a menut.
;
; Menu opciok:
;   [1] Sinclair ZX Spectrum 48K inditasa (16-szin grafikus overlay)
;   [2] Visszateres a TVC BASIC-be
;
; Spectrum kozben ALT+ESC visszalep a menube!
; ==============================================================================

	org $C000

; TVC Extension ROM Fejlec (MOPS)
header:
	db "MOPS"                   ; TVC Extension ROM azonosito ($C000-$C003)
	db 6, "EMU256"             ; Kartya nev (6 karakter, $C004-$C00A)
	dw init                     ; $C00B: INIT RUTIN CIME (Cold resetkor ide ugrik a TVC OS!)
	db 1                        ; Funkciok szama ($C00D)
	dw void_ret                 ; Funkcio 0: void_ret ($C00E)

void_ret:
	ret

; Konstansok
REG_SYS_COMMAND             equ $00
REG_SCREEN_VIDEOMODE        equ $A0
REG_EMU_COMMAND             equ $D0     ; 0: Stop, 1: Run ZX Spectrum, 2: Reset
REG_EMU_KBD_ROW             equ $D1     ; TVC matrix sor index (0..9)
REG_EMU_KBD_DATA            equ $D2     ; TVC matrix sor adat

PORT02_SHADOW               equ $0003
PORT03_SHADOW               equ $0B11

; Kartya RAM valtozok ($D800-$DFFF kozott a kartyan belul)
CARD_RAM_BASE               equ $D800
card_base_port              equ CARD_RAM_BASE + 0   ; 1 byte: $10, $20, $30, vagy $40
slot_mem_bits               equ CARD_RAM_BASE + 1   ; 1 byte: $00, $40, $80, vagy $C0
saved_sp                    equ CARD_RAM_BASE + 2   ; 2 byte: mentett stack pointer
ext_vector_addr             equ CARD_RAM_BASE + 4   ; 2 byte: TVC OS EXT vektor cime
jump_code_addr              equ CARD_RAM_BASE + 6   ; 2 byte: IX+$10 cime
orig_isr                    equ CARD_RAM_BASE + 8   ; 3 byte: eredeti $0038 ISR
filehandle_save             equ CARD_RAM_BASE + 12  ; 6 byte: atmeneti tarolo ISR-hez

; ------------------------------------------------------------------------------
; TVC KARTYA INICIALIZALAS (COLD BOOT KOR FUT LE)
; ------------------------------------------------------------------------------
init:
	; IX tartalmazza a TVC altal kiosztott kartya-munkateruletet ($0040, $0070, $00A0, $00D0)
	push ix
	pop hl
	ld a, l
	sub $10
	and $C0                     ; $00, $40, $80, $C0 (Port $03 slot memoria bitek)
	ld (slot_mem_bits), a
	rrca
	rrca
	add a, $10                 ; $10, $20, $30, $40 (kartya I/O port alapcime)
	ld (card_base_port), a
	ld (ix+8), a

	; Overlay kikapcsolasa (Mode 0: TVC nativ kepernyo latszik, EXTC=1)
	ld c, a
	ld a, REG_SCREEN_VIDEOMODE
	out (c), a
	inc c
	xor a                      ; Mode 0
	out (c), a
	dec c

	; Beallitjuk az EXT vektort a TVC-ben
	call setup_ext

	ret

; ------------------------------------------------------------------------------
; EXT VEKTOR HOOK (A TVC256k++ MINTAJARA)
; ------------------------------------------------------------------------------
setup_ext:
	ld a, (ix+8)               ; 0x10, 0x20, 0x30, 0x40
	srl a
	srl a
	srl a
	srl a                      ; 1, 2, 3, 4
	dec a                      ; 0, 1, 2, 3 (kartya slot index)
	push af

	sla a                      ; 0, 2, 4, 6
	ld e, a
	ld d, 0
	ld hl, $0021               ; EXT0 ugrasvektor alapcim
	add hl, de                 ; HL = a kartya EXT vektora ($0021, $0023, $0025, vagy $0027)
	ld (ext_vector_addr), hl
	push hl

	push ix
	pop de
	ld hl, $0010
	add hl, de                 ; DE = IX + $10 (page 0 RAM a jump_code-nak)
	ld (jump_code_addr), hl
	ex de, hl                  ; DE = jump_code cime
	pop hl                     ; HL = ext vektor cime
	ld (hl), e
	inc hl
	ld (hl), d                 ; EXT vektorba beirjuk a jump_code cimet

	push de
	ld hl, common_jump_code
	ld bc, common_jump_code_end - common_jump_code
	ldir                       ; Atmasoljuk a common_jump_code-ot a page 0 RAM-ba
	pop hl                     ; HL = jump_code cime

	pop af                     ; A = slot index (0..3)
	rrca
	rrca                       ; 00, 40, 80, C0
	ld de, card_select - common_jump_code + 1
	add hl, de
	ld (hl), a                 ; Beallitjuk a kartya slot maszkjat a jump_code-ban

	; Ideiglenesen felulirjuk a megszakitasvektort ($0038)
	ld hl, ($0038)
	ld (orig_isr), hl
	ld a, ($003a)
	ld (orig_isr+2), a

	ld a, $C3                  ; JP utasitas
	ld ($0038), a
	ld hl, (jump_code_addr)
	ld ($0039), hl

	ret

; ------------------------------------------------------------------------------
; PAGE 0 RAM-BA MASOLODO UGROKOD ES ATMENETI ISR
; ------------------------------------------------------------------------------
common_jump_code:
	push af
	di
	ld a, $F0                  ; U0-U1-U2-EXT
	out ($02), a
card_select:
	ld a, $00                  ; Ide irja a setup_ext a slot maszkot
	out ($03), a
call_position:
	call temporary_isr

	pop af
	ld (PORT03_SHADOW), a
	out ($03), a
	pop af
	ld (PORT02_SHADOW), a
	out ($02), a

	pop af
	ei
	ret
common_jump_code_end:

temporary_isr:
	ld (filehandle_save), hl
	ld (filehandle_save+2), bc
	pop hl                     ; return address
	ld b, a                    ; B = kartya slot maszk
	ld a, (PORT02_SHADOW)
	push af
	ld a, (PORT03_SHADOW)
	push af
	push hl
	and $3F
	or b
	ld (PORT03_SHADOW), a
	ld a, $F0
	ld (PORT02_SHADOW), a

	ld hl, (ext_vector_addr)
	ld a, (hl)
	inc hl
	or (hl)                    ; EXT vektor mar kinullazodott a boot vegen?
	jr nz, .not_yet

	; Beallitjuk a jump_code cimet az EXT vektorba
	ld (filehandle_save+4), de
	dec hl
	ld de, (jump_code_addr)
	ld (hl), e
	inc hl
	ld (hl), d

	; Atirjuk a call_position celjat ext_code-ra!
	ld hl, (jump_code_addr)
	ld de, call_position - common_jump_code + 1
	add hl, de
	ld de, ext_code
	ld (hl), e
	inc hl
	ld (hl), d

	; Visszaallitjuk az eredeti ISR rutint ($0038)
	ld hl, (orig_isr)
	ld ($0038), hl
	ld a, (orig_isr+2)
	ld ($003a), a
	ld de, (filehandle_save+4)

.not_yet:
	ld bc, (filehandle_save+2)
	ld hl, (filehandle_save)
	out ($07), a               ; CRTC cursor interrupt nyugtazas
	ret

; ------------------------------------------------------------------------------
; EXT PARANCS BELEPESI PONTJA
; ------------------------------------------------------------------------------
ext_code:
	pop hl                     ; return address
	ld b, a
	ld a, (PORT02_SHADOW)
	push af
	ld a, (PORT03_SHADOW)
	push af
	push hl
	and $3F
	or b
	ld (PORT03_SHADOW), a
	ld a, $F0
	ld (PORT02_SHADOW), a
	ei

	call show_menu             ; Megnyitjuk a menut

	di
	ret

; ------------------------------------------------------------------------------
; BILLENTYŰZET PUFFER ÜRÍTÉSE (RST 30h / $93, $91)
; ------------------------------------------------------------------------------
flush_keyboard:
	rst $30
	db $93                     ; Puffer tele / van billentyu? (C = $FF ha van)
	inc a                      ; Ha A=$FF -> 0 (z flag)
	ret z                      ; Nincs billentyu a pufferben
	rst $30
	db $91                     ; Kiolvassuk es eldobjuk
	jr flush_keyboard

; ------------------------------------------------------------------------------
; TVC SZÖVEGES MENÜ
; ------------------------------------------------------------------------------
show_menu:
	ei                         ; Biztositjuk a megszakitasokat az OS-nek
	call flush_keyboard        ; Kiuritjuk a jatek kozben nyomott gombokat (pl. ESC)
	ld hl, msg_menu
	call print_cstring

.menu_loop:
	; Karakter olvasasa a TVC OS-tol (RST 30h / $91)
	rst $30
	db $91
	ld a, c

	cp '1'
	jp z, start_spectrum

	cp '2'
	jr z, .exit_menu

	cp $1B                     ; ESC
	jr z, .exit_menu

	jr .menu_loop

.exit_menu:
	ld hl, msg_exit
	call print_cstring
	ret

; ------------------------------------------------------------------------------
; SPECTRUM EMULATOR INDITASA & OVERLAY BEKAPCSOLASA
; ------------------------------------------------------------------------------
start_spectrum:
	; Megszakitasok tiltasa az emulacio alatt (a TVC OS ne zavarja a matrixot)
	di
	ld (saved_sp), sp

	; 1. Overlay bekapcsolasa (Mode 3: 16-szin grafikus overlay)
	ld a, (card_base_port)
	ld c, a
	ld a, REG_SCREEN_VIDEOMODE
	out (c), a
	inc c
	ld a, 3
	out (c), a
	dec c

	; 2. Emulacio inditasa az RP2350-en
	ld a, REG_EMU_COMMAND
	out (c), a
	inc c
	ld a, 1                    ; 1 = RUN ZX SPECTRUM
	out (c), a
	dec c

bridge_loop:
	; A TVC billentyuzetmatrix 10 soranak atadasa az RP2350-nek
	; Port $03-ra a slot_mem_bits-szel egyutt irunk, hogy a ROM lapozas ne szalljon el!
	ld b, 10
	ld e, 0                    ; Sor szamlalo

.scan_row:
	ld a, (slot_mem_bits)
	or e                       ; Megtartjuk a 6-7. biteket!
	out ($03), a
	in a, ($58)
	cpl                        ; Invertaljuk: 1 = lenyomva
	ld d, a                    ; D-ben taroljuk az aktualis sort

	; Adjuk at az RP2350-nek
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
	ld a, d
	out (c), a
	dec c

	inc e
	djnz .scan_row

	; Vizsgaljuk az ALT + ESC kilepesi kombinaciot
	; Sor 0: bit 0 = ESC
	; Sor 9: bit 6 = ALT
	ld a, (slot_mem_bits)
	out ($03), a               ; Sor 0
	in a, ($58)
	cpl
	bit 0, a                   ; ESC lenyomva?
	jr z, .no_exit

	ld a, (slot_mem_bits)
	or 9                       ; Sor 9
	out ($03), a
	in a, ($58)
	cpl
	bit 6, a                   ; ALT lenyomva?
	jr z, .no_exit

	; ALT+ESC lenyomva -> Kilepes az emulatorbol vissza a menube!
	; 1. Overlay kikapcsolasa (Mode 0)
	ld a, (card_base_port)
	ld c, a
	ld a, REG_SCREEN_VIDEOMODE
	out (c), a
	inc c
	xor a                      ; Mode 0
	out (c), a
	dec c

	; 2. Emulacio megallitasa az RP2350-en
	ld a, REG_EMU_COMMAND
	out (c), a
	inc c
	xor a                      ; Stop
	out (c), a
	dec c

	; 3. Stack pointer visszaallitasa
	ld sp, (saved_sp)

	; 4. Visszateres a TVC menube (JP a CALL helyett, nincs veremnovekedes!)
	jp show_menu

.no_exit:
	; Rovid kesleltetes (~10 ms)
	ld h, 10
.delay_outer:
	ld b, 0
.delay_inner:
	djnz .delay_inner
	dec h
	jr nz, .delay_outer

	jr bridge_loop

; ------------------------------------------------------------------------------
; SZÖVEG KIÍRÓ SEGÉDRUTIN (RST 30h / $21)
; ------------------------------------------------------------------------------
print_cstring:
	push bc
	push af
.print_loop:
	ld c, (hl)
	xor a
	cp c
	jr z, .done
	push hl
	rst $30
	db $21
	pop hl
	inc hl
	jr .print_loop
.done:
	pop af
	pop bc
	ret

; ------------------------------------------------------------------------------
; SZÖVEGES ÜZENETEK
; ------------------------------------------------------------------------------
msg_menu:
	db 12                       ; CLS kód TVC-n
	db "\r\n ========================================\r\n"
	db "   TVC256k++ MULTI-EMULATOR  v0.1.4\r\n"
	db " ========================================\r\n\r\n"
	db "  [1] Sinclair ZX Spectrum 48K\r\n"
	db "  [2] Return to TVC BASIC\r\n\r\n"
	db "  Valassz egy szamot (1-2): ", 0

msg_exit:
	db "\r\n\r\n  Visszateres a TVC BASIC-be...\r\n\r\n", 0

	; A ROM 8 KB-os ($C000-$DFFF), kipotoljuk a hatralevo reszt $FF-fel
	ds ($C000 + $2000 - $), $FF
