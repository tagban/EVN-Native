// evedit.net design mockup: starfield, phone menu, Captain Hector's visits.
// Sprites are read from generated/site-art (the player's own game files, never committed).
const ART = '../../../generated/site-art/';

/* ---------- starfield: three layers drifting slowly, as in flight ---------- */
(function stars() {
  const c = document.getElementById('stars');
  if (!c) return;
  const g = c.getContext('2d');
  const still = matchMedia('(prefers-reduced-motion: reduce)').matches;
  let w, h, dpr, layers;
  function seed() {
    dpr = Math.min(devicePixelRatio || 1, 2);
    w = c.width = innerWidth * dpr; h = c.height = innerHeight * dpr;
    const n = Math.round(innerWidth * innerHeight / 2600);
    layers = [0.6, 1.0, 1.6].map((size, i) => ({
      speed: [3, 7, 14][i] * dpr,
      stars: Array.from({ length: Math.round(n / (i + 1)) }, () => ({
        x: Math.random() * w, y: Math.random() * h, s: size * dpr * (0.6 + Math.random() * 0.6),
        a: 0.35 + Math.random() * 0.65, t: Math.random() * 6.3,
      })),
    }));
  }
  let last = performance.now();
  function frame(now) {
    const dt = Math.min(0.05, (now - last) / 1000); last = now;
    g.fillStyle = '#000'; g.fillRect(0, 0, w, h);
    for (const L of layers) for (const s of L.stars) {
      if (!still) { s.x -= L.speed * dt; if (s.x < -2) { s.x = w + 2; s.y = Math.random() * h; } s.t += dt * 1.3; }
      g.globalAlpha = s.a * (0.8 + 0.2 * Math.sin(s.t));
      g.fillStyle = '#fff'; g.fillRect(s.x, s.y, s.s, s.s);
    }
    g.globalAlpha = 1;
    if (!still) requestAnimationFrame(frame);
  }
  seed(); addEventListener('resize', () => { seed(); if (still) frame(performance.now()); });
  requestAnimationFrame(frame);
})();

/* ---------- phone menu ---------- */
document.querySelectorAll('.menu-btn').forEach(b => b.addEventListener('click', () => {
  const p = document.querySelector('.menu-panel');
  const open = p.classList.toggle('open');
  b.setAttribute('aria-expanded', open);
}));

/* ---------- sprites: <i class="spr" data-ship="valkyrie" data-f="4" data-s="2"> ---------- */
const SHIPS = {
  shuttle: [24, 36], pegasus: [64, 36], starbridge: [48, 36], starliner: [96, 36], lightning: [48, 36],
  valkyrie: [48, 36], argosy: [48, 36], 'fed-carrier': [128, 64], manticore: [112, 36], 'aurora-cruiser': [120, 64],
  firebird: [32, 36], phoenix: [32, 36], thunderhead: [48, 36], arachnid: [96, 36], manta: [40, 36], scarab: [96, 36],
  raven: [192, 64], viper: [32, 36], wraith: [48, 36], 'vellos-arrow': [64, 36], 'krypt-pod': [48, 36],
  zephyr: [48, 36], leviathan: [144, 64], dragon: [80, 36], cambrian: [120, 36],
};
function ship(el) {
  const [size, n] = SHIPS[el.dataset.ship];
  el.classList.add('spr');
  el.style.setProperty('--w', size + 'px'); el.style.setProperty('--h', size + 'px'); el.style.setProperty('--n', n);
  if (el.dataset.s) el.style.setProperty('--s', el.dataset.s);
  // data-f is a heading in degrees (0 = north, clockwise), turned into the nearest frame
  if (el.dataset.f) el.style.setProperty('--f', Math.round((+el.dataset.f % 360) / (360 / n)) % n);
  el.style.backgroundImage = `url(${ART}ship-${el.dataset.ship}.png)`;
}
document.querySelectorAll('[data-ship]').forEach(ship);
document.querySelectorAll('img[data-art]').forEach(i => { i.src = ART + i.dataset.art + '.png'; });

/* ---------- Captain Hector: an occasional visit, to say thank you ----------
   Not a nag. He comes at most once a week, on about a third of visits, after the reader has been
   on a page for a while, and leaves with one click. The thank-you list is data (hector.json on the
   real site), so names can be added without touching code. */
