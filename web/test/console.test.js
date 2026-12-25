// How the console copes when a board misbehaves.
import test from 'node:test';
import assert from 'node:assert/strict';
import { BoardConsole } from '../js/console.js';
import { DemoFirmware, DEMO_DATASET } from '../js/demo.js';

const text = (s) => new TextEncoder().encode(s);

test('a board that never reads: fails in time, without freezing the page, and still closes', async () => {
  const port = { readable: new ReadableStream(), writable: new WritableStream({ write: () => new Promise(() => {}) }) };
  const con = new BoardConsole(port); con.start();
  let ticks = 0; const beat = setInterval(() => ticks++, 20);
  await assert.rejects(con.waitUntilReady(3500), /isn’t answering/);
  clearInterval(beat); assert.ok(ticks > 50, `page froze: ${ticks}`);
  const t = Date.now(); await con.close(); assert.ok(Date.now() - t < 2500);
});
test('unplugging fails the waiting command at once', async () => {
  let out, lost = 0;
  const port = { readable: new ReadableStream({ start: (c) => { out = c; } }), writable: new WritableStream() };
  const con = new BoardConsole(port, { onLost: () => lost++ }); con.start();
  const t = Date.now(), pending = con.health();
  setTimeout(() => { port.readable = null; out.error(new Error('lost')); }, 30);
  await assert.rejects(pending, /disconnected/);
  assert.ok(Date.now() - t < 1000); assert.equal(lost, 1);
});
test('a line glitch doesn’t end the session', async () => {
  let first, second, lost = 0; const log = [];
  const port = { readable: new ReadableStream({ start: (c) => { first = c; } }), writable: new WritableStream() };
  const con = new BoardConsole(port, { onLine: (l) => log.push(l), onLost: () => lost++ }); con.start();
  port.readable = new ReadableStream({ start: (c) => { second = c; } }); first.error(new Error('framing'));
  second.enqueue(text('still here\r\n')); await new Promise((r) => setTimeout(r, 20));
  assert.deepEqual([log, lost], [['still here'], 0]); await con.close();
});
test('the key stays out of the log even when the board’s own messages split it up', async () => {
  const fw = new DemoFirmware({ joinMs: 0 }), log = [], print = fw.print.bind(fw);
  fw.print = (s) => print(s.includes('provision add') ? s.replace(/(provision add .{9})/, '$1\nI (123) health: hi\n') : s);
  const con = new BoardConsole(fw, { onLine: (l) => log.push(l) }); con.start();
  await con.provision(DEMO_DATASET); await con.close();
  assert.ok(log.length && log.every((l) => l.startsWith('PROVISION ')), log.join('|'));
});
