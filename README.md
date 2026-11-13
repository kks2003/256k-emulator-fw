# 256k-emulator-fw

**Multi-Emulator Firmware a Videoton TVC256k++ bővítőkártyához (Raspberry Pi RP2350B MCU)**  
**Verzió: `v0.17.2`** *(ZX Spectrum 48K, USB Commander .SNA/.Z80 betöltéssel, kísérleti Game Boy emuláció, és az eredeti TVC256k++ firmware választható 2. firmware-ként)*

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
| **Sinclair ZX Spectrum 48K / 128K** | **256 × 192** | **100% pixel-pontos (24 px border)** | 🟢 Kész / Tesztelés alatt |
| **Nintendo Game Boy (Classic)** | 160 × 144 | Középre zárt ablakban kerettel | 🟠 Kísérleti (Peanut-GB + minigb_apu hang) |
| **Sega SG-1000** | 256 × 192 | 100% pixel-pontos | 🟠 Kísérleti |
| **ColecoVision** | 256 × 192 | 100% pixel-pontos | 🟠 Kísérleti (BIOS a pendrive-ról) |
| **MSX1 (C-BIOS)** | 256 × 192 | 100% pixel-pontos | 🟠 Kísérleti |
| **Commodore VIC-20** | 176 × 184 | Kényelmesen elfér a 256 pixelben | 🟡 Tervezett |
| **Microkey Primo A-64** | 256 × 192 | 100% pixel-pontos | 🟠 Kísérleti (ROM a pendrive-ról) |
| **HT-1080Z** | 384 × 192 → 256 × 192 | 4 pixeles karaktercellák | 🟠 Kísérleti (ROM a pendrive-ról) |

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
| **SPACE** | **SPACE** (`SHIFT + SPACE` = `BREAK`) | - |
| **SHIFT** | `CAPS SHIFT` | - |
| **ALT** | `SYMBOL SHIFT` | - |
| **`,` / `.`** | `,` / `.` (`SYMBOL SHIFT + N / M`) | - |
| **É / Á / Ű** | **Virtuális tűzgomb** (mint a botkormány tűz gombja) | Tűzgomb |
| **LOCK** | **USB Commander** be/ki (snapshot betöltés pendrive-ról) | - |
| **ALT + ESC** | Kilépés a TVC menübe | - |
| **Beépített TVC Botkormány: Fel** | `7` | Irány: Fel |
| **Beépített TVC Botkormány: Le** | `6` | Irány: Le |
| **Beépített TVC Botkormány: Balra** | `5` | Irány: Balra |
| **Beépített TVC Botkormány: Jobbra** | `8` | Irány: Jobbra |
| **Beépített TVC Botkormány: Tűz** (benyomás) | `SPACE` és `0` | Tűzgomb |

**USB Commander:** a fájlok ábécérendben, elöl a mappák; a név mellett külön oszlopban a kiterjesztés (mappánál `DIR`), alul a pozíció (pl. `8/57`) és a betölthető típusok. FEL/LE lép, BAL/JOBB lapoz, RETURN / tűz / SPACE betölt vagy mappába lép, ESC / LOCK vissza. Az ékezetes fájlneveket (á é í ó ö ő ú ü ű) is helyesen mutatja és megnyitja (UTF-8 fájlnevek).

A billentyűk mátrixbeli helye a TVC dokumentációja (port `$03` / `$58`, 10×8 mátrix) és a MAME `tvc.cpp` alapján van beállítva.

### 🎵 ZX Spectrum 128K (menü [3])

A 128K-s Spectrum: 128 kB RAM (8 lapozható bank, 0x7FFD port), a két 128K ROM (az Amstrad engedélyével terjeszthető, a Fuse emulátor ROM-jai, MAME CRC-vel ellenőrizve) és az **AY-3-8912 hangchip** (3 hangcsatorna, zaj, burkológörbe; a regiszterírások a képkockán belüli pontos idejükön hatnak). A hang a kártya 16 bites DAC-ján szól, a csipogóval keverve.

