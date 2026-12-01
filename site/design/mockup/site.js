// evedit.net design mockup: starfield, phone menu, Cap'n Hector's visits.
// Sprites are read from generated/site-art (the player's own game files, never committed).
const ART = '../../../generated/site-art/';
// Downloads, pictures and index.json's copy on Cloudflare R2 (spec: "Where the files live")
const FILES = 'https://files.evedit.net/';

/* ---------- api.evedit.net (spec: "Ratings", "Submitting a plug-in") ----------
   The service is live. With live false, the submit and key pages keep what you send in this browser
   and ratings stay in it. turnstile is the bot check's site key, from Cloudflare (public: it's
   meant to be in the page). On this computer only, ?api=http://127.0.0.1:8787 points the pages at
   site/api/dev.mjs, for the rest of the visit. */
/* ---------- the porting tracker (spec: "The porting tracker") ----------
   The converter publishes archive/porting.json on files.evedit.net. The home page shows a sample,
   marked as one, until the file loads: when the bucket doesn't yet let evedit.net read it (CORS),
   or with live false. On this computer only, ?porting=<path to a .json on this server> reads a
   local copy. */
const PORTING = (() => {
  const conf = { url: FILES + 'archive/porting.json', live: true };
  if (!/^(127\.0\.0\.1|localhost)$/.test(location.hostname)) return conf;
  const dev = new URLSearchParams(location.search).get('porting');
  return dev && /^\/[\w./-]+\.json$/.test(dev) && !dev.includes('..') ? { url: dev, live: true } : conf;
})();

const API = (() => {
  const conf = { base: 'https://api.evedit.net', live: true, turnstile: '0x4AAAAAAGbzBHHgExET1zIY' };
  if (!/^(127\.0\.0\.1|localhost)$/.test(location.hostname)) return conf;
  let dev = new URLSearchParams(location.search).get('api');
  try { if (dev) sessionStorage.setItem('evedit-api', dev); else dev = sessionStorage.getItem('evedit-api'); } catch (e) {}
  return dev && /^http:\/\/(127\.0\.0\.1|localhost):\d+\/?$/.test(dev) ? { base: dev.replace(/\/$/, ''), live: true, turnstile: '' } : conf;
})();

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
  // EV Override's and EV Classic's own ships, from their TCs
  'evo-ue-fighter': [32, 36], 'evo-ue-destroyer': [64, 36], 'evo-ue-carrier': [80, 36], 'evo-voinian-frigate': [64, 36], 'evo-voinian-cruiser': [96, 36],
  'evo-voinian-dreadnought': [120, 36], 'evo-krait': [32, 36], 'evo-turncoat': [56, 36], 'evo-ue-cruiser': [96, 36],
  'evo-crescent-warship': [72, 36], 'evo-igazra': [80, 36], 'evo-azdgari-warship': [72, 36], 'evo-lazira': [64, 36],
  'ev-shuttlecraft': [24, 36], 'ev-bulk-freighter': [72, 36], 'ev-confederate-frigate': [48, 36], 'ev-confederate-cruiser': [72, 36], 'ev-rapier': [32, 36],
  'ev-lightning': [32, 36], 'ev-luxury-liner': [48, 36], 'ev-rebel-cruiser': [64, 36], 'ev-kestrel': [48, 36],
  'ev-manta': [32, 36], 'ev-corvette': [48, 36], 'ev-alien-fighter': [32, 36], 'ev-alien-cruiser': [48, 36],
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

/* ---------- A plug-in's own picture ----------
   index.json's `picture` on an item: {file, path, width, height, size, sha256, of, from} (spec:
   "Each plug-in's own picture"). Pages load it from files.evedit.net, at its path. Without a path
   (extract_art.py's stand-ins) it's the site's own copy, art/pics/<id>-<first 12 of sha256>.png.
   A picture is drawn to fit a box: a smaller one grows by whole steps (2x, 3x), kept sharp, as the
   game's own sprites are; a bigger one shrinks to fit. */
function picURL(id, p) { return p.path ? FILES + p.path : ART + 'pics/' + id + '-' + p.sha256.slice(0, 12) + '.png'; }
const PICTURE_OF = { shipyard: 'shipyard picture', ship: 'ship', planet: 'planet', outfit: 'outfit picture', target: 'targeting picture' };
function fitPic(w, h, boxW, boxH, maxUp) {
  let k = Math.min(boxW / w, boxH / h);
  if (k >= 1) k = Math.max(1, Math.min(maxUp, Math.floor(k)));
  return { w: Math.round(w * k), h: Math.round(h * k), sharp: k > 1 };
}
document.querySelectorAll('img[data-art]').forEach(i => { i.src = ART + i.dataset.art + '.png'; });

