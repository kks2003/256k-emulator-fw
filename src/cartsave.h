#ifndef CARTSAVE_H
#define CARTSAVE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// -----------------------------------------------------------------------------
// Battery-backed cartridge RAM (Game Boy, Master System, Game Gear, NES), kept on
// the pendrive next to the ROM: "Game.gb" -> "Game.sav".
// -----------------------------------------------------------------------------
// Everything runs on Core 0. The file is written when the game has finished
// changing its RAM (no change between two looks, 2 s apart), and at once when
// the Commander opens, the emulator stops or the TVC is reset. A game that
// uses the RAM all the time as work RAM is only saved in the latter cases.
//
// The new contents go to "Game.sv~" first, which then replaces the .sav: if the
// TVC is switched off meanwhile, one of the two files is always complete.

typedef struct {
    char path[232];        // of the .sav file; "" = nothing to save
    uint8_t *ram;
    uint32_t size;
    bool trim;             // write only the used 8 / 16 / 32 kB
    volatile bool touched; // the game may have written to the RAM
    uint32_t saved_hash;   // contents of the file (or of the fresh RAM)
    uint32_t seen_hash;    // at the last look
} cartsave_t;

extern cartsave_t cartsave_gb, cartsave_sms, cartsave_nes;

// Attach the RAM (already filled with its power-on contents) to the save file
// of rom_path and read the file, if there is one. Returns NULL or an error
// text; then nothing will be written, so the file on the pendrive stays safe.
const char *cartsave_attach(cartsave_t *s, const char *rom_path, uint8_t *ram, size_t size, bool trim);

// Another cartridge is coming: forget the old one (flush it before).
void cartsave_detach(cartsave_t *s);

// From the main loop, as often as you like.
void cartsave_poll(void);

// Write whatever has changed now. Returns false if that failed.
bool cartsave_flush(void);

#endif // CARTSAVE_H
