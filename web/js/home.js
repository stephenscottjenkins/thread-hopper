import { playLed } from './led.js';

const $ = (id) => document.getElementById(id);

// The house: plug the repeater in and out.
const hero = playLed($('hero-led'));
const house = document.querySelector('.house');
const show = (on) => {
  house.dataset.on = on;
  hero.set(on ? 'ok' : 'off', 3);
  $('plug').textContent = on ? 'Unplug the repeater' : 'Plug it back in';
  $('plug-note').textContent = on ? 'Three gadgets upstairs use the repeater, so its light blinks three times.' : 'Upstairs is out of reach. The lock downstairs still works.';
};
$('plug').addEventListener('click', () => show(house.dataset.on !== 'true'));
show(true);

// The light: every pattern the board can show.
const LIGHTS = [
  ['Four gadgets', 'ok', 4, 'Lit means good. It blinks off once for each gadget it’s helping, then pauses.'],
  ['No gadgets yet', 'ok', 0, 'Solid light: connected and ready. Gadgets move over in their own time.'],
  ['Joining', 'joining', 0, 'Slow, even blinking: it found your network and is settling in.'],
  ['Searching', 'searching', 0, 'Fast flicker: it’s looking for your network.'],
  ['Weak spot', 'problem', 1, 'Mostly dark means a problem. One flash: the signal is weak here, so try another spot.'],
  ['Not repeating', 'problem', 2, 'Two flashes: it’s connected but not repeating. Your network may already have enough repeaters.'],
  ['Cut off', 'problem', 3, 'Three flashes: it can’t reach your home network. Check your Apple TV or HomePod is on, or move the board closer. It keeps trying by itself.'],
  ['Not set up', 'problem', 4, 'Four flashes: it has no network details yet. Set it up from this site.'],
];
const lamp = playLed($('lamp'));
const buttons = LIGHTS.map(([label, pattern, count, text]) => {
  const b = document.createElement('button');
  b.type = 'button'; b.className = 'chip'; b.textContent = label;
  b.addEventListener('click', () => {
    lamp.set(pattern, count);
    $('lamp-text').textContent = text;
    buttons.forEach((x) => x.setAttribute('aria-pressed', x === b));
  });
  return b;
});
$('lamp-choices').append(...buttons);
buttons[0].click();
