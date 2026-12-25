import { parseDataset } from './dataset.js';
import { ledFor } from './health.js';
import { playLed } from './led.js';
import { mask } from './console.js';

const $ = (id) => document.getElementById(id);
const params = new URLSearchParams(location.search);
const demo = params.has('demo');
const canFlash = demo || 'serial' in navigator;
const led = playLed($('lamp'));
const state = { dataset: null, keep: false, external: null, busy: false, session: 0, con: null };

$('demo-banner').hidden = !demo;
$('unsupported').hidden = canFlash;
$('flash').disabled = $('check').disabled = $('erase').disabled = !canFlash;

// ---- steps
function go(step, focus = true) {
  for (let i = 1; i <= 4; i++) $(`s${i}`).dataset.state = i < step ? 'done' : i === step ? 'now' : 'todo';
  // Once a board is done its dataset is gone from the page, so start over with “Flash another board”.
  document.querySelectorAll('.change').forEach((b) => { b.hidden = step === 4; });
  if (!focus) return;
  const h = $(`s${step}`).querySelector('h2');
  h.tabIndex = -1; h.focus({ preventScroll: true });
  $(`s${step}`).scrollIntoView({ block: 'start', behavior: matchMedia('(prefers-reduced-motion: reduce)').matches ? 'auto' : 'smooth' });
}
const summary = (step, text) => { $(`s${step}`).querySelector('.summary').textContent = text; };
document.querySelectorAll('.change').forEach((b, i) => b.addEventListener('click', () => {
  if (state.busy) return;
  stopLive();
  go(i + 1);
}));

const log = (line) => {
  const pre = $('log');
  const follow = pre.scrollTop + pre.clientHeight > pre.scrollHeight - 30;
  pre.textContent = (pre.textContent + mask(line).trimEnd() + '\n').slice(-40000);
  if (follow) pre.scrollTop = pre.scrollHeight;
};

// ---- 1: network
document.querySelectorAll('[data-source]').forEach((b) => b.addEventListener('click', () => {
  document.querySelectorAll('[data-source]').forEach((x) => {
    x.setAttribute('aria-pressed', x === b);
    $(`g-${x.dataset.source}`).hidden = x !== b;
  });
}));

function checkDataset() {
  const d = parseDataset($('dataset').value);
  state.dataset = d.ok ? d : null;
  $('use').disabled = !d.ok;
  $('result').className = `result ${d.ok ? 'good' : 'bad'}`;
  $('result').textContent = !d.ok ? d.message
    : `Found “${d.name}” on channel ${d.channel}${d.fromApple ? ', which looks like an Apple Home network' : ''}. Is that yours?`;
}
$('dataset').addEventListener('input', checkDataset);
$('use').addEventListener('click', () => { state.keep = false; summary(1, state.dataset.name); go(2); });
$('keep').addEventListener('click', () => { state.keep = true; summary(1, 'Keep the board’s network'); go(2); });

// ---- 2: antenna
document.querySelectorAll('[data-antenna]').forEach((b) => b.addEventListener('click', () => {
  state.external = b.dataset.antenna === 'external';
  summary(2, state.external ? 'External antenna' : 'Built-in antenna');
  $('flash-note').textContent = state.keep
    ? 'This updates the firmware. The board keeps the network it already has.'
    : `This erases whatever is on the board, then sets it up for “${state.dataset.name}”.`;
  go(3);
}));

// ---- 3: flash
async function pick() {
  if (demo) {
    const { DemoBoard } = await import('./demo.js');
    return new DemoBoard({ weak: params.has('weak') });
  }
  const { pickBoard } = await import('./board.js');
  return pickBoard();
}
const explain = (error) => error?.name === 'NotFoundError' ? 'No board was chosen. If yours isn’t in the list, see the tips below.'
  : error?.name === 'InvalidStateError' || error?.name === 'NetworkError' || /Failed to open serial port/i.test(error?.message ?? '') ? 'Another program is using the board. Close any serial monitors and try again.'
  : error?.message || 'Something went wrong. Unplug the board, plug it back in and try again.';

