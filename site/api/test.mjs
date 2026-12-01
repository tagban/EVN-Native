// Tests for api.evedit.net, run with Node 22+ (node:sqlite stands in for D1, a Map for R2):
//   node site/api/test.mjs
import assert from 'node:assert/strict';
import worker, { network } from './worker.js';
import { inspect } from './inspect.js';
import { slug } from './submissions.js';
import { database, Bucket } from './local.mjs';

const enc = s => new TextEncoder().encode(s);
const hex = b => [...new Uint8Array(b)].map(x => x.toString(16).padStart(2, '0')).join('');
const sha = async b => hex(await crypto.subtle.digest('SHA-256', b));
const b64u = b => Buffer.from(b).toString('base64url');
const EMPTY = await sha(new Uint8Array());

const { DB, sqlite } = database();

// ---------- files to send ----------

const crc32 = (() => {
  const t = new Uint32Array(256);
  for (let n = 0; n < 256; n++) { let c = n; for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1; t[n] = c >>> 0; }
  return b => { let c = 0xffffffff; for (const x of b) c = t[(c ^ x) & 255] ^ (c >>> 8); return (c ^ 0xffffffff) >>> 0; };
})();
// A stored zip. entries: [{name, data, flags, mode}]; mode makes it a Unix entry with that mode.
function zip(entries) {
  const parts = [], cd = [];
  let off = 0;
  for (const e of entries) {
    const name = enc(e.name), data = typeof e.data === 'string' ? enc(e.data) : (e.data || new Uint8Array());
    const lh = Buffer.alloc(30);
    lh.writeUInt32LE(0x04034b50, 0); lh.writeUInt16LE(20, 4); lh.writeUInt16LE((e.flags || 0) | 0x800, 6);
    lh.writeUInt32LE(crc32(data), 14); lh.writeUInt32LE(data.length, 18); lh.writeUInt32LE(data.length, 22);
    lh.writeUInt16LE(name.length, 26);
    parts.push(lh, name, data);
    const ch = Buffer.alloc(46);
    ch.writeUInt32LE(0x02014b50, 0); ch.writeUInt16LE(e.mode ? 0x0314 : 20, 4); ch.writeUInt16LE(20, 6);
    ch.writeUInt16LE((e.flags || 0) | 0x800, 8); ch.writeUInt32LE(crc32(data), 16);
    ch.writeUInt32LE(data.length, 20); ch.writeUInt32LE(data.length, 24); ch.writeUInt16LE(name.length, 28);
    ch.writeUInt32LE(e.mode ? (e.mode << 16) >>> 0 : 0, 38); ch.writeUInt32LE(off, 42);
    cd.push(ch, name);
    off += 30 + name.length + data.length;
  }
  const cdBuf = Buffer.concat(cd), eocd = Buffer.alloc(22);
  eocd.writeUInt32LE(0x06054b50, 0); eocd.writeUInt16LE(entries.length, 8); eocd.writeUInt16LE(entries.length, 10);
  eocd.writeUInt32LE(cdBuf.length, 12); eocd.writeUInt32LE(off, 16);
  return new Uint8Array(Buffer.concat([...parts, cdBuf, eocd]));
}
// BinHex 4.0 of a header naming a file and its Finder type (forks left out: the check reads the header).
function binhex(name, type) {
  const h = [name.length, ...Buffer.from(name, 'latin1'), 0, ...Buffer.from(type, 'latin1'), ...enc('????'), 0, 0, 0, 0, 0, 8, 0, 0, 0, 0, 0, 0];
  const rle = h.flatMap(b => b === 0x90 ? [0x90, 0] : [b]);
  while (rle.length % 3) rle.push(0);
  const A = '!"#$%&\'()*+,-012345689@ABCDEFGHIJKLMNPQRSTUVXYZ[`abcdefhijklmpqr';
  let s = '';
  for (let i = 0; i < rle.length; i += 3) {
    const n = rle[i] << 16 | rle[i + 1] << 8 | rle[i + 2];
    s += A[n >> 18 & 63] + A[n >> 12 & 63] + A[n >> 6 & 63] + A[n & 63];
  }
  return enc('(This file must be converted with BinHex 4.0)\r:' + s + ':\r');
}
function macbinary(name, type) {
  const h = new Uint8Array(128 + 16);
  h[1] = name.length; h.set(Buffer.from(name, 'latin1'), 2); h.set(Buffer.from(type, 'latin1'), 65);
  h[86] = 16;  // data fork of 16 bytes
  return h;
}
const rez = tag => new Uint8Array([...enc('BRGR'), 1, 0, 0, 0, ...enc(tag)]);
const evn = tag => zip([{ name: 'plugin.json', data: '{"format":1}' }, { name: tag + '.rez', data: rez(tag) }]);

// ---------- the service ----------

const FILES = new Bucket(), PENDING = new Bucket();
const inArchive = rez('already-there');
await FILES.put('archive/ids.txt', '1891\n2024\nred-cube\n');
await FILES.put('archive/sha256.txt', `${await sha(inArchive)} 1891\n`);
const env = { DB, FILES, PENDING, NETWORK_KEY: 'test-secret', TURNSTILE_SECRET: 'ts', ORIGINS: 'https://evedit.net' };
const ctx = { waitUntil() {} };
const realFetch = globalThis.fetch;
globalThis.fetch = async (url, init) => {
  if (String(url).startsWith('https://challenges.cloudflare.com/')) {
    return Response.json({ success: init.body.get('response') === 'ok' && init.body.get('secret') === 'ts' });
  }
  return realFetch(url, init);
};

