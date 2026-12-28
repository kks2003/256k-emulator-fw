# 256k-emulator-fw

**Multi-emulátor firmware a Videoton TVC256k++ bővítőkártyához (Raspberry Pi RP2350B)**  
**Verzió: `v0.24.2`** – 15 gép (ZX Spectrum 48K/128K, Game Boy, Primo A-64, HT-1080Z, Sega SG-1000, ColecoVision, MSX1, Sega Master System, Game Gear, Nintendo NES, Atari 2600, Jupiter Ace, Sinclair ZX81, Amstrad CPC 6128), USB pendrive-ról betöltve, lemezes mód a TVC saját VT-DOS és UPM rendszeréhez, és az eredeti TVC256k++ firmware választható második firmware-ként.

---

## 🎯 Célkitűzés

A projekt célja, hogy a **Videoton TVC** számítógéphez készült **TVC256k++ bővítőkártya** hardveres képességeit (RP2350B kétmagos mikrokontroller, 8 MB PSRAM, 16 MB flash, hardveres videó overlay) kihasználva **klasszikus retro gépeket emuláljon** közvetlenül a TVC-n.

A TVC ebben a felállásban „retro terminálként” működik:
- **Kép:** a TVC monitorán / TV-jén jelenik meg az emulált gép képe, a kártya hardveres overlay-én (256×240 pont, 16 szín). Az overlay körül a TVC kerete fekete.
- **Hang:** a kártya 16 bites PWM DAC-ja, 44,1 kHz-en, folyamatos lejátszással a TVC képkocka-üteméhez igazítva.
- **Billentyűzet:** a TVC saját billentyűzete és botkormánya (a külső botkormány is) vezérli az emulált gépet.
- **Programok:** USB pendrive-ról, a beépített USB Commanderrel (snapshot, cartridge, kazetta- és lemezkép).
- **Menü:** a kártya I/O ROM-jában (`$C000–$DFFF`); a TVC BASIC-ből az `EXT n` paranccsal jön elő.
- **Meglévő adatok védelme:** a firmware a flash első 1 MB-ját használja, a meglévő 15 MB-os LittleFS flash meghajtót **nem bántja**.

---

## 🕹️ Gépek

| Menü | Gép | Programok | ROM a pendrive `/roms/` mappájában | Valódi kártyán |
| :---: | :--- | :--- | :--- | :---: |
| 1 | Eredeti TVC256k++ firmware | – | – | ✅ |
| 2 / 3 | ZX Spectrum 48K / 128K | `.SNA` `.Z80` `.TAP` `.TZX` | – (beépített) | ✅ 48K |
| 4 | Atari 2600 | `.A26` `.BIN` | – | ⏳ |
| 5 | Nintendo Game Boy | `.GB` `.GBC` (DMG) | – | ✅ kép és hang |
| 6 | Microkey Primo A-64 | `.PTP` `.PRI` `.PP` | `primo.rom` | ⏳ |
| 7 | HT-1080Z | `.CAS` `.CMD` | `ht1080z.rom`, `ht1080z_chr.rom` | ⏳ |
| 8 | Sega SG-1000 | `.SG` | – | ✅ |
| 9 | ColecoVision | `.COL` | `coleco.rom` | ⏳ |
| M | MSX1 (C-BIOS) | `.ROM` `.MX1` | – (beépített C-BIOS) | ⏳ |
| S | Sega Master System | `.SMS` | – | ⏳ |
| N | Nintendo NES | `.NES` | – | ⏳ |
| G | Sega Game Gear | `.GG` | – | ⏳ |
| J | Jupiter Ace | `.TAP` | `jupace.rom` | ⏳ |
| Z | Sinclair ZX81 (16 kB) | `.P` `.P81` `.81` | `zx81.rom` | ⏳ |
| A | Amstrad CPC 6128 | `.DSK` `.CDT` `.SNA` | `cpc6128.rom`, `amsdos.rom` | ⏳ |
| V | VT-DOS 1.2 (a TVC-n fut) | `.DSK` `.IMG` lemezkép | `hbf.rom` (1.2), `vtdos12.rom` | ✅ |
| U | UPM (a TVC-n fut) | `.DSK` `.IMG` lemezkép | `hbf.rom` (1.2), `upm.rom` | ✅ |

