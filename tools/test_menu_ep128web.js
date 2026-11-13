// Tests the TVC menu (src/tvc_rom/tvc_boot.asm) on the real TVC ROM in Ep128web
// (https://kks2003.github.io/Ep128web/, automation API: window.ep).
// The menu is assembled for RAM ($6000, card RAM vars at $7800, card port $40
// = empty slot 3), poked into a TVC 64k and started with X=USR(show_menu).
// Card commands (REG_EMU_COMMAND writes) are caught with an I/O watchpoint.
//
// usage: node tools/test_menu_ep128web.js <ep128emu_roms-2.0.11.bin> [steps-json] [png-prefix]
//   steps: [{"key":"ArrowDown"},{"key":"Joy1Fire"},{"combo":["AltLeft","Escape"]}, ...]
// needs: sjasmplus, Playwright (Chromium)
const { chromium } = require('playwright');
const { execFileSync } = require('child_process');
const fs = require('fs'), os = require('os'), path = require('path');

const romsFile = process.argv[2];
const steps = JSON.parse(process.argv[3] || '[{"key":"ArrowDown"},{"key":"Enter"}]');
const prefix = process.argv[4] || '';
const root = path.join(__dirname, '..');
const tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'tvcmenu-'));
const src = fs.readFileSync(path.join(root, 'src/tvc_rom/tvc_boot.asm'), 'utf8')
  .replace(/^\torg \$C000/m, '\torg $6000')
  .replace(/^(CARD_RAM_BASE\s+equ) \$D800/m, '$1 $7800')
  .replace(/^\tds \(\$C000 \+ \$2000 - \$\), \$FF$/m, '');
fs.writeFileSync(path.join(tmp, 'menu.asm'), src);
execFileSync('sjasmplus', ['--nologo', '--raw=' + path.join(tmp, 'menu.bin'),
  '--sym=' + path.join(tmp, 'menu.sym'), path.join(tmp, 'menu.asm')], { stdio: 'ignore' });
const sym = fs.readFileSync(path.join(tmp, 'menu.sym'), 'utf8');
const showMenu = parseInt(/^show_menu: EQU 0x([0-9A-F]+)/m.exec(sym)[1], 16);

(async () => {
  const browser = await chromium.launch();
  const page = await browser.newPage();
  await page.goto('https://kks2003.github.io/Ep128web/', { timeout: 60000 });
  await page.waitForFunction(() => window.ep, null, { timeout: 60000 });
  const out = await page.evaluate(async ({ roms, code, steps, showMenu }) => {
    const log = [], shots = [];
    await ep.load([{ name: 'ep128emu_roms-2.0.11.bin', bytes: new Uint8Array(roms) }]);
    ep.manual(true);
    await ep.machine('tvc64-12');
    code.forEach((b, i) => ep.poke(0x6000 + i, b));
    ep.poke(0x7800, 0x40); ep.poke(0x7801, 0xC0); ep.poke(0x7813, 0); ep.poke(0x7814, ep.peek(0x0B4F));
    let reg = -1;
    ep.watch('iow', '40-41');
    ep.onBreak(() => {
      const r = ep.regs();
      if (r.C === 0x40) reg = r.A;
      else if (r.C === 0x41 && reg === 0xD0) log.push('CARD COMMAND ' + r.A);
      return true;
    });
    await ep.type('X=USR(' + showMenu + ')\n');
    ep.runFrames(50);
    log.push('--- start\n' + ep.screenText()); shots.push(ep.screenshot());
    for (const s of steps) {
      if (s.combo) { ep.keyDown(...s.combo); ep.runFrames(10); ep.keyUp(...s.combo); }
      else await ep.press(s.key, 120);
      ep.runFrames(s.frames || 20);
      log.push('--- after ' + (s.key || s.combo.join('+')) + '\n' + ep.screenText()); shots.push(ep.screenshot());
    }
    return { log, shots };
  }, { roms: [...fs.readFileSync(romsFile)], code: [...fs.readFileSync(path.join(tmp, 'menu.bin'))], steps, showMenu });
  console.log(out.log.join('\n'));
  if (prefix) out.shots.forEach((d, i) => fs.writeFileSync(`${prefix}${i}.png`, Buffer.from(d.split(',')[1], 'base64')));
  await browser.close();
})().catch(e => { console.error(e.message); process.exit(1); });