/* ---------- Cap'n Hector: a visit now and then, to say thank you ----------
   In the shareware days the game sent "Captain Hector, Shareware Enforcer" after unregistered
   pilots. The real Cap'n Hector is a parrot: Hector D. Byrd, an African Grey, hatched on January 14.
   Here she's retired, and she comes to thank the people who made the games, never to sell.
   She comes within 15 seconds of a page loading: always on someone's first visit and on her hatch
   day, otherwise at most once a week, on about a third of visits. She leaves with one click.
   Usually she flies her ship, the one the page's game gives its Shareware Enforcer (data/hector.json):
   a Starbridge in Nova, a UE Destroyer in EV Override, a Confederate Frigate in Escape Velocity.
   About one visit in three she flies in herself. Her thank-you is picked at random, never the same
   twice running, from the lines for the page's game and the ones for every game. The list is data
   (hector.json on the real site), so names are added without touching code; every name and fact
   comes from a source (data/hector.json). */
const HECTOR = {
  ships: { evn: 'starbridge', evo: 'evo-ue-destroyer', ev: 'ev-confederate-frigate' },
  everyDays: 7, chance: 0.35, parrot: 1 / 3, withinSeconds: [4, 15],
  thanks: [
    { to: 'Matt Burch', text: 'Matt Burch wrote Escape Velocity, and built EV Nova’s engine while working as an engineer. He wrote the Nova Resource Bible too. Every jump in this archive started with him. Thank you, Matt!' },
    { to: 'Matt Burch', game: 'ev', text: 'Matt Burch programmed Escape Velocity himself, and wrote its scenario too. Thank you, Matt!' },
    { to: 'Andrew Welch', text: 'Andrew Welch headed Ambrosia Software, which published the EV games, and directed EV Nova himself. Thank you, Andrew!' },
    { to: 'ATMOS', text: 'ATMOS, a group of students in Australia, made EV Nova’s scenario, art and sound, and helped bring it to Windows. Thank you, all of you!' },
    { to: 'Override Nova', game: 'evn', text: 'Dafydd Williams, Jason Cook and Scott Vardy started Override Nova as students in Tasmania. Thank you!' },
    { to: 'Philip Chick', game: 'evn', text: 'Philip “particlestan” Chick drew concept art for the Patrol Boat, the Carachnor and the Subarashii, and textured the Starbridge. Thank you!' },
    { to: 'Jarrod Rainsford', game: 'evn', text: 'Jarrod Rainsford helped Scott Vardy think up EV Nova’s setting. Thank you, Jarrod!' },
    { to: 'Ralph Sutherland', game: 'evn', text: 'Ralph “Dr.Ralph” Sutherland made w00tware tools that helped build EV Nova, and its nebula images and environmental sounds. Thank you!' },
    { to: 'Rodger Sutherland', game: 'evn', text: 'Rodger Sutherland made w00tware tools and alpha tested EV Nova. Thank you, Rodger!' },
    { to: 'Peter Cartwright', text: 'Peter Cartwright wrote EV Override with the support of his school friends. It began as a plug-in for EV, and Ambrosia made it the sequel. Thank you!' },
    { to: 'Patrick Delahanty', game: 'ev', text: 'Patrick Delahanty voiced Escape Velocity’s fighter pilots; Killer Tracks and Ambrosia Labs made the music. Thank you!' },
    { to: 'Patrick Delahanty', game: 'evo', text: 'Patrick Delahanty voiced EV Override’s fighter pilots, and a plug-in of extra phrases joined them in the game. Thank you!' },
    { to: 'andrews05', text: 'Andrew Simmonds, andrews05, made EV Nova CE fit any screen and play TCs from .nplay files, and ported EV and EV Override to Nova. This whole project builds on CE. Thank you!' },
    { to: 'FunkyFr3sh', text: 'FunkyFr3sh set up CE’s patching tools, and the switch between window and full screen. Thank you!' },
    { to: 'SeverianVoid', text: 'SeverianVoid raised EV Nova CE’s memory from 1 GB to 2 GB. Thank you!' },
    { to: 'Throstur', text: 'Throstur fixed an off-by-one in EV Nova CE’s ship stats display. Thank you!' },
    { to: 'G33K', text: 'G33K worked on WINE Nova, EV Nova under Wine. Thank you, G33K!' },
    { to: 'the plug-in makers', text: 'Everything in the archive was made by someone in this community, much of it more than twenty years ago. Thank you, all of you!' },
  ],
};
/* Hector herself: an African Grey (grey feathers, a white face, a black beak, a red tail), drawn for
   this site in the game's chunky pixels, wearing a captain's hat. 20 x 16, facing left, two wing
   frames. One letter per pixel; '.' is empty. */