✅ = a valódi kártyán kipróbálva, ⏳ = hoszt-tesztelve, a kártyás teszt még hátravan.

**Betöltés:** a futó gépben a **LOCK** nyitja meg a USB Commandert, amely csak az adott gép fájljait listázza. A Spectrum kazettáinál (`LOAD ""` / Tape Loader) és a CPC lemezeinél és kazettáinál (`RUN"név`, `|TAPE`) a firmware magától beírja a betöltő parancsot; a Primón (`LOAD`), a HT-1080Z-n (`CLOAD` / `SYSTEM`) és a Jupiter Ace-en (`LOAD név`, `0 0 BLOAD név`) a felhasználónak kell. A cartridge-ek és a snapshotok azonnal indulnak. A kazettás betöltés 8× gyorsítva fut. A CPC lemezre írt adat nem kerül vissza a pendrive-ra.

**Spectrum gyorsmentés:** játék közben a **LOCK** megnyitja a Commandert, ott az **M** gomb elmenti a gép teljes állapotát az éppen látható mappába, a betöltött játék nevével és sorszámmal (`Játék 01.sna`, `Játék 02.sna` …). Folytatás: a mentett `.sna` betöltése. 48K és 128K módban is működik, a fájlt más Spectrum emulátorok is olvassák; magnós betöltés közben nem érdemes menteni, mert a szalag helyzete nem kerül bele.

**Játékmentés (Game Boy, Master System, Game Gear, NES):** az elemes memóriájú cartridge-ek mentése a ROM mellé kerül, azonos névvel, `.sav` kiterjesztéssel (`Játék.gb` → `Játék.sav`), és a játék következő betöltésekor magától visszatöltődik. A firmware kb. 2–4 másodperccel azután ír, hogy a játék befejezte a mentést, valamint LOCK, ALT + ESC és RESET esetén; kikapcsolás előtt ezt várd meg. Az új mentés előbb `.sv~` néven készül el, így írás közbeni áramszünetnél a régi megmarad. Részletek: [`src/cartsave.h`](src/cartsave.h).

---

## 🏗️ Rendszerarchitektúra

- **Core 1 – TVC busz és videó:** a TVC bővítőbusz kiszolgálása GPIO megszakításból (I/O ROM, kártya-RAM, portok, billentyűmátrix), és a 256×240-es, 16 színű overlay soronkénti kiadása PIO-val és DMA-val, a TVC 6,25 MHz-es órajeléhez, VSYNC és BORDER jeleihez igazítva. Az overlay sorpuffere a Core 1 saját SCRATCH_X memóriájában van.
- **Core 0 – emulátorok és USB:** az USB host (pico-pio-usb, pendrive), a USB Commander, az emulált gépek (képkockánként a TVC VSYNC-re), a hang (DMA gyűrűpuffer a PWM DAC-ra).
- **Közös modulok:** Z80 mag (`src/spectrum/z80emu.c`, 1 kB-os lapozó busz: `z80bus.h`), TMS9918, SN76489, AY-3-8912, közös 128 kB-os gép-RAM, PSRAM-területek (`emu_mem.h`), ROM-betöltés a pendrive-ról (`sysrom.c`).

---

## 📁 A repó felépítése

```text
256k-emulator-fw/
├── CMakeLists.txt            # Pico SDK 2.x (RP2350B, copy_to_ram)
├── src/
│   ├── main.c                # két mag, TVC busz, overlay, hang, parancsok
│   ├── commander.c           # USB Commander (fájlválasztó)
│   ├── cartsave.c            # játékmentés (.sav) a pendrive-ra
│   ├── fw_select.c           # firmware-slotok (eredeti 256k++ indítása)
│   ├── tvc-*.pio             # PIO: busz, overlay
│   ├── tvc_rom/              # TVC oldali menü (Z80, sjasmplus) és C fejléce
│   ├── spectrum/             # Z80 mag, Spectrum 48K/128K, ULA, kazetta (TAP/TZX)
│   ├── gameboy.c             # Game Boy (Peanut-GB + minigb_apu)
│   ├── primo/  ht1080z/  sg1000/  coleco/  msx/  sms/  jupace/  cpc/  nes/  a2600/  zx81/  hbf/
│   ├── m6502.c               # 6502 mag (NES, Atari 2600)
│   ├── tms9918.c  sn76489.c  ay8912.c
│   └── emu_mem.c  sysrom.c  usb_host.c
├── lib/                      # Peanut-GB, minigb_apu, C-BIOS, FatFs, LittleFS, TinyUSB, pico-pio-usb
├── firmware/                 # a lefordított firmware (.uf2), flash-elésre kész
├── orig-fw/                  # az eredeti TVC256k++ firmware (1. slot)
└── tools/                    # bin2c, a két firmware összefűzése, menüteszt Ep128web-ben
```

