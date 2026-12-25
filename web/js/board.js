// A real board on USB: flash it with Espressif's esptool-js, then open its console.

import { ESPLoader, Transport } from '../vendor/esptool.js';
import { BoardConsole } from './console.js';

const USB = { usbVendorId: 0x303a, usbProductId: 0x1001 };   // ESP32-C6 built-in USB
const wait = (ms) => new Promise((r) => setTimeout(r, ms));

// The settings area of the flash (see partitions.csv), where the network key is stored, and its MD5 when blank.
const SETTINGS = { address: 0x9000, size: 0x6000, blankMd5: '5c65ae66b72ed07bba39174eb31762ed' };

// Turn the library's and the browser's errors into something people can act on.
function plain(error) {
  const text = error?.message ?? '';
  if (/Failed to connect with the device/i.test(text)) {
    return new Error('The board didn’t respond. Unplug it, hold its B (boot) button while plugging it back in, let go, then try again.');
  }
  if (/MD5 of file/i.test(text)) return new Error('The firmware didn’t copy correctly. Try again, with a different cable if you have one.');
  if (/device has been lost|disconnected|port is closed/i.test(text)) return new Error('The board was unplugged partway through. Plug it back in and try again.');
  return error;
}

export async function pickBoard() {
  return new RealBoard(await navigator.serial.requestPort({ filters: [USB] }));
}

// Downloaded once, as the page opens, so flashing works with the internet turned off.
let firmware;
export function loadFirmware() {
  firmware ??= downloadFirmware().catch((error) => { firmware = undefined; throw error; });
  return firmware;
}

async function downloadFirmware() {
  const get = async (path) => {
    const res = await fetch(`firmware/${path}`, { cache: 'no-cache' }).catch(() => null);
    if (!res?.ok) throw new Error('Couldn’t download the firmware. Check your connection and try again.');
    return res;
  };
  const manifest = await (await get('manifest.json')).json();
  const files = await Promise.all(manifest.parts.map(async (part) => {
    const data = new Uint8Array(await (await get(part.path)).arrayBuffer());
    const hash = new Uint8Array(await crypto.subtle.digest('SHA-256', data));
    if ([...hash].map((b) => b.toString(16).padStart(2, '0')).join('') !== part.sha256) {
      throw new Error('The firmware download was damaged. Reload the page and try again.');
    }
    return { data, address: part.offset };
  }));
  return { manifest, files };
}

class RealBoard {
  constructor(port) { this.port = port; }

  async flash({ eraseAll, onStatus, onProgress, onLog }) {
    onStatus('Getting the firmware ready');
    const { manifest, files } = await loadFirmware();
    const total = files.reduce((n, f) => n + f.data.length, 0);
    const before = files.map((_, i) => files.slice(0, i).reduce((n, f) => n + f.data.length, 0));

    await this.#withLoader({ onStatus, onLog }, async (loader) => {
      onStatus(eraseAll ? 'Erasing the board' : 'Writing the firmware');
      await loader.writeFlash({
        fileArray: files, eraseAll, compress: true,
        flashMode: manifest.flashMode, flashFreq: manifest.flashFreq, flashSize: manifest.flashSize,
        reportProgress: (i, written, size) => {
          onStatus('Writing the firmware');
          onProgress((before[i] + (written / size) * files[i].data.length) / total);
        },
      });
      onStatus('Restarting the board');
      await this.#restart(loader, onLog);
    });
    await wait(1500);
  }

  // Wipe the whole chip, not just the settings: deleted settings can linger in flash.
  async erase({ onStatus, onLog }) {
    await this.#withLoader({ onStatus, onLog }, async (loader) => {
      onStatus('Erasing the board. Keep it plugged in');
      await loader.eraseFlash();
      onStatus('Checking that it’s blank');
      if (await loader.flashMd5sum(SETTINGS.address, SETTINGS.size) !== SETTINGS.blankMd5) {
        throw new Error('Some data is still on the board. Try again.');
      }
      await this.#restart(loader, onLog);
    });
  }

  // The work is already done and checked, and the board can drop off USB as it resets, so this never fails.
  async #restart(loader, onLog) {
    try { await loader.after('hard_reset'); } catch (error) { onLog(`Restart: ${error?.message ?? error}`); }
  }

  // The firmware names itself after the last four digits of its hardware address.
  isSame(health) {
    const id = health.remote.match(/-([0-9a-f]{4})\.local$/)?.[1];
    return !id || !this.mac || this.mac.replace(/:/g, '').toLowerCase().endsWith(id);
  }

  async #withLoader({ onStatus, onLog }, work) {
    onStatus('Connecting to the board');
    const transport = new Transport(this.port);
    const line = (text) => onLog(String(text));
    // Baud rate means nothing on native USB; 115200 avoids closing and reopening the port.
    const loader = new ESPLoader({ transport, baudrate: 115200, terminal: { clean() {}, writeLine: line, write: line } });
    try {
      await loader.main();
      // Compare the exact name: an ESP32-C61 is a different chip.
      const name = loader.chip.CHIP_NAME;
      if (name !== 'ESP32-C6') throw new Error(`This is an ${name}, not an ESP32-C6, so it was left alone.`);
      // Without the helper program running, the library skips a full erase without saying so.
      if (!loader.IS_STUB) throw new Error('This board is locked, so it can’t be changed from here.');
      this.mac = await loader.chip.readMac(loader);
      await work(loader);
    } catch (error) {
      throw plain(error);
    } finally {
      await transport.disconnect().catch(() => {});
    }
  }

  async openConsole(handlers) {
    // After a reset the board can drop off USB for a moment and come back as a new port object.
    let lastError;
    for (let i = 0; i < 20; i++) {
      const ports = (await navigator.serial.getPorts()).filter((p) => p.connected !== false
        && p.getInfo().usbVendorId === USB.usbVendorId && p.getInfo().usbProductId === USB.usbProductId);
      // Only guess when there's nothing to confuse it with.
      const port = ports.includes(this.port) ? this.port : ports.length === 1 ? ports[0] : null;
      if (port) {
        try {
          await port.open({ baudRate: 115200, bufferSize: 8192 });
          this.port = port;
          // Drop RTS before DTR: the other way round resets the chip.
          await port.setSignals({ requestToSend: false }).catch(() => {});
          await port.setSignals({ dataTerminalReady: false }).catch(() => {});
          const con = new BoardConsole(port, handlers);
          con.start();
          const close = con.close.bind(con);
          con.close = async () => { await close(); await port.close().catch(() => {}); };
          return con;
        } catch (error) { lastError = error; }
      }
      await wait(500);
    }
    throw new Error(lastError?.name === 'NetworkError' || lastError?.name === 'InvalidStateError'
      ? 'Another program is using the board. Close any serial monitors and try again.'
      : 'The board didn’t come back after restarting. Unplug any other boards, plug this one back in and try again.');
  }
}
