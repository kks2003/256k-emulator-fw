; ==============================================================================
; Disk mode: Z80 code that the card adds to the disk ROM and the DOS modules
; ==============================================================================
; sjasmplus --raw=hbf_boot.bin hbf_boot.asm, then tools/bin2c.py -> hbf_boot.h
; hbf_dos.c copies the parts (see the table at the start) to their places.
;
; Card I/O (base = $10 + $10 * slot): +9 write: what the window $C000-$DFFF shows
;   0 = disk ROM and RAM, 1/2 = first / second 8 kB of the DOS module,
;   $F0 = leave the disk mode;  +9 read: 0 = BASIC, 1 = start the DOS module

PORT_BANK     equ 9
HBF_SLOT_MEM  equ $DFFE        ; disk ROM variables: slot bits for port 3,
HBF_IO_BASE   equ $D02B        ; I/O base of the card
HBF_INIT_END  equ $C311        ; last step of the disk ROM's init
COLD_FLAG     equ $0B22
STUB_RAM      equ $8F00        ; U2
LOADER_RAM    equ $9000
MENU_RAM      equ $4000

	org 0
	dw hook_a, hook_b - hook_a
	dw vt_loader_a, vt_loader_b - vt_loader_a
	dw upm_loader_a, upm_loader_b - upm_loader_a
	dw stubs_a, stubs_b - stubs_a
	dw stub_port - $3D40 + 1, loader_src - $CF00 + 1

; ------------------------------------------------------------------------------
; Runs from the unused end of the disk ROM's first page, when its init is ready
; (the init calls $CF00 in place of $C311 and then runs $C311 once more)
; ------------------------------------------------------------------------------
hook_a:
	phase $CF00
hook:
	call HBF_INIT_END              ; SF = 1: first file table
	xor a
	call HBF_INIT_END              ; SF = 0: second one
	; TVC 64k+: the first video bank for the screen and both pages
	xor a
	out ($0F), a
	ld a, (HBF_IO_BASE)
	add a, PORT_BANK
	ld c, a
	; Keyboard row 7: ESC (bit 3) = back to the menu, SPACE (bit 5) = BASIC
	ld a, (HBF_SLOT_MEM)
	or 7
	out ($03), a
	ex (sp), hl
	ex (sp), hl
	in a, ($58)
	ld b, a
	ld a, (HBF_SLOT_MEM)
	out ($03), a
	bit 3, b
	jr z, to_menu
	bit 5, b
	jr z, .basic
	in a, (c)
	or a
	jr z, .basic
	push bc
	ld hl, load_stub
	ld de, STUB_RAM
	ld bc, load_stub_end - load_stub
	ldir
	pop bc
	call STUB_RAM                  ; comes back only if it cannot be started
.basic:
	xor a                          ; $C311 runs with SF = 0 after this
	ret

to_menu:
	push bc
	ld hl, menu_stub
	ld de, MENU_RAM
	ld bc, menu_stub_end - menu_stub
	ldir
	pop bc
	jp MENU_RAM

load_stub:                         ; at STUB_RAM, C = bank port
	ld a, 1
	out (c), a
	push bc
loader_src:
	ld hl, $0000                   ; place of the loader in the module window
	ld de, LOADER_RAM
	ld bc, $0100
	ldir
	pop bc
	jp LOADER_RAM
load_stub_end:

menu_stub:                         ; at MENU_RAM
	ld a, $F0
	out (c), a
	ld b, 0
.wait:
	djnz .wait
	ld a, $FF
	ld (COLD_FLAG), a
	xor a
	out ($02), a
	jp 0
menu_stub_end:
	assert $ <= $CFF0
	dephase
hook_b:

; ------------------------------------------------------------------------------
; VT-DOS: the module goes to U3 (page 0), the hardware part of it runs from the
; card's window instead of the cartridge (see the stubs)
; ------------------------------------------------------------------------------
vt_loader_a:
	phase LOADER_RAM
