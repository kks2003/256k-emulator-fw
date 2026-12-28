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
; Menu: fel/le (kurzor vagy botkormany) lepes, ENTER / tuz / SPACE inditas,
; gyorsgombok 1-9, M, B; ESC: vissza a BASIC-be. Az elso pont az eredeti
; 256k++ firmware. Az emulatorokbol ALT+ESC lep vissza a menube.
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
REG_FW_DIAG                 equ $D9     ; $D9..$DB olvasas: a legutobbi firmware-valtas allapota
REG_FW_SLOTS                equ $D8     ; olvasas: n. bit = az n. firmware-slot ervenyes
REG_DISK_MODE               equ $DC     ; olvasas: 1 = a lemez kesz; iras: a kartya lemezkartya lesz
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
menu_sel                    equ CARD_RAM_BASE + 19  ; 1 byte: kivalasztott menupont
saved_border                equ CARD_RAM_BASE + 20  ; 1 byte: a BASIC keretszine
ext5_call                   equ CARD_RAM_BASE + 21  ; 1 byte: 1 = EXT 5 (azonnal az eredeti firmware)

EXT5_VECTOR                 equ $0021 + 5*2         ; USRTAB: az EXT 5 rutin cime

; TVC OS rendszerhivasok (RST 30h) es rendszervaltozok
F_EDCHOUT                   equ $21    ; editor karakter-kiiras (C)
F_CPOS                      equ $23    ; kurzor: B = oszlop, C = sor (1-tol)
F_VMODE                     equ $04    ; C = 0/1/2: 2/4/16 szinu mod, CLS
F_PAL                       equ $0C    ; DE -> 4 paletta-kod
F_KBDCHIN                   equ $91    ; billentyu varas, C = kod
INK_VAR                     equ $0B4D
PAPER_VAR                   equ $0B4E
BORDER_VAR                  equ $0B4F

; Menu kinezet
MENU_ITEMS                  equ 19
MENU_ENTRY                  equ 5      ; gyorsgomb + kezelo + szoveg
MENU_ROW0                   equ 3
MENU_COL                    equ 2
MSG_ROW                     equ 22
MENU_BORDER                 equ $02    ; sotetkek keret
INK_TEXT                    equ 1      ; feher
INK_HILITE                  equ 0      ; sotetkek betu ...
PAPER_HILITE                equ 2      ; ... sarga alapon
INK_TITLE                   equ 3      ; cian
KEY_UP                      equ $05    ; kurzor / botkormany fel (2. botkormany: $E5)
KEY_DOWN                    equ $18    ; le (2. botkormany: $F8)
KEY_ENTER                   equ $0D
KEY_FIRE                    equ $06    ; botkormany tuz (ep128web-ben merve; 2. botkormany: $E6)
KEY_ESC                     equ $1B

; TVC ekezetes betuk (karakterkeszlet 80H..88H nagy, 90H..98H kis betuk)
A_ equ $80
E_ equ $81
I_ equ $82
O_ equ $83
OE_ equ $84
OEE_ equ $85
U_ equ $86
UE_ equ $87
UU_ equ $88
a_ equ $90
e_ equ $91
i_ equ $92
o_ equ $93
oe_ equ $94
oee_ equ $95
u_ equ $96
ue_ equ $97
uu_ equ $98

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
	jr z, warm_reset

	; Beallitjuk az EXT vektort a TVC-ben
	call setup_ext

	ret

; Meleg reset: ha a page 0 ugrokodja egy MASIK firmware-e (az eredetibol a
; RESET nyomva tartasaval leptek vissza), a TVC-nek hideg reset kell, kulonben
; az EXT parancs rossz cimre ugrana. Ha nincs ott ugrokod, nem nyulunk hozza.
warm_reset:
	ld a, (ix+$10)
	cp $F5                     ; push af
	ret nz
	ld a, (ix+$11)
	cp $F3                     ; di
	ret nz
	ld l, (ix+$10 + call_position - common_jump_code + 1)
	ld h, (ix+$10 + call_position - common_jump_code + 2)
	ld de, ext_code
	or a
	sbc hl, de
	ret z                      ; a mienk
	add hl, de
	ld de, temporary_isr
	or a
	sbc hl, de
	ret z                      ; a mienk, a boot kozben
	di
	ld a, $F0                  ; U0-U1-U2-EXT: az $4000 biztosan az U1
	out ($02), a
	ld hl, cold_reset_code
	ld de, FW_SWITCH_RAM
	ld bc, fw_switch_code_end - cold_reset_code
	ldir
	jp FW_SWITCH_RAM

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
	ld bc, ext5_entry_end - common_jump_code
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
; EXT 5: ugyanaz a belepes, CY = 1 jelzessel (a TVC BASIC az EXT rutinokat CY = 0-val
; hivja). A kartya 48 bajtos munkateruleten ennek itt meg van hely.
ext5_entry:
	scf
	jr common_jump_code
