// A pretend board, so the whole flow can be tried (and tested) without hardware.
// It speaks the same console protocol as the firmware.

import { BoardConsole } from './console.js';

const wait = (ms) => new Promise((r) => setTimeout(r, ms));

export class DemoFirmware {
  constructor({ joinMs = 5000, network = '', weak = false } = {}) {
    Object.assign(this, { joinMs, network, weak, hex: '', external: false, joinedAt: network ? Date.now() - 60000 : 0 });
    this.readable = new ReadableStream({ start: (c) => { this.out = c; } });
    let line = '';
    this.writable = new WritableStream({
      write: (chunk) => {
        for (const ch of new TextDecoder().decode(chunk)) {
          if (ch !== '\r') { line += ch; continue; }
          this.print(`\x1b[0mesp32c6> ${line}`);
          this.run(line.trim());
          line = '';
        }
      },
    });
  }
  print(text) { this.out.enqueue(new TextEncoder().encode(text.replace(/\n/g, '\r\n') + '\r\n')); }
  run(cmd) {
    const [name, a, b] = cmd.split(' ');
    if (name === 'health') this.print(this.report());
    else if (name === 'antenna') {
      this.external = a === 'external';
      this.print(`Antenna: ${this.external ? 'external (U.FL)' : 'internal (ceramic)'}. Saved.`);
    } else if (cmd === 'provision begin') { this.hex = ''; this.print('PROVISION READY'); }
    else if (name === 'provision' && a === 'add') { this.hex += b; this.print(`PROVISION ADDED ${this.hex.length}`); }
    else if (cmd === 'provision commit') {
      const name = this.hex.match(/^(?:..)*?03(0[1-9a-f]|10)((?:[2-7][0-9a-f])+)/);
      this.network = name ? new TextDecoder().decode(Uint8Array.from(name[2].slice(0, parseInt(name[1], 16) * 2).match(/../g), (h) => parseInt(h, 16))) : 'Demo';
      this.joinedAt = Date.now() + this.joinMs;
      this.print('PROVISION OK');
    } else this.print('Unrecognized command');
  }
  report() {
    const age = Date.now() - this.joinedAt;
    const rssi = this.weak ? -89 : -68;
    const children = age > 12000 ? 2 : age > 6000 ? 1 : 0;
    const verdict = !this.network ? 'NO-CREDENTIALS: no network credentials'
      : age < -this.joinMs / 2 ? 'SEARCHING: detached for 1s, looking for the network'
      : age < 0 ? 'JOINING: attached as child for 2s (parent -68 dBm); will request router role shortly'
      : this.weak ? `DEGRADED: best router link is weak (${rssi} dBm); move closer or check the antenna`
      : `OK: repeating: router linked to 1 router(s) (best ${rssi} dBm), serving ${children} child(ren)`;
    const up = age >= 0 && this.network;
    return ['=== Thread Router Repeater health ===', `Verdict   : ${verdict}`, 'Firmware  : demo (ESP-IDF v6.1.1)',
      'Uptime    : 1m05s   boots: 1   last reset: USB', `Network   : '${this.network}'  channel 25  PAN 0x1234`,
      `Antenna   : ${this.external ? 'external (U.FL)' : 'internal (ceramic)'}`,
      'Remote    : thread-repeater-demo.local, UDP 4747, name registered', `Children  : ${up ? children : 0} / 20`,
      ...(up ? [`0x4c00  router         ${rssi}      ${rssi}      3   5s`] : []),
      ...(up ? Array.from({ length: children }, (_, i) => `0xd00${i + 1}  child(sleepy)  -6${i}      -6${i}      3   ${i}s`) : []),
      '====================================='].join('\n');
  }
}

export class DemoBoard {
  constructor(options) { this.options = options; }
  async flash({ eraseAll, onStatus, onProgress, onLog }) {
    onStatus('Connecting to the board'); await wait(500);
    onLog('Chip is ESP32-C6 (demo)');
    if (eraseAll) { onStatus('Erasing the board'); await wait(500); }
    onStatus('Writing the firmware');
    for (let i = 1; i <= 20; i++) { await wait(90); onProgress(i / 20); }
    onStatus('Restarting the board'); await wait(500);
    this.firmware = new DemoFirmware(this.options);
  }
  async erase({ onStatus }) {
    onStatus('Erasing the board. Keep it plugged in'); await wait(1500);
    this.firmware = undefined;
  }
  isSame() { return true; }
  async openConsole(handlers) {
    this.firmware ??= new DemoFirmware({ ...this.options, network: 'MyHomeDemo' });
    const con = new BoardConsole(this.firmware, handlers);
    con.start();
    return con;
  }
}

// A made-up network. The key is all zeros on purpose: it opens nothing.
export const DEMO_DATASET = '0e080000000000010000' + '000300000f' + '01021234' + '02081122334455667788' + '030a4d79486f6d6544656d6f'
  + '0510' + '00'.repeat(16) + '0708fd00112233445566' + '0410' + '00'.repeat(16) + '0c0402a0f7f8';
