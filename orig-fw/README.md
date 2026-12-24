# Eredeti TVC256k++ firmware (2. firmware-slot)

Ez a mappa az eredeti TVC256k++ kártya-firmware forrását tartalmazza:
[dikdom/tvc256kplusplus](https://github.com/dikdom/tvc256kplusplus),
`sources/firmware/TVC-IO`, **v0.25** (commit `da192ee`). Licenc: lásd
`tvc256kpp/LICENSE` (GPL-3.0; a saját fájlok MIT, a `psram.c` GPL-3.0-or-later).

A multi-emulátor firmware a kártya flash-én több firmware-t tárol, és a TVC
menüjéből lehet köztük váltani (lásd `src/fw_select.h`):

| Slot | Flash cím | Tartalom |
| :--- | :--- | :--- |
| 0 | `0x10000000` | multi-emulátor firmware (bekapcsoláskor ez indul) |
| 1 | `0x10080000` | eredeti TVC256k++ firmware (ez a mappa) |
| – | `0x10100000–` | a meglévő 15 MB-os LittleFS flash drive (nem változik) |

## Eltérések az eredetitől

- `tvc256kpp/linker/memmap_custom.ld`: a FLASH régió `0x10080000`-n kezdődik
  (512 kB), hogy a firmware a saját flash-címéről fusson. Címfordítást
  (RP2350 partíció/ATRANS) szándékosan nem használunk: az eredeti firmware a
  flash drive-ot abszolút XIP-címekről olvassa, ezt a címfordítás elrontaná.
- `TVC-IO-main-sys.c`: az egérsebesség tárolója (`MOUSE_SPEED_STORAGE_ADDR`) a
  `0x40000` flash-címről a saját slot utolsó szektorába (`0xFF000`) került. A régi
  cím a multi-emulátor képébe esik: az eredeti firmware az első induláskor kitörölt
  belőle 4 kB-ot, ezért utána az `EXT 0` nem hozta be a menüt (v0.22.1-ig).
- A Z80 kártya-ROM az eredeti repó előre fordított `binaries/tvc-256k++.bin`
  fájlja, az `EXT x,1` kiegészítéssel (lásd lent; az eredeti sjasm 0.42-vel készült a `Z80/*.asm` forrásból, ami azóta csak a
  sorvégekben változott).
- A közös könyvtárak (`lib/fatfs`, `lib/littlefs`, `lib/pico-pio-usb`,
  `lib/tinyusb-new`) bájtra azonosak az eredetivel, ezeket a repó gyökeréből
  használjuk.
- A repó CI-je GCC 13-mal fordít (az eredeti GCC 14.2-vel), így a kép ~4 kB-tal
  nagyobb lett és nem fért a 512 kB RAM-ba. Ezért a nem időkritikus fájlok
  (LittleFS, FAT, flash drive, zx7, USB-leírók) `-Os`-sel fordulnak; a
  buszkezelés, videó, hang, SID és PSRAM kód változatlanul `-O3`.

## Váltás és visszatérés

- TVC menü **[4] Eredeti 256k++ FW**, majd `I`: a kártya újraindul az eredeti
  firmware-rel, a TVC kb. 3 másodperc múlva hidegindítást csinál, és onnan az
  eredeti kártya működik (`EXT n` CLI, 256k RAM, flash drive, stb.).
- Az eredeti firmware a TVC dupla RESET-jére újraindítja a kártyát – ilyenkor is
  az eredeti marad.
- **Vissza a multi-emulátorra: `EXT x,1` a TVC BASIC-ben** (`x` ugyanaz a szám,
  mint a sima `EXT x` hívásnál, pl. `EXT 0,1`). A kártya újraindul, a TVC kb.
  3 másodperc múlva hidegindítást csinál. A sima `EXT x` továbbra is az eredeti
  parancssort (CLI) indítja. A TVC ki- és bekapcsolása is a menühöz visz vissza.
- Ehhez a Z80 kártya-ROM egy kis kiegészítést kapott
  ([`menu-return/menu-return.asm`](menu-return/menu-return.asm)): az upstream
  fájl üres részében futó kód a `REG_MENU_RETURN` (`0xDF`) regiszterbe ír, erre
  a `return_to_menu()` (`tvc-graphics.c`) indítja újra a kártyát.
- A menü jobb felső sarkában a `K:llrrRR` kód a legutóbbi váltás állapota
  (lépés + a kártya újraindulásának oka, lásd `src/fw_select.h`).

## Flash-elés

A build `256k-multi-fw.uf2` fájlja egyszerre írja be mindkét firmware-t (a flash
első 1 MB-jába; a LittleFS drive-ot nem érinti). A `256k-emulator-fw.uf2` csak
a 0. slotot írja; ha a 1. slot üres, a menüpont nem csinál semmit (a TVC
újraindul, és a multi-emulátor marad).