vt_loader:
	ld (.fail_sp + 1), sp
	ld sp, $8000                   ; U1: page 2 will show the video memory
	; U3 has to be usable in page 0 (64k+, or a modified 64k)
	ld a, $B0                      ; U0,U1,U2,U3
	out ($02), a
	ld hl, $C100
	ld (hl), $55
	ld a, $F8                      ; U3,U1,U2,card
	out ($02), a
	ld hl, $0100
	ld a, (hl)
	cp $55
	jr nz, .fail
	ld (hl), $AA
	ld a, $B0
	out ($02), a
	ld a, ($C100)
	cp $AA
	jr nz, .fail
	ld a, $F8
	out ($02), a
	push bc
	ld hl, $C08B
	ld de, $008B
	ld bc, $2000 - $008B
	ldir
	pop bc
	ld a, 2
	out (c), a
	push bc
	ld hl, $C000
	ld de, $2000
	ld bc, $1F6C
	ldir
	pop bc
	ld a, c
	ld (stub_port + 1), a
	; the TVC's own start-up, which sets the colours, is not over yet
	xor a
	out ($60), a
	ld a, $50                      ; green on black, as in BASIC
	out ($61), a
	ld hl, $FF09                   ; interrupts of the user programs
	ld ($3DFE), hl
	xor a
	out (c), a
	jp $008B
.fail:
	xor a
	out (c), a
	ld a, $F0
	out ($02), a
.fail_sp:
	ld sp, $0000
	ret
	assert $ <= LOADER_RAM + $100
	dephase
vt_loader_b:

; ------------------------------------------------------------------------------
; UPM: the module (moved to $4000) goes to the second bank of the video memory
; ------------------------------------------------------------------------------
upm_loader_a:
	phase LOADER_RAM
upm_loader:
	ld (.fail_sp + 1), sp
	ld sp, LOADER_RAM
	ld a, 1                        ; page 1: bank 1, page 2 and screen: bank 0
	out ($0F), a
	; is there a second video bank? (64k+)
	ld hl, $4000
	ld (hl), $55                   ; U1
	ld a, $F4                      ; U0,VID,U2,card
	out ($02), a
	ld (hl), $AA
	ld a, $F0
	out ($02), a
	ld a, (hl)
	cp $55
	jr nz, .fail
	ld a, $F4
	out ($02), a
	ld a, (hl)
	cp $AA
	jr nz, .fail
	push bc
	ld de, $4000
	ld hl, $C000
	ld bc, $2000
	ldir
	pop bc
	ld a, 2
	out (c), a
	push bc
	ld hl, $C000
	ld bc, $2000
	ldir
	pop bc
	xor a
	out (c), a
	ld a, c
	sub PORT_BANK
	ld ($42B3), a                  ; I/O base of the disk card
	jp $4004
.fail:
	xor a
	out ($0F), a
	out (c), a
	ld a, $F0
	out ($02), a
.fail_sp:
	ld sp, $0000
	ret
	assert $ <= LOADER_RAM + $100
	dephase
upm_loader_b:

; ------------------------------------------------------------------------------
; VT-DOS: window switching, in the unused bytes at $FD40 of the module (it is in
; U3, seen at $3D40 in page 0). All keep the flags and every register but A, as
; the LD A,n / OUT (2),A pairs do that they replace.
; ------------------------------------------------------------------------------
stubs_a:
	phase $3D40
stub_port:
	out ($00), a                   ; I/O port written by the loader
	ret
stub_enter:                        ; was: cartridge, now: module in the window
	ld a, 1
	call stub_port
	ld a, $D8                      ; U3,U1,VID,card
	out ($02), a
	ret
stub_enter_i:
	ld a, $DE                      ; interrupt table in the window
	ld i, a
	jr stub_enter
stub_leave_i:
	ld a, $FE                      ; interrupt table in U3
	ld i, a
stub_leave:
	ld a, 0
	call stub_port
	ld a, $B8                      ; U3,U1,U2,U3
	out ($02), a
	ret
stub_disk:
	ld a, 0
	call stub_port
	ld a, $F8                      ; U3,U1,U2,card
	out ($02), a
	ret
stub_int_end:                      ; end of an interrupt of the module
	call stub_enter
	pop hl
	pop af
	ei
	ret
	assert $ <= $3DFD
	dephase
stubs_b:
	display "enter ", /H, stub_enter, " enter_i ", stub_enter_i, " leave_i ", stub_leave_i, " leave ", stub_leave, " disk ", stub_disk, " int_end ", stub_int_end