const PARROT = {
  colors: { L: '#c4c7cc', M: '#969aa2', D: '#6a6e77', d: '#4b4e56', W: '#eeeeee', E: '#111111', K: '#34343c',
            R: '#d42a2a', r: '#8e1a1a', T: '#1c1c22', G: '#e0b040' },
  up: [
    '...........LD.......', '..........LDDd......', '.....TTTT.LDDDd.....', '....TTTTTTDDDd......',
    '...GGGGGGGGDd.......', '....LLLLLLL.........', '...LWELLLMMM........', '.KKWWLLLMMMMM.......',
    'KKKKLLMMMMMMMMM.....', '.KK.DMMMMMMMMMMMM...', '.....DMMMMMMMMMMMRR.', '......DDMMMMMMMRRRR.',
    '........DDDMMDDRRRRr', '............DRRRRrr.', '..............RRrr..', '................r...'],
  down: [
    '....................', '....................', '.....TTTT...........', '....TTTTTT..........',
    '...GGGGGGGG.........', '....LLLLLLL.........', '...LWELLLMMM........', '.KKWWLLLMMMMM.......',
    'KKKKLLMMMMMMMMM.....', '.KK.DMMMMMMMMMMMM...', '.....DMMMMDDDMMMMRR.', '......DDMDDDDdMMRRRR',
    '........DDDDddRRRRRr', '.......LDDdd..RRRrr.', '......LDdd.....Rrr..', '....................'],
};
function parrotFrame(rows, cls) {
  let rects = '';
  rows.forEach((row, y) => {
    for (let x = 0; x < row.length;) {
      const c = row[x]; let n = 1;
      while (row[x + n] === c) n++;
      if (c !== '.') rects += `<rect x="${x}" y="${y}" width="${n}" height="1" fill="${PARROT.colors[c]}"/>`;
      x += n;
    }
  });
  return `<g class="${cls}">${rects}</g>`;
}
// px: the size of one of her pixels; flap: both frames, taking turns
function parrotSVG(px, flap) {
  return `<svg class="parrot${flap ? ' flap' : ''}" viewBox="0 0 20 16" width="${20 * px}" height="${16 * px}" shape-rendering="crispEdges" role="img" aria-label="Cap’n Hector, an African Grey parrot">` +
    (flap ? parrotFrame(PARROT.up, 'w-up') : '') + parrotFrame(PARROT.down, 'w-down') + '</svg>';
}
function hatchDay() { const d = new Date(); return d.getMonth() === 0 && d.getDate() === 14; }
function hectorDue() {
  try {
    if (hatchDay() && new Date(+localStorage.getItem('hector-last') || 0).toDateString() !== new Date().toDateString()) return true;
    if (!localStorage.getItem('hector-first')) { localStorage.setItem('hector-first', Date.now()); return true; }
    const last = +localStorage.getItem('hector-last') || 0;
    return Date.now() - last > HECTOR.everyDays * 864e5 && Math.random() < HECTOR.chance;
  } catch (e) { return false; }
}
function pageGame() { const page = document.querySelector('.page'); return HECTOR.ships[page && page.dataset.game] ? page.dataset.game : 'evn'; }
function hectorNext() {
  const game = pageGame();
  const pool = HECTOR.thanks.filter(t => !t.game || t.game === game);
  let lastText = '';
  try { lastText = localStorage.getItem('hector-said') || ''; } catch (e) {}
  const fresh = pool.filter(t => t.text !== lastText);
  const t = (fresh.length ? fresh : pool)[Math.floor(Math.random() * (fresh.length || pool.length))];
  try { localStorage.setItem('hector-said', t.text); localStorage.setItem('hector-last', Date.now()); } catch (e) {}
  return t;
}
function heading(dx, dy) { return (Math.atan2(dx, -dy) * 180 / Math.PI + 360) % 360; }
// who: 'ship' or 'parrot'; left out, she comes in person about one visit in three (always on her hatch day)
function hail(who) {
  if (document.querySelector('.hail.open')) return;
  const t = hectorNext();
  const bird = who ? who === 'parrot' : hatchDay() || Math.random() < HECTOR.parrot;
  const sh = HECTOR.ships[pageGame()], size = SHIPS[sh][0];
  const panel = document.createElement('aside');
  panel.className = 'hail'; panel.setAttribute('role', 'dialog'); panel.setAttribute('aria-label', 'Incoming hail');
  panel.innerHTML = `
    <div class="frame"><div class="in">
      <div class="plate"><span class="led"></span><h2>Incoming hail</h2><span class="dim mono">ch. 7100</span></div>
      <div class="body">
        <div class="cam viewport"><div class="stars"></div>${bird ? parrotSVG(4, false) : `<i class="spin" data-ship="${sh}" data-s="${(76 / size).toFixed(2)}"></i>`}</div>
        <div>
          <div class="who">Cap’n Hector<small>Hector D. Byrd · Shareware Enforcer (retired)</small></div>
          <p>${bird && hatchDay() ? 'Squawk! It’s my hatch day, so I flew over myself. Nobody owes a shareware fee here; I just came to remember the good times.'
            : bird ? 'Squawk! I left the ship parked out past Arcturus VII and flew the rest. Nobody owes a shareware fee here; I just came to remember the good times.'
            : 'Nobody owes a shareware fee here, so I just drop by now and then to remember the good times.'}</p>
          <p>${t.text}</p>
        </div>
      </div>
      <div class="acts"><a class="btn" href="index.html#credits">All credits</a><button class="btn red" data-close>Thanks, Cap’n</button></div>
    </div></div>`;
  // inside the page, so the hail wears the page's game's theme
  (document.querySelector('.page') || document.body).appendChild(panel);
  panel.querySelectorAll('[data-ship]').forEach(ship);
  const still = matchMedia('(prefers-reduced-motion: reduce)').matches;
  let fly;
  if (bird) {
    fly = document.createElement('div');
    fly.className = 'flyby bird'; fly.innerHTML = parrotSVG(3, true);
  } else {
    fly = document.createElement('i');
    fly.className = 'flyby'; fly.dataset.ship = sh; fly.dataset.s = (72 / size).toFixed(2);
  }
  // she arrives from the upper right and stops beside the panel (above it on a phone)
  const phone = innerWidth <= 900;
  const from = [innerWidth + 80, innerHeight * 0.12];
  const ph = panel.offsetHeight;
  const to = phone ? [innerWidth / 2 - 36, innerHeight - 8 - ph - 84] : [innerWidth - 444 - 120, innerHeight - 24 - ph / 2 - 36];
  if (!bird) fly.dataset.f = heading(to[0] - from[0], to[1] - from[1]);
  document.body.appendChild(fly); if (!bird) ship(fly);
  const face = right => { const svg = fly.querySelector('svg'); if (svg) svg.style.transform = right ? 'scaleX(-1)' : ''; };
  const open = () => { panel.classList.add('open'); panel.querySelector('[data-close]').focus({ preventScroll: true }); };
  if (still) { fly.remove(); open(); }
  else fly.animate([{ transform: `translate(${from[0]}px,${from[1]}px)` }, { transform: `translate(${to[0]}px,${to[1]}px)` }],
    { duration: bird ? 2600 : 1800, easing: 'cubic-bezier(.2,.7,.3,1)', fill: 'forwards' }).onfinish = () => {
      if (bird) {
        // she hovers, facing the panel (to her right on a desktop)
        if (!phone) face(true);
        fly.classList.add('hover');
      } else {
        // the ship turns to face the panel (east on desktop, south on a phone), then hails
        const n = SHIPS[sh][1];
        fly.style.setProperty('--f', Math.round((phone ? 180 : 90) / (360 / n)) % n);
      }
      open();
    };
  panel.querySelector('[data-close]').addEventListener('click', () => {
    panel.classList.remove('open');
    if (still) { panel.remove(); return; }
    // and leaves to the upper left
    const out = [-120, -60];
    if (bird) { face(false); fly.classList.remove('hover'); }
    else {
      const n = SHIPS[sh][1];
      fly.style.setProperty('--f', Math.round(heading(out[0] - to[0], out[1] - to[1]) / (360 / n)) % n);
    }
    fly.animate([{ transform: `translate(${to[0]}px,${to[1]}px)` }, { transform: `translate(${out[0]}px,${out[1]}px)` }],
      { duration: bird ? 1900 : 1400, easing: 'cubic-bezier(.6,0,.9,.6)', fill: 'forwards' }).onfinish = () => { fly.remove(); panel.remove(); };
  });
}
/* ---------- ratings: <div class="rate" data-rate="<item id>" data-avg="4.4" data-count="12"> ----------
   One rating per item from each network, no account (spec: Ratings). With the service live it reads
   and sets the rating at api.evedit.net (GET and POST /v1/rating/<id>), starting from data-avg and
   data-count (ratings.json) until it answers; otherwise it keeps your rating in this browser. */
