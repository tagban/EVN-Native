// The resource reference's data, for docs.html and ids.html, after site.js and archive.js. Both read
// what site/design/extract_ref.py writes into the site's art folder: types-<game>.json (our notes on
// every resource type, field by field), ids-<game>.json (every resource's name in a base game),
// ids-<game>-<type>.json (that type's records, decoded) and bits-<game>.json (the control bits the
// base game's expressions test and set). Games: evn, evo, ev.
const REF_DIR = ART + 'ref/';
const REF_GAMES = { evn: 'EV Nova', evo: 'EV Override', ev: 'Escape Velocity' };
// The data sets: Nova CE's own data, and Ambrosia's own OS X releases of EV Override and EV (Nova data)
const BASE_GAMES = { evn: 'EV Nova (Community Edition)', evo: 'EV Override (Ambrosia)', ev: 'Escape Velocity (Ambrosia)' };
const BASE_SHORT = { evn: 'Nova CE', evo: 'EV Override', ev: 'EV' };
// andrews05's conversions, the TCs the launcher plays
const TC_GAMES = { evo: 'EV Override for Nova', ev: 'EV Classic for Nova' };
// Each game's Bible, as the library keeps it
const BIBLE = {
  evn: { href: 'library-doc.html?id=1385', name: 'the Nova Bible (Community Edition)' },
  evo: { href: 'library-doc.html?id=2386', name: 'the EV Override Bible 1.0.2' },
  ev: { href: 'item.html?id=1133', name: 'the EV Bible' },
};
const KIND_SIZE = { int8: 1, uint8: 1, flags8: 1, int16: 2, uint16: 2, hex16: 2, flags16: 2, int32: 4, uint32: 4,
  hex32: 4, flags32: 4, color: 4, bits64: 8, point: 4, rect: 8 };

// shïp -> ship, as the files are named
const typeFile = t => String(t).replace('®', 'r').normalize('NFD').replace(/[̀-ͯ]/g, '').trim();
const refGame = g => (REF_GAMES[g] ? g : 'evn');
const fsize = f => KIND_SIZE[f.kind] || f.size || null;
function kindText(f) {
  if (f.kind === 'cstr') return 'text';
  if (f.kind === 'ncb') return `expression[${f.size}]`;
  if (f.kind === 'text' || f.kind === 'unused' || f.kind === 'bytes') return `${f.kind}[${f.size}]`;
  return f.kind;
}
const atText = at => typeof at === 'string' ? at.replace('text+', 'text + ') : String(at);

const cache = {};
function refJSON(name) {
  if (!cache[name]) cache[name] = fetch(REF_DIR + name, { cache: 'no-cache' }).then(r => (r.ok ? r.json() : null)).catch(() => null);
  return cache[name];
}
const loadTypes = g => refJSON(`types-${g}.json`);
const loadIds = g => refJSON(`ids-${g}.json`);
const loadRecords = (g, t) => refJSON(`ids-${g}-${typeFile(t)}.json`);
const loadOther = g => refJSON(`ids-${g}-other.json`);
const loadBits = g => refJSON(`bits-${g}.json`);

const docsURL = (g, t, hash) => `docs.html?game=${g}&type=${encodeURIComponent(typeFile(t))}${hash ? '#' + hash : ''}`;
const idsURL = (g, t, id) => `ids.html?game=${g}&type=${encodeURIComponent(typeFile(t))}${id != null ? '&id=' + id : ''}`;

