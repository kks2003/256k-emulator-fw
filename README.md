# 256k-emulator-fw

**Multi-Emulator Firmware a Videoton TVC256k++ bővítőkártyához (Raspberry Pi RP2350B MCU)**  
**Verzió: `v0.1.2`** *(Teljes z80emu ciklushelyes CPU maggal, Sinclair 48K boot és snapshot támogatással)*

---

## 🎯 Célkitűzés

A projekt célja, hogy a **Videoton TVC** számítógéphez készült **TVC256k++ bővítőkártya** hardveres képességeit (RP2350B kétmagos mikrokontroller, 8 MB PSRAM, 16 MB Flash, hardveres videó overlay) kihasználva **klasszikus retro rendszereket emuláljon** közvetlenül a TVC-n.

A TVC számítógép ebben a felállásban egy intelligens „retro terminálként” működik:
- **Kijelző:** A TVC monitorán / TV-jén jelenik meg az emulált gép képe a kártya hardveres RGB overlay-e segítségével.
- **Billentyűzet:** A TVC saját fizikai billentyűzete vezérli az emulált játékokat és rendszereket.
- **Autoboot:** A kártya beépített I/O ROM-jából (`$C000–$DFFF`) a TVC bekapcsoláskor azonnal, automatikusan elindítja a bridge kódot — külső kazettás vagy lemezes betöltésre **nincs szükség**.
- **Meglévő adatok védelme:** A firmware kizárólag a Flash memória első 1 MB-ját használja, a meglévő 15 MB-os LittleFS Flash meghajtó tartalmát **nem bántja és nem törli**.

---

## 🕹️ Támogatott és tervezett rendszerek

| Rendszer | Felbontás | Natív illeszkedés | Státusz |
| :--- | :---: | :---: | :---: |
| **Sinclair ZX Spectrum 48K** | **256 × 192** | **100% pixel-pontos (24 px border)** | 🟢 Kész / Tesztelés alatt |
| **Nintendo Game Boy (Classic)** | 160 × 144 | Középre zárt ablakban kerettel | 🟡 Tervezett |
| **ColecoVision / Sega SG-1000** | 256 × 192 | 100% pixel-pontos | 🟡 Tervezett |
| **Commodore VIC-20** | 176 × 184 | Kényelmesen elfér a 256 pixelben | 🟡 Tervezett |

---

## 🏗️ Rendszerarchitektúra

A mikrokontroller két magja szigorúan elválasztott feladatokat végez:

- **Core 0 — Host I/O és Videóvezérlés:**
  - TVC bővítőbusz kiszolgálása (Z80 busz időzítések, MREQ, IORQ).
  - 256×240 pixeles, 16 színű hardveres overlay pixelstream generálása a TVC 6.25 MHz órajeléhez és HSYNC jeléhez igazítva.
  - TVC billentyűzetmátrix olvasása és FIFO továbbítása Core 1 felé.
- **Core 1 — Emulációs Motor (ZX Spectrum):**
  - Ciklusszintű Z80 CPU emuláció (3.5 MHz).
  - Sinclair 48K ROM (16 KB) és RAM (48 KB).
  - ULA videóátalakítás: a 256×192-es Spectrum bitmap és színattribútumok valós idejű lefordítása a TVC 16 színű palettájára.
  - Port `$FE` kezelése (billentyűzet, beeper hang, keretszín).
  - `.SNA` snapshot betöltő támogatás.

---

## 📁 A repó struktúrája

```text
256k-emulator-fw/
├── CMakeLists.txt              # Pico SDK 2.x CMake konfiguráció
├── pico_sdk_import.cmake       # Raspberry Pi Pico SDK import
├── docs/                       # Részletes műszaki leírások
│   └── ARCHITECTURE.md         # Rendszerarchitektúra és memóriatérkép
├── src/
│   ├── main.c                  # Kétmagos indítás és főciklus
│   ├── tvc-overlay.pio         # PIO videó overlay generátor
│   ├── tvc-system.pio          # PIO buszvezérlő
│   ├── tvc-dbushandler.pio     # PIO adatbusz kezelő
│   ├── spectrum/               # ZX Spectrum 48K modul
│   │   ├── z80.h / z80.c       # Hordozható, ciklushelyes Z80 CPU mag
│   │   ├── spectrum.h / .c     # Spectrum 48K gépmodell és busz
│   │   ├── spectrum_ula.h / .c # ULA videorenderer (256x192 -> 256x240)
│   │   └── spectrum_rom.h      # Beágyazott Sinclair 48K ROM
│   └── tvc_rom/                # TVC oldali Z80 indítókód
│       ├── tvc_boot.asm        # Z80 forráskód (MOPS fejléc + billentyűzetolvasó)
│       └── tvc_boot_rom.h      # C fejlécbe ágyazott 12 KB I/O ROM
└── tools/
    ├── bin2c.py                # Bináris fájlok C headerbe konvertálása
    └── build_tvc_boot.py       # TVC boot ROM fordító és csomagoló
```