const consoleHandlers = (session) => ({
  onLine: log,
  onLost: () => { if (session === state.session) lost(); },
});

function setBusy(busy) {
  state.busy = busy;
  $('flash').disabled = $('check').disabled = $('erase').disabled = $('again').disabled = busy || !canFlash;
  document.querySelectorAll('.change').forEach((b) => { b.disabled = busy; });
}
const status = (text) => { $('progress-text').textContent = text; };

$('flash').addEventListener('click', async () => {
  $('flash-error').textContent = '';
  setBusy(true);
  let con;
  try {
    const board = await pick();
    await stopLive();
    $('progress').hidden = false; $('bar').value = 0;
    await board.flash({ eraseAll: !state.keep, onStatus: status, onLog: log, onProgress: (p) => { $('bar').value = p; } });
    status('Starting the board');
    con = await board.openConsole(consoleHandlers(++state.session));
    if (!board.isSame(await con.waitUntilReady())) throw new Error('A different board answered. Unplug the others and try again.');
    status('Saving your settings');
    await con.setAntenna(state.external);
    if (!state.keep) {
      await con.provision(state.dataset.hex);
      // Done with it: don't leave the network key sitting in the page.
      $('dataset').value = ''; checkDataset();
    }
    summary(3, 'Done');
    live(con);
  } catch (error) {
    state.session++;
    await con?.close().catch(() => {});
    log(`Error: ${error?.message ?? error}`);
    $('flash-error').textContent = explain(error);
  } finally {
    $('progress').hidden = true;
    setBusy(false);
  }
});

$('check').addEventListener('click', async () => {
  setBusy(true);
  try {
    const board = await pick();
    await stopLive();
    go(4);
    summary(1, ''); summary(2, ''); summary(3, '');
    tell('Connecting to the board', '');
    const con = await board.openConsole(consoleHandlers(++state.session));
    live(con);
  } catch (error) {
    if (error?.name !== 'NotFoundError') {
      go(4);
      tell('Couldn’t connect', explain(error));
      $('again').hidden = false;
    }
  } finally { setBusy(false); }
});

// ---- 4: live health
const tell = (title, text) => {
  if ($('live-title').textContent !== title) $('live-title').textContent = title;
  if ($('live-text').textContent !== text) $('live-text').textContent = text;
};

function lost() {
  state.con?.close().catch(() => {});   // frees the port, so the same board can be used again
  state.con = null;
  led.set('off');
  tell('Board unplugged', 'If it said it was working, it will rejoin by itself wherever you plug it in.');
  $('again').hidden = false;
}

async function stopLive() {
  state.session++;
  const con = state.con;
  state.con = null;
  await con?.close().catch(() => {});
}

function describe(h, waited) {
  const gadgets = h.children === 1 ? '1 gadget is' : `${h.children} gadgets are`;
  switch (h.state) {
    case 'OK': return ['It’s working', h.children ? `${gadgets} using it right now.` : 'It’s ready. Gadgets move over in their own time, which can take hours or days.'];
    case 'JOINING': return ['Joining your network', 'It found the network and is settling in. This usually takes under a minute.'];
    case 'NO-CREDENTIALS': return ['Not set up yet', 'This board has no network details. Choose “Flash another board” to set it up.'];
    case 'DEGRADED':
      if (h.reason.includes('link is weak')) return ['Working, but the signal is weak', 'Move it closer to your Apple TV or HomePod, and away from metal.'];
      if (h.reason.includes('one-router partition')) return ['Cut off from your network', 'It can’t reach the rest of your network. Move it closer to your Apple TV or HomePod. It keeps trying by itself.'];
      if (h.reason.includes('no border router')) return ['Can’t reach your home network', 'Check that your Apple TV, HomePod or hub is on. The repeater will reconnect by itself.'];
      return ['Connected, but not repeating', 'It may be too far away, or your network may already have enough repeaters.'];
    default: return waited > 90
      ? ['Can’t find your network', 'Move it closer to your Apple TV or HomePod. If it’s already close, get a fresh copy of the dataset, and check your antenna choice.']
      : ['Looking for your network', 'This can take a minute.'];
  }
}