- A 128K-s menüben a TVC SHIFT + 6 / 7 (= Spectrum CAPS SHIFT + 6 / 7) lép, ENTER választ.
- **Kazetta:** a USB Commander a `.TAP` és `.TZX` szalagképeket is betölti. A firmware újraindítja a gépet, és magától beírja a `LOAD ""`-t (48K), illetve a 128K menüjében a „Tape Loader”-t választja. A szalagjelet valódi impulzusokként adja az EAR bemenetre, ezért a gyorstöltős és egyedi betöltők is működnek (TZX: 10, 11, 12, 13, 14, 20, 24/25 blokkok; a 15, 18, 19 blokkokat átugorja). A szalag csak akkor halad, amikor egy betöltő olvassa (kb. 2 mp tétlenség után megáll, pl. többrészes játékoknál), és betöltés közben 8× gyorsan fut.
- A USB Commander (menü [4], vagy LOCK) a 128K-s `.SNA` (131103 / 147487 bájt) és `.Z80` (v2/v3, 128K) snapshotokat is betölti, és magától átvált 128K-ra; a 48K-s snapshotokhoz vissza 48K-ra.

### 🕹️ Sega SG-1000 (menü [8])

Sega SG-1000 PAL időzítéssel (50 Hz, mint a TVC): Z80, TMS9918A videochip (minden mód, sprite-ok, ütközés, 5. sprite jelzés), SN76489 hangchip a 16 bites DAC-on, 1 kB RAM, legfeljebb 48 kB-os cartridge. A cartridge-et (`.SG`) a USB Commander tölti be (LOCK).

- **Irányítás:** a beépített botkormány az 1., a külső (2.) botkormány a 2. kontroller; FIRE / **É** = 1. gomb, ACC / **Á** = 2. gomb; RETURN = PAUSE.
- A TMS9918 színeit a TVC 16 színéből a legközelebbi helyettesíti.

### 🕹️ ColecoVision (menü [9])

ColecoVision PAL időzítéssel: Z80, TMS9928A (a képkocka-megszakítás NMI), SN76489A hang, 1 kB RAM. A **BIOS-t** a pendrive `/roms/coleco.rom` fájljából tölti (8 kB), a cartridge-et (`.COL`, legfeljebb 32 kB) a USB Commander (LOCK).

- **Irányítás:** botkormány = 1. kontroller (a külső = 2.), FIRE / **É** = bal gomb, ACC / **Á** = jobb gomb, a 0–9 számgombok = számbillentyűzet, `*` gomb = `*`, `-`/`=` gomb = `#`.

### 🖥️ MSX1 (menü [M])