ext5_entry_end:
	assert ext5_entry_end - common_jump_code <= $20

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

	; EXT 5: egybol az eredeti firmware, ha mas nem foglalta el
	ld hl, (EXT5_VECTOR)
	ld a, h
	or l
	jr nz, .ext5_used
	ld hl, (jump_code_addr)
	ld de, ext5_entry - common_jump_code
	add hl, de
	ld (EXT5_VECTOR), hl
.ext5_used:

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
	ld a, 0
	rla                        ; CY: EXT 5
	ld (ext5_call), a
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
	ld a, (BORDER_VAR)
	ld (saved_border), a
	ei

	ld a, (ext5_call)
	or a
	call z, show_menu          ; Megnyitjuk a menut
	ld a, (ext5_call)
	or a
	call nz, ext5_original

	di
	ret

; ------------------------------------------------------------------------------
; TVC SZÖVEGES MENÜ
; ------------------------------------------------------------------------------
show_menu:
	; 4 szinu mod (32 oszlop x 24 sor), torolt kepernyo, sajat paletta
	ld c, 1
	rst $30
	db F_VMODE
	; A PAL hivas alatt az OS a SYS ROM-ot lapozza a $C000-$FFFF teruletre,
	; ezert a 4 paletta-bajtot a TVC RAM-jaba (a verembe) tesszuk, nem a
	; kartya ROM-jabol adjuk at.
	ld hl, (menu_palette + 2)
	push hl
	ld hl, (menu_palette)
	push hl
	ld hl, 0
	add hl, sp
	ex de, hl                  ; DE -> a 4 bajt a veremben
	rst $30
	db F_PAL
	pop hl
	pop hl
	ld a, MENU_BORDER
	ld (BORDER_VAR), a
	call ink_normal

	; Fejlec es lablec
	ld hl, menu_static
.static_loop:
	ld b, (hl)                 ; oszlop (0 = vege)
	inc hl
	xor a
	cp b
	jr z, .static_done
	ld c, (hl)                 ; sor
	inc hl
	ld a, (hl)                 ; szin (INK)
	inc hl
	ld (INK_VAR), a
	rst $30
	db F_CPOS                  ; HL megmarad
	call print_cstring
	inc hl                     ; a lezaro 0 utan
	jr .static_loop
.static_done:
	call ink_normal
	; A legutobbi firmware-valtas allapota: K:llrrRR (lasd src/fw_select.h)
	ld bc, 2 + 256 * 24
	rst $30
	db F_CPOS
	ld a, 'K'
	call put_char
	ld a, ':'
	call put_char
	ld e, REG_FW_DIAG
.diag_loop:
	ld a, (card_base_port)
	ld c, a
	out (c), e
	inc c
	in a, (c)
	call print_hex
	inc e
	ld a, e
	cp REG_FW_DIAG + 3
	jr nz, .diag_loop

	; Ervenyes kivalasztas (a kartya RAM-ja bekapcsolaskor barmi lehet)
	ld a, (menu_sel)
	cp MENU_ITEMS
	jr c, .sel_ok
	xor a
	ld (menu_sel), a
.sel_ok:
	; Az osszes menupont kirajzolasa
	xor a
.draw_all:
	push af
	call draw_item
	pop af
	inc a
	cp MENU_ITEMS
	jr c, .draw_all

.menu_loop:
	rst $30                    ; billentyu (botkormany is: fel/le/tuz)
	db F_KBDCHIN
	ld a, c
	cp $E0                     ; kulso (2.) botkormany: a belso kodja + $E0
	jr c, .not_joy2
	and $1F
.not_joy2:
	cp KEY_FIRE
	jr z, menu_select
	cp KEY_UP
	jr z, .menu_up
	cp KEY_DOWN
	jr z, .menu_down
	cp KEY_ENTER
	jr z, menu_select
	cp KEY_ESC
	jp z, menu_exit
	cp ' '
	jr z, menu_select

	; Gyorsgomb: kisbetu -> nagybetu, kereses a tablazatban
	cp 'a'
	jr c, .find_key
	cp 'z' + 1
	jr nc, .find_key
	sub $20
