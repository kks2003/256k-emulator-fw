#include "hbf_dos.h"
#include "hbf_boot.h"
#include "upm_reloc.h"
#include <string.h>

// Parts of hbf_boot.asm: offset and length at the start of the binary
#define UPM_SUM         0xABE89B6Du     // of the known UPM module

enum { PART_HOOK, PART_VT_LOADER, PART_UPM_LOADER, PART_STUBS, PART_VT_KEYS, PART_UPM_KEYS };
#define HOOK_ADDRESS    0x0F00u     // in the disk ROM
#define VT_LOADER_AT    0x0E80u     // unused bytes of the modules
#define UPM_LOADER_AT   0x0400u
#define VT_STUBS_AT     0x3D40u
#define VT_KEYS_AT      0x1000u     // seen at $D000
#define UPM_KEYS_AT     0x0600u     // seen at $4600
#define VT_SCAN_END     0x06B2u
#define UPM_SCAN_END    0x12A0u     // DJNZ / RET of the keyboard scans

// Addresses in page 0 (hbf_boot.asm prints them)
#define STUB_ENTER      0x3D43u
#define STUB_ENTER_I    0x3D4Du
#define STUB_LEAVE_I    0x3D53u
#define STUB_LEAVE      0x3D57u
#define STUB_DISK       0x3D61u
#define STUB_INT_END    0x3D6Bu

typedef struct { uint16_t at, expected, stub; } vt_patch_t;

// LD A,n / OUT (2),A pairs of the VT-DOS module: n, and what replaces them
static const vt_patch_t vt_patches[] = {
    { 0x00B3, 0x18, STUB_ENTER   },     // start: hardware init
    { 0x00C9, 0xB8, STUB_LEAVE   },
    { 0x2289, 0x18, STUB_ENTER_I },     // console and printer calls
    { 0x2292, 0xB8, STUB_LEAVE_I },
    { 0x264B, 0xF8, STUB_DISK    },     // variables in the disk card's RAM
    { 0x265A, 0xF8, STUB_DISK    },
    { 0x2661, 0x18, STUB_ENTER   },
    { 0x3F43, 0xF8, STUB_DISK    },     // interrupt
    { 0x3F50, 0x18, STUB_ENTER   },
    { 0x3F57, 0xB8, STUB_LEAVE   },
};

static uint16_t word(size_t at) {
    return (uint16_t)(hbf_boot[at] | hbf_boot[at + 1] << 8);
}

static void put_part(int part, uint8_t *dst) {
    memcpy(dst, hbf_boot + word((size_t)part * 4), word((size_t)part * 4 + 2));
}

static bool filled(const uint8_t *p, uint8_t v, size_t n) {
    while (n--) if (*p++ != v) return false;
    return true;
}

// The keyboard scan goes on at address `to` (KEYS_CODE in hbf_boot.asm)
static bool hook_keys(uint8_t *end, uint16_t to) {
    static const uint8_t expected[] = { 0x23, 0x10, 0xF5, 0xC9 };
    if (memcmp(end - 1, expected, sizeof(expected))) return false;
    end[0] = 0xC3;
    end[1] = (uint8_t)to;
    end[2] = (uint8_t)(to >> 8);
    return true;
}

static const char *prepare_rom(uint8_t *rom, uint16_t loader) {
    static const uint8_t last_step[] = { 0xF6, 0x80, 0xCD, 0x11, 0xC3 };
    if (memcmp(rom, "MOPS\x04""DISK", 9) || memcmp(rom + 0x30C, last_step, sizeof(last_step)) ||
        !filled(rom + HOOK_ADDRESS, 0, 0x100)) return "Nem VT-DOS 1.2 lemez-ROM";
    rom[0x30F] = HOOK_ADDRESS & 0xFF;
    rom[0x310] = 0xC0 | (HOOK_ADDRESS >> 8);
    put_part(PART_HOOK, rom + HOOK_ADDRESS);
    size_t src = HOOK_ADDRESS + word(26);
    rom[src] = (uint8_t)loader;
    rom[src + 1] = (uint8_t)(loader >> 8);
    return NULL;
}