async function call(method, path, { ip = '203.0.113.7', origin, body, type = 'application/json', headers = {}, raw } = {}) {
  const h = { 'CF-Connecting-IP': ip, ...headers };
  if (origin) h.Origin = origin;
  if (body !== undefined) h['Content-Type'] = type;
  const res = await worker.fetch(new Request('https://api.evedit.net' + path, {
    method, headers: h, body: raw ?? (body === undefined ? undefined : JSON.stringify(body)), duplex: 'half' }), env, ctx);
  const ct = res.headers.get('Content-Type') || '';
  const out = ct.startsWith('application/json') ? await res.text() : new Uint8Array(await res.arrayBuffer());
  return { status: res.status, body: typeof out === 'string' && out ? JSON.parse(out) : out, headers: res.headers };
}

async function key() {
  const k = await crypto.subtle.generateKey({ name: 'Ed25519' }, true, ['sign', 'verify']);
  return { k, pub: b64u(await crypto.subtle.exportKey('raw', k.publicKey)) };
}
// A signed request. A file's body is signed with its SHA-256 as given (fileHash).
async function as(who, method, path, { body, file, fileHash, headers = {}, time, ip, origin, tamper } = {}) {
  let raw, hash = EMPTY;
  const h = { ...headers };
  if (file) { raw = file; hash = fileHash; h['Content-Length'] = String(file.length); }
  else if (body !== undefined) { raw = JSON.stringify(body); hash = await sha(enc(raw)); h['Content-Type'] = 'application/json'; }
  const t = time ?? Math.floor(Date.now() / 1000), nonce = b64u(crypto.getRandomValues(new Uint8Array(16)));
  const sig = await crypto.subtle.sign({ name: 'Ed25519' }, who.k.privateKey, enc(['evedit-v1', method, path, t, nonce, hash].join('\n')));
  Object.assign(h, { 'Evedit-Key': who.pub, 'Evedit-Time': String(t), 'Evedit-Nonce': nonce, 'Evedit-Signature': b64u(sig) });
  if (tamper) raw = tamper(raw);
  return call(method, path, { ip, origin, headers: h, raw });
}
const form = (over = {}) => ({
  name: 'Red Wing', version: '1.0', game: 'EV Nova', category: 'Plugins', description: 'A new ship.\n\nWith a cockpit.',
  by: '', credits: [{ what: 'shield sprite', from: 'PlugPack V18', by: 'its authors' }], nickname: 'Wing Maker',
  rights: true, turnstile: 'ok', ...over });
// Send a submission and its file; answers the file's answer (or the refusal of the first step).
async function send(who, file, over = {}, opts = {}) {
  const f = { name: over.fileName || 'redwing.zip', size: file.length, sha256: await sha(file) };
  const s = await as(who, 'POST', '/v1/submissions', { body: { ...form(over), file: f }, ip: opts.ip });
  if (s.status !== 201) return s;
  return as(who, 'PUT', s.body.upload, { file, fileHash: opts.fileHash || f.sha256, ip: opts.ip });
}

// ---------- ratings ----------

assert.equal(network('203.0.113.7'), '203.0.113.7');
assert.equal(network('2001:db8:1:2::1'), '2001:db8:1:2::/64');
assert.equal(network('2001:0db8:0001:0002:ffff:0:0:9'), '2001:db8:1:2::/64');
assert.equal(network('::ffff:203.0.113.7'), '203.0.113.7');
assert.equal(network('::1'), '0:0:0:0::/64');
assert.equal(network('not an address'), '');

const rate = (item, stars, opts = {}) => call('POST', '/v1/rating/' + item, { ...opts, body: { stars } });
let r = await rate('1891', 4);
assert.deepEqual(r.body, { item: '1891', average: 4, count: 1, mine: 4 });
r = await rate('1891', 2);
assert.deepEqual(r.body, { item: '1891', average: 2, count: 1, mine: 2 });
r = await rate('1891', 5, { ip: '198.51.100.20' });
assert.deepEqual(r.body, { item: '1891', average: 3.5, count: 2, mine: 5 });
await rate('2024', 5, { ip: '2001:db8:1:2::1' });
r = await rate('2024', 3, { ip: '2001:db8:1:2:aaaa::42' });
assert.deepEqual(r.body, { item: '2024', average: 3, count: 1, mine: 3 });
r = await call('GET', '/v1/rating/1891', { ip: '::ffff:203.0.113.7' });
assert.equal(r.body.mine, 2);
r = await rate('1891', 0, { ip: '198.51.100.20' });
assert.deepEqual(r.body, { item: '1891', average: 2, count: 1, mine: null });
assert.equal((await rate('1891', 6)).status, 400);
assert.equal((await rate('1891', 2.5)).status, 400);
assert.equal((await rate('9999', 3)).status, 404);
assert.equal((await rate('../x', 3)).status, 404);
assert.equal((await rate('1891', 3, { origin: 'https://elsewhere.example' })).status, 403);
assert.equal((await call('POST', '/v1/rating/1891', { body: { stars: 3 }, type: 'text/plain' })).status, 415);
assert.equal((await rate('1891', 3, { ip: '' })).status, 400);
r = await rate('red-cube', 4, { origin: 'https://evedit.net', ip: '192.0.2.5' });
assert.equal(r.status, 200);
assert.equal(r.headers.get('Access-Control-Allow-Origin'), 'https://evedit.net');
assert.equal((await call('OPTIONS', '/v1/rating/1891', { origin: 'https://evedit.net' })).status, 204);
assert.equal((await call('OPTIONS', '/v1/rating/1891', { origin: 'https://elsewhere.example' })).status, 403);
for (let i = 0; i < 55; i++) await rate('2024', 1 + (i % 5), { ip: '192.0.2.200' });
let last;
for (let i = 0; i < 6; i++) last = await rate('2024', 4, { ip: '192.0.2.200' });
assert.equal(last.status, 429);
r = await call('GET', '/v1/ratings.json');
assert.deepEqual(r.body.items, { '1891': { average: 2, count: 1 }, '2024': { average: 3.5, count: 2 }, 'red-cube': { average: 4, count: 1 } });
console.log('ratings: pass');