.find_key:
	ld e, a
	ld hl, menu_table
	ld b, 0                    ; B = index
.find_loop:
	ld a, (hl)
	cp e
	jr z, .key_found
	ld a, l
	add a, MENU_ENTRY
	ld l, a
	jr nc, .find_next
	inc h
.find_next:
	inc b
	ld a, b
	cp MENU_ITEMS
	jr c, .find_loop
	jr .menu_loop
.key_found:
	ld a, b
	call menu_move
	jr menu_select

.menu_up:
	ld a, (menu_sel)
	or a
	jr nz, .up_dec
	ld a, MENU_ITEMS
.up_dec:
	dec a
	call menu_move
	jr .menu_loop

.menu_down:
	ld a, (menu_sel)
	inc a
	cp MENU_ITEMS
	jr c, .down_ok
	xor a
.down_ok:
	call menu_move
	jr .menu_loop

; A kivalasztott menupont inditasa (a kezelok JP-vel ternek vissza show_menu-re)
menu_select:
	ld a, (menu_sel)
	call menu_entry            ; HL = tablazat-bejegyzes
	inc hl
	ld e, (hl)
	inc hl
	ld d, (hl)
	ex de, hl
	jp (hl)

; A = uj kivalasztas: a regi es az uj sor ujrarajzolasa
menu_move:
	ld b, a
	ld a, (menu_sel)
	cp b
	ret z
	ld c, a                    ; C = regi
	ld a, b
	ld (menu_sel), a
	ld a, c
	call draw_item             ; regi sor (mar normal)
	ld a, (menu_sel)
	jp draw_item               ; uj sor (kiemelt)

; HL = menu_table + A * MENU_ENTRY
menu_entry:
	ld hl, menu_table
	ld de, MENU_ENTRY
	or a
	ret z
.me_loop:
	add hl, de
	dec a
	jr nz, .me_loop
	ret

; A = index: egy menusor kirajzolasa (a kivalasztott inverz sav, "> " jellel)
draw_item:
	push af
	add a, MENU_ROW0
	ld c, a                    ; sor
	ld b, MENU_COL             ; oszlop
	rst $30
	db F_CPOS
	pop af
	ld b, a
	ld a, (menu_sel)
	cp b
	ld a, b
	push af                    ; Z = kivalasztott
	call menu_entry            ; HL = bejegyzes (gyorsgomb, kezelo, szoveg)
	pop af
	ld a, ' '
	jr nz, .di_colors
	ld a, INK_HILITE           ; kiemelt sav: sotet betu sarga alapon
	ld (INK_VAR), a
	ld a, PAPER_HILITE
	ld (PAPER_VAR), a
	ld a, '>'
.di_colors:
	call put_char              ; jelzo
	ld a, ' '
	call put_char
	ld a, (hl)                 ; gyorsgomb
	call put_char
	ld a, ' '
	call put_char
	call put_char
	inc hl
	inc hl
	inc hl
	ld e, (hl)
	inc hl
	ld d, (hl)
	ex de, hl
	call print_cstring         ; a szovegek azonos hosszuak (szokozzel kitoltve)
	; vissza a normal szinekre
ink_normal:
	ld a, INK_TEXT
	ld (INK_VAR), a
	xor a
	ld (PAPER_VAR), a
	ret

; A = karakter kiirasa az editorral (HL megmarad)
print_hex:
	push af
	rrca
	rrca
	rrca
	rrca
	call .digit
	pop af
.digit:
	and $0F
	cp 10
	jr c, .dec
	add a, 'A' - '0' - 10
.dec:
	add a, '0'
put_char:
	push af
	push bc
	push de
	ld c, a
	rst $30
	db F_EDCHOUT
	pop de
	pop bc
	pop af
	ret

; HL = uzenet a menu alatti sorokba (MSG_ROW..)
print_msg:
	ld bc, MSG_ROW + 256 * 1
	rst $30
	db F_CPOS
	jp print_cstring

