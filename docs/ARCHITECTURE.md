# 256k-emulator-fw — Rendszerarchitektúra

## 1. Áttekintés

A **256k-emulator-fw** egy egyedi firmware a **Videoton TVC256k++** bővítőkártyához (RP2350B MCU), amely lehetővé teszi klasszikus 8 bites számítógépek és konzolok (elsőként a **Sinclair ZX Spectrum 48K**) futtatását a TVC-n keresztül, miközben a TVC saját billentyűzete, tápellátása és monitora szolgál interfészként.

---

## 2. Kétmagos architektúra (RP2350 Dual-Core)

- **Core 0 (Host I/O & Videóvezérlés):**
  - TVC Z80 busz kiszolgálása (MREQ, IORQ, P2/P3 lapozás).
  - 256x240 @ 50 Hz RGB overlay pixelstream generálása a TVC felé (szinkronizálva a TVC 6.25 MHz órajelével és HSYNC jelével).
  - Billentyűzetmátrix adatok fogadása a TVC host bridge-től, és továbbítása Core 1 felé a hardveres FIFO-n.
- **Core 1 (Emulációs Motor):**
  - ZX Spectrum 48K Z80 CPU ciklusszintű emulációja (~3.5 MHz).
  - Spectrum ULA (videó és hang) kezelése.
  - 256x192-es képkockák konvertálása a TVC 256x240-es overlay pufferébe (alul-felül 24 pixel kerettel).
  - .SNA / .Z80 snapshot betöltő.

---

## 3. TVC Autoboot & Z80 Bridge

A TVC I/O ROM területén (`$C000–$DFFF`) egy beépített Z80 program található `MOPS` fejléccel:
1. Bekapcsoláskor a TVC OS azonnal felismeri a kártyát.
2. A TVC Z80 egy végtelen ciklusban a TVC hardveres billentyűmátrixát olvassa (Port `$03` és `$58`).
3. Az adatokat a kártya I/O portjain keresztül másolja az RP2350 felé.
4. Nincs szükség külső kazettás vagy lemezes betöltésre!

---

## 4. Memóriatérkép

- **Flash (16 MB):**
  - `0x10000000 – 0x100FFFFF` (1 MB): Firmware kód (.uf2), Sinclair 48K ROM, TVC boot kód.
  - `0x10100000 – 0x10FFFFFF` (15 MB): Meglévő TVC LittleFS flash meghajtó (játékok, programok).
- **RAM:**
  - 520 KB RP2350 belső SRAM.
  - 8 MB külső PSRAM (opcionális extra emulátorokhoz és savestate-ekhez).