---

## ⌨️ TVC Billentyűzet- és Botkormány-kiosztás

A TVC fizikai kezelőszervei (a beépített mikrókapcsolós botkormány és a billentyűzet) közvetlenül le vannak képezve a Spectrum és a Kempston interfészre:

| TVC Fizikai Gomb / Irány | ZX Spectrum 48K Funkció | Kempston Joystick (Port $1F) |
| :--- | :--- | :---: |
| **A..Z, 0..9** (magyar QWERTZ) | A gombon szereplő betű (a felső sorban lévő fizikai `Z` gomb a Spectrum `Z`-t, az alsó sorban lévő `Y` az `Y`-t üti) | - |
| **RETURN** | **ENTER** | - |
| **DEL** | **DELETE** (`Caps Shift + 0`) | - |
| **SPACE** | **SPACE** | - |
| **SHIFT** | `CAPS SHIFT` | - |
| **ALT / CTRL** | `SYMBOL SHIFT` | - |
| **ESC** | `BREAK` (`Caps Shift + Space`) | - |
| **ALT + ESC** | **Spectrum Reset** (újraindítás a 48K BASIC-be) | - |
| **INS** | **Gyors játékbetöltés** (beépített *Pooyan* azonnali indítása) | - |
| **Beépített TVC Botkormány: Fel** | Cursor UP (`Caps Shift + 7`) | Irány: Fel |
| **Beépített TVC Botkormány: Le** | Cursor DOWN (`Caps Shift + 6`) | Irány: Le |
| **Beépített TVC Botkormány: Balra** | Cursor LEFT (`Caps Shift + 5`) | Irány: Balra |
| **Beépített TVC Botkormány: Jobbra** | Cursor RIGHT (`Caps Shift + 8`) | Irány: Jobbra |
| **Beépített TVC Botkormány: Tűz** (benyomás) | Space / Tűzgomb | Tűzgomb |
| **Külső Botkormány (Joystick 2)** | Szabványos Kempston vezérlés | Teljes 4 irány + Tűz |

---

## ⚙️ Fordítás (Build)

### 1. Automatikus felhőbeli fordítás (GitHub Actions)
A tároló tartalmaz egy dedikált `.github/workflows/build.yml` munkafolyamatot. Minden `push` eseménykor a GitHub Actions szerver automatikusan előállítja a legfrissebb `256k-emulator-fw.uf2` fájlt, amely a **GitHub Actions -> Artifacts** menüpontból egyetlen kattintással letölthető!

### 2. Helyi fordítás (Local Build)
A projekt a hivatalos **Raspberry Pi Pico SDK 2.x**-et használja (`RP2350` célprocesszorral).

```bash
mkdir build
cd build
cmake -DPICO_BOARD=weact_studio_rp2350b_core ..
cmake --build .
```

A fordítás kimenete a `256k-emulator-fw.uf2` fájl.

---

## ⚡ Flashelés a kártyára

1. Vedd ki a kártyát a TVC-ből és kösd össze a PC-vel USB-C kábelen keresztül.
2. Helyezd BOOT módba (nyomd le a `BOOT` és `RST` gombokat, engedd fel a `RST`-t, majd a `BOOT`-ot).
3. Másold rá a lefordított `.uf2` fájlt a megjelenő meghajtóra (vagy használd a `picotool` segédprogramot).
4. Tedd vissza a kártyát a TVC-be és kapcsold be a gépet.

A kártya bekapcsoláskor automatikusan elindítja a Spectrum emulációt!

---

## 📜 Licenc

GPL-3.0 Licenc.
A Sinclair ZX Spectrum 48K ROM az Amstrad Ltd. engedélyével használható nem kereskedelmi célokra.
A TVC busz és PIO kódok a [dikdom/tvc256kplusplus](https://github.com/dikdom/tvc256kplusplus) projektből származnak.