// ---------- what a file is ----------

const look = b => inspect(async (o, n) => b.subarray(o, o + n), b.length);
assert.deepEqual(await look(rez('x')), { ok: true, kind: 'rez' });
assert.equal((await look(evn('x'))).kind, 'ours');
assert.deepEqual(await look(zip([{ name: 'Wing/Red.rez', data: rez('r') }, { name: 'Wing/', data: '' }, { name: 'Read Me.txt', data: 'hi' }])),
  { ok: true, kind: 'zip', files: 2, rez: 1, forks: 0, nested: 0 });
assert.equal((await look(zip([{ name: 'Wing/Red', data: 'fork' }, { name: '__MACOSX/Wing/._Red', data: 'AppleDouble' }]))).forks, 1);
assert.deepEqual(await look(binhex('Red Wing', 'Np\x95f')), { ok: true, kind: 'binhex', name: 'Red Wing', type: 'Np\x95f', game: 'EV Nova' });
assert.equal((await look(binhex('Old', 'Mp\x95f'))).game, 'Escape Velocity');
assert.equal((await look(binhex('x\x90y', 'Op\x95f'))).name, 'x\x90y'.replace('\x90', 'ê'));
assert.equal((await look(macbinary('Wing', 'Np\x95f'))).kind, 'macbinary');
const refused = async (b, words) => { const x = await look(b); assert.equal(x.ok, false); assert.match(x.reason, words); };
await refused(binhex('Wing.sit', 'SIT!'), /StuffIt/);
await refused(macbinary('Wing', 'SITD'), /StuffIt/);
await refused(binhex('Wing', 'APPL'), /program/);
await refused(enc('SIT!\0\0\0\0rLau'), /StuffIt/);
await refused(new Uint8Array([0x4d, 0x5a, 0x90, 0, 3, 0]), /program/);
await refused(new Uint8Array([0xcf, 0xfa, 0xed, 0xfe, 7, 0, 0, 1]), /program/);
await refused(enc('#!/bin/sh\necho hi\n'), /program/);
await refused(zip([{ name: 'Wing/setup.exe', data: 'MZ' }]), /program/);
await refused(zip([{ name: 'Wing.app/Contents/Info.plist', data: '<plist/>' }]), /program/);
await refused(zip([{ name: 'wing', data: 'x', mode: 0o100755 }]), /program/);
assert.equal((await look(zip([{ name: 'wing.rez', data: rez('w'), mode: 0o100644 }]))).ok, true);
await refused(zip([{ name: '../../evil.rez', data: rez('e') }]), /climbs/);
await refused(zip([{ name: 'secret.rez', data: rez('s'), flags: 1 }]), /encrypted/);
await refused(zip([{ name: 'Wing.sit', data: 'SIT!' }]), /StuffIt/);
await refused(enc('just some text, not a plug-in'), /isn’t a kind/);
await refused(new Uint8Array([0x50, 0x4b, 3, 4, 0, 0]), /damaged/);
console.log('file checks: pass');

// ---------- submitting ----------

const author = await key(), other = await key(), owner = await key(), stranger = await key();
env.OWNER_KEY = owner.pub;
const plugin = zip([{ name: 'Red Wing/Red Wing.rez', data: rez('red wing') }, { name: 'Red Wing/Read Me.txt', data: 'Fly it.' }]);

// the bot check, the rights tick, the nickname
r = await as(author, 'POST', '/v1/submissions', { body: { ...form({ turnstile: '' }), file: { name: 'a.zip', size: 9, sha256: EMPTY } } });
assert.equal(r.status, 400); assert.match(r.body.error, /bot check/);
r = await as(author, 'POST', '/v1/submissions', { body: { ...form({ turnstile: 'bot' }), file: { name: 'a.zip', size: 9, sha256: EMPTY } } });
assert.equal(r.status, 403);
r = await as(author, 'POST', '/v1/submissions', { body: { ...form({ rights: false }), file: { name: 'a.zip', size: 9, sha256: EMPTY } } });
assert.match(r.body.error, /tick the box/);
r = await as(author, 'POST', '/v1/submissions', { body: { ...form({ nickname: ' x' }), file: { name: 'a.zip', size: 9, sha256: EMPTY } } });
assert.match(r.body.error, /nickname/);
r = await as(author, 'POST', '/v1/submissions', { body: { ...form(), file: { name: 'a.exe', size: 9, sha256: EMPTY } } });
assert.equal(r.status, 415);
r = await as(author, 'POST', '/v1/submissions', { body: { ...form(), file: { name: 'a.zip', size: 101 * 1024 * 1024, sha256: EMPTY } } });
assert.equal(r.status, 413);
r = await as(author, 'POST', '/v1/submissions', { body: { ...form({ category: 'Utilities' }), file: { name: 'a.zip', size: 9, sha256: EMPTY } } });
assert.match(r.body.error, /category/);