---

## ⌨️ ZX Spectrum billentyűzet és botkormány

A TVC fizikai kezelőszervei (a beépített botkormány és a billentyűzet) közvetlenül le vannak képezve a Spectrum billentyűzetére és a Kempston interfészre:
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
| **LOCK** | **USB Commander** be/ki (snapshot / kazetta betöltés pendrive-ról) | - |
| **ALT + ESC** | Kilépés a TVC menübe | - |
| **Beépített TVC Botkormány: Fel** | `7` | Irány: Fel |
| **Beépített TVC Botkormány: Le** | `6` | Irány: Le |
| **Beépített TVC Botkormány: Balra** | `5` | Irány: Balra |
| **Beépített TVC Botkormány: Jobbra** | `8` | Irány: Jobbra |
| **Beépített TVC Botkormány: Tűz** (benyomás) | `SPACE` és `0` | Tűzgomb |

**USB Commander:** a fájlok ábécérendben, elöl a mappák; a név mellett külön oszlopban a kiterjesztés (mappánál `DIR`), alul a pozíció (pl. `8/57`) és a betölthető típusok. FEL/LE lép, BAL/JOBB lapoz, RETURN / tűz / SPACE betölt vagy mappába lép, ESC / LOCK vissza. Egy mappából legfeljebb 2000 bejegyzést mutat, és újranyitáskor a legutóbb betöltött fájlon áll. Az ékezetes fájlneveket (á é í ó ö ő ú ü ű) is helyesen mutatja és megnyitja (UTF-8 fájlnevek).

A billentyűk mátrixbeli helye a TVC dokumentációja (port `$03` / `$58`, 10×8 mátrix) és a MAME `tvc.cpp` alapján van beállítva.

### 🎵 ZX Spectrum 128K (menü [3])

A 128K-s Spectrum: 128 kB RAM (8 lapozható bank, 0x7FFD port), a két 128K ROM (az Amstrad engedélyével terjeszthető, a Fuse emulátor ROM-jai, MAME CRC-vel ellenőrizve) és az **AY-3-8912 hangchip** (3 hangcsatorna, zaj, burkológörbe; a regiszterírások a képkockán belüli pontos idejükön hatnak). A hang a kártya 16 bites DAC-ján szól, a csipogóval keverve.

- A 128K-s menüben a TVC SHIFT + 6 / 7 (= Spectrum CAPS SHIFT + 6 / 7) lép, ENTER választ.
- **Kazetta:** a USB Commander a `.TAP` és `.TZX` szalagképeket is betölti. A firmware újraindítja a gépet, és magától beírja a `LOAD ""`-t (48K), illetve a 128K menüjében a „Tape Loader”-t választja. A szalagjelet valódi impulzusokként adja az EAR bemenetre, ezért a gyorstöltős és egyedi betöltők is működnek (TZX: 10, 11, 12, 13, 14, 20, 24/25 blokkok; a 15, 18, 19 blokkokat átugorja). A szalag csak akkor halad, amikor egy betöltő olvassa (kb. 2 mp tétlenség után megáll, pl. többrészes játékoknál), és betöltés közben 8× gyorsan fut.
- A USB Commander (LOCK) a 128K-s `.SNA` (131103 / 147487 bájt) és `.Z80` (v2/v3, 128K) snapshotokat is betölti, és magától átvált 128K-ra; a 48K-s snapshotokhoz vissza 48K-ra.

### 🕹️ Sega SG-1000 (menü [8])

Sega SG-1000 PAL időzítéssel (50 Hz, mint a TVC): Z80, TMS9918A videochip (minden mód, sprite-ok, ütközés, 5. sprite jelzés), SN76489 hangchip a 16 bites DAC-on, 1 kB RAM, legfeljebb 48 kB-os cartridge. A cartridge-et (`.SG`) a USB Commander tölti be (LOCK).

