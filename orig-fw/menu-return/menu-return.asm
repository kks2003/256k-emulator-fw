; EXT x,1 : vissza a multi-emulator menujebe az eredeti TVC256k++ firmware-bol.
;
; Az eredeti (elore forditott) Z80 kartya-ROM-ot egesziti ki, az upstream
; binaries/tvc-256k++.bin valtozatlan marad. Forditas (orig-fw/menu-return):
;   sjasmplus --raw=tvc-256k++.bin menu-return.asm
;
; A BASIC "EXT n,hl,de,bc" utasitasa az elso parametert HL-ben adja at. Ha nincs
; parameter, HL-ben veletlen maradek van, ezert a BASIC sort is megnezzuk.

ROM_ORIG              macro from, len
	incbin "../tvc256kpp/binaries/tvc-256k++.bin", from, len
	endm

EXT_CODE              equ $C261  ; tvc-init.asm .ext_code
PRINT_CHAR_FN         equ $21    ; RST $30: karakter kiirasa (C)
TOKEN_COMMA           equ $A4    ; BASIC tokenek
TOKEN_EXT             equ $D1
PORT02_SHADOW         equ $0003
PORT03_SHADOW         equ $0B11
COLD_FLAG             equ $0B22
TVC256_IOPORT         equ $D800
REG_MENU_RETURN       equ $DF    ; TVC-IO-main-sys.h
MENU_RETURN_MAGIC     equ $4D
WAIT_RAM              equ $4000

	org $C000
	ROM_ORIG 0, EXT_CODE - $C000
	; eredetileg: pop hl / ld b,a / ld a,(PORT02_SHADOW)
	jp ext_entry
	nop
	nop
ext_continue:
	ROM_ORIG ext_continue - $C000, ext_entry - ext_continue

	org $D5A0                    ; ures ($75) terulet a 0. lapon
ext_entry:
	ld b, a                      ; kartya valaszto bitek (az eredeti is B-be teszi)
	ld a, h
	or a
	jr nz, .normal
	dec l
	jr nz, .normal

	; HL = 1. Volt vesszo az utasitasban? HL' a BASIC sorban a kovetkezo tokenre
	; mutat; ha visszafele elobb jon az EXT tokenje, mint vesszo, nincs parameter.
	exx
	push hl
	exx
	pop hl
	ld c, 12
.scan:
	dec hl
	ld a, (hl)
	cp TOKEN_COMMA
	jr z, to_menu
	cp TOKEN_EXT
	jr z, .normal
	dec c
	jr nz, .scan
	jr to_menu

.normal:
	pop hl                       ; az eredeti elso utasitasai
	ld a, (PORT02_SHADOW)
	jp ext_continue

to_menu:
	ld a, (PORT03_SHADOW)
	and $3F
	or b
	ld (PORT03_SHADOW), a
	ld a, $F0
	ld (PORT02_SHADOW), a
	ei
	ld hl, msg_menu
.print:
	ld a, (hl)
	or a
	jr z, .printed
	push hl
	ld c, a
	rst $30
	db PRINT_CHAR_FN
	pop hl
	inc hl
	jr .print
.printed:
	di
	; a kartya ujraindulasa alatt nincs kartya-ROM: a tobbi a TVC RAM-jabol fut
	ld a, (TVC256_IOPORT)
	ld c, a
	ld hl, wait_code
	ld de, WAIT_RAM
	push bc
	ld bc, wait_code_end - wait_code
	ldir
	pop bc
	jp WAIT_RAM

wait_code:                           ; csak relativ ugrasok!
	ld sp, WAIT_RAM + $0F00
	ld a, REG_MENU_RETURN
	out (c), a
	inc c
	ld a, MENU_RETURN_MAGIC
	out (c), a                   ; innentol a kartya ujraindul
	ld de, 3000                  ; ~3 mp
.wait:
	ld b, 0
.wait_inner:
	djnz .wait_inner
	dec de
	ld a, d
	or e
	jr nz, .wait
	ld a, $FF                    ; hideg RESET (mint tvc_boot.asm: cold_reset_code)
	ld (COLD_FLAG), a
	xor a
	out ($02), a
	jp 0
wait_code_end:

msg_menu:
	db "\r\nVissza a multi-emul", $90, "tor men", $97, "j", $91, "be...\r\n", 0   ; TVC ekezetek
ext_end:
	assert ext_end <= $D7C0
	ROM_ORIG ext_end - $C000, $3000 - (ext_end - $C000)