// signatures: wrong key, old, reused, tampered, from another site
r = await as(author, 'GET', '/v1/submissions', { time: Math.floor(Date.now() / 1000) - 600 });
assert.equal(r.status, 401); assert.match(r.body.error, /clock/);
r = await as(author, 'POST', '/v1/submissions', { body: form(), tamper: raw => raw.replace('Red Wing', 'Blue Wing') });
assert.equal(r.status, 401); assert.match(r.body.error, /signature/);
r = await call('GET', '/v1/submissions');
assert.equal(r.status, 401);
{
  const t = Math.floor(Date.now() / 1000), nonce = 'n'.repeat(22);
  const sig = b64u(await crypto.subtle.sign({ name: 'Ed25519' }, author.k.privateKey, enc(['evedit-v1', 'GET', '/v1/submissions', t, nonce, EMPTY].join('\n'))));
  const h = { 'Evedit-Key': author.pub, 'Evedit-Time': String(t), 'Evedit-Nonce': nonce, 'Evedit-Signature': sig };
  assert.equal((await call('GET', '/v1/submissions', { headers: h })).status, 200);
  r = await call('GET', '/v1/submissions', { headers: h });
  assert.equal(r.status, 401); assert.match(r.body.error, /already used/);
}
r = await as(author, 'POST', '/v1/submissions', { body: form(), origin: 'https://elsewhere.example' });
assert.equal(r.status, 403);

// a good one: waiting for votes, with what the checks found
r = await send(author, plugin);
assert.equal(r.status, 200);
const first = r.body.submission;
assert.equal(first.status, 'waiting');
assert.equal(PENDING.m.size, 1);
const firstRow = sqlite.prepare('SELECT * FROM submissions WHERE id = ?').get(first.id);
assert.deepEqual(JSON.parse(firstRow.checks), { ok: true, kind: 'zip', files: 2, rez: 1, forks: 0, nested: 0 });
assert.equal(JSON.parse(firstRow.fields).by, 'Wing Maker');   // the nickname when "by" is empty

// the same file again, or one already in the archive
r = await send(author, plugin);
assert.equal(r.status, 409); assert.match(r.body.error, /already waiting/);
r = await send(author, inArchive, { fileName: 'there.rez' });
assert.equal(r.status, 409); assert.deepEqual(r.body, { error: 'it’s already in the archive', item: '1891' });

// nicknames: the first key keeps one, and a key keeps its own
r = await send(other, rez('other'), { nickname: 'wing maker', fileName: 'o.rez' }, { ip: '198.51.100.9' });
assert.equal(r.status, 409); assert.match(r.body.error, /taken/);
r = await send(author, rez('a2'), { nickname: 'Someone Else', fileName: 'a2.rez' });
assert.equal(r.status, 409); assert.match(r.body.error, /this key sends as Wing Maker/);

// a file that doesn't match its SHA-256, and one the checks refuse
{
  // the signature covers the SHA-256 given, so a file signed with another doesn't verify; an
  // unfinished upload holds one of the key's 3 places for an hour, unless taken back
  const file = rez('bad hash'), s = await as(author, 'POST', '/v1/submissions', { body: { ...form(), file: { name: 'b.rez', size: file.length, sha256: await sha(file) } } });
  r = await as(author, 'PUT', s.body.upload, { file, fileHash: await sha(rez('something else')) });
  assert.equal(r.status, 401);
  r = await as(author, 'GET', '/v1/submissions');
  assert.equal(r.body.submissions.find(x => x.id === s.body.submission.id).status, 'uploading');
  assert.equal((await as(author, 'DELETE', '/v1/submissions/' + s.body.submission.id)).body.submission.status, 'withdrawn');
}
{
  const file = rez('mismatch'), f = { name: 'm.rez', size: file.length, sha256: await sha(rez('claimed')) };
  const s = await as(author, 'POST', '/v1/submissions', { body: { ...form(), file: { ...f, size: file.length } } });
  r = await as(author, 'PUT', s.body.upload, { file, fileHash: f.sha256 });
  assert.equal(r.status, 422); assert.equal(r.body.submission.status, 'refused'); assert.match(r.body.submission.reason, /SHA-256/);
}
r = await send(author, zip([{ name: 'Red Wing/Install.command', data: '#!/bin/sh' }]), { fileName: 'p.zip' });
assert.equal(r.status, 422); assert.equal(r.body.submission.status, 'refused'); assert.match(r.body.submission.reason, /program/);
assert.equal(PENDING.m.size, 1);   // the refused file is gone

// someone else's submission can't be uploaded to or taken back
{
  const file = rez('mine'), s = await as(author, 'POST', '/v1/submissions', { body: { ...form(), file: { name: 'mine.rez', size: file.length, sha256: await sha(file) } } });
  r = await as(other, 'PUT', s.body.upload, { file, fileHash: await sha(file), ip: '198.51.100.9' });
  assert.equal(r.status, 403);
  r = await as(other, 'DELETE', '/v1/submissions/' + s.body.submission.id, { ip: '198.51.100.9' });
  assert.equal(r.status, 403);
  r = await as(author, 'DELETE', '/v1/submissions/' + s.body.submission.id);
  assert.equal(r.body.submission.status, 'withdrawn');
}

// 3 waiting per nickname
// (another network: this one has sent 5 today)
const ip2 = { ip: '198.51.100.30' };
r = await send(author, evn('second'), { name: 'Second', fileName: 'second.evn' }, ip2);
assert.equal(r.body.submission.status, 'waiting');
const second = r.body.submission;
r = await send(author, binhex('Third', 'Np\x95f'), { name: 'Third', fileName: 'third.hqx' }, ip2);
assert.equal(r.body.submission.status, 'waiting');
const third = r.body.submission;
r = await send(author, rez('fourth'), { name: 'Fourth', fileName: 'fourth.rez' }, ip2);
assert.equal(r.status, 429); assert.match(r.body.error, /3 waiting/);

