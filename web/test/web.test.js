import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { createHash } from 'node:crypto';
import { parseDataset } from '../js/dataset.js';
import { parseHealth, ledFor, REPORT_START } from '../js/health.js';
import { steps } from '../js/led.js';
import { BoardConsole, mask } from '../js/console.js';
import { DemoFirmware, DEMO_DATASET } from '../js/demo.js';

test('reads a good dataset, however it was pasted', () => {
  for (const text of [DEMO_DATASET, ` "${DEMO_DATASET.toUpperCase()}"\nDone\n`, DEMO_DATASET.replace(/(.{40})/g, '$1\n')]) {
    const d = parseDataset(text);
    assert.equal(d.ok, true, d.message);
    assert.deepEqual([d.name, d.channel, d.panId, d.hex], ['MyHomeDemo', 15, '0x1234', DEMO_DATASET]);
  }
});

test('never returns the key as a field', () => {
  assert.ok(!Object.keys(parseDataset(DEMO_DATASET)).some((k) => /key|pskc/i.test(k)));
});

test('explains bad datasets', () => {
  const bad = {
    'hello': /characters/, ['ab'.repeat(16)]: /only the network key/, ['ab'.repeat(8)]: /extended PAN ID/,
    [DEMO_DATASET.slice(0, -1)]: /missing or extra/, [DEMO_DATASET.slice(0, -4)]: /cut off/,
    [DEMO_DATASET + DEMO_DATASET]: /too long|twice/, [DEMO_DATASET.replace('0510' + '00'.repeat(16), '')]: /network key/,
    [DEMO_DATASET.replace('000300000f', '0003000063')]: /Channel 99/, [DEMO_DATASET + '340400007530']: /pending/,
  };
  for (const [text, message] of Object.entries(bad)) {
    const d = parseDataset(text);
    assert.equal(d.ok, false); assert.match(d.message, message);
  }
  assert.equal(parseDataset('  ').empty, true);
});

const REPORT = `Verdict   : DEGRADED: best router link is weak (-88 dBm); move closer or check the antenna
Firmware  : 1.0.0 (ESP-IDF v6.1.1)
Uptime    : 2m05s   boots: 17   last reset: power-on
Network   : 'Home'  channel 25  PAN 0xedee  partition 0x0f9c98d4  leader id 19
Antenna   : external (U.FL)
Remote    : thread-hopper-9ee8.local, UDP 4747, name registered
Children  : 1 / 10
RLOC16  Type          AvgRSSI  LastRSSI  LQI  Age
0x4c00  router         -88      -90      3   5s
0xd002  child(sleepy)  -73      -72      3   9s`;

test('reads a real report', () => {
  const h = parseHealth(REPORT);
  assert.deepEqual([h.state, h.network, h.link, h.children, h.uptime, h.remote], ['DEGRADED', 'Home', -88, 1, '2m05s', 'thread-hopper-9ee8.local']);
  assert.deepEqual(ledFor(h), { pattern: 'problem', count: 1 });
});

test('the reasons ledFor looks for still exist in the firmware', () => {
  const c = readFileSync(new URL('../../main/health.c', import.meta.url), 'utf8');
  for (const text of ['link is weak', 'one-router partition', 'no border router', '=== Thread Hopper health ===']) assert.ok(c.includes(text), text);
});

test('LED blinks once per child', () => {
  const dark = (n) => steps('ok', n).filter(([on]) => !on).length;
  assert.deepEqual([dark(0), dark(1), dark(4), dark(20)], [0, 1, 4, 9]);
});

test('sets up a board over the console without logging the dataset', async () => {
  const log = [];
  const con = new BoardConsole(new DemoFirmware({ joinMs: 0 }), { onLine: (l) => log.push(l) });
  con.start();
  assert.equal((await con.waitUntilReady()).state, 'NO-CREDENTIALS');
  await con.setAntenna(true);
  await con.provision(DEMO_DATASET);
  const h = await con.health();
  assert.deepEqual([h.state, h.network, h.antenna], ['OK', 'MyHomeDemo', 'external (U.FL)']);
  await con.close();
  assert.ok(log.length > 5);
  assert.ok(!log.join('\n').includes(DEMO_DATASET.slice(0, 12)) && !/[0-9a-f]{20}/i.test(log.join('\n')));
  assert.equal(mask('provision add 0e08'), 'provision add [hidden]');
});

test('published firmware matches its manifest', () => {
  const m = JSON.parse(readFileSync(new URL('../firmware/manifest.json', import.meta.url)));
  for (const p of m.parts) {
    const b = readFileSync(new URL(`../firmware/${p.path}`, import.meta.url));
    assert.equal(createHash('sha256').update(b).digest('hex'), p.sha256);
  }
});

test('reports from boards with the old name are still recognized', () => {
  for (const name of ['Thread Hopper', 'Thread Router Repeater']) assert.match(`=== ${name} health ===`, REPORT_START);
  assert.doesNotMatch('=== Something else health ===', REPORT_START);
});
