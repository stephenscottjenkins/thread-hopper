// The same blink patterns as led_task in main/health.c, for any element: sets data-lit="true|false".

const BLINK = 500, GAP = 500, PAUSE = 3000, MAX = 9;

export function steps(pattern, count = 0) {
  if (pattern === 'ok' || pattern === 'problem') {
    const background = pattern === 'ok';
    const n = Math.min(count, MAX);
    if (!n) return [[background, 1000]];
    const out = [[background, 1200]];   // on screen only: a lead-in, so the first blink isn't missed
    for (let i = 0; i < n; i++) out.push([!background, BLINK], [background, i + 1 < n ? GAP : PAUSE - 1200]);
    return out;
  }
  if (pattern === 'joining') return [[true, 500], [false, 500]];
  if (pattern === 'searching') return [[true, 200], [false, 200]];   // the board is faster; slowed here so a large light doesn't strobe
  return [[false, 1000]];
}

export function playLed(element) {
  let timer = 0, current = '';
  const set = (pattern, count = 0) => {
    const key = `${pattern}:${count}`;
    if (key === current) return;
    current = key;
    clearTimeout(timer);
    const list = steps(pattern, count);
    let i = 0;
    const tick = () => {
      const [on, ms] = list[i];
      element.dataset.lit = on;
      i = (i + 1) % list.length;
      if (list.length > 1) timer = setTimeout(tick, ms);
    };
    tick();
  };
  return { set };
}