// 5 a day per network (another key on the same network)
for (let i = 0; i < 2; i++) await send(stranger, rez('s' + i), { name: 'S' + i, nickname: 'Stranger', fileName: `s${i}.rez` }, { ip: '192.0.2.77' });
for (let i = 0; i < 3; i++) {
  r = await send(await key(), rez('h' + i), { name: 'H' + i, nickname: 'Helper ' + i, fileName: `h${i}.rez` }, { ip: '192.0.2.77' });
  assert.equal(r.body.submission.status, 'waiting');
}
const sixth = await key();
r = await send(sixth, rez('six'), { nickname: 'Sixth', fileName: 'six.rez' }, { ip: '192.0.2.77' });
assert.equal(r.status, 429); assert.match(r.body.error, /5 today/);
console.log('submitting: pass');

// ---------- voting, in the launcher ----------

// A player's launcher key, first seen two days ago, on a network of its own.
let playerN = 0;
async function player(old = true) {
  const p = await key();
  p.ip = '10.9.0.' + (++playerN);
  await as(p, 'GET', '/v1/pending', { ip: p.ip });
  if (old) sqlite.prepare('UPDATE keys SET at = at - 172800 WHERE key = ?').run(p.pub);
  return p;
}
const play = (p, id) => as(p, 'GET', `/v1/pending/${id}/file`, { ip: p.ip });
const thumbs = (p, id, up, note) => as(p, 'POST', `/v1/pending/${id}/vote`, { ip: p.ip, body: note === undefined ? { up } : { up, note } });
const players = [];
for (let i = 0; i < 6; i++) players.push(await player());
const [p1, p2, p3, p4, p5, p6] = players;

// what's waiting, as the launcher lists it
r = await as(p1, 'GET', '/v1/pending', { ip: p1.ip });
assert.deepEqual(r.body.items.map(i => i.name), ['Red Wing', 'Second', 'Third', 'S0', 'S1', 'H0', 'H1', 'H2']);
assert.equal(r.body.votes_from, null);
const rw = r.body.items[0];
assert.equal(rw.nickname, 'Wing Maker');
assert.deepEqual(rw.votes, { up: 0, down: 0, needed: 4 });
assert.deepEqual(rw.credits, [{ what: 'shield sprite', from: 'PlugPack V18', by: 'its authors' }]);
assert.equal(rw.mine, null); assert.equal(rw.fetched, false); assert.equal(rw.yours, false);
assert.equal((await as(p1, 'GET', '/v1/pending', { ip: p1.ip, origin: 'https://evedit.net' })).status, 403);
r = await as(author, 'GET', '/v1/pending');
assert.equal(r.body.items[0].yours, true);

// who can vote
assert.match((await thumbs(p1, first.id, true)).body.error, /download it/);
r = await play(p1, first.id);
assert.deepEqual(r.body, plugin);
const fresh = await player(false);
await play(fresh, first.id);
r = await thumbs(fresh, first.id, true);
assert.equal(r.status, 403); assert.match(r.body.error, /day old/);
r = await as(fresh, 'GET', '/v1/pending', { ip: fresh.ip });
assert.ok(r.body.votes_from > Date.now() / 1000);
await as(author, 'GET', `/v1/pending/${first.id}/file`);
assert.match((await as(author, 'POST', `/v1/pending/${first.id}/vote`, { body: { up: true } })).body.error, /your own/);
const sameNet = await player();
sameNet.ip = '203.0.113.7';     // where Red Wing was sent from
await play(sameNet, first.id);
assert.match((await thumbs(sameNet, first.id, true)).body.error, /sent from this network/);
r = await as(p1, 'POST', `/v1/pending/${first.id}/vote`, { ip: p1.ip, body: { up: true }, origin: 'https://evedit.net' });
assert.equal(r.status, 403);
assert.match((await thumbs(p1, first.id, false)).body.error, /say what’s wrong/);

// thumbs up: 3 isn't enough
for (const p of [p1, p2, p3]) { await play(p, first.id); r = await thumbs(p, first.id, true); }
assert.deepEqual(r.body, { status: 'waiting', votes: { up: 3, down: 0, needed: 4 } });
// one per network: a second key next to p3 is refused
const besideP3 = await player();
besideP3.ip = p3.ip;
await play(besideP3, first.id);
r = await thumbs(besideP3, first.id, true);
assert.equal(r.status, 409); assert.match(r.body.error, /someone on this network/);
// a vote can be changed, and changed back
await thumbs(p3, first.id, false, 'Crashes when it jumps.');
r = await as(author, 'GET', '/v1/submissions');
let rwMine = r.body.submissions.find(s => s.id === first.id);
assert.deepEqual(rwMine.votes, { up: 2, down: 1, needed: 4 });
assert.deepEqual(rwMine.notes, ['Crashes when it jumps.']);
await thumbs(p3, first.id, true);

