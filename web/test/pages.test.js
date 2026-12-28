import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync, existsSync } from 'node:fs';

const web = new URL('../', import.meta.url);
for (const page of ['index.html', 'flash.html', 'cases.html', 'dataset.html']) {
  test(`${page}: every local link, file and id exists`, () => {
    const html = readFileSync(new URL(page, web), 'utf8');
    for (const [, link] of html.matchAll(/(?:href|src)="([^"]+)"/g)) {
      if (link.startsWith('https://')) continue;   // another site, not a local file
      const [path, id] = link.split('#');
      if (path && path !== './') assert.ok(existsSync(new URL(path.split('?')[0], web)), link);
      const target = !path ? html : readFileSync(new URL(path === './' ? 'index.html' : path.split('?')[0], web), 'utf8');
      if (id) assert.ok(target.includes(`id="${id}"`), link);
    }
    const script = { 'index.html': 'js/home.js', 'flash.html': 'js/app.js' }[page];   // the others have no script
    const js = script ? readFileSync(new URL(script, web), 'utf8') : '';
    for (const [, id] of js.matchAll(/\$\('([\w-]+)'\)/g)) assert.ok(html.includes(`id="${id}"`), id);
    assert.ok(html.includes("connect-src 'self'"));
  });
}
