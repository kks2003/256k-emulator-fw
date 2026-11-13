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
REG_FW_SLOTS                equ $D8     ; olvasas: n. bit = az n. firmware-slot ervenyes
REG_EMU_KBD_BASE            equ $E0     ; $E0..$E9: TVC matrix sorok (0..9) közvetlen regiszterei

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
launch_cmd                  equ CARD_RAM_BASE + 18  ; 1 byte: REG_EMU_COMMAND (1=Spectrum, 4=Commander, 5=Game Boy)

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

	; Meleg reset (RESET gomb) eseten ($0B21 = $FF) NEM telepitjuk ujra az
	; EXT hookot (ugyanigy, mint az eredeti TVC256k++ firmware):
	; - a page 0 RAM-ban levo ugrokod es az EXT vektor megmarad,
	; - a TVC OS meleg resetkor nem nullazza az EXT vektort, igy az ideiglenes
	;   ISR ($0038) soha nem allna vissza, es elnyelne minden megszakitast
	;   (billentyuzet halott, a gep "lefagy").
	ld a, ($0B21)
	inc a
	ret z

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
; TVC SZÖVEGES MENÜ
; ------------------------------------------------------------------------------
show_menu:
	ld hl, msg_menu
	call print_cstring

.menu_loop:
	; Karakter olvasasa a TVC OS-tol (RST 30h / $91)
	rst $30
	db $91
	ld a, c

	cp '1'
	jp z, start_spectrum_basic

	cp '2'
	jp z, start_spectrum_commander

	cp '3'
	jp z, start_gameboy

	cp '4'
	jp z, boot_original_fw

	cp '5'
	jp z, start_primo

	cp '6'
	jp z, start_ht1080z

	cp '7'
	jp z, start_spectrum128

	cp '8'
	jp z, start_sg1000

	cp '9'
	jp z, start_coleco

	and $DF                    ; betuk: kisbetu -> nagybetu
	cp 'M'
	jp z, start_msx

	cp $1B                     ; ESC
	jr z, .exit_menu

	jr .menu_loop

.exit_menu:
	ld hl, msg_exit
	call print_cstring
	ret

; ------------------------------------------------------------------------------
; ATVALTAS AZ EREDETI TVC256k++ FIRMWARE-RE (2. firmware a kartya flash-en)
; ------------------------------------------------------------------------------
; Az RP2350 ujraindul es az eredeti firmware-t inditja (kikapcsolasig az marad).
; Ujraindulas kozben a kartya nem valaszol, ezert a varakozas es a TVC hideg
; RESET-je a TVC sajat RAM-jabol (U1, $4000) fut, nem a kartya ROM-jabol.
FW_SWITCH_RAM               equ $4000
CMD_BOOT_ORIGINAL           equ $11    ; REG_EMU_COMMAND $10 + slot: az 1. slot (eredeti firmware) inditasa
COLD_FLAG                   equ $0B22  ; $FF: hideg RESET kell (TVC ROM lista)

boot_original_fw:
	; Van-e ervenyes eredeti firmware (1. slot) a kartya flash-en?
	ld a, (card_base_port)
	ld c, a
	ld a, REG_FW_SLOTS
	out (c), a
	inc c
	in a, (c)
	dec c
	bit 1, a
	jr nz, .orig_present
	ld hl, msg_no_orig
	call print_cstring
	rst $30                    ; gombnyomasra vissza a menube
	db $91
	jp show_menu

.orig_present:
	ld hl, msg_confirm_orig
	call print_cstring
.confirm_loop:
	rst $30
	db $91
	ld a, c
	and $DF                    ; kisbetu -> nagybetu
	cp 'I'
	jr z, .confirmed
	cp 'N'
	jp z, show_menu
	cp $1B & $DF               ; ESC
	jp z, show_menu
	jr .confirm_loop

.confirmed:
	ld hl, msg_switching
	call print_cstring

	di
	; A kodot a TVC RAM-jaba masoljuk, es beirjuk a kartya I/O portjat
	ld hl, fw_switch_code
	ld de, FW_SWITCH_RAM
	ld bc, fw_switch_code_end - fw_switch_code
	ldir
	ld a, (card_base_port)
	ld (FW_SWITCH_RAM + fw_switch_code_port - fw_switch_code + 1), a
	jp FW_SWITCH_RAM

; Ez a resz a TVC RAM-jaba ($4000) masolodik es onnan fut.
fw_switch_code:
	ld sp, FW_SWITCH_RAM + $0F00
fw_switch_code_port:
	ld c, $00                  ; kartya I/O port (masolaskor beirva)
	ld a, REG_EMU_COMMAND
	out (c), a
	inc c
	ld a, CMD_BOOT_ORIGINAL
	out (c), a                 ; innentol a kartya ujraindul

	; ~3 mp varakozas, amig az eredeti firmware elindul
	ld de, 3000
.fw_wait:
	ld b, 0