// the fourth publishes it
await play(p4, first.id);
r = await thumbs(p4, first.id, true);
assert.equal(r.body.status, 'published');
const item = r.body.item;
assert.equal(item.id, 'red-wing');
assert.equal(item.status, 'tested');
assert.equal(item.author, 'Wing Maker');
assert.equal(item.path, `archive/evn/red-wing/${(await sha(plugin)).slice(0, 12)}/redwing.zip`);
assert.deepEqual(item.source, { file: 'redwing.zip', size: plugin.length, sha256: await sha(plugin), kind: 'submitted' });
assert.deepEqual(item.submitted, { nickname: 'Wing Maker', seq: 1 });
assert.equal((await FILES.get(item.path)).size, plugin.length);
assert.equal([...PENDING.m.keys()].some(k => k.startsWith(first.id)), false);
let addedR2 = JSON.parse(await (await FILES.get('archive/added.json')).text());
assert.deepEqual(addedR2.items.map(i => i.id), ['red-wing']);
r = await call('GET', '/v1/added.json');
assert.deepEqual(r.body, addedR2);
assert.equal(r.headers.get('Access-Control-Allow-Origin'), '*');
assert.equal((await rate('red-wing', 5, { ip: '192.0.2.50' })).status, 200);
assert.equal((await thumbs(p5, first.id, true)).status, 409);
r = await as(author, 'GET', '/v1/submissions');
rwMine = r.body.submissions.find(s => s.id === first.id);
assert.equal(rwMine.status, 'published'); assert.equal(rwMine.item, 'red-wing');
assert.equal(r.body.submissions.some(s => s.key || s.nickname || s.sha256), false);

// two thumbs down hold it; taking one back lets it wait again
for (const p of [p1, p2]) { await play(p, second.id); await thumbs(p, second.id, false, 'Nothing changes in the game.'); }
r = await as(author, 'GET', '/v1/submissions');
assert.equal(r.body.submissions.find(s => s.id === second.id).status, 'held');
r = await as(p5, 'GET', '/v1/pending', { ip: p5.ip });
assert.equal(r.body.items.some(i => i.id === second.id), false);
assert.equal((await play(p5, second.id)).status, 404);
r = await as(p1, 'GET', '/v1/pending', { ip: p1.ip });
assert.equal(r.body.items.find(i => i.id === second.id).status, 'held');
r = await thumbs(p1, second.id, true);
assert.deepEqual(r.body, { status: 'waiting', votes: { up: 1, down: 1, needed: 4 } });
await play(p5, second.id);
r = await thumbs(p5, second.id, false, 'It needs a readme.');
assert.equal(r.body.status, 'held');
console.log('voting: pass');

// ---------- the owner ----------

// the owner's tools are the owner's only
for (const [m, path] of [['GET', 'queue'], ['GET', 'log'], ['GET', 'settings'], ['GET', 'key-requests']]) {
  assert.equal((await as(author, m, '/v1/owner/' + path)).status, 403);
}
r = await as(author, 'POST', '/v1/owner/settings', { body: { votes_needed: 1 } });
assert.equal(r.status, 403);
r = await as(owner, 'GET', '/v1/submissions');
assert.deepEqual([r.body.nickname, r.body.owner], ['Tagban', true]);

// the queue, with every vote
r = await as(owner, 'GET', '/v1/owner/queue');
const q2 = r.body.items.find(i => i.id === second.id);
assert.equal(q2.status, 'held');
assert.deepEqual(q2.all_votes.map(v => [v.up, v.note]).sort(), [[false, 'It needs a readme.'], [false, 'Nothing changes in the game.'], [true, null]]);

// publish without votes, under another name; reject with a note
r = await as(owner, 'POST', `/v1/owner/submissions/${third.id}/publish`, { body: { item: { name: 'Red Cube' }, note: 'Published by hand.' } });
assert.equal(r.status, 200);
assert.equal(r.body.item.id, 'red-cube-2');   // red-cube is the archive's already
assert.equal(r.body.item.status, 'converted');
assert.equal(r.body.item.name, 'Red Cube');
r = await as(owner, 'POST', `/v1/owner/submissions/${second.id}/reject`, { body: { note: '' } });
assert.equal(r.status, 400);
r = await as(owner, 'POST', `/v1/owner/submissions/${second.id}/reject`, { body: { note: 'The .evn holds nothing yet.' } });
assert.equal(r.body.submission.status, 'rejected');
assert.equal((await as(owner, 'POST', `/v1/owner/submissions/${second.id}/publish`, { body: {} })).status, 409);
r = await as(author, 'GET', '/v1/submissions');
const mineByName = Object.fromEntries(r.body.submissions.map(s => [s.name, s]));
assert.equal(mineByName.Second.note, 'The .evn holds nothing yet.');
assert.equal(mineByName.Third.note, 'Published by hand.');
assert.equal(mineByName.Third.item, 'red-cube-2');

// the owner's own go out at once, with no bot check; nobody else can be Tagban
r = await send(owner, evn('owner pack'), { name: 'Owner Pack', nickname: 'Tagban', turnstile: undefined, fileName: 'pack.evn' }, { ip: '192.0.2.99' });
assert.equal(r.body.submission.status, 'published');
assert.equal(r.body.item.id, 'owner-pack');
r = await send(await key(), rez('fake'), { nickname: 'TAGBAN', fileName: 'fake.rez' }, { ip: '192.0.2.98' });
assert.equal(r.status, 409); assert.match(r.body.error, /taken/);

// settings
r = await as(owner, 'POST', '/v1/owner/settings', { body: { votes_needed: 0 } });
assert.equal(r.status, 400);
r = await as(owner, 'POST', '/v1/owner/settings', { body: { votes_needed: 2 } });
assert.deepEqual(r.body, { votes_needed: 2 });
console.log('owner: pass');

// ---------- new versions, and more keys ----------