const HECTOR = {
  ship: 'thunderhead',
  everyDays: 7, chance: 0.35, afterSeconds: 25,
  thanks: [
    { to: 'Matt Burch', text: 'Matt Burch wrote Escape Velocity. Every jump you make in this archive started with him. Thanks, Matt.' },
    { to: 'Andrew Welch', text: 'Andrew Welch founded Ambrosia Software, which published the EV games and kept them flying for years. Thanks, Andrew.' },
    { to: 'ATMOS', text: 'ATMOS made EV Nova: the ships, the worlds, the stories. Thanks to all of you.' },
    { to: 'andrews05 and FunkyFr3sh', text: 'Community Edition keeps Nova running on today’s machines, and this whole project builds on it. Thanks, both of you.' },
    { to: 'the plug-in makers', text: 'Everything in the archive was made by someone in this community, much of it more than twenty years ago. Thank you, all of you.' },
  ],
};
function hectorDue() {
  try {
    // never on someone's first visit
    if (!localStorage.getItem('hector-first')) { localStorage.setItem('hector-first', Date.now()); return false; }
    const last = +localStorage.getItem('hector-last') || 0;
    return Date.now() - last > HECTOR.everyDays * 864e5 && Math.random() < HECTOR.chance;
  } catch (e) { return false; }
}
function hectorNext() {
  let i = 0;
  try { i = (+localStorage.getItem('hector-next') || 0) % HECTOR.thanks.length; localStorage.setItem('hector-next', i + 1); localStorage.setItem('hector-last', Date.now()); } catch (e) {}
  return HECTOR.thanks[i];
}
function heading(dx, dy) { return (Math.atan2(dx, -dy) * 180 / Math.PI + 360) % 360; }
function hail() {
  if (document.querySelector('.hail.open')) return;
  const t = hectorNext();
  const panel = document.createElement('aside');
  panel.className = 'hail'; panel.setAttribute('role', 'dialog'); panel.setAttribute('aria-label', 'Incoming hail');
  panel.innerHTML = `
    <div class="frame"><div class="in">
      <div class="plate"><span class="led"></span><h2>Incoming hail</h2><span class="dim mono">ch. 7100</span></div>
      <div class="body">
        <div class="cam viewport"><div class="stars"></div><i class="spin" data-ship="${HECTOR.ship}" data-s="1.6"></i></div>
        <div>
          <div class="who">Captain Hector<small>Shareware Enforcer (retired)</small></div>
          <p>Nobody owes a shareware fee here, so I just drop by now and then to remember the good times.</p>
          <p>${t.text}</p>
        </div>
      </div>
      <div class="acts"><a class="btn" href="#credits">All credits</a><button class="btn red" data-close>Thanks, Hector</button></div>
    </div></div>`;
  document.body.appendChild(panel);
  panel.querySelectorAll('[data-ship]').forEach(ship);
  const still = matchMedia('(prefers-reduced-motion: reduce)').matches;
  const fly = document.createElement('i');
  fly.className = 'flyby'; fly.dataset.ship = HECTOR.ship; fly.dataset.s = '1.5';
  // he arrives from the upper right and stops beside the panel (above it on a phone)
  const phone = innerWidth <= 900;
  const from = [innerWidth + 80, innerHeight * 0.12];
  const ph = panel.offsetHeight;
  const to = phone ? [innerWidth / 2 - 36, innerHeight - 8 - ph - 84] : [innerWidth - 444 - 120, innerHeight - 24 - ph / 2 - 36];
  fly.dataset.f = heading(to[0] - from[0], to[1] - from[1]);
  document.body.appendChild(fly); ship(fly);
  const open = () => { panel.classList.add('open'); panel.querySelector('[data-close]').focus({ preventScroll: true }); };
  if (still) { fly.remove(); open(); }
  else fly.animate([{ transform: `translate(${from[0]}px,${from[1]}px)` }, { transform: `translate(${to[0]}px,${to[1]}px)` }],
    { duration: 1800, easing: 'cubic-bezier(.2,.7,.3,1)', fill: 'forwards' }).onfinish = () => {
      // he turns to face the panel (east on desktop, south on a phone), then hails
      const n = SHIPS[HECTOR.ship][1];
      fly.style.setProperty('--f', Math.round((phone ? 180 : 90) / (360 / n)) % n);
      open();
    };
  panel.querySelector('[data-close]').addEventListener('click', () => {
    panel.classList.remove('open');
    if (still) { panel.remove(); return; }
    // and leaves to the upper left
    const out = [-120, -60];
    const n = SHIPS[HECTOR.ship][1];
    fly.style.setProperty('--f', Math.round(heading(out[0] - to[0], out[1] - to[1]) / (360 / n)) % n);
    fly.animate([{ transform: `translate(${to[0]}px,${to[1]}px)` }, { transform: `translate(${out[0]}px,${out[1]}px)` }],
      { duration: 1400, easing: 'cubic-bezier(.6,0,.9,.6)', fill: 'forwards' }).onfinish = () => { fly.remove(); panel.remove(); };
  });
}
document.querySelectorAll('[data-hail]').forEach(b => b.addEventListener('click', e => { e.preventDefault(); hail(); }));
// The mockup only hails on request (?hector, or the button); the real site uses hectorDue().
const MOCKUP = true;
if (/[?&]hector\b/.test(location.search)) setTimeout(hail, 800);
else if (!MOCKUP && hectorDue()) setTimeout(hail, HECTOR.afterSeconds * 1000);