Európai (50 Hz-es) MSX1 a szabad **C-BIOS** 0.29a rendszerrel (BSD jellegű licenc, [lib/cbios/LICENSE](lib/cbios/LICENSE), http://cbios.sourceforge.net/): Z80, TMS9929A, AY-3-8910 hang, 64 kB RAM, slotok az openMSX C-BIOS_MSX1_EU konfigurációja szerint. A C-BIOS-ban nincs BASIC: a 1. slotba tett cartridge-et indítja.

- **Cartridge:** `.ROM` / `.MX1` a USB Commanderből (LOCK), legfeljebb 512 kB (a PSRAM-ban marad). Sima 8–64 kB-os ROM-ok és a Konami, Konami SCC (SCC hang nélkül), ASCII8, ASCII16 MegaROM-ok; a bankváltó típusát a firmware a ROM kódjából találja ki (mint az openMSX).
- **Irányítás:** billentyűk felirat szerint, DEL = BS, ALT = GRAPH, **Ö Ü Ó Ő Ú = F1…F5**, `^` = STOP, Í = TAB; a botkormány az MSX 1. joystickja és a kurzorbillentyűk, FIRE / É = A gomb (és SPACE), ACC / Á = B gomb.

### 🕹️ Sega Master System / Game Gear (menü [S] / [G])

Sega Master System (európai, PAL 50 Hz) és Game Gear: Z80, „mode 4” VDP (4 bites csempék, 64 sprite, görgetés, sor-megszakítás), SN76489 hang a Sega-féle zajgenerátorral, 8 kB RAM, Sega bankváltó (legfeljebb 32 kB cartridge RAM, mentés nélkül) és Codemasters bankváltó. BIOS nem kell. A cartridge-et (`.SMS` / `.GG`, legfeljebb 512 kB) a USB Commander tölti be (LOCK), a PSRAM-ban marad.
- A színeket (SMS: 64, Game Gear: 4096) a TVC 16 színéből a legközelebbivel mutatja. A Game Gear 160×144-es képe középen van.
- **Irányítás:** botkormány (beépített / külső 2) = 1. / 2. kontroller, FIRE / É = 1. gomb, ACC / Á = 2. gomb, RETURN = PAUSE (SMS) / START (Game Gear), LOCK = cartridge választó.
- A régi SG-1000 játékok (TMS9918 módok) az SG-1000 emulátoron futnak (menü [8]).

### 🔤 Jupiter Ace (menü [J])

Jupiter Ace (Jupiter Cantab, 1982): Z80 3,25 MHz, Forth a ROM-ban, 32×24 karakteres kép átdefiniálható karakterkészlettel, csipogó, 51 kB RAM (3 kB beépített + 48 kB bővítés). A hardver a MAME `cantab/jupace.cpp` alapján.
- **ROM:** a pendrive `/roms/jupace.rom` fájlja (8 kB; a MAME `rom-a.z1` + `rom-b.z2` egymás után).
- **Programok:** `.TAP` szalag a USB Commanderből (LOCK), utána az Ace-en `LOAD név` (szótár) vagy `0 0 BLOAD név` (bájtok). A szalag csak akkor halad, amikor az Ace olvassa, és gyorsítva (8×) töltődik.
- **Billentyűk:** felirat szerint (Spectrum-szerű kiosztás), SHIFT = SHIFT, ALT = SYMBOL SHIFT, DEL = DELETE, botkormány = kurzor (SHIFT + 5/6/7/8), FIRE / É = SPACE. A Forth szavak nagybetűsek: CAPS LOCK = SHIFT + 2.

### 💾 Amstrad CPC 6128 (menü [A])

Amstrad CPC 6128: Z80 4 MHz, 128 kB RAM, Gate Array (mode 0/1/2, 27 szín), CRTC 6845, 8255 PPI, AY-3-8912 hang, µPD765 lemezvezérlő `.DSK` lemezképekkel (szabványos és „EXTENDED” formátum). A hardver a CPCWiki leírásai alapján.
- **ROM-ok a pendrive-on:** `/roms/cpc6128.rom` (32 kB: OS + BASIC 1.1) és `/roms/amsdos.rom` (16 kB) – ugyanazok a fájlok, mint a MAME-ben / Caprice32-ben (az Amstrad engedélyezte a terjesztésüket emulátorokhoz).
- **Programok** a USB Commanderből (LOCK): `.DSK` – az A: meghajtóba kerül, a gép újraindul, és magától beírja a `RUN"név` parancsot (a lemez első BASIC / bináris programja; ha nincs ilyen, `CAT`); `.SNA` pillanatkép – azonnal indul. `.CDT` kazetta – a gép újraindul, beírja a `|TAPE`, `RUN"` parancsokat és leüt egy billentyűt; a szalag a kazettamotorral indul és áll, betöltés közben 8× gyorsan (a lemezkép és a kazetta ugyanazt a tárhelyet használja, egyszerre csak az egyik lehet betöltve). A lemezre írás csak a memóriában marad (nem menti a pendrive-ra).
- **Kép:** a 320 / 640 pont széles CPC képet a firmware a 256 pontos overlay-re kicsinyíti (a mode 0 és mode 1 játékok jól néznek ki, a 80 oszlopos mode 2 szöveg nehezen olvasható); a 27 színt a TVC 16 színéből a legközelebbivel mutatja.
- **Billentyűk:** felirat szerint; ALT = COPY, Ü = TAB, Ö = CAPS LOCK, Ó = CLR; botkormány = CPC joystick 1 és a kurzorbillentyűk, FIRE / É = tűz 1, ACC / Á = tűz 2; külső botkormány = joystick 2.

### 🎮 Game Boy (menü [5], kísérleti)

A ROM-ot (`.gb` / `.gbc`, csak DMG-kompatibilis játékok) a USB Commander tölti be a pendrive-ról a kártya 8 MB-os PSRAM-jába. Az emulátor a [Peanut-GB](https://github.com/deltabeard/Peanut-GB) (MIT) könyvtár. A kép 160×144 pixel, 4 szürke árnyalattal, középen. A hangot a Peanut-GB-hez készült [minigb_apu](https://github.com/deltabeard/Peanut-GB/tree/master/examples/sdl2/minigb_apu) (MIT) emulálja. Mentés (cartridge RAM a pendrive-ra) egyelőre nincs.

| TVC | Game Boy |
| :--- | :--- |
| Botkormány (beépített és külső) | D-pad |
| FIRE, **É**, X | A |
| ACC, **Á**, Z | B |
| RETURN | START |
| SPACE, **Ű** | SELECT |
| LOCK | ROM választó (Commander) |
| ALT + ESC | vissza a TVC menübe (a [5] utána ott folytatja) |

### 🇭🇺 Primo A-64 (menü [6])

Microkey Primo A-64/B-64 emuláció (2,5 MHz Z80, 48 kB RAM, 256×192 fekete-fehér kép, hang). A gép ROM-ját jogi okból nem tartalmazza a firmware: a pendrive `/roms/primo.rom` fájlját (16 kB; `primob64.rom` vagy `primoa64.rom` néven is jó) tölti be.

- **Programok:** LOCK → USB Commander (Primo mód). `.PTP` szalagkép vagy `.PRI` (`.PRG`) fájl: kiválasztás után a Primón `LOAD` – a szalag magától indul, amikor a Primo olvasni kezdi, és gyorsítva (8×) töltődik. A `.PRI`-t a firmware a [primotools](https://github.com/vargaviktor/primotools) `pri2ptp` eljárásával alakítja szalaggá. `.PP` fájl: azonnal betöltődik és elindul.
- **Források:** [primo.homeserver.hu](http://primo.homeserver.hu/) (PTP formátum), a primotools PTP→WAV átalakítója (szalagjel), MAME `primo.cpp` (hardver).
- **Billentyűk:** felirat szerint (a magyar ékezetes betűk is), DEL = CLS, ESC = BRK, ALT = UPPER, CTRL = CTR; a botkormány a kurzorbillentyűket adja, a tűz a SPACE-t.

### 🇭🇺 HT-1080Z (menü [7])

A HT-1080Z (TRS-80 Model I / System-80 kompatibilis iskolaszámítógép) emulációja: 1,77 MHz Z80, Level II BASIC, 48 kB RAM, 64×16 szöveg 2×3-as blokkgrafikával. A ROM-okat a pendrive `/roms` mappájából tölti: `ht1080z.rom` (14 kB: 3001+3002+3003+z13 egymás után) és opcionálisan `ht1080z_chr.rom` (2 kB karaktergenerátor; nélküle a Spectrum betűkészlete látszik).

- **Kép:** a 384 pixel széles képet 4 pixeles karaktercellákkal mutatja (64 oszlop = 256 pixel; a betűk középső két oszlopa összeolvad), 32 oszlopos módban 8 pixeles cellákkal.
- **Programok:** LOCK → USB Commander (HT-1080Z mód). `.CAS` szalagkép: a HT-n `CLOAD` (BASIC) vagy `SYSTEM` (gépi kód) – a szalag a kazettamotorral indul és áll, gyorsítva (8×). `.CMD` fájl: azonnal betöltődik és elindul.
- **Billentyűk:** felirat szerint; DEL = ←, ESC = BREAK, CTRL = CLEAR; a botkormány a nyilakat adja, a tűz a SPACE-t.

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

A fordítás kimenetei:
- `256k-multi-fw.uf2` – **ezt érdemes flash-elni**: a multi-emulátor és az eredeti TVC256k++ firmware együtt (lásd lent).
- `256k-emulator-fw.uf2` – csak a multi-emulátor (0. slot).
- `tvc256kpp-orig.uf2` – csak az eredeti firmware a 0x10080000 címre (1. slot).

---

## ⚡ Flashelés a kártyára

1. Vedd ki a kártyát a TVC-ből és kösd össze a PC-vel USB-C kábelen keresztül.
2. Helyezd BOOT módba (nyomd le a `BOOT` és `RST` gombokat, engedd fel a `RST`-t, majd a `BOOT`-ot).
3. Másold rá a lefordított `.uf2` fájlt a megjelenő meghajtóra (vagy használd a `picotool` segédprogramot).
4. Tedd vissza a kártyát a TVC-be és kapcsold be a gépet.

A TVC BASIC-ből az `EXT n` paranccsal jön elő a menü (`n` = a kártya foglalatának sorszáma, jobbról balra 0–3).

A menüben a **fel/le kurzorbillentyűkkel (vagy a botkormánnyal)** lehet lépni, **ENTER, tűzgomb vagy SPACE** indítja a kijelölt pontot (sárga sáv). Gyorsgombok:

| Gomb | Menüpont |
|---|---|
| 1 | Eredeti 256k++ firmware |
| 2 | ZX Spectrum 48K |
| 3 | ZX Spectrum 128K |
| 4 | Spectrum USB Commander |
| 5 | Game Boy |
| 6 | Primo A-64 |
| 7 | HT-1080Z |
| 8 | Sega SG-1000 |
| 9 | ColecoVision |
| M | MSX1 (C-BIOS) |
| S | Sega Master System |
| G | Sega Game Gear |
| J | Jupiter Ace |
| A | Amstrad CPC 6128 |
| B / ESC | vissza a TVC BASIC-be |

A menü a legutóbb választott ponton nyílik meg újra. Az eredeti firmware-re váltás kérdésére `I` vagy RETURN = igen.

A menü a valódi TVC ROM alatt is tesztelhető az [Ep128web](https://kks2003.github.io/Ep128web/) emulátorban (RAM-ba fordítva, `X=USR(...)`-val indítva):

```bash
node tools/test_menu_ep128web.js ep128emu_roms-2.0.11.bin '[{"key":"ArrowDown"},{"key":"Joy1Fire"}]' menu_
```

### Több firmware a kártyán

A `256k-multi-fw.uf2` a flash első 1 MB-jába két firmware-t ír; a meglévő 15 MB-os LittleFS flash drive-ot nem érinti:

| Slot | Flash cím | Firmware |
| :--- | :--- | :--- |
| 0 | `0x10000000` | multi-emulátor (bekapcsoláskor ez indul) |
| 1 | `0x10080000` | eredeti TVC256k++ firmware v0.25 ([dikdom/tvc256kplusplus](https://github.com/dikdom/tvc256kplusplus)) |

A menü első, **[1] Eredeti 256k++ firmware** pontja (megerősítés: `I`) újraindítja a kártyát az eredeti firmware-rel, a TVC pedig kb. 3 másodperc múlva hidegindítást csinál. Visszatérés a multi-emulátorra: **a TVC ki- és bekapcsolásával**. Részletek: [`orig-fw/README.md`](orig-fw/README.md), [`src/fw_select.h`](src/fw_select.h).

---

## 📜 Licenc

GPL-3.0 Licenc.
A Sinclair ZX Spectrum 48K és 128K ROM-ok az Amstrad engedélyével terjeszthetők.
A C-BIOS (MSX) a saját BSD jellegű licence alatt áll: lásd [lib/cbios/LICENSE](lib/cbios/LICENSE).
A TVC busz és PIO kódok a [dikdom/tvc256kplusplus](https://github.com/dikdom/tvc256kplusplus) projektből származnak.