- **Irányítás:** a beépített botkormány az 1., a külső (2.) botkormány a 2. kontroller; FIRE / **É** = 1. gomb, ACC / **Á** = 2. gomb; RETURN = PAUSE.
- A TMS9918 színeit a TVC 16 színéből a legközelebbi helyettesíti. A kép soronként készül (a kép közepén váltott regiszterek is látszanak). Az eredeti japán gépek 60 Hz-esek, itt 50 Hz-en futnak, ezért kissé lassabbak.

### 🕹️ ColecoVision (menü [9])

ColecoVision PAL időzítéssel: Z80, TMS9928A (a képkocka-megszakítás NMI), SN76489A hang, 1 kB RAM. A **BIOS-t** a pendrive `/roms/coleco.rom` fájljából tölti (8 kB), a cartridge-et (`.COL`, legfeljebb 32 kB) a USB Commander (LOCK).

- **Irányítás:** botkormány = 1. kontroller (a külső = 2.), FIRE / **É** = bal gomb, ACC / **Á** = jobb gomb, a 0–9 számgombok = számbillentyűzet, `*` gomb = `*`, `-`/`=` gomb = `#`.

### 🖥️ MSX1 (menü [M])

Európai (50 Hz-es) MSX1 a szabad **C-BIOS** 0.29a rendszerrel (BSD jellegű licenc, [lib/cbios/LICENSE](lib/cbios/LICENSE), http://cbios.sourceforge.net/): Z80, TMS9929A, AY-3-8910 hang, 64 kB RAM, slotok az openMSX C-BIOS_MSX1_EU konfigurációja szerint. A C-BIOS-ban nincs BASIC: a 1. slotba tett cartridge-et indítja.

- **Cartridge:** `.ROM` / `.MX1` a USB Commanderből (LOCK), legfeljebb 512 kB (a PSRAM-ban marad). Sima 8–64 kB-os ROM-ok és a Konami, Konami SCC (SCC hang nélkül), ASCII8, ASCII16 MegaROM-ok; a bankváltó típusát a firmware a ROM kódjából találja ki (mint az openMSX).
- **Irányítás:** billentyűk felirat szerint, DEL = BS, ALT = GRAPH, **Ö Ü Ó Ő Ú = F1…F5**, `^` = STOP, Í = TAB; a botkormány az MSX 1. joystickja és a kurzorbillentyűk, FIRE / É = A gomb (és SPACE), ACC / Á = B gomb.

### 🕹️ Sega Master System / Game Gear (menü [S] / [G])

Sega Master System (európai, PAL 50 Hz) és Game Gear: Z80, „mode 4” VDP (4 bites csempék, 64 sprite, görgetés, sor-megszakítás), SN76489 hang a Sega-féle zajgenerátorral, 8 kB RAM, Sega bankváltó (legfeljebb 32 kB cartridge RAM, `.sav` mentéssel) és Codemasters bankváltó. BIOS nem kell. A cartridge-et (`.SMS` / `.GG`, legfeljebb 512 kB) a USB Commander tölti be (LOCK), a PSRAM-ban marad.
- A színeket (SMS: 64, Game Gear: 4096) a TVC 16 színéből a legközelebbivel mutatja. A Game Gear 160×144-es képe középen van.
- **Irányítás:** botkormány (beépített / külső 2) = 1. / 2. kontroller, FIRE / É = 1. gomb, ACC / Á = 2. gomb, RETURN = PAUSE (SMS) / START (Game Gear), LOCK = cartridge választó.
- A régi SG-1000 játékok (TMS9918 módok) az SG-1000 emulátoron futnak (menü [8]).

### 🔤 Jupiter Ace (menü [J])

Jupiter Ace (Jupiter Cantab, 1982): Z80 3,25 MHz, Forth a ROM-ban, 32×24 karakteres kép átdefiniálható karakterkészlettel, csipogó, 51 kB RAM (3 kB beépített + 48 kB bővítés). A hardver a MAME `cantab/jupace.cpp` alapján.
- **ROM:** a pendrive `/roms/jupace.rom` fájlja (8 kB; a MAME `rom-a.z1` + `rom-b.z2` egymás után).
- **Programok:** `.TAP` szalag a USB Commanderből (LOCK), utána az Ace-en `LOAD név` (szótár) vagy `0 0 BLOAD név` (bájtok). A szalag csak akkor halad, amikor az Ace olvassa, és gyorsítva (8×) töltődik.
- **Billentyűk:** felirat szerint (Spectrum-szerű kiosztás), SHIFT = SHIFT, ALT = SYMBOL SHIFT, DEL = DELETE, botkormány = kurzor (SHIFT + 5/6/7/8), FIRE / É = SPACE. A Forth szavak nagybetűsek: CAPS LOCK = SHIFT + 2.

### 🕹️ Atari 2600 (menü [4])

Az Atari Video Computer System (1977): 6507 processzor, a TIA kép- és hangchip, 128 bájt RAM. ROM nem kell hozzá. Saját kód (`src/a2600/`): a TIA a valódi chip számlálóival, képpontonként működik (HMOVE, sor közbeni írások, ütközések), valódi gépen ellenőrzött nyilvános tesztprogramokkal és szabad játékokkal próbálva.

- **Cartridge:** `.a26` / `.bin`, legfeljebb 64 kB; a bankváltót a firmware a méretből és a kódból ismeri fel: 2K, 4K, CommaVid, F8, F6, F4 (Superchip RAM-mal is), FA, E0, E7, FE, 3F, 3E, EF, F0, DPC (Pitfall II). Az ARM processzort tartalmazó mai cartridge-ek (DPC+, CDF) és a Supercharger kazetták nem mennek.
- **Irányítás:** beépített botkormány = 1. játékos, külső = 2.; FIRE / É / X = tűz, **RETURN = RESET (start)**, SZÓKÖZ / Ű = SELECT (játékváltozat), 1 / 2 = az 1. / 2. játékos nehézsége, 3 = színes / fekete-fehér, P = botkormány vagy tekerő (paddle) – ilyenkor a botkormány bal / jobb forgatja a gombot, LOCK = Commander.
- **Kép:** 160 pont széles kép 256-ra nyújtva, a 128 szín a TVC 16 színére kerekítve. Az amerikai (NTSC, 60 Hz) és az európai (PAL, 50 Hz) játékokat a firmware magától megkülönbözteti.

### ⬛ Sinclair ZX81 (menü [Z])

Sinclair ZX81 16 kB RAM-mal (50 Hz): Z80 3,25 MHz-en, a képet itt is maga a processzor rajzolja az ULA logikájával, ezért a FAST és a SLOW mód és a szoftveres trükkök is a valódi módon működnek. A ROM-ot a pendrive `/roms/zx81.rom` fájljából tölti (8 kB).

- **ROM:** az [Open81](https://github.com/cheveron/open81) projekt GPL v2 licenccel közzétett forrásából fordítható; az eredmény bájtra egyezik az eredeti gép 2. változatú ROM-jával (MD5 `db398d4e4e93a6d4dee3bfe146918219`).
- **Programok:** `.P` / `.81` / `.P81` a USB Commanderből (LOCK). A gép újraindul, magától beírja a `LOAD ""` parancsot, és a program azonnal betöltődik. Az önindítós programok elindulnak, a többinél `R` (RUN) és RETURN kell. Menteni (`SAVE`) nem lehet.
- **Billentyűk:** egy gomb egy egész parancs, mint a valódi gépen (`P` = PRINT, `J` = LOAD…). RETURN = NEW LINE, DEL = RUBOUT, SHIFT + P = idézőjel, Á = GRAPHICS, Ű = FUNCTION, SZÓKÖZ = BREAK. A botkormány az 5 6 7 8 gombokat nyomja (a legtöbb játék ezeket használja), a tűz és az É a 0-t.
- **Hang:** a gépnek nincs hangja; a ZonX-81 hangkártyát (AY-3-8910) használó programok szólnak.

### 🍄 Nintendo NES (menü [N])

Amerikai (NTSC, 60 Hz) Nintendo Entertainment System: 6502 (2A03) az ismert nem dokumentált utasításokkal, 2C02 képprocesszor soronkénti – sor közbeni írásnál osztott – rajzolással, mind az öt hangcsatorna (2 négyszög, háromszög, zaj, DMC minta). Saját kód a nesdev wiki leírásai alapján (`src/nes/`), nyilvános NES-tesztprogramokkal ellenőrizve.

- **Cartridge:** `.nes` (iNES / NES 2.0) a pendrive-ról, a kártya PSRAM-jába töltve. Támogatott áramkörök (mapper): 0, 1 (MMC1), 2 (UxROM), 3 (CNROM), 4 (MMC3), 7 (AxROM), 11, 13, 34, 66, 71, 87, 94, 140, 180, 185, 206. Más mappernél a Commander kiírja a számát.
- **Mentés:** az elemes játékok állása `.sav` fájlba kerül a ROM mellé (lásd feljebb).
- **Irányítás:** beépített botkormány = 1. pad, külső = 2. pad; FIRE / É / X = A, ACC / Á / Y = B, RETURN = START, SZÓKÖZ / Ű = SELECT, LOCK = Commander.
- **Kép:** a teljes 256×240 pont látszik; a NES 64 színe a TVC 16 színére kerekítve. A gép a saját 60 Hz-es sebességével fut az 50 Hz-es TVC képen, ezért minden hatodik kép kimarad.
- **Korlátok:** az európai (PAL) változatok gyorsabban futnak; a Famicom lemezes és bővített hangú játékai nem támogatottak.

### 💾 Amstrad CPC 6128 (menü [A])

Amstrad CPC 6128: Z80 4 MHz, 128 kB RAM, Gate Array (mode 0/1/2, 27 szín), CRTC 6845, 8255 PPI, AY-3-8912 hang, µPD765 lemezvezérlő `.DSK` lemezképekkel (szabványos és „EXTENDED” formátum). A hardver a CPCWiki leírásai alapján.
- **ROM-ok a pendrive-on:** `/roms/cpc6128.rom` (32 kB: OS + BASIC 1.1) és `/roms/amsdos.rom` (16 kB) – ugyanazok a fájlok, mint a MAME-ben / Caprice32-ben (az Amstrad engedélyezte a terjesztésüket emulátorokhoz).
- **Programok** a USB Commanderből (LOCK): `.DSK` – az A: meghajtóba kerül, a gép újraindul, és magától beírja a `RUN"név` parancsot (a lemez első BASIC / bináris programja; ha nincs ilyen, `CAT`); `.SNA` pillanatkép – azonnal indul. `.CDT` kazetta – a gép újraindul, beírja a `|TAPE`, `RUN"` parancsokat és leüt egy billentyűt; a szalag a kazettamotorral indul és áll, betöltés közben 8× gyorsan (a lemezkép és a kazetta ugyanazt a tárhelyet használja, egyszerre csak az egyik lehet betöltve). A lemezre írás csak a memóriában marad (nem menti a pendrive-ra).
- **Kép:** a 320 / 640 pont széles CPC képet a firmware a 256 pontos overlay-re kicsinyíti (a mode 0 és mode 1 játékok jól néznek ki, a 80 oszlopos mode 2 szöveg nehezen olvasható); a 27 színt a TVC 16 színéből a legközelebbivel mutatja.
- **Billentyűk:** felirat szerint; ALT = COPY, Ü = TAB, Ö = CAPS LOCK, Ó = CLR; botkormány = CPC joystick 1 és a kurzorbillentyűk, FIRE / É = tűz 1, ACC / Á = tűz 2; külső botkormány = joystick 2.

### 💽 VT-DOS és UPM (menü [V] / [U])

Ez nem emulált gép: a rendszer magán a TVC-n fut, a kártya pedig úgy viselkedik, mint a HBF lemezkártya (WD1793 vezérlő, 16 kB lemez-ROM, 4 kB RAM). A programmodul nem kell a gépbe, a firmware a modul tartalmát a kártyáról adja be a TVC memóriájába.

- **TVC:** 64k+ kell hozzá (az UPM a második videomemória-lapot, a VT-DOS a 0. lapra lapozható U3-at használja; ez utóbbi módosított 64k-n is megvan). Más gépen a lemezes BASIC indul el.
- **ROM-ok a pendrive `/roms/` mappájában** (mind 16 kB): `hbf.rom` (az 1.2-es lemez-ROM, mindkét rendszerhez ez kell), `vtdos12.rom` és `upm.rom` (a programmodulok, `.crt` kiterjesztéssel is jók).
- **Indítás:** a menüben V vagy U, majd a Commanderben a lemezkép: **RETURN** = az A: meghajtóba és indul, **B** = a B: meghajtóba (ezt előbb). 360 és 720 kB-os képek.
- **RESET:** a rendszer újraindul ugyanazokkal a lemezekkel. RESET, és közben **ESC** nyomva: vissza a normál kártyához (`EXT 0` = menü). RESET **SPACE**-szel: BASIC a lemezkártyával.
- **VT-DOS `BASIC` parancs:** a TVC BASIC-be lép, a lemezegység ott is használható (`SAVE`, `LOAD`). Vissza a VT-DOS-ba: kétszer RESET.
- **Írás:** a lemezekre írni is lehet (a VT-DOS `FORMAT` is működik, a 360 kB-os kép ilyenkor 720 kB-os lesz). A változást a kártya az utolsó írás után kb. 1 másodperccel menti a pendrive-on lévő `.DSK` fájlba, ezért kikapcsolás vagy a pendrive kihúzása előtt várj 2-3 másodpercet. Csak olvasható fájl = írásvédett lemez.
- **Lemezcsere futás közben: LOCK+ESC** – megnyílik a Commander, a TVC addig áll. RETURN = A:, B = B:, ESC = vissza a DOS-hoz. UPM alatt a csere után nyomj CTRL+C-t.
- **A lemezkép fájljai:** a Commanderben **T** megnyitja a kijelölt lemezképet: RETURN kimásolja a fájlt a pendrive-ra (a lemezkép mellé), **B** pendrive-ról másol a lemezre, **D** (kétszer) töröl, ESC vissza. **N** új, üres 720 kB-os lemezt készít (VT-DOS vagy UPM formátumút, amelyik menüpontból nyitottad).
- Az UPM `FORMAT` / `FORMATVC` programja nem használható: a HBF kártya azonosítóját keresi, amit a 256k++ nem tud adni. Helyette az **N** gomb való.

A programmodulok javításai a `src/hbf/hbf_dos.c` és `hbf_boot.asm` fájlban vannak; az UPM áthelyezési táblázatát a `tools/upm_reloc.py` készíti.

### 🎮 Game Boy (menü [5])

A ROM-ot (`.gb` / `.gbc`, csak DMG-kompatibilis játékok) a USB Commander tölti be a pendrive-ról a kártya 8 MB-os PSRAM-jába. Az emulátor a [Peanut-GB](https://github.com/deltabeard/Peanut-GB) (MIT) könyvtár. A kép 160×144 pixel, 4 szürke árnyalattal, középen. A hangot a Peanut-GB-hez készült [minigb_apu](https://github.com/deltabeard/Peanut-GB/tree/master/examples/sdl2/minigb_apu) (MIT) emulálja. Az elemes cartridge-ek mentése `.sav` fájlba kerül a ROM mellé.

| TVC | Game Boy |
| :--- | :--- |
| Botkormány (beépített és külső) | D-pad |
| FIRE, **É**, X | A |
| ACC, **Á**, Y | B |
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

A HT-1080Z (TRS-80 Model I / System-80 kompatibilis iskolaszámítógép) emulációja: 1,77 MHz Z80, Level II BASIC, 48 kB RAM, 64×16 szöveg 2×3-as blokkgrafikával. A ROM-okat a pendrive `/roms` mappájából tölti: `ht1080z.rom` (14 kB: 12 kB BASIC + 2 kB bővítő EPROM egymás után) és opcionálisan `ht1080z_chr.rom` (2 kB karaktergenerátor; nélküle a 32 oszlopos módban a Spectrum betűkészlete látszik).

- **Kép:** a 384 pont széles kép 64 oszlopos módban 4 pontos karaktercellákba kerül (64 oszlop = 256 pont). Ebbe az eredeti 5 pont széles betűk nem férnek el olvashatóan, ezért a firmware saját 3×5-ös betűkészlettel (kétszeres magassággal) rajzol; a blokkgrafika és a 32 oszlopos mód az eredeti karaktergenerátort használja.
- **Programok:** LOCK → USB Commander (HT-1080Z mód). `.CAS` szalagkép: a HT-n `CLOAD` (BASIC) vagy `SYSTEM` (gépi kód) – a szalag a kazettamotorral indul és áll, gyorsítva (8×). `.CMD` fájl: azonnal betöltődik és elindul.
- **Billentyűk:** felirat szerint; DEL = ←, ESC = BREAK, CTRL = CLEAR; a botkormány a nyilakat adja, a tűz a SPACE-t.

---

## ⚙️ Fordítás (Build)

### 1. Automatikus felhőbeli fordítás (GitHub Actions)
A tároló tartalmaz egy dedikált `.github/workflows/build.yml` munkafolyamatot. Minden `push` után a GitHub Actions lefordítja a firmware-t; a `256k-multi-fw-vX.Y.Z.uf2` a **GitHub Actions → Artifacts** alól tölthető le.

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

A lefordított, kártyán kipróbált firmware: [`firmware/256k-multi-fw-v0.24.2.uf2`](firmware/256k-multi-fw-v0.24.2.uf2) (a fájl oldalán a letöltés gombbal menthető). Fordítani nem kell hozzá semmit.

1. Vedd ki a kártyát a TVC-ből és kösd össze a PC-vel USB-C kábelen keresztül.
2. Helyezd BOOT módba (nyomd le a `BOOT` és `RST` gombokat, engedd fel a `RST`-t, majd a `BOOT`-ot).
3. Másold rá a letöltött `.uf2` fájlt a megjelenő meghajtóra (vagy használd a `picotool` segédprogramot).
4. Tedd vissza a kártyát a TVC-be és kapcsold be a gépet.

A TVC BASIC-ből az `EXT n` paranccsal jön elő a menü (`n` = a kártya foglalatának sorszáma, jobbról balra 0–3).

A menüben a **fel/le kurzorbillentyűkkel (vagy a botkormánnyal)** lehet lépni, **RETURN, tűzgomb vagy SPACE** indítja a kijelölt pontot (sárga sáv). Bármelyik gépből **ALT + ESC** lép vissza a menübe. Gyorsgombok:

| Gomb | Menüpont |
|---|---|
| 1 | Eredeti 256k++ firmware |
| 2 | ZX Spectrum 48K |
| 3 | ZX Spectrum 128K |
| 4 | Atari 2600 |
| 5 | Game Boy |
| 6 | Primo A-64 |
| 7 | HT-1080Z |
| 8 | Sega SG-1000 |
| 9 | ColecoVision |
| M | MSX1 (C-BIOS) |
| S | Sega Master System |
| N | Nintendo NES |
| G | Sega Game Gear |
| J | Jupiter Ace |
| Z | Sinclair ZX81 |
| A | Amstrad CPC 6128 |
| V | VT-DOS 1.2 (lemezkép) |
| U | UPM (lemezkép) |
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

A menü első, **[1] Eredeti 256k++ firmware** pontja (megerősítés: `I`), vagy a TVC BASIC-ben az **`EXT 5`** (kérdés nélkül, menü nélkül) újraindítja a kártyát az eredeti firmware-rel, a TVC pedig kb. 3 másodperc múlva hidegindítást csinál. Visszatérés a multi-emulátorra: a TVC BASIC-ben **`EXT x,1`** (`x` ugyanaz a szám, amivel a kártyát hívod, pl. `EXT 0,1`); a sima `EXT x` az eredeti kártya parancssorát indítja. Részletek: [`orig-fw/README.md`](orig-fw/README.md), [`src/fw_select.h`](src/fw_select.h).

---

## 📜 Licenc

GPL-3.0 Licenc.

- A Sinclair ZX Spectrum 48K és 128K ROM-ok az Amstrad engedélyével terjeszthetők, ezért be vannak építve.
- A C-BIOS (MSX) a saját BSD jellegű licence alatt áll: [lib/cbios/LICENSE](lib/cbios/LICENSE).
- [Peanut-GB](https://github.com/deltabeard/Peanut-GB) és minigb_apu (Game Boy): MIT licenc.
- A többi gép ROM-ját a firmware nem tartalmazza; ezeket a felhasználónak kell a pendrive-ra tennie.
- A TVC busz és PIO kódok a [dikdom/tvc256kplusplus](https://github.com/dikdom/tvc256kplusplus) projektből származnak.