async function live(con) {
  const session = state.session;
  state.con = con;
  go(4);
  $('stats').hidden = $('next').hidden = $('again').hidden = true;
  tell('Waiting for the board', '');
  led.set('searching');
  let searchingSince = Date.now(), misses = 0;
  while (session === state.session && !con.closed) {
    try {
      const h = await con.health();
      if (session !== state.session) return;
      misses = 0;
      if (!['SEARCHING', 'STARTING'].includes(h.state)) searchingSince = Date.now();
      const { pattern, count } = ledFor(h);
      led.set(pattern, count);
      tell(...describe(h, (Date.now() - searchingSince) / 1000));
      const stats = [['Network', h.network || 'None'], ['Signal', h.link === null ? 'Measuring' : `${h.link} dBm`],
        ['Gadgets connected', h.children], ['Antenna', h.antenna], ['Name on your network', h.registered ? h.remote : 'Not registered yet'], ['Firmware', h.firmware.split(' ')[0]]];
      $('stats').replaceChildren(...stats.map(([k, v]) => {
        const div = document.createElement('div'), dt = document.createElement('dt'), dd = document.createElement('dd');
        dt.textContent = k; dd.textContent = v; div.append(dt, dd); return div;
      }));
      $('stats').hidden = false;
      $('next').hidden = h.state !== 'OK';
      $('again').hidden = false;
    } catch {
      if (session === state.session && !con.closed && ++misses >= 3) {
        tell('The board isn’t answering', 'It may not have this firmware yet, or another program may be using it.');
        led.set('off');
        $('again').hidden = false;
      }
    }
    await new Promise((r) => setTimeout(r, 2000));
  }
}

async function startOver(focus) {
  await stopLive();
  led.set('off');
  state.dataset = null; state.external = null;
  $('dataset').value = '';
  checkDataset();
  go(1, focus);
}
$('again').addEventListener('click', () => startOver(true));

// ---- erase
$('to-erase').addEventListener('click', () => { $('erase-box').open = true; });
$('erase').addEventListener('click', async () => {
  const say = (text, kind = '') => { $('erase-status').className = `result ${kind}`; $('erase-status').textContent = text; };
  say('');
  setBusy(true);
  try {
    const board = await pick();
    if (state.con) await startOver(false);   // the live view would be showing a board that's about to be blank
    await board.erase({ onStatus: (text) => say(`${text}…`), onLog: log });
    say('Erased, and checked. The board is blank.', 'good');
  } catch (error) {
    log(`Error: ${error?.message ?? error}`);
    say(error?.name === 'NotFoundError' ? 'No board was chosen, so nothing was erased.' : `The erase didn’t finish, so don’t give the board away yet. ${explain(error)}`, 'bad');
  } finally { setBusy(false); }
});

addEventListener('beforeunload', (e) => { if (state.busy && !demo) e.preventDefault(); });
if (demo) import('./demo.js').then(({ DEMO_DATASET }) => { $('dataset').value = DEMO_DATASET; checkDataset(); });
else if (canFlash) {
  // Load everything early: it lets people go offline before pasting, and the board picker opens right after the click.
  import('./board.js').then((m) => m.loadFirmware())
    .then(() => { $('offline').textContent = 'Everything is loaded, so you can go offline now.'; })
    .catch(() => { $('offline').textContent = 'The firmware hasn’t loaded yet. Reload the page before going offline.'; });
}
go(1, false);
