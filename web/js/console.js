// Talk to the repeater's serial console over any object with `readable` and `writable` streams.

import { REPORT_START, REPORT_END, parseHealth } from './health.js';

const ANSI = /\x1b\[[0-9;?]*[ -/]*[@-~]/g;
// The console echoes what it's sent, including the dataset. Never let long hex reach the log.
export const mask = (line) => line.replace(/[0-9a-fA-F]{20,}/g, '[hidden]').replace(/(provision add )\S*/g, '$1[hidden]');

const wait = (ms) => new Promise((r) => setTimeout(r, ms));

export class BoardConsole {
  constructor(port, { onLine = () => {}, onLost = () => {} } = {}) {
    this.port = port;
    this.onLine = onLine;
    this.onLost = onLost;
    this.waiters = new Set();
    this.queue = Promise.resolve();
    this.closed = false;
  }

  start() { this.loop = this.#read(); }

  async #read() {
    const decoder = new TextDecoder();
    let rest = '', ended = false;
    // A glitch on the line ends one stream but the port offers a new one. When unplugged, `readable` is null.
    for (let errors = 0; !ended && !this.closed && this.port.readable && errors < 10;) {
      this.reader = this.port.readable.getReader();
      try {
        for (;;) {
          const { value, done } = await this.reader.read();
          if (done) { ended = true; break; }
          rest += decoder.decode(value, { stream: true });
          const lines = rest.split(/\r\n|\n|\r/);
          rest = lines.pop();
          for (const raw of lines) this.#line(raw.replace(ANSI, ''));
        }
      } catch { errors++; }
      this.reader.releaseLock();
    }
    if (!this.closed) { this.#shut(); this.onLost(); }
  }

  #line(line) {
    // While the dataset is being sent, log only the board's replies: its echo of the key can be split across lines.
    if (line.trim() && (!this.sendingSecret || line.startsWith('PROVISION '))) this.onLine(mask(line));
    for (const w of [...this.waiters]) w.line(line);
  }

  #shut() {
    this.closed = true;
    for (const w of [...this.waiters]) w.fail(new Error('The board was disconnected.'));
  }

  // Send one command and wait until `until(line)` returns something other than undefined.
  command(text, until, timeout = 4000) {
    const run = () => new Promise((resolve, reject) => {
      if (this.closed) return reject(new Error('The board was disconnected.'));
      const finish = (fn, value) => { clearTimeout(timer); this.waiters.delete(waiter); fn(value); };
      const waiter = {
        fail: (error) => finish(reject, error),
        line: (line) => {
          try {
            const result = until(line);
            if (result !== undefined) finish(resolve, result);
          } catch (error) { finish(reject, error); }
        },
      };
      const timer = setTimeout(() => finish(reject, new Error('The board didn’t answer.')), timeout);
      this.waiters.add(waiter);
      this.#write(text + '\r').catch(waiter.fail);
    });
    const result = this.queue.then(run);
    this.queue = result.catch(() => {});   // one command at a time, and a failure doesn't block the next
    return result;
  }

  async #write(text) {
    // A board that isn't reading (still booting, or running something else) can leave a write unfinished.
    if (this.writer) throw new Error('The board isn’t reading.');
    this.writer = this.port.writable.getWriter();
    try { await this.writer.write(new TextEncoder().encode(text)); } finally { this.writer.releaseLock(); this.writer = null; }
  }

  health(timeout = 4000) {
    let lines = null;
    return this.command('health', (line) => {
      if (REPORT_START.test(line)) lines = [];
      else if (lines && REPORT_END.test(line)) return parseHealth(lines.join('\n')) ?? undefined;
      else lines?.push(line);
    }, timeout);
  }

  // Wait for the firmware to finish starting after a flash or reset.
  async waitUntilReady(timeout = 25000) {
    const end = Date.now() + timeout;
    while (!this.closed && Date.now() < end) {
      try { return await this.health(2500); } catch { await wait(300); /* still booting */ }
    }
    throw new Error('The board isn’t answering. Unplug it, plug it back in and try again.');
  }

  setAntenna(external) {
    return this.command(`antenna ${external ? 'external' : 'internal'} save`, (line) => {
      if (/^Antenna: .* Saved\.$/.test(line)) return true;
      if (/^(Failed|Usage|Antenna switch|OpenThread is busy)/.test(line)) throw new Error(`The antenna choice wasn’t saved (${line}).`);
    });
  }

  async provision(hex) {
    const reply = (want) => (line) => {
      const m = line.match(/^PROVISION (READY|ADDED|OK|ERROR)\s*(.*)$/);
      if (!m) {
        if (/Unrecognized command/.test(line)) throw new Error('This firmware is too old to set up from here. Install the new firmware first.');
        return undefined;
      }
      if (m[1] === 'ERROR') throw new Error(`The board rejected the network details: ${m[2]}.`);
      return m[1] === want ? m[2] || true : undefined;
    };
    this.sendingSecret = true;
    try {
      await this.command('provision begin', reply('READY'));
      for (let i = 0; i < hex.length; i += 64) {
        const total = await this.command(`provision add ${hex.slice(i, i + 64)}`, reply('ADDED'));
        if (Number(total) !== Math.min(i + 64, hex.length)) throw new Error('Some of the network details were lost on the way. Try again.');
      }
      await this.command('provision commit', reply('OK'), 10000);
    } finally { this.sendingSecret = false; }
  }

  async close() {
    this.#shut();
    // Never hang here: an unplugged or stuck board may not finish either of these.
    const stop = Promise.allSettled([this.reader?.cancel(), this.writer?.abort(), this.loop]);
    await Promise.race([stop, wait(2000)]);
  }
}