function rating(el) {
  const id = el.dataset.rate, key = 'rate-' + id;
  // average and count include `mine`
  let avg = +el.dataset.avg || 0, count = +el.dataset.count || 0, mine = 0, said = '';
  if (!API.live) {
    try { mine = +localStorage.getItem(key) || 0; } catch (e) {}
    if (mine) { avg = (avg * count + mine) / (count + 1); count += 1; }
  }
  function draw(hover) {
    const show = hover || mine;
    el.innerHTML = `
      <div class="row"><span class="lbl">Rating now</span>
        <span class="now">${count ? `<b>${avg.toFixed(1)}</b> of 5 · ${count} ${count === 1 ? 'player' : 'players'}` : 'No ratings yet'}</span></div>
      <div class="row"><span class="stars-in" role="group" aria-label="Your rating">${[1, 2, 3, 4, 5].map(n =>
        `<button type="button" data-n="${n}" class="${n <= show ? 'lit' : ''}" aria-pressed="${n === mine}" aria-label="${n} of 5">★</button>`).join('')}</span>
        <span class="mine">${said || (mine ? `Yours: ${mine}. Change it any time, or <button type="button" data-n="0">take it back</button>.` : 'Rate it: no account needed.')}</span></div>`;
  }
  function took(out) { avg = out.average || 0; count = out.count || 0; mine = out.mine || 0; }
  async function send(n) {
    const r = await fetch(API.base + '/v1/rating/' + encodeURIComponent(id),
      { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify({ stars: n }) });
    const out = await r.json().catch(() => ({}));
    if (!r.ok) throw new Error(out.error ? out.error.charAt(0).toUpperCase() + out.error.slice(1) + '.' : 'Your rating wasn’t saved. Try again in a while.');
    return out;
  }
  el.addEventListener('click', async e => {
    const b = e.target.closest('[data-n]'); if (!b) return;
    const n = +b.dataset.n;
    said = '';
    if (API.live) {
      try { took(await send(n)); } catch (err) { said = String(err.message || 'Your rating wasn’t saved. Try again in a while.').replace(/[&<>"]/g, c => '&#' + c.charCodeAt(0) + ';'); }
    } else {
      const sum = avg * count - mine + n;
      count += (n ? 1 : 0) - (mine ? 1 : 0); avg = count ? sum / count : 0; mine = n;
      try { mine ? localStorage.setItem(key, mine) : localStorage.removeItem(key); } catch (e) {}
    }
    draw();
    const again = el.querySelector(`.stars-in [data-n="${mine || 1}"]`); if (again) again.focus();
  });
  el.addEventListener('mouseover', e => { const b = e.target.closest('.stars-in [data-n]'); if (b) light(+b.dataset.n); });
  el.addEventListener('mouseleave', () => light(mine));
  function light(n) { el.querySelectorAll('.stars-in [data-n]').forEach(b => b.classList.toggle('lit', +b.dataset.n <= n)); }
  draw();
  if (API.live) fetch(API.base + '/v1/rating/' + encodeURIComponent(id), { cache: 'no-cache' })
    .then(r => r.ok ? r.json() : null).then(out => { if (out) { took(out); draw(); } }).catch(() => {});
}
document.querySelectorAll('[data-rate]').forEach(rating);

document.querySelectorAll('[data-hail]').forEach(b => b.addEventListener('click', e => { e.preventDefault(); hail(); }));
// ?hector hails at once (?hector=parrot or ?hector=ship to pick); otherwise she comes when she's due,
// within 15 seconds of the page loading.
const asked = location.search.match(/[?&]hector(?:=(parrot|ship))?\b/);
if (asked) setTimeout(() => hail(asked[1]), 800);
else if (hectorDue()) {
  const [a, b] = HECTOR.withinSeconds;
  setTimeout(() => hail(), (a + Math.random() * (b - a)) * 1000);
}