// the author's new version goes out at once, keeps the id, and needs no bot check
const v2 = evn('red wing 2');
r = await send(author, v2, { name: 'Red Wing', version: '2.0', updates: 'red-wing', turnstile: undefined, fileName: 'redwing2.evn' }, ip2);
assert.equal(r.body.submission.status, 'published');
assert.equal(r.body.item.id, 'red-wing'); assert.equal(r.body.item.version, '2.0'); assert.equal(r.body.item.status, 'converted');
addedR2 = JSON.parse(await (await FILES.get('archive/added.json')).text());
assert.deepEqual(addedR2.items.map(i => [i.id, i.version, i.submitted.seq]), [['red-cube-2', '1.0', 2], ['owner-pack', '1.0', 3], ['red-wing', '2.0', 4]]);

// someone else's "new version" waits for votes, and becomes an item of its own
r = await send(stranger, evn('claim'), { name: 'Red Wing 3', updates: 'red-wing', nickname: 'Stranger', fileName: 'claim.evn' }, { ip: '192.0.2.88' });
assert.equal(r.body.submission.status, 'waiting');
const claim = r.body.submission;
for (const p of [p5, p6]) { await play(p, claim.id); r = await thumbs(p, claim.id, true); }
assert.equal(r.body.item.id, 'red-wing-3');   // 2 thumbs up now
assert.equal(sqlite.prepare(`SELECT nick FROM owners WHERE item = 'red-wing'`).get().nick, 'wing maker');

// a second key: the first signs the request, the new one signs the link
const laptop = await key();
const linkProof = async (from, to, signer) => b64u(await crypto.subtle.sign({ name: 'Ed25519' }, signer.k.privateKey, enc(`evedit-link\n${from.pub}\n${to.pub}`)));
r = await as(author, 'POST', '/v1/keys', { body: { key: laptop.pub, proof: await linkProof(author, laptop, author) } });
assert.equal(r.status, 401);
r = await as(author, 'POST', '/v1/keys', { body: { key: laptop.pub, proof: await linkProof(author, laptop, laptop) } });
assert.deepEqual(r.body, { nickname: 'Wing Maker', key: laptop.pub });
r = await as(laptop, 'GET', '/v1/submissions');
assert.equal(r.body.nickname, 'Wing Maker');
assert.ok(r.body.submissions.length >= 5);
r = await send(laptop, evn('red wing 3'), { name: 'Red Wing', version: '3.0', updates: 'red-wing', turnstile: undefined, fileName: 'redwing3.evn' }, { ip: '192.0.2.66' });
assert.equal(r.body.item.version, '3.0');
r = await as(stranger, 'POST', '/v1/keys', { ip: '192.0.2.88', body: { key: laptop.pub, proof: await linkProof(stranger, laptop, laptop) } });
assert.equal(r.status, 409);
console.log('versions and keys: pass');

// ---------- asking for a key ----------

const claimer = await key();
const ask = (who, over = {}, ip = '192.0.2.120') => as(who, 'POST', '/v1/key-requests', { ip, body: {
  nickname: 'Old Author', email: 'old.author@example.com', kind: 'claim', items: ['1891'],
  proof: 'My readme from 1999 names me, and the address in it is this one.', turnstile: 'ok', ...over } });
assert.match((await ask(claimer, { email: '' })).body.error, /e-mail/);
assert.match((await ask(claimer, { email: 'not an address' })).body.error, /e-mail/);
assert.match((await ask(claimer, { kind: 'please' })).body.error, /lost, claim or other/);
assert.match((await ask(claimer, { items: [] })).body.error, /which plug-ins/);
assert.equal((await ask(claimer, { turnstile: 'bot' })).status, 403);
r = await ask(claimer);
assert.equal(r.status, 201);
const req1 = r.body.request.id;
assert.equal(r.body.request.email, undefined);
assert.equal((await ask(claimer)).status, 409);
r = await as(claimer, 'GET', '/v1/key-requests');
assert.deepEqual(r.body.requests.map(q => [q.status, q.kind, q.items]), [['open', 'claim', ['1891']]]);
assert.equal(JSON.stringify(r.body).includes('@'), false);
// 3 a day per network
for (let i = 0; i < 2; i++) assert.equal((await ask(await key(), { nickname: 'Asker ' + i, kind: 'lost', items: [] }, '192.0.2.121')).status, 201);
const lastAsker = await key();
assert.equal((await ask(lastAsker, { nickname: 'Asker 2', kind: 'other', items: [] }, '192.0.2.121')).status, 201);
r = await ask(await key(), { nickname: 'Asker 3', kind: 'other', items: [] }, '192.0.2.121');
assert.equal(r.status, 429);

// the owner sees the address, and grants: the key gets the nickname and the plug-ins
r = await as(owner, 'GET', '/v1/owner/key-requests');
const seen1 = r.body.requests.find(q => q.id === req1);
assert.equal(seen1.email, 'old.author@example.com');
assert.equal(seen1.existing, null);
r = await as(owner, 'POST', `/v1/owner/key-requests/${req1}/grant`, { body: { note: 'Welcome back.' } });
assert.deepEqual(r.body, { request: req1, status: 'granted', nickname: 'Old Author', items: ['1891'] });
assert.equal(sqlite.prepare('SELECT email FROM key_requests WHERE id = ?').get(req1).email, null);
assert.equal((await as(owner, 'POST', `/v1/owner/key-requests/${req1}/grant`, { body: {} })).status, 409);
r = await as(claimer, 'GET', '/v1/key-requests');
assert.deepEqual([r.body.nickname, r.body.requests[0].status, r.body.requests[0].note], ['Old Author', 'granted', 'Welcome back.']);
// a new version of the claimed plug-in goes out at once under its archive id
r = await send(claimer, evn('1891 v2'), { name: 'Old Plug', version: '2.0', updates: '1891', nickname: 'Old Author', turnstile: undefined, fileName: 'old2.evn' }, { ip: '192.0.2.122' });
assert.equal(r.body.item.id, '1891');
assert.equal(r.body.item.path, `archive/evn/1891/${(await sha(evn('1891 v2'))).slice(0, 12)}/old2.evn`);