.fw_wait_inner:
	djnz .fw_wait_inner        ; ~1 ms
	dec de
	ld a, d
	or e
	jr nz, .fw_wait

	; Hideg RESET: COLD_FLAG = $FF, SYS ROM a 0. lapra, ugras a 0-ra.
	; A TVC OS ujra inicializal mindent, az eredeti kartya initje is lefut.
	ld a, $FF
	ld (COLD_FLAG), a
	xor a
	out ($02), a
	jp 0
fw_switch_code_end:

; ------------------------------------------------------------------------------
; SPECTRUM EMULATOR INDITASA & OVERLAY BEKAPCSOLASA
; ------------------------------------------------------------------------------
start_spectrum_basic:
	ld a, 1
	jr launch_emu

start_spectrum_commander:
	ld a, 4
	jr launch_emu

start_gameboy:
	ld a, 5                    ; Game Boy (ROM valaszto a pendrive-rol)
	jr launch_emu

start_primo:
	ld a, 6                    ; Primo (ROM: /roms/primo.rom a pendrive-on)
	jr launch_emu

start_ht1080z:
	ld a, 7                    ; HT-1080Z (ROM: /roms/ht1080z.rom a pendrive-on)
	jr launch_emu

start_spectrum128:
	ld a, 8                    ; ZX Spectrum 128K (AY hanggal)
	jr launch_emu

start_sg1000:
	ld a, 9                    ; Sega SG-1000 (cartridge a pendrive-rol)
	jr launch_emu

start_coleco:
	ld a, 10                   ; ColecoVision (BIOS: /roms/coleco.rom)
	jr launch_emu

start_msx:
	ld a, 11                   ; MSX1 (C-BIOS, cartridge a pendrive-rol)
	jr launch_emu

launch_emu:
	ld (launch_cmd), a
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

	; 2. Emulacio inditasa az RP2350-en a kivalasztott paranccsal
	ld a, REG_EMU_COMMAND
	out (c), a
	inc c
	ld a, (launch_cmd)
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

	; Adjuk at az RP2350-nek közvetlen regisztercimmel ($E0 + e)
	ld a, (card_base_port)
	ld c, a
	ld a, REG_EMU_KBD_BASE
	add a, e                   ; A = $E0..$E9
	out (c), a                 ; Port 0: regiszter cím = $E0 + e
	inc c
	ld a, d
	out (c), a                 ; Port 1: sor adatai
	dec c

	inc e
	djnz .scan_row

	; Vizsgaljuk az ALT + ESC kilepesi kombinaciot (mindketto a 7. sorban van!)
	; Row 7: Bit 0 = ALT ($01), Bit 3 = ESC ($08) -> maszk: $09
	ld a, (slot_mem_bits)
	or 7                       ; Sor 7 kivalasztasa
	out ($03), a
	in a, ($58)
	cpl
	and $09                    ; ALT es ESC bitek
	cp $09                     ; Mindketto le van nyomva egyszerre?
	jr nz, .no_exit

	; ALT+ESC lenyomva -> Varjuk meg, amig felengedik az ESC-et vagy ALT-ot!
.wait_esc_up:
	ld a, (slot_mem_bits)
	or 7
	out ($03), a
	in a, ($58)
	cpl
	and $09
	jr nz, .wait_esc_up

	; Kilepes az emulatorbol vissza a menube!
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
	db "\r\n ========================\r\n"
	db " TVC256k MULTI-EMU v0.10.0\r\n"
	db " ========================\r\n\r\n"
	db " [1] ZX Spectrum 48K\r\n"
	db " [2] Spectrum USB Commander\r\n"
	db " [3] Game Boy (pendrive)\r\n"
	db " [4] Eredeti 256k++ FW\r\n"
	db " [5] Primo A-64\r\n"
	db " [6] HT-1080Z\r\n"
	db " [7] ZX Spectrum 128K\r\n"
	db " [8] Sega SG-1000\r\n"
	db " [9] ColecoVision\r\n"
	db " [M] MSX1 (C-BIOS)\r\n"
	db " [ESC] Vissza a BASIC-be\r\n\r\n"
	db " Valassz (1-9, M): ", 0

msg_confirm_orig:
	db "\r\n\r\n Eredeti TVC256k++ firmware\r\n"
	db " kikapcsolasig. Biztos? (I/N) ", 0

msg_no_orig:
	db "\r\n\r\n Az eredeti firmware nincs\r\n"
	db " a kartya flash-en! A\r\n"
	db " 256k-multi-fw.uf2 fajlt\r\n"
	db " kell feltolteni. (gomb)", 0

msg_switching:
	db "\r\n Atvaltas, a TVC ujraindul...\r\n", 0

msg_exit:
	db "\r\n\r\n  Visszateres a BASIC-be...\r\n\r\n", 0

	; A ROM 8 KB-os ($C000-$DFFF), kipotoljuk a hatralevo reszt $FF-fel
	ds ($C000 + $2000 - $), $FF
