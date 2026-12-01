// The archive's data, for archive.html and item.html, after site.js (spec: "How the archive's data
// shows", "Where the files live"). The pages read index.json from evedit.net, or from
// files.evedit.net when DreamHost doesn't answer, then the plug-ins published since from the
// service's added.json, and the ratings. Pictures and downloads come from files.evedit.net, at
// index.json's paths. On this computer only, ?index=<path to a .json on this server> reads a local
// copy of index.json, for the rest of the visit. FILES is in site.js.
const INDEX_URLS = (() => {
  const real = ['archive/index.json', FILES + 'archive/index.json'];
  if (!/^(127\.0\.0\.1|localhost)$/.test(location.hostname)) return real;
  let dev = new URLSearchParams(location.search).get('index');
  try { if (dev) sessionStorage.setItem('evedit-index', dev); else dev = sessionStorage.getItem('evedit-index'); } catch (e) {}
  return dev && /^\/[\w./-]+\.json$/.test(dev) && !dev.includes('..') ? [dev] : real;
})();

const GAMES = { evn: 'EV Nova', evo: 'EV Override', ev: 'Escape Velocity', tc: 'Other TCs' };
const GAME_CODE = { 'EV Nova': 'evn', 'EV Override': 'evo', 'Escape Velocity': 'ev' };
const CAT_WORD = { Plugins: 'Plug-ins', Cheats: 'Cheats', Guides: 'Guides', Utilities: 'Utilities', Misc: 'Misc' };
const CAT_ORDER = ['Plug-ins', 'Cheats', 'Guides', 'Utilities', 'Misc'];
// In the order the filters list them
const STATUS_WORD = {
  tested: 'Tested', converted: 'Converted', ported: 'Ported', 'needs-port': 'Porting', page: 'Web page',
  asis: 'As is', 'not-a-plugin': 'Not a plug-in', unsupported: 'Can’t open', missing: 'Missing',
};
const SAY = {
  tested: 'Loads, and someone has played it.',
  converted: 'Only the format changed. It loads; nobody has played it here yet.',
  ported: 'Moved from the original game onto the Nova engine. Nobody has played it yet.',
  'needs-port': 'Being moved onto the Nova engine, and held back until it’s ready. The original file is here meanwhile.',
  page: 'A guide, to be readable as a web page in the library. Until then, it’s here to download.',
  asis: 'Kept as downloaded, for history. Most need classic Mac OS or old Windows.',
  'not-a-plugin': 'Not a plug-in: a saved pilot, a program or something else the game doesn’t load, so there’s nothing to convert. The original file is here as it was.',
  unsupported: 'Our converter can’t open the saved original yet. It’s offered as it is, in case it opens on an old Mac.',
  missing: 'The saved original is broken or empty, so there’s nothing to convert. Have a good copy? Send it in.',
  missingKept: 'Our converter can’t open the saved original. It’s offered as it is, in case it opens on an old Mac. Have a good copy? Send it in.',
};
const DOWNLOADS = new Set(['tested', 'converted', 'ported']);

function human(n) { return n < 1024 ? n + ' B' : n < 1048576 ? (n / 1024).toFixed(n < 10240 ? 1 : 0) + ' KB' : (n / 1048576).toFixed(1) + ' MB'; }
// A file's format, as its button shows it: from its name (".sit.hqx"), else from what it holds
const KIND_EXT = { macbinary: '.bin', binhex: '.hqx', zip: '.zip', stuffit5: '.sit', stuffit: '.sit', stuffitx: '.sitx',
  compactpro: '.cpt', gzip: '.gz', rar: '.rar', 'disk image': '.dmg', rez: '.rez', parts: '.zip', folder: '.zip',
  'split zip': '.zip', 'stuffit segment': '.sit' };
