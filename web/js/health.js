// Read the firmware's `health` report (see build_report in main/health.c).

export const REPORT_START = /^=== Thread (?:Hopper|Router Repeater) health ===/;   // the second name is firmware 1.0.0 and older
export const REPORT_END = /^={30,}\s*$/;

export function parseHealth(text) {
  const field = (name) => text.match(new RegExp(`^${name}\\s*: (.*)$`, 'm'))?.[1].trim() ?? '';
  const verdict = field('Verdict').match(/^([A-Z-]+): ?(.*)$/);
  if (!verdict) return null;
  const neighbors = [...text.matchAll(/^(0x[0-9a-f]{4})\s+(\S+)\s+(-?\d+)\s+(-?\d+)\s+(\d+)\s+(\d+)s/gm)].map((m) => ({
    id: m[1], child: m[2].startsWith('child'), rssi: Number(m[3]), last: Number(m[4]), age: Number(m[6]),
  }));
  const routers = neighbors.filter((n) => !n.child);
  return {
    state: verdict[1],
    reason: verdict[2],
    firmware: field('Firmware'),
    uptime: field('Uptime').split('   ')[0],
    network: field('Network').match(/^'(.*)'  channel/)?.[1] ?? '',
    antenna: field('Antenna'),
    remote: field('Remote').split(',')[0],
    registered: /name registered/.test(field('Remote')),
    children: Number(field('Children').split('/')[0]) || 0,
    link: routers.length ? Math.max(...routers.map((r) => r.rssi)) : null,
    neighbors,
  };
}

// Which problem pattern the LED shows. The report gives the reason in words, so match those.
export function ledFor(health) {
  if (health.state === 'OK') return { pattern: 'ok', count: health.children };
  if (health.state === 'NO-CREDENTIALS') return { pattern: 'problem', count: 4 };
  if (health.state === 'DEGRADED') {
    const r = health.reason;
    return { pattern: 'problem', count: r.includes('link is weak') ? 1 : /one-router partition|no border router/.test(r) ? 3 : 2 };
  }
  return { pattern: health.state === 'JOINING' ? 'joining' : 'searching', count: 0 };
}