; Kilepes a BASIC-be: alap kepernyo (VMODE 1 = alap paletta), eredeti keretszin
menu_exit:
	ld c, 1
	rst $30
	db F_VMODE
	ld a, (saved_border)
	ld (BORDER_VAR), a
	ld a, 1
	ld (INK_VAR), a
	xor a
	ld (PAPER_VAR), a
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

; EXT 5: kerdes nelkul az eredeti firmware; ha nincs a kartyan, a menu jon be
ext5_original:
	call orig_present
	jp z, show_menu
	ld hl, msg_ext5
	call print_cstring
	jr start_original_fw

; NZ: ervenyes az eredeti firmware (1. slot) a kartya flash-en
orig_present:
	ld a, (card_base_port)
	ld c, a
	ld a, REG_FW_SLOTS
	out (c), a
	inc c
	in a, (c)
	bit 1, a
	ret

boot_original_fw:
	; Van-e ervenyes eredeti firmware (1. slot) a kartya flash-en?
	call orig_present
	jr nz, .orig_present
	ld hl, msg_no_orig
	call print_msg
	rst $30                    ; gombnyomasra vissza a menube
	db $91
	jp show_menu

.orig_present:
	ld hl, msg_confirm_orig
	call print_msg
.confirm_loop:
	rst $30
	db $91
	ld a, c
	cp KEY_ENTER               ; RETURN = igen
	jr z, .confirmed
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
	call print_msg

start_original_fw:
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

cold_reset_code:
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

start_a2600:
	ld a, 3                    ; Atari 2600 (cartridge a pendrive-rol)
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

start_sms:
	ld a, 12                   ; Sega Master System (cartridge a pendrive-rol)
	jr launch_emu

start_jupace:
	ld a, 14                   ; Jupiter Ace (ROM a pendrive-rol)
	jr launch_emu

start_zx81:
	ld a, 4                    ; Sinclair ZX81 (ROM a pendrive-rol)
	jr launch_emu

start_cpc:
	ld a, 15                   ; Amstrad CPC 6128 (ROM-ok a pendrive-rol)
	jr launch_emu

start_nes:
	ld a, 2                    ; Nintendo NES (.NES a pendrive-rol)
	jr launch_emu

start_vtdos:
	ld a, $20                  ; VT-DOS (lemezkep a pendrive-rol)
	jr launch_emu

start_upm:
	ld a, $21                  ; UPM
	jr launch_emu

start_gg:
	ld a, 13                   ; Sega Game Gear (cartridge a pendrive-rol)
	jr launch_emu

launch_emu:
	ld (launch_cmd), a
	; Megszakitasok tiltasa az emulacio alatt (a TVC OS ne zavarja a matrixot)
	di
	; Fekete keret az overlay korul (a menu kekje helyett). A keretet a TVC
	; megszakitasa irja a $00 portra a BORDER valtozobol: mindkettot beallitjuk.
	xor a
	ld (BORDER_VAR), a
	out ($00), a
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
	jp nz, .no_exit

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

	; 4. Megszakitasok vissza: a TVC OS a billentyuzetet megszakitasbol
	;    olvassa, nelkule a menu orokre varna egy gombra
	ei

	; 5. Visszateres a TVC menube (JP a CALL helyett, nincs veremnovekedes!)
	jp show_menu

.no_exit:
	; Lemezes mod: ha a Commander betoltotte a lemezt, a kartya atvalt
	ld a, (card_base_port)
	ld c, a
	ld a, REG_DISK_MODE
	out (c), a
	inc c
	in a, (c)
	dec a
	jr z, start_disk_mode

	; Rovid kesleltetes (~10 ms)
	ld h, 10
.delay_outer:
	ld b, 0
.delay_inner:
	djnz .delay_inner
	dec h
	jr nz, .delay_outer

	jp bridge_loop

; A kartya ablakaban ezutan a lemez-ROM latszik: a TVC RAM-jabol valtunk at,
; utana hideg RESET. C = a kartya 2. portja (REG_DISK_MODE mar ki van valasztva)
start_disk_mode:
	ld hl, disk_switch_code
	ld de, FW_SWITCH_RAM
	ld b, a                    ; 0
	push bc
	ld bc, disk_switch_code_end - disk_switch_code
	ldir
	ld hl, cold_reset_code
	ld bc, fw_switch_code_end - cold_reset_code
	ldir
	pop bc
	jp FW_SWITCH_RAM
disk_switch_code:
	out (c), a
.wait:                             ; kozben kikapcsol az overlay
	djnz .wait