static const char *prepare_vtdos(uint8_t *m) {
    static const char err[] = "Nem VT-DOS 1.2 programmodul";
    if (memcmp(m, "MOPS", 4) || memcmp(m + 0x2C, "VT-DOS", 6)) return err;
    if (!filled(m + 0x0E80, 0, 0x1180) || !filled(m + VT_STUBS_AT, 0, 0x80)) return err;
    for (size_t i = 0; i < sizeof(vt_patches) / sizeof(vt_patches[0]); i++) {
        const uint8_t *p = m + vt_patches[i].at;
        if (p[0] != 0x3E || p[1] != vt_patches[i].expected || p[2] != 0xD3 || p[3] != 0x02) return err;
    }
    for (size_t i = 0; i < sizeof(vt_patches) / sizeof(vt_patches[0]); i++) {
        uint8_t *p = m + vt_patches[i].at;
        p[0] = 0xCD;                    // CALL stub / NOP
        p[1] = (uint8_t)vt_patches[i].stub;
        p[2] = (uint8_t)(vt_patches[i].stub >> 8);
        p[3] = 0x00;
    }
    put_part(PART_STUBS, m + VT_STUBS_AT);
    put_part(PART_VT_LOADER, m + VT_LOADER_AT);
    if (!hook_keys(m + VT_SCAN_END, 0xC000u + VT_KEYS_AT)) return err;
    put_part(PART_VT_KEYS, m + VT_KEYS_AT);
    // IM 2 while the window shows the module: table $DE00-$DF00 -> $DDDD
    static const uint8_t handler[] = {
        0xF5, 0xE5,                                             // PUSH AF, PUSH HL
        0x21, (uint8_t)STUB_INT_END, STUB_INT_END >> 8,         // LD HL,end of the interrupt
        0xC3, 0x2F, 0x3F,                                       // JP $3F2F
    };
    memcpy(m + 0x1DDD, handler, sizeof(handler));
    memset(m + 0x1E00, 0xDD, 0x101);
    return NULL;
}

static const char *prepare_upm(uint8_t *m) {
    static const char err[] = "Nem UPM programmodul";
    uint32_t sum = 0;
    for (size_t i = 0; i < HBF_MODULE_SIZE; i++) sum = (sum << 5) + sum + m[i];
    if (sum != UPM_SUM) return err;     // the table fits one version only
    for (size_t i = 0; i < sizeof(upm_reloc) / sizeof(upm_reloc[0]); i++) m[upm_reloc[i] + 1] += 0x40;
    // Paging: U0 and the second video bank in place of the cartridge and U1
    for (size_t i = 0; i + 4 < HBF_MODULE_SIZE; i++) {
        if (m[i] != 0x3E || (m[i + 1] != 0xA8 && m[i + 1] != 0x88)) continue;
        if ((m[i + 2] == 0xD3 && m[i + 3] == 0x02) ||
            (m[i + 2] == 0x32 && m[i + 3] == 0x12 && m[i + 4] == 0xFE)) m[i + 1] += 0x0C;
    }
    m[0x034D + 3] = 0xB4;               // first value of the paging variable
    static const uint8_t start[] = { 0x31, 0x00, 0xD8, 0x3E, 0xB4, 0xD3, 0x02, 0xC3, 0x86, 0x40 };
    memcpy(m + 0x007C, start, sizeof(start));
    m[0x0087] = m[0x009E] = 0xB4;
    static const uint8_t boot_a[] = { 0xC3, 0x19, 0xFE };           // no "*" prompt
    memcpy(m + 0x00E6, boot_a, sizeof(boot_a));
    static const uint8_t disk_card[] = { 0x0E, 0x10, 0xAF, 0xC9 };  // the loader writes the port
    memcpy(m + 0x02B2, disk_card, sizeof(disk_card));
    static const uint8_t constat[] = { 0x3A, 0xEB, 0xFE, 0xB7, 0xC9 };
    memcpy(m + 0x37F5, constat, sizeof(constat));   // the stack may be in U1 here
    put_part(PART_UPM_LOADER, m + UPM_LOADER_AT);
    if (!hook_keys(m + UPM_SCAN_END, 0x4000u + UPM_KEYS_AT)) return err;
    put_part(PART_UPM_KEYS, m + UPM_KEYS_AT);
    return NULL;
}

const char *hbf_dos_prepare(hbf_system_t system, uint8_t *rom, uint8_t *module) {
    const char *err = prepare_rom(rom, 0xC000u + (system == HBF_UPM ? UPM_LOADER_AT : VT_LOADER_AT));
    if (!err && system == HBF_VTDOS) err = prepare_vtdos(module);
    if (!err && system == HBF_UPM) err = prepare_upm(module);
    return err;
}
