// Decode and check a Thread "active operational dataset" (hex TLVs). Runs only in this page.
// The result never includes the network key.

const NEEDED = { 0: 'channel', 1: 'PAN ID', 2: 'extended PAN ID', 3: 'network name', 5: 'network key', 7: 'mesh-local prefix', 14: 'timestamp' };
const LENGTHS = { 0: 3, 1: 2, 2: 8, 4: 16, 5: 16, 7: 8, 14: 8 };
const MAX_BYTES = 254;

const fail = (message) => ({ ok: false, message });

export function parseDataset(text) {
  // Accept what people really paste: spaces, line breaks, quotes, 0x, and ot-ctl's trailing "Done".
  const hex = text.replace(/\bDone\b/gi, '').replace(/0x/gi, '').replace(/[\s"'`:,>]/g, '').toLowerCase();
  if (!hex) return { ok: false, empty: true, message: '' };
  if (/[^0-9a-f]/.test(hex)) {
    return fail('That has characters that don’t belong. A dataset uses only the digits 0–9 and the letters a–f.');
  }
  if (hex.length === 32) return fail('That looks like only the network key. You need the full “Active dataset TLVs”, which is much longer.');
  if (hex.length === 16) return fail('That looks like only the extended PAN ID. You need the full “Active dataset TLVs”, which is much longer.');
  if (hex.length % 2) return fail('One character is missing or extra. Copy the whole string again.');
  if (hex.length / 2 > MAX_BYTES) return fail('That’s too long to be a dataset. Check that you pasted it only once.');

  const bytes = Uint8Array.from(hex.match(/../g), (h) => parseInt(h, 16));
  const tlv = new Map();
  for (let i = 0; i < bytes.length;) {
    const type = bytes[i], length = bytes[i + 1];
    if (length === undefined || i + 2 + length > bytes.length) {
      return fail('The end is cut off. Copy the whole string again.');
    }
    if (tlv.has(type)) return fail('Part of this appears twice. Check that you pasted it only once.');
    if (LENGTHS[type] !== undefined && LENGTHS[type] !== length) {
      return fail('This doesn’t decode as a Thread dataset. Copy the whole string again.');
    }
    tlv.set(type, bytes.subarray(i + 2, i + 2 + length));
    i += 2 + length;
  }
  if (tlv.has(51) || tlv.has(52)) return fail('This is a pending dataset (a change that hasn’t happened yet). You need the active one.');
  const missing = Object.keys(NEEDED).filter((t) => !tlv.has(Number(t))).map((t) => NEEDED[t]);
  if (missing.length) return fail(`This dataset is missing its ${missing.join(', ')}. Copy the full “Active dataset TLVs”.`);

  const channel = (tlv.get(0)[1] << 8) | tlv.get(0)[2];
  if (channel < 11 || channel > 26) return fail(`Channel ${channel} isn’t a Thread channel (11–26). Copy the string again.`);
  const name = new TextDecoder().decode(tlv.get(3));
  if (!name || tlv.get(3).length > 16) return fail('The network name doesn’t look right. Copy the string again.');
  const seconds = tlv.get(14).subarray(0, 6).reduce((n, b) => n * 256 + b, 0);
  return {
    ok: true, hex, name, channel,
    panId: '0x' + [...tlv.get(1)].map((b) => b.toString(16).padStart(2, '0')).join(''),
    // Some networks use a small counter instead of a real date.
    date: seconds > 1262304000 ? new Date(seconds * 1000) : null,
    fromApple: /^MyHome\d+$/.test(name),
  };
}