// Our notes' text: `code`, and [[type]] for a link to that type's page in the same game
function rich(s, g) {
  return esc(s).replace(/`([^`]+)`/g, '<code>$1</code>')
    .replace(/\[\[([^\]#|]+)(?:#([^\]|]+))?\]\]/g, (m, t, h) => `<a href="${docsURL(g, t, h ? 'f' + h : '')}"><code>${t}</code></a>`);
}
const paras = (list, g) => (list || []).map(p => `<p>${rich(p, g)}</p>`).join('');

// Numbers in a "values" key: "-1", "0–63", "128..2175", "1000 and up"
function inValue(key, v) {
  const s = String(key).replace(/\s/g, '').replace(/−/g, '-');
  let m = s.match(/^(-?\d+)$/);
  if (m) return +m[1] === v;
  m = s.match(/^(-?\d+)(?:–|—|\.\.|to|-(?=-?\d))(-?\d+)$/i);
  if (m) return v >= +m[1] && v <= +m[2];
  m = s.match(/^(-?\d+)(?:andup|\+|ormore)$/i);
  if (m) return v >= +m[1];
  return false;
}
// The record a value names, as [type, id], or null: [low, high, type, add, options] names ID
// value × times + add. With {if: offset, in: [...]} it holds only while another field of the record
// has one of those values; `at(offset)` gives that field's value.
const refId = (v, add, o) => v * ((o && o.times) || 1) + add;
function refOf(f, v, at) {
  if (typeof v !== 'number') return null;
  for (const [lo, hi, t, add, o] of f.refs || []) {
    if (o && o.if != null && (!at || !o.in.includes(at(o.if)))) continue;
    if (v >= lo && v <= hi) return [t, refId(v, add, o)];
  }
  return null;
}
function meaning(f, v) {
  for (const [k, what] of f.values || []) if (inValue(k, v)) return what;
  return '';
}
const hex = (v, n) => '0x' + (v >>> 0).toString(16).toUpperCase().padStart(n, '0');
// A run of used IDs as text: 128–135, 140
function runs(ids) {
  const out = [];
  for (const id of ids) {
    const last = out[out.length - 1];
    if (last && id === last[1] + 1) last[1] = id; else out.push([id, id]);
  }
  return out;
}
function freeRuns(used, first, last) {
  const set = new Set(used), out = [];
  let start = null;
  for (let id = first; id <= last + 1; id++) {
    const free = id <= last && !set.has(id);
    if (free && start === null) start = id;
    if (!free && start !== null) { out.push([start, id - 1]); start = null; }
  }
  return out;
}
const runText = ([a, b]) => (a === b ? String(a) : `${a}–${b}`);
const plural = (n, w, ws) => `${n.toLocaleString()} ${n === 1 ? w : ws || w + 's'}`;

// Shared look for both pages
document.head.insertAdjacentHTML('beforeend', `<style>
  .tabs { display: flex; gap: 0; border-bottom: 1px solid var(--grid); margin-bottom: 18px; overflow-x: auto; scrollbar-width: none; }
  .tabs a { position: relative; flex: none; padding: 12px 18px 11px; text-decoration: none; font: 13px/1 var(--f-head); letter-spacing: .08em; text-transform: uppercase; color: var(--text-dim); }
  .tabs a::before { content: ""; display: inline-block; width: 7px; height: 7px; margin-right: 8px; background: var(--accent); vertical-align: 1px; }
  .tabs a:hover, .tabs a[aria-current="page"] { color: var(--text); }
  .tabs a[aria-current="page"]::after { content: ""; position: absolute; left: 0; right: 0; bottom: -1px; height: 3px; background: var(--accent); box-shadow: 0 0 10px var(--accent); }
  .ref-grid { display: grid; grid-template-columns: 220px minmax(0, 1fr) 260px; gap: 22px; align-items: start; }
  .ref-grid.two { grid-template-columns: 220px minmax(0, 1fr); }
  .toc { position: sticky; top: 84px; }
  .toc .list { max-height: calc(100vh - 140px); overflow: auto; padding: 6px 0 8px; }
  .toc .list a { font-size: 12.5px; padding: 5px 14px; }
  .toc .list a code { font: 12px var(--f-mono); color: var(--text); }
  .toc .list a .t { min-width: 0; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
  .toc .list a .n { flex: none; font-family: var(--f-mono); font-size: 11px; }
  .toc .grp { padding: 10px 14px 4px; font: 10.5px var(--f-head); letter-spacing: .12em; text-transform: uppercase; color: var(--text-dim); }
  .doc { padding: 24px 30px 30px; font: 15px/1.6 var(--f-ui); color: #e4e4e8; }
  .doc h2 { font-size: 20px; margin: 34px 0 10px; color: var(--text); scroll-margin-top: 84px; }
  .doc h2:first-child { margin-top: 0; }
  .doc h3 { font-size: 13px; margin: 20px 0 6px; color: var(--text-dim); letter-spacing: .1em; }
  .doc p { margin: 0 0 12px; max-width: 78ch; }
  .doc code, .rtab code { font: 12.5px var(--f-mono); color: #f2f2f4; background: #17171c; padding: 0 3px; }
  .doc a code, .rtab a code { color: inherit; }
  .doc a, .rtab a { color: var(--accent); }
  .doc ul { margin: 0 0 12px; padding-left: 20px; max-width: 78ch; }
  .doc li { margin: 0 0 8px; }
  .rtab-wrap { overflow-x: auto; margin: 0 0 14px; border: 1px solid var(--grid); }
  .rtab { width: 100%; border-collapse: collapse; font-size: 13px; line-height: 1.5; }
  .rtab th { position: sticky; top: 0; z-index: 1; background: #141418; padding: 7px 10px; text-align: left; font: 10.5px var(--f-head); letter-spacing: .1em; text-transform: uppercase; color: var(--text-dim); font-weight: normal; border-bottom: 1px solid var(--grid); white-space: nowrap; }
  .rtab td { padding: 7px 10px; vertical-align: top; border-top: 1px solid #1d1d22; overflow-wrap: anywhere; }
  .rtab td.num, .rtab th.num { text-align: right; font-family: var(--f-mono); font-size: 12px; white-space: nowrap; overflow-wrap: normal; }
  .rtab td.k { font-family: var(--f-mono); font-size: 11.5px; color: var(--text-dim); white-space: nowrap; overflow-wrap: normal; }
  .rtab .lbl { display: block; font: 11px var(--f-mono); color: var(--text-dim); }
  .rtab td.fname { width: 24%; min-width: 150px; overflow-wrap: break-word; }
  .rtab td.fname b { color: #fff; }
  .rtab td.fname .lbl { overflow-wrap: anywhere; }
  .rtab .sub { margin-top: 6px; font-size: 12.5px; color: #cfcfd4; }
  .rtab .sub b { font: 10px var(--f-head); letter-spacing: .1em; text-transform: uppercase; color: var(--text-dim); font-weight: normal; margin-right: 6px; }
  .bits { width: 100%; border-collapse: collapse; margin-top: 8px; font-size: 12.5px; }
  .bits td { padding: 4px 8px 4px 0; border-top: 1px solid #1a1a1f; vertical-align: top; }
  .bits td:first-child { font-family: var(--f-mono); font-size: 11.5px; color: var(--accent); white-space: nowrap; width: 1%; }
  .bits td:nth-child(2) { color: #fff; width: 30%; }
  .rtab tr:target td, .rtab tr.hit td { background: color-mix(in srgb, var(--accent-dim) 35%, transparent); }
  .chips { display: flex; flex-wrap: wrap; gap: 6px; margin: 10px 0 0; }
  .ref-head .in { padding: 22px 24px; }
  .ref-head h1 { font-size: 34px; overflow-wrap: anywhere; }
  .ref-head h1 code { font: 30px var(--f-mono); text-transform: none; color: var(--accent); margin-right: 12px; letter-spacing: 0; }
  .ref-head .sub { margin: 8px 0 0; color: #cfcfd4; font-size: 15px; max-width: 70ch; }
  .side { display: grid; gap: 22px; position: sticky; top: 84px; }
  .side .pad { font-size: 13px; line-height: 1.55; }
  .side .pad p { margin: 0 0 8px; }
  .side .list a { font-size: 12.5px; }
  .mist li { margin-bottom: 10px; }
  .btn.contents-btn { display: none; }
  .btn[hidden] { display: none; }
  .ref-find { display: flex; gap: 10px; align-items: center; padding: 12px 14px; border-bottom: 1px solid var(--grid); flex-wrap: wrap; }
  .ref-find .field { flex: 1; min-width: 180px; height: 32px; padding-left: 10px; }
  .ref-find .n { font-size: 12px; color: var(--text-dim); }
  @media (max-width: 1180px) { .ref-grid { grid-template-columns: 200px minmax(0, 1fr); } .ref-grid .side { grid-column: 1 / -1; position: static; grid-template-columns: 1fr 1fr; } }
  @media (max-width: 900px) {
    .ref-grid, .ref-grid.two { grid-template-columns: minmax(0, 1fr); gap: 12px; }
    .toc { position: static; display: none; } .toc.open { display: block; }
    .toc .list { max-height: 60vh; }
    .btn.contents-btn { display: flex; }
    .ref-grid .side { grid-template-columns: 1fr; }
    .doc { padding: 18px 16px 22px; }
    .ref-head .in { padding: 18px 16px; } .ref-head h1 { font-size: 26px; } .ref-head h1 code { font-size: 24px; }
    .tabs { margin-left: calc(var(--gutter) * -1); margin-right: calc(var(--gutter) * -1); padding: 0 var(--gutter); }
  }
  /* On a phone the field table stacks: offset and name, then what it does under them */
  @media (max-width: 700px) {
    .ftab thead { display: none; }
    .ftab > tbody > tr { display: grid; grid-template-columns: auto minmax(0, 1fr); border-top: 1px solid #26262c; }
    .ftab > tbody > tr > td { border-top: 0; }
    .ftab > tbody > tr > td.num { padding-right: 0; }
    .ftab > tbody > tr > td.fname { width: auto; min-width: 0; }
    .ftab > tbody > tr > td:last-child { grid-column: 1 / -1; padding-top: 0; }
    .bits td:nth-child(2) { width: auto; }
  }
</style>`);

function contentsButton() {
  const b = document.getElementById('contents-btn'), toc = document.getElementById('toc');
  if (!b) return;
  b.addEventListener('click', () => { const open = toc.classList.toggle('open'); b.setAttribute('aria-expanded', open); });
}