disk_switch_code_end:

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
; (menu adatok lent)
; ------------------------------------------------------------------------------
; ------------------------------------------------------------------------------
; MENU ADATOK
; ------------------------------------------------------------------------------
; Paletta (60H..63H port-kodok, xIxGxRxB): 0 sotetkek alap, 1 feher szoveg,
; 2 sarga kiemeles, 3 cian fejlec
menu_palette:
	db $01, $55, $54, $51

; Statikus szovegek: oszlop, sor, INK, szoveg, 0 ... 0
menu_static:
	db 2, 1, INK_TITLE, "TVC256k++  MULTI-EMUL", A_, "TOR", 0
	db 2, 2, INK_TEXT,  "v0.24.2 USB pendrive", 0
	db 2, 22, INK_TITLE, "FEL/LE: l", e_, "p  RETURN/T", UU_, "Z: ind", i_, "t", 0
	db 0

; Menupontok: gyorsgomb, kezelo, szoveg (24 karakterre kitoltve)
menu_table:
	db '1'
	dw boot_original_fw
	dw txt_orig
	db '2'
	dw start_spectrum_basic
	dw txt_spec48
	db '3'
	dw start_spectrum128
	dw txt_spec128
	db '4'
	dw start_a2600
	dw txt_a2600
	db '5'
	dw start_gameboy
	dw txt_gameboy
	db '6'
	dw start_primo
	dw txt_primo
	db '7'
	dw start_ht1080z
	dw txt_ht1080z
	db '8'
	dw start_sg1000
	dw txt_sg1000
	db '9'
	dw start_coleco
	dw txt_coleco
	db 'M'
	dw start_msx
	dw txt_msx
	db 'S'
	dw start_sms
	dw txt_sms
	db 'N'
	dw start_nes
	dw txt_nes
	db 'G'
	dw start_gg
	dw txt_gg
	db 'J'
	dw start_jupace
	dw txt_jupace
	db 'Z'
	dw start_zx81
	dw txt_zx81
	db 'A'
	dw start_cpc
	dw txt_cpc
	db 'V'
	dw start_vtdos
	dw txt_vtdos
	db 'U'
	dw start_upm
	dw txt_upm
	db 'B'
	dw menu_exit
	dw txt_basic

txt_orig:      db "Eredeti 256k++ firmware ", 0
txt_spec48:    db "ZX Spectrum 48K         ", 0
txt_spec128:   db "ZX Spectrum 128K        ", 0
txt_a2600:     db "Atari 2600              ", 0
txt_gameboy:   db "Game Boy                ", 0
txt_primo:     db "Primo A-64              ", 0
txt_ht1080z:   db "HT-1080Z                ", 0
txt_sg1000:    db "Sega SG-1000            ", 0
txt_coleco:    db "ColecoVision            ", 0
txt_msx:       db "MSX1 (C-BIOS)           ", 0
txt_sms:       db "Sega Master System      ", 0
txt_nes:       db "Nintendo NES            ", 0
txt_gg:        db "Sega Game Gear          ", 0
txt_jupace:    db "Jupiter Ace             ", 0
txt_zx81:      db "Sinclair ZX81           ", 0
txt_cpc:       db "Amstrad CPC 6128        ", 0
txt_vtdos:     db "VT-DOS 1.2 (lemezk", e_, "p)   ", 0
txt_upm:       db "UPM (lemezk", e_, "p)          ", 0
txt_basic:     db "Vissza a TVC BASIC-be   ", 0

msg_confirm_orig:
	db "Eredeti 256k++ FW. Vissza:     \r\n"
	db "EXT 0,1  Indulhat? (I/N)", 0

msg_no_orig:
	db "Az eredeti firmware hi", a_, "nyzik!     \r\n"
	db "T", oe_, "ltsd fel: 256k-multi-fw.uf2\r\n"
	db "(nyomj meg egy gombot)", 0

msg_switching:
	db A_, "tv", a_, "lt", a_, "s, a TVC ", u_, "jraindul...    \r\n"
	db "                              ", 0

msg_ext5:
	db "Eredeti 256k++ firmware...", 13, 10, 0

msg_exit:
	db "\r\n  Visszat", e_, "r", e_, "s a BASIC-be...\r\n\r\n", 0

	; A ROM 8 KB-os ($C000-$DFFF), kipotoljuk a hatralevo reszt $FF-fel
	ds ($C000 + $2000 - $), $FF