// decline: the address goes with it
r = await as(owner, 'GET', '/v1/owner/key-requests');
const req2 = r.body.requests.find(q => q.nickname === 'Asker 2').id;
r = await as(owner, 'POST', `/v1/owner/key-requests/${req2}/decline`, { body: { note: 'Write to me from the address in the readme.' } });
assert.equal(r.body.status, 'declined');
assert.equal(sqlite.prepare('SELECT email FROM key_requests WHERE id = ?').get(req2).email, null);
r = await as(lastAsker, 'GET', '/v1/key-requests');
assert.equal(r.body.requests[0].note, 'Write to me from the address in the readme.');

// an author's record: keys, plug-ins, address; the owner changes the address, and it's logged
r = await as(owner, 'GET', '/v1/owner/authors/' + encodeURIComponent('Old Author'));
assert.deepEqual([r.body.email, r.body.items, r.body.keys.length], ['old.author@example.com', ['1891'], 1]);
r = await as(owner, 'POST', '/v1/owner/authors/' + encodeURIComponent('old author') + '/email', { body: { email: 'new.address@example.com' } });
assert.deepEqual(r.body, { nickname: 'Old Author', email: 'new.address@example.com' });
assert.equal((await as(owner, 'POST', '/v1/owner/authors/Old%20Author/email', { body: { email: 'nope' } })).status, 400);
r = await as(owner, 'GET', '/v1/owner/authors/wing%20maker');
assert.deepEqual([r.body.nickname, r.body.email, r.body.keys.length, r.body.items], ['Wing Maker', null, 2, ['red-cube-2', 'red-wing']]);
// give an item to a nickname
r = await as(owner, 'POST', '/v1/owner/items/red-cube-2/owner', { body: { nickname: 'Old Author' } });
assert.equal(r.status, 200);
assert.equal(sqlite.prepare(`SELECT nick FROM owners WHERE item = 'red-cube-2'`).get().nick, 'old author');
console.log('key requests: pass');

// ---------- pulling and putting back ----------

r = await as(owner, 'POST', '/v1/owner/items/red-wing/pull', { body: {} });
assert.equal(r.status, 200);
addedR2 = JSON.parse(await (await FILES.get('archive/added.json')).text());
assert.equal(addedR2.items.some(i => i.id === 'red-wing'), false);
assert.equal((await rate('red-wing', 4, { ip: '192.0.2.51' })).status, 404);
r = await as(owner, 'POST', '/v1/owner/items/red-wing/restore', { body: {} });
addedR2 = JSON.parse(await (await FILES.get('archive/added.json')).text());
assert.equal(addedR2.items.find(i => i.id === 'red-wing').version, '3.0');
r = await as(owner, 'GET', '/v1/owner/items/red-wing');
assert.deepEqual(r.body.versions.map(v => v.version), ['1.0', '2.0', '3.0']);
r = await as(owner, 'POST', '/v1/owner/items/red-wing/restore', { body: { seq: r.body.versions[1].seq } });
addedR2 = JSON.parse(await (await FILES.get('archive/added.json')).text());
const back = addedR2.items.find(i => i.id === 'red-wing');
assert.equal(back.version, '2.0');
assert.equal(back.submitted.seq, Math.max(...addedR2.items.map(i => i.submitted.seq)));   // newest, so it wins over index.json
assert.equal((await as(owner, 'POST', '/v1/owner/items/no-such/pull', { body: {} })).status, 404);

// a lost key stops speaking for its author; the settings' owner key can't be removed here
r = await as(owner, 'POST', `/v1/owner/keys/${laptop.pub}/remove`, { body: {} });
assert.equal(r.status, 200);
assert.equal((await as(laptop, 'GET', '/v1/submissions')).body.nickname, null);
assert.equal((await as(owner, 'POST', `/v1/owner/keys/${owner.pub}/remove`, { body: {} })).status, 409);

// the log, private to the owner
r = await as(owner, 'GET', '/v1/owner/log');
const said = r.body.log.map(l => l.what);
for (const w of ['published without the votes', 'rejected', 'set the thumbs up needed', 'granted a key request', 'declined a key request',
  'changed an author’s address', 'gave an item', 'pulled', 'put back', 'removed a key']) assert.ok(said.includes(w), w);
assert.ok(r.body.log.every(l => l.who === 'Tagban'));
console.log('pulling and the log: pass');

// no IP address is stored anywhere, and no e-mail address is ever public
const tables = sqlite.prepare(`SELECT name FROM sqlite_master WHERE type = 'table'`).all().map(t => t.name);
const dump = JSON.stringify(tables.map(t => sqlite.prepare('SELECT * FROM ' + t).all()));
for (const ip of ['203.0.113.7', '198.51.100', '192.0.2.', '2001:db8', '10.9.0.']) assert.ok(!dump.includes(ip), ip);
assert.ok(!JSON.stringify(addedR2).includes('@'));
assert.ok(!JSON.stringify((await call('GET', '/v1/added.json')).body).includes('@'));
assert.equal(slug('Dësc Fixer', new Set()), 'd-sc-fixer');
assert.equal(slug('1984', new Set()), 'item-1984');

console.log('api.evedit.net: all tests pass');
