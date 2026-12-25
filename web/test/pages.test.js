import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync, existsSync } from 'node:fs';

const web = new URL('../', import.meta.url);
for (const page of ['index.html', 'flash.html']) {
  test(`${page}: every local link, file and id exists`, () => {
    const html = readFileSync(new URL(page, web), 'utf8');
    for (const [, link] of html.matchAll(/(?:href|src)="([^"]+)"/g)) {
      if (link.startsWith('https://')) continue;   // another site, not a local file
      const [path, id] = link.split('#');
      if (path && path !== './') assert.ok(existsSync(new URL(path.split('?')[0], web)), link);
      if (id) assert.ok(html.includes(`id="${id}"`), link);
    }
    const js = readFileSync(new URL(page === 'index.html' ? 'js/home.js' : 'js/app.js', web), 'utf8');
    for (const [, id] of js.matchAll(/\$\('([\w-]+)'\)/g)) assert.ok(html.includes(`id="${id}"`), id);
    assert.ok(html.includes("connect-src 'self'"));
  });
}
