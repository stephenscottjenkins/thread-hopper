// The real board code, with the USB library and ports swapped for fakes.
import test, { mock, beforeEach } from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { createHash } from 'node:crypto';

const BLANK = createHash('md5').update(Buffer.alloc(0x6000, 0xff)).digest('hex');
let fake, calls, ports;
const boom = (what) => { if (fake.fail === what) throw new Error(fake.message ?? 'lost'); };
mock.module('../vendor/esptool.js', { namedExports: {
  Transport: class { async disconnect() { calls.push('disconnect'); } },
  ESPLoader: class {
    chip = { CHIP_NAME: fake.chip, readMac: async () => '54:32:04:21:9e:e8' };
    IS_STUB = fake.stub;
    async main() { boom('main'); return fake.chip; }
    async writeFlash(o) { boom('write'); calls.push(o); o.reportProgress(o.fileArray.length - 1, 5, 5); }
    async eraseFlash() { boom('erase'); calls.push('erase'); }
    async flashMd5sum(a, n) { assert.deepEqual([a, n], [0x9000, 0x6000]); return fake.md5; }
    async after(mode) { boom('reset'); calls.push(mode); }
  },
} });
const makePort = (over = {}) => ({
  getInfo: () => ({ usbVendorId: 0x303a, usbProductId: 0x1001 }), connected: true, signals: [],
  async open() { this.readable = new ReadableStream(); this.writable = new WritableStream(); },
  async close() { this.closedCount = (this.closedCount ?? 0) + 1; },
  async setSignals(s) { this.signals.push(s); }, ...over,
});
let picked;
Object.defineProperty(globalThis, 'navigator', { configurable: true, value: { serial: { requestPort: async () => picked, getPorts: async () => ports } } });
globalThis.fetch = async (url) => new Response(readFileSync(new URL(`../${url}`, import.meta.url)));
const { pickBoard } = await import('../js/board.js');
const io = { onStatus() {}, onLog() {}, onProgress(p) { calls.push(p); } };
beforeEach(() => { fake = { chip: 'ESP32-C6', stub: true, md5: BLANK }; calls = []; picked = makePort(); ports = [picked]; });
const erase = async () => (await pickBoard()).erase(io);
const flash = async (eraseAll) => (await pickBoard()).flash({ ...io, eraseAll });

test('erase: wipes, checks, restarts, frees the port', async () => {
  await erase(); assert.deepEqual(calls, ['erase', 'hard_reset', 'disconnect']);
});
for (const chip of ['ESP32-C61', 'ESP32-S3', 'ESP32-C3']) test(`${chip} is never written or erased`, async () => {
  fake.chip = chip;
  await assert.rejects(erase, /left alone/); await assert.rejects(() => flash(true), /left alone/);
  assert.deepEqual(calls, ['disconnect', 'disconnect']);
});
test('a skipped or incomplete erase is never reported as done', async () => {
  fake.stub = false; await assert.rejects(erase, /locked/); await assert.rejects(() => flash(true), /locked/);
  fake.stub = true; fake.md5 = 'x'; await assert.rejects(erase, /still on the board/);
});
test('failures are explained, and free the port', async () => {
  fake = { ...fake, fail: 'main', message: 'Failed to connect with the device' }; await assert.rejects(erase, /hold its B/);
  fake = { ...fake, fail: 'write', message: 'MD5 of file does not match data in flash!' }; await assert.rejects(() => flash(false), /didn’t copy correctly/);
  fake = { ...fake, fail: 'erase', message: 'The device has been lost.' }; await assert.rejects(erase, /unplugged partway/);
  assert.deepEqual(calls, ['disconnect', 'disconnect', 'disconnect']);
});
test('dropping off USB during the final reset is not a failure', async () => {
  fake.fail = 'reset'; await erase(); await flash(true);
});
test('flash: right files and settings; an update never touches the settings area', async () => {
  await flash(false);
  const o = calls.find((c) => c.fileArray);
  assert.deepEqual([o.eraseAll, o.flashMode, o.flashFreq, o.flashSize], [false, 'dio', '80m', '2MB']);
  assert.deepEqual(o.fileArray.map((f) => f.address), [0, 0x8000, 0x10000]);
  for (const f of o.fileArray) assert.ok(f.address + f.data.length <= 0x9000 || f.address >= 0xf000);
  assert.ok(calls.includes(1));
});
test('console: opens without resetting the chip, and closing frees the port', async () => {
  const con = await (await pickBoard()).openConsole({});
  assert.deepEqual(picked.signals, [{ requestToSend: false }, { dataTerminalReady: false }]);
  await con.close(); assert.equal(picked.closedCount, 1);
});
test('console: finds a board that came back as a new port, but never guesses between two', async (t) => {
  const back = makePort(); ports = [back];
  const board = await pickBoard();
  await (await board.openConsole({})).close(); assert.equal(back.closedCount, 1);
  t.mock.timers.enable({ apis: ['setTimeout'] });
  ports = [makePort(), makePort()];
  let error; (await pickBoard()).openConsole({}).catch((e) => { error = e; });
  for (let i = 0; i < 200 && !error; i++) { await Promise.resolve(); t.mock.timers.tick(500); await new Promise(setImmediate); }
  assert.match(error.message, /Unplug any other boards/);
});
test('recognises its own board', async () => {
  const board = await pickBoard(); await board.erase(io);
  assert.equal(board.isSame({ remote: 'thread-repeater-9ee8.local' }), true);
  assert.equal(board.isSame({ remote: 'thread-repeater-1234.local' }), false);
  assert.equal(board.isSame({ remote: 'off' }), true);
});