function extOf(file, kind) {
  const m = String(file || '').match(/(\.(sit|sitx|sea|zip|hqx|bin|cpt|gz|tgz|tar|rar|dmg|img|smi|rez|evn|evo|ev|exe|7z))+$/i);
  if (m) return m[0].toLowerCase();
  if (KIND_EXT[kind]) return KIND_EXT[kind];
  const last = String(file || '').match(/\.[A-Za-z0-9]{1,5}$/);
  return last ? last[0].toLowerCase() : '';
}
// "0 Mass Outfits.sit" shows as "0 Mass Outfits": Ambrosia's index named some items by their file
const shown = n => String(n).replace(/(\.(sit|sitx|sea|hqx|bin|zip|cpt|gz|rar|dmg|smi|img))+$/i, '') || String(n);
const stamp = s => String(s || '').replace(/\//g, '-');

// Items without a picture of their own show a ship from their game, the same one each visit
const POOL = {
  evn: ['shuttle', 'pegasus', 'starbridge', 'lightning', 'valkyrie', 'argosy', 'firebird', 'phoenix', 'thunderhead', 'manta',
    'viper', 'wraith', 'vellos-arrow', 'krypt-pod', 'zephyr', 'dragon', 'arachnid', 'scarab', 'manticore'],
  evo: ['evo-ue-fighter', 'evo-ue-destroyer', 'evo-ue-carrier', 'evo-voinian-frigate', 'evo-voinian-cruiser', 'evo-krait',
    'evo-turncoat', 'evo-ue-cruiser', 'evo-crescent-warship', 'evo-igazra', 'evo-azdgari-warship', 'evo-lazira'],
  ev: ['ev-shuttlecraft', 'ev-bulk-freighter', 'ev-confederate-frigate', 'ev-confederate-cruiser', 'ev-rapier', 'ev-lightning',
    'ev-luxury-liner', 'ev-rebel-cruiser', 'ev-kestrel', 'ev-manta', 'ev-corvette', 'ev-alien-fighter', 'ev-alien-cruiser'],
};
function hashOf(s) { let h = 2166136261; for (const c of String(s)) h = Math.imul(h ^ c.charCodeAt(0), 16777619); return h >>> 0; }
function thumbFor(id, game, cat) {
  if (cat === 'Guides') return { doc: 1 };
  if (cat === 'Utilities') return { tool: 1 };
  const pool = POOL[game] || POOL.evn, h = hashOf(id), sh = pool[h % pool.length];
  return { ship: sh, f: (h >> 8) % 360, s: Math.min(3, Math.round(64 / SHIPS[sh][0] * 10) / 10) };
}

// One index.json item, as the pages show it
function fromIndex(a) {
  const game = GAME_CODE[a.game] || 'tc', src = a.source || {}, amb = a.ambrosia || {}, cat = CAT_WORD[a.category] || a.category;
  return {
    id: a.id, name: shown(a.name), game, tc: !!a.tc, cat, status: a.status,
    bytes: a.path ? a.size : src.size || 0, size: a.path ? human(a.size) : src.path ? human(src.size) : '',
    url: a.path ? FILES + a.path : null, ext: a.file ? extOf(a.file) : '', file: a.file || null, sha256: a.sha256 || null,
    orig: src.path ? { url: FILES + src.path, ext: extOf(src.file, src.kind), size: human(src.size), file: src.file,
      sha256: src.sha256, zipped: !!src.zipped, parts: src.parts || null } : null,
    dl: amb.downloads || 0, rating: amb.rating || 0, votes: amb.votes || 0, date: stamp(amb.date),
    author: a.author || '', desc: a.description || '', picture: a.picture || null, thumb: thumbFor(a.id, game, cat),
    filedWith: a.filed_with || null, raw: a,
  };
}
// One added.json item: a plug-in sent in and published since, in index.json's shape. It's published
// as its author sent it, so its file may be a .rez, .zip, .hqx or .bin.
function fromAdded(a) {
  const it = fromIndex(a), src = a.source || {};
  it.tcName = it.game === 'tc' ? a.game : null; it.tc = it.tc || it.game === 'tc';
  it.name = a.name + (a.version ? ' ' + a.version : '');
  it.sentBy = a.submitted && a.submitted.nickname; it.credits = a.credits || []; it.isNew = true;
  it.thumb = a.category === 'Guides' ? { doc: 1 } : thumbFor(a.id, it.game, it.cat);
  if (src.kind === 'submitted') it.orig = null;
  return it;
}

async function getJSON(url) {
  const r = await fetch(url, { cache: 'no-cache' });
  if (!r.ok) throw new Error(url + ': ' + r.status);
  return r.json();
}
// index.json, or null when neither host answers
async function loadIndex() {
  for (const url of INDEX_URLS) {
    try { const d = await getJSON(url); if (d && d.format === 1 && Array.isArray(d.items)) return d; } catch (e) {}
  }
  return null;
}
async function loadAdded() {
  if (!API.live) return [];
  try { return (await getJSON(API.base + '/v1/added.json')).items || []; } catch (e) { return []; }
}
// {id: {average, count}} for every rated item
async function loadRatings() {
  if (!API.live) return {};
  try { return (await getJSON(API.base + '/v1/ratings.json')).items || {}; } catch (e) { return {}; }
}
// The whole archive as the pages list it: index.json's items, then those published since. When both
// have an item, a higher submitted.seq than index.json's added_through wins.
async function loadArchive() {
  const [index, added] = await Promise.all([loadIndex(), loadAdded()]);
  if (!index) return null;
  const items = index.items.map(fromIndex), through = index.added_through || 0;
  for (const a of added) {
    const at = items.findIndex(i => String(i.id) === String(a.id));
    if (at < 0) items.push(fromAdded(a));
    else if (a.submitted && a.submitted.seq > through) items[at] = fromAdded(a);
  }
  return { items, index };
}

// The item's own picture when it has one, else the look it had before: a game sprite, or the guide
// and utility icons. `box` is [width, height, most it grows].
function thumbHTML(t, big) {
  if (t.ship) return `<i data-ship="${t.ship}" data-f="${t.f || 0}" data-s="${(t.s || 1) * (big ? 1.5 : 1)}"${big ? ' class="spin"' : ''}></i>`;
  if (t.art) return `<img data-art="${t.art}" alt="" style="max-width:${big ? 80 : 70}%;max-height:${big ? 170 : 92}px">`;
  if (t.doc) return '<span class="doc-ico"></span>';
  return '<span class="tool-ico"></span>';
}
function viewHTML(it, big) {
  const p = it.picture;
  if (!p) return thumbHTML(it.thumb, big);
  const f = big ? fitPic(p.width, p.height, 300, 176, 4) : fitPic(p.width, p.height, 164, 92, 3);
  return `<img class="pic${f.sharp ? ' sharp' : ''}" src="${picURL(it.id, p)}" width="${f.w}" height="${f.h}" alt="" loading="lazy" data-id="${esc(it.id)}" data-big="${big ? 1 : ''}" onerror="picFailed(this)">`;
}
function hydrate(root) { root.querySelectorAll('[data-ship]').forEach(ship); root.querySelectorAll('img[data-art]').forEach(i => { i.src = ART + i.dataset.art + '.png'; }); }
const esc = s => String(s).replace(/[&<>"]/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c]));
const same = (a, b) => String(a) === String(b);
const who = s => String(s || '').toLowerCase().replace(/[“”"]/g, '').trim();
