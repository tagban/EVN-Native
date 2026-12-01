// evedit.net submissions: anyone sends a plug-in; players try it in the launcher and vote; enough
// thumbs up publish it into the archive through added.json; the owner can override. See
// site/design/spec.md, "Submitting a plug-in".
//
// Everyone is an Ed25519 key. A signed request carries Evedit-Key (the public key, base64url),
// Evedit-Time (Unix seconds), Evedit-Nonce (16 or more random bytes, base64url) and
// Evedit-Signature (base64url) over these lines:
//   evedit-v1 / METHOD / path / time / nonce / SHA-256 of the body in hex
// For a file upload the body's SHA-256 is the one given when the submission was made; R2 refuses
// bytes that don't match.

import { Refusal, json, fromUs, requestNetwork, mac, sha256hex, unb64u, hex, now, archiveList } from './util.js';
import { inspect } from './inspect.js';
import { ID } from './ratings.js';

const MAX_FILE = 100 * 1024 * 1024;           // the most Cloudflare's free plan takes in one request
const MAX_JSON = 64 * 1024;
const PER_NETWORK_DAY = 5, PER_NICK_WAITING = 3, QUEUE_BYTES = 2 * 1024 ** 3, REQUESTS_PER_DAY = 3;
const SKEW = 300;                              // a signature is good for 5 minutes either way
const UPLOAD_WINDOW = 3600;                    // a submission's file must follow within an hour
const VOTER_AGE = 86400;                       // a key can vote once it's a day old
const HOLD_AT = 2;                             // thumbs down that hold a plug-in for the owner
export const GAMES = { 'EV Nova': 'evn', 'EV Override': 'evo', 'Escape Velocity': 'ev' };
const CATEGORIES = ['Plugins', 'Cheats', 'Guides', 'Misc'];
const NICK = /^[A-Za-z0-9._-](?:[A-Za-z0-9 ._-]{0,30}[A-Za-z0-9._-])$/;
const EMAIL = /^[^\s@<>()",;:]{1,64}@[A-Za-z0-9-]+(\.[A-Za-z0-9-]+)+$/;
const FILE_EXT = /\.(evn|evo|ev|rez|zip|hqx|bin)$/i;
const SHA = /^[0-9a-f]{64}$/;
const SUB = '([0-9a-f]{32})';
const ITEM = '([a-z0-9][a-z0-9-]{0,63})';
const EMPTY = 'e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855';
// still taking a place in the queue; ?n is the oldest an unfinished upload can be
const open = n => `(status IN ('waiting', 'held') OR (status = 'uploading' AND at >= ?${n}))`;

export async function submissions(request, env, ctx, url) {
  const p = url.pathname, m = request.method;
  let r;
  const go = (method, re) => m === method && (r = p.match(new RegExp('^' + re + '$')));
  if (go('GET', '/v1/added.json')) return added(request, env, ctx);
  // authors
  if (go('POST', '/v1/submissions')) return submit(request, env, url);
  if (go('GET', '/v1/submissions')) return mine(request, env, url);
  if (go('PUT', '/v1/submissions/' + SUB + '/file')) return upload(request, env, url, r[1]);
  if (go('DELETE', '/v1/submissions/' + SUB)) return withdraw(request, env, url, r[1]);
  if (go('POST', '/v1/keys')) return linkKey(request, env, url);
  if (go('POST', '/v1/key-requests')) return askForKey(request, env, url);
  if (go('GET', '/v1/key-requests')) return myRequests(request, env, url);
  // players, in the launcher
  if (go('GET', '/v1/pending')) return pending(request, env, url);
  if (go('GET', '/v1/pending/' + SUB + '/file')) return pendingFile(request, env, url, r[1]);
  if (go('POST', '/v1/pending/' + SUB + '/vote')) return vote(request, env, url, r[1]);
  // the owner
  if (p.startsWith('/v1/owner/')) return owner(request, env, url, p.slice('/v1/owner/'.length), m);
  return null;
}

// ---------- who's asking ----------

const ownerNickname = env => env.OWNER_NICK || 'Tagban';

// Checks the signature and answers who it is: {key, at (first seen), nick, nickname, owner}.
async function signed(request, env, url, bodyHash) {
  const h = n => request.headers.get(n) || '';
  const key = h('Evedit-Key'), time = Number(h('Evedit-Time')), sig = unb64u(h('Evedit-Signature'));
  const nonce = h('Evedit-Nonce'), pub = unb64u(key);
  if (!pub || pub.length !== 32 || !sig || sig.length !== 64 || !Number.isInteger(time) || !/^[A-Za-z0-9_-]{22,86}$/.test(nonce)) {
    throw new Refusal(401, 'sign the request');
  }
  if (Math.abs(now() - time) > SKEW) throw new Refusal(401, 'this computer’s clock is off; set it right and try again');
  const text = ['evedit-v1', request.method, url.pathname, String(time), nonce, bodyHash].join('\n');
  if (!(await verify(pub, sig, text))) throw new Refusal(401, 'the signature doesn’t match');
  const t = now();
  const fresh = await env.DB.prepare('INSERT INTO seen (sig, at) VALUES (?1, ?2) ON CONFLICT(sig) DO NOTHING RETURNING sig')
    .bind(await sha256hex(sig), t).first();
  if (!fresh) throw new Refusal(401, 'that request was already used');
  await env.DB.prepare('DELETE FROM seen WHERE at < ?1').bind(t - 2 * SKEW).run();
  await env.DB.prepare('INSERT INTO keys (key, nick, at) VALUES (?1, NULL, ?2) ON CONFLICT(key) DO NOTHING').bind(key, t).run();
  // the owner's first key comes from the service's settings, and always carries the owner's nickname
  const ownerNick = ownerNickname(env).toLowerCase();
  if (env.OWNER_KEY && key === env.OWNER_KEY) {
    await env.DB.batch([
      env.DB.prepare('INSERT INTO authors (nick, nickname, at) VALUES (?1, ?2, ?3) ON CONFLICT(nick) DO NOTHING').bind(ownerNick, ownerNickname(env), t),
      env.DB.prepare('UPDATE keys SET nick = ?2 WHERE key = ?1').bind(key, ownerNick),
    ]);
  }
  const row = await env.DB.prepare(
    'SELECT keys.at, keys.nick, authors.nickname FROM keys LEFT JOIN authors ON authors.nick = keys.nick WHERE keys.key = ?1').bind(key).first();
  return { key, at: row.at, nick: row.nick || null, nickname: row.nickname || null, owner: row.nick === ownerNick };
}

async function verify(pub, sig, text) {
  try {
    const k = await crypto.subtle.importKey('raw', pub, { name: 'Ed25519' }, false, ['verify']);
    return await crypto.subtle.verify({ name: 'Ed25519' }, k, sig, new TextEncoder().encode(text));
  } catch { return false; }
}

// Votes and waiting files are for the launcher. A web page always sends Origin.
function launcherOnly(request) {
  if (request.headers.get('Origin')) throw new Refusal(403, 'only the launcher can do that');
}

async function jsonBody(request) {
  if (!(request.headers.get('Content-Type') || '').startsWith('application/json')) throw new Refusal(415, 'send JSON');
  const buf = new Uint8Array(await request.arrayBuffer());
  if (buf.length > MAX_JSON) throw new Refusal(413, 'too long');
  let body;
  try { body = JSON.parse(new TextDecoder().decode(buf)); } catch { throw new Refusal(400, 'bad JSON'); }
  if (!body || typeof body !== 'object' || Array.isArray(body)) throw new Refusal(400, 'bad JSON');
  return { body, hash: await sha256hex(buf) };
}

async function daily(env, what, request, most, message) {
  const lim = await env.DB.prepare(
    `INSERT INTO daily (who, day, n) VALUES (?1, ?2, 1)
     ON CONFLICT(who) DO UPDATE SET n = CASE WHEN daily.day = excluded.day THEN daily.n + 1 ELSE 1 END, day = excluded.day
     RETURNING n`).bind(await mac(env, what + '\n' + requestNetwork(request)), Math.floor(now() / 86400)).first();
  if (lim && lim.n > most) throw new Refusal(429, message);
}

async function turnstile(env, token, request) {
  if (!env.TURNSTILE_SECRET) throw new Refusal(503, 'this isn’t open yet');
  if (typeof token !== 'string' || !token || token.length > 2048) throw new Refusal(400, 'the bot check is missing; reload the page');
  const form = new FormData();
  form.append('secret', env.TURNSTILE_SECRET);
  form.append('response', token);
  const ip = request.headers.get('CF-Connecting-IP');
  if (ip) form.append('remoteip', ip);
  const r = await fetch('https://challenges.cloudflare.com/turnstile/v0/siteverify', { method: 'POST', body: form });
  const out = await r.json().catch(() => ({}));
  if (!out.success) throw new Refusal(403, 'the bot check failed; reload the page and try again');
}

// ---------- what a submission says ----------

function clean(v, field, max, lines = false) {
  if (v === undefined || v === null) v = '';
  if (typeof v !== 'string') throw new Refusal(400, field + ' must be text');
  let s = v.normalize('NFC').replace(/\r\n?/g, '\n');
  s = lines ? s.replace(/[\u0000-\u0009\u000b-\u001f\u007f]/g, '').replace(/[ \t]+\n/g, '\n').replace(/\n{3,}/g, '\n\n')
    : s.replace(/[\u0000-\u001f\u007f]/g, ' ').replace(/\s+/g, ' ');
  s = s.trim();
  if (s.length > max) throw new Refusal(400, `${field} is too long: ${max} characters at most`);
  return s;
}

function fields(b) {
  const f = {
    name: clean(b.name, 'name', 80),
    version: clean(b.version, 'version', 20),
    game: clean(b.game, 'game', 60),
    category: b.category,
    description: clean(b.description, 'description', 2000, true),
    by: clean(b.by, 'by', 120),
    credits: [],
    updates: b.updates ? String(b.updates) : null,
  };
  if (!f.name) throw new Refusal(400, 'give it a name');
  if (!f.game) throw new Refusal(400, 'say which game it’s for');
  if (!CATEGORIES.includes(f.category)) throw new Refusal(400, 'the category is Plugins, Cheats, Guides or Misc');
  if (f.updates !== null && !ID.test(f.updates)) throw new Refusal(400, 'updates: that isn’t an archive item');
  if (b.credits !== undefined && b.credits !== null) {
    if (!Array.isArray(b.credits) || b.credits.length > 20) throw new Refusal(400, 'credits: up to 20');
    f.credits = b.credits.map(c => ({
      what: clean(c && c.what, 'credit', 120), from: clean(c && c.from, 'credit', 120), by: clean(c && c.by, 'credit', 120),
    })).filter(c => c.what || c.from || c.by);
  }
  return f;
}

function nickname(v) {
  const n = clean(v, 'nickname', 32);
  if (!NICK.test(n)) throw new Refusal(400, 'a nickname is 2 to 32 letters, digits, spaces, dots, dashes or underscores');
  return n;
}

async function votesNeeded(env) {
  const s = await env.DB.prepare(`SELECT value FROM settings WHERE name = 'votes_needed'`).first();
  return s ? +s.value : +(env.VOTES_NEEDED || 4);
}

async function tally(env, id) {
  const t = await env.DB.prepare('SELECT COALESCE(SUM(up), 0) AS up, COALESCE(SUM(1 - up), 0) AS down FROM votes WHERE submission = ?1').bind(id).first();
  return { up: t.up, down: t.down };
}

// What a submission looks like to its author, to players, and to the owner.
async function view(env, row, who = 'author') {
  const f = JSON.parse(row.fields);
  const v = {
    id: row.id, name: f.name, version: f.version, game: f.game, category: f.category,
    file: { name: row.file, size: row.size }, status: row.status,
  };
  if (row.status === 'uploading' && row.at < now() - UPLOAD_WINDOW) v.status = 'expired';
  if (row.reason) v.reason = row.reason;
  if (row.note) v.note = row.note;
  if (row.item) v.item = row.item;
  if (['waiting', 'held', 'published'].includes(row.status)) {
    v.votes = { ...(await tally(env, row.id)), needed: await votesNeeded(env) };
    const { results } = await env.DB.prepare('SELECT note FROM votes WHERE submission = ?1 AND up = 0 ORDER BY at').bind(row.id).all();
    v.notes = results.map(r => r.note);
  }
  if (who !== 'author') {
    Object.assign(v, { nickname: row.nickname, description: f.description, by: f.by, credits: f.credits,
      updates: f.updates, sha256: row.sha256, checks: row.checks ? JSON.parse(row.checks) : null });
  }
  return v;
}

async function getRow(env, id) {
  const row = await env.DB.prepare('SELECT * FROM submissions WHERE id = ?1').bind(id).first();
  if (!row) throw new Refusal(404, 'no such submission');
  return row;
}

const safe = name => name.replace(/[^A-Za-z0-9._-]/g, '_');
const pendingKey = (id, name) => `${id}/${safe(name)}`;

function rangeReader(bucket, key) {
  return async (offset, length) => {
    const o = await bucket.get(key, { range: { offset, length } });
    return new Uint8Array(await o.arrayBuffer());
  };
}

async function dropPending(env, id) {
  const l = await env.PENDING.list({ prefix: id + '/' });
  if (l.objects.length) await env.PENDING.delete(l.objects.map(o => o.key));
}

async function owns(env, nick, item) {
  return !!nick && !!item && !!(await env.DB.prepare('SELECT 1 AS y FROM owners WHERE item = ?1 AND nick = ?2').bind(item, nick).first());
}

// The owner's private log: every override, grant, and change to an address.
async function log(env, who, what, detail = '') {
  await env.DB.prepare('INSERT INTO log (at, who, what, detail) VALUES (?1, ?2, ?3, ?4)').bind(now(), who.nickname || who.key.slice(0, 8), what, detail).run();
}

// ---------- authors ----------

async function submit(request, env, url) {
  fromUs(request, env);
  const { body, hash } = await jsonBody(request);
  const me = await signed(request, env, url, hash);
  const f = fields(body);
  if (body.rights !== true) throw new Refusal(400, 'tick the box to say you may share it');
  const nick = nickname(body.nickname), lower = nick.toLowerCase();
  const file = body.file || {};
  const name = clean(file.name, 'file name', 120);
  if (!FILE_EXT.test(name)) throw new Refusal(415, 'send an .evn, .evo, .ev, .rez, .zip, .hqx or .bin file');
  if (!Number.isInteger(file.size) || file.size < 1) throw new Refusal(400, 'the file is empty');
  if (file.size > MAX_FILE) throw new Refusal(413, 'a file can be up to 100 MB');
  if (typeof file.sha256 !== 'string' || !SHA.test(file.sha256)) throw new Refusal(400, 'file.sha256 is 64 hex digits');
  const t = now();

  // the nickname: the first key to use one keeps it; the owner's is kept for the owner's keys
  if (me.nick && me.nick !== lower) throw new Refusal(409, `this key sends as ${me.nickname}`);
  if (!me.nick && (lower === ownerNickname(env).toLowerCase()
      || await env.DB.prepare('SELECT 1 AS y FROM authors WHERE nick = ?1').bind(lower).first())) {
    throw new Refusal(409, 'that nickname is taken');
  }
  if (!f.by) f.by = me.nickname || nick;

  // already in the archive, or already sent
  const hashes = await archiveList(env, 'sha256.txt');
  const there = hashes && hashes.find(l => l.startsWith(file.sha256 + ' '));
  if (there) throw new Refusal(409, 'it’s already in the archive', { item: there.split(' ')[1] });
  const dup = await env.DB.prepare(
    `SELECT status, item FROM submissions WHERE sha256 = ?1 AND (status = 'published' OR ${open(2)})`).bind(file.sha256, t - UPLOAD_WINDOW).first();
  if (dup) throw dup.status === 'published'
    ? new Refusal(409, 'it’s already in the archive', { item: dup.item })
    : new Refusal(409, 'it’s already waiting');

  // the bot check, unless this nickname has published before
  const known = me.owner || (me.nick && await env.DB.prepare('SELECT 1 AS y FROM owners WHERE nick = ?1 LIMIT 1').bind(me.nick).first());
  if (!known) await turnstile(env, body.turnstile, request);

  // limits
  if (!me.owner) await daily(env, 'submit', request, PER_NETWORK_DAY, 'that’s 5 today from this network; try again tomorrow');
  if (me.nick && !me.owner) {
    const n = await env.DB.prepare(`SELECT COUNT(*) AS n FROM submissions WHERE nick = ?1 AND ${open(2)}`).bind(me.nick, t - UPLOAD_WINDOW).first();
    if (n.n >= PER_NICK_WAITING) throw new Refusal(429, 'you have 3 waiting; send more once they’re published');
  }
  const queued = await env.DB.prepare(`SELECT COALESCE(SUM(size), 0) AS n FROM submissions WHERE ${open(1)}`).bind(t - UPLOAD_WINDOW).first();
  if (queued.n + file.size > QUEUE_BYTES) throw new Refusal(503, 'the queue is full; try again in a few days');

  const id = hex(crypto.getRandomValues(new Uint8Array(16)));
  const writes = [];
  if (!me.nick) {
    writes.push(env.DB.prepare('INSERT INTO authors (nick, nickname, at) VALUES (?1, ?2, ?3)').bind(lower, nick, t));
    writes.push(env.DB.prepare('UPDATE keys SET nick = ?2 WHERE key = ?1').bind(me.key, lower));
  }
  writes.push(env.DB.prepare(
    `INSERT INTO submissions (id, key, nick, nickname, status, fields, file, size, sha256, net, at)
     VALUES (?1, ?2, ?3, ?4, 'uploading', ?5, ?6, ?7, ?8, ?9, ?10)`).bind(id, me.key, lower, me.nickname || nick,
    JSON.stringify(f), name, file.size, file.sha256, await mac(env, 'vote\n' + id + '\n' + requestNetwork(request)), t));
  try { await env.DB.batch(writes); } catch { throw new Refusal(409, 'that nickname is taken'); }
  return json({ submission: await view(env, await getRow(env, id)), upload: `/v1/submissions/${id}/file` }, 201, request, env);
}

async function upload(request, env, url, id) {
  fromUs(request, env);
  const row = await getRow(env, id);
  const me = await signed(request, env, url, row.sha256);
  if (row.key !== me.key) throw new Refusal(403, 'not yours');
  if (row.status !== 'uploading' || row.at < now() - UPLOAD_WINDOW) throw new Refusal(409, 'this submission isn’t waiting for its file; send it again');
  if (Number(request.headers.get('Content-Length')) !== row.size) throw new Refusal(400, 'the file’s size doesn’t match');
  const where = pendingKey(id, row.file);
  const refuse = async reason => {
    await env.DB.prepare(`UPDATE submissions SET status = 'refused', reason = ?2, decided = ?3 WHERE id = ?1`).bind(id, reason, now()).run();
    return json({ submission: await view(env, await getRow(env, id)) }, 422, request, env);
  };
  try { await env.PENDING.put(where, request.body, { sha256: row.sha256 }); }
  catch { return refuse('The file’s SHA-256 doesn’t match what was sent. Send it again.'); }
  const res = await inspect(rangeReader(env.PENDING, where), row.size);
  if (!res.ok) { await env.PENDING.delete(where); return refuse(res.reason); }
  await env.DB.prepare(`UPDATE submissions SET status = 'waiting', checks = ?2 WHERE id = ?1`).bind(id, JSON.stringify(res)).run();

  // a new version of the author's own plug-in, and anything of the owner's, go out at once
  const { updates } = JSON.parse(row.fields);
  const theirs = await owns(env, row.nick, updates);
  if (theirs || me.owner) {
    const item = await publish(env, await getRow(env, id), { status: 'converted', itemId: theirs ? updates : undefined });
    return json({ submission: await view(env, await getRow(env, id)), item }, 200, request, env);
  }
  return json({ submission: await view(env, await getRow(env, id)) }, 200, request, env);
}

async function mine(request, env, url) {
  const me = await signed(request, env, url, EMPTY);
  const { results } = await env.DB.prepare('SELECT * FROM submissions WHERE key = ?1 OR nick = ?2 ORDER BY at DESC LIMIT 50')
    .bind(me.key, me.nick || '').all();
  const list = [];
  for (const r of results) list.push(await view(env, r));
  return json({ nickname: me.nickname, owner: me.owner, submissions: list }, 200, request, env);
}

async function withdraw(request, env, url, id) {
  fromUs(request, env);
  const row = await getRow(env, id);
  const me = await signed(request, env, url, EMPTY);
  if (row.key !== me.key && !(me.nick && row.nick === me.nick)) throw new Refusal(403, 'not yours');
  if (!['waiting', 'held', 'uploading'].includes(row.status)) throw new Refusal(409, 'it’s been decided already');
  await env.DB.prepare(`UPDATE submissions SET status = 'withdrawn', decided = ?2 WHERE id = ?1`).bind(id, now()).run();
  await dropPending(env, id);
  return json({ submission: await view(env, await getRow(env, id)) }, 200, request, env);
}

// Another key for the same nickname: the key that has it signs the request, and the new key signs
// "evedit-link / old key / new key", so nobody can attach a key they don't hold.
async function linkKey(request, env, url) {
  fromUs(request, env);
  const { body, hash } = await jsonBody(request);
  const me = await signed(request, env, url, hash);
  if (!me.nick) throw new Refusal(409, 'this key has no nickname yet');
  const nk = unb64u(body.key), proof = unb64u(body.proof);
  if (!nk || nk.length !== 32 || !proof || proof.length !== 64) throw new Refusal(400, 'send key and proof, base64url');
  if (!(await verify(nk, proof, `evedit-link\n${me.key}\n${body.key}`))) throw new Refusal(401, 'the new key’s proof doesn’t match');
  await env.DB.prepare('INSERT INTO keys (key, nick, at) VALUES (?1, NULL, ?2) ON CONFLICT(key) DO NOTHING').bind(body.key, now()).run();
  const other = await env.DB.prepare('SELECT nick FROM keys WHERE key = ?1').bind(body.key).first();
  if (other.nick && other.nick !== me.nick) throw new Refusal(409, 'that key already has a nickname');
  await env.DB.prepare('UPDATE keys SET nick = ?2 WHERE key = ?1').bind(body.key, me.nick).run();
  if (me.owner) await log(env, me, 'linked an owner key', body.key.slice(0, 8));
  return json({ nickname: me.nickname, key: body.key }, 200, request, env);
}

// Asking the owner for a key: a lost key, a new computer, or claiming plug-ins as their author.
// The e-mail address is kept only where the owner's tools read it, and only to check it's them.
async function askForKey(request, env, url) {
  fromUs(request, env);
  const { body, hash } = await jsonBody(request);
  const me = await signed(request, env, url, hash);
  const nick = nickname(body.nickname);
  const email = clean(body.email, 'e-mail', 254);
  if (!EMAIL.test(email)) throw new Refusal(400, 'give an e-mail address the owner can write to');
  const kind = body.kind;
  if (!['lost', 'claim', 'other'].includes(kind)) throw new Refusal(400, 'say what it’s for: lost, claim or other');
  if (body.items !== undefined && !Array.isArray(body.items)) throw new Refusal(400, 'items: archive ids');
  const items = (body.items || []).map(String);
  if (items.length > 50 || items.some(i => !ID.test(i))) throw new Refusal(400, 'items: up to 50 archive ids');
  if (kind === 'claim' && !items.length) throw new Refusal(400, 'say which plug-ins are yours');
  const proof = clean(body.proof, 'proof', 2000, true);
  await turnstile(env, body.turnstile, request);
  await daily(env, 'ask', request, REQUESTS_PER_DAY, 'that’s 3 requests today from this network; try again tomorrow');
  if (await env.DB.prepare(`SELECT 1 AS y FROM key_requests WHERE key = ?1 AND status = 'open'`).bind(me.key).first()) {
    throw new Refusal(409, 'this key has a request waiting already');
  }
  const id = hex(crypto.getRandomValues(new Uint8Array(16)));
  await env.DB.prepare(`INSERT INTO key_requests (id, key, nickname, email, kind, items, proof, status, at)
                        VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, 'open', ?8)`)
    .bind(id, me.key, nick, email, kind, JSON.stringify(items), proof, now()).run();
  return json({ request: { id, nickname: nick, kind, items, status: 'open' } }, 201, request, env);
}

// The answers to this key's requests. Never the address.
async function myRequests(request, env, url) {
  const me = await signed(request, env, url, EMPTY);
  const { results } = await env.DB.prepare('SELECT id, nickname, kind, items, status, note FROM key_requests WHERE key = ?1 ORDER BY at DESC LIMIT 20')
    .bind(me.key).all();
  return json({ nickname: me.nickname, requests: results.map(r => ({ ...r, items: JSON.parse(r.items) })) }, 200, request, env);
}

// ---------- players: "Review plug-ins not yet published" in the launcher ----------

// Everything waiting, plus anything held that this key voted on, so its vote can be changed.
async function pending(request, env, url) {
  launcherOnly(request);
  const me = await signed(request, env, url, EMPTY);
  const { results } = await env.DB.prepare(
    `SELECT * FROM submissions WHERE status = 'waiting' OR (status = 'held' AND id IN (SELECT submission FROM votes WHERE key = ?1)) ORDER BY at`)
    .bind(me.key).all();
  const items = [];
  for (const row of results) {
    const v = await view(env, row, 'player');
    const mv = await env.DB.prepare('SELECT up, note FROM votes WHERE submission = ?1 AND key = ?2').bind(row.id, me.key).first();
    v.mine = mv ? { up: !!mv.up, note: mv.note } : null;
    v.yours = row.key === me.key || (!!me.nick && row.nick === me.nick);
    v.fetched = !!(await env.DB.prepare('SELECT 1 AS y FROM fetched WHERE submission = ?1 AND key = ?2').bind(row.id, me.key).first());
    items.push(v);
  }
  const ready = me.at + VOTER_AGE;
  return json({ items, votes_from: ready > now() ? ready : null }, 200, request, env);
}

async function pendingFile(request, env, url, id) {
  launcherOnly(request);
  const me = await signed(request, env, url, EMPTY);
  const row = await getRow(env, id);
  const had = await env.DB.prepare('SELECT 1 AS y FROM fetched WHERE submission = ?1 AND key = ?2').bind(id, me.key).first();
  const obj = (row.status === 'waiting' || (row.status === 'held' && (had || me.owner))) && await env.PENDING.get(pendingKey(id, row.file));
  if (!obj) throw new Refusal(404, 'its file is gone');
  if (!had) await env.DB.prepare('INSERT INTO fetched (submission, key, at) VALUES (?1, ?2, ?3)').bind(id, me.key, now()).run();
  return new Response(obj.body, { headers: {
    'Content-Type': 'application/octet-stream', 'Content-Length': String(row.size), 'Cache-Control': 'no-store',
    'Content-Disposition': `attachment; filename*=UTF-8''${encodeURIComponent(row.file)}` } });
}

async function vote(request, env, url, id) {
  launcherOnly(request);
  const { body, hash } = await jsonBody(request);
  const me = await signed(request, env, url, hash);
  const row = await getRow(env, id);
  if (row.status !== 'waiting' && row.status !== 'held') throw new Refusal(409, 'it isn’t waiting');
  if (typeof body.up !== 'boolean') throw new Refusal(400, 'up is true or false');
  const note = clean(body.note, 'note', 500, true);
  if (!body.up && !note) throw new Refusal(400, 'say what’s wrong, for the author');
  if (me.key === row.key || (me.nick && me.nick === row.nick)) throw new Refusal(403, 'you can’t vote on your own');
  if (me.at > now() - VOTER_AGE) throw new Refusal(403, 'a new key can vote once it’s a day old');
  if (!(await env.DB.prepare('SELECT 1 AS y FROM fetched WHERE submission = ?1 AND key = ?2').bind(id, me.key).first())) {
    throw new Refusal(409, 'download it and try it first');
  }
  const net = await mac(env, 'vote\n' + id + '\n' + requestNetwork(request));
  if (net === row.net) throw new Refusal(403, 'it was sent from this network');
  try {
    await env.DB.prepare(`INSERT INTO votes (submission, key, net, up, note, at) VALUES (?1, ?2, ?3, ?4, ?5, ?6)
                          ON CONFLICT(submission, key) DO UPDATE SET up = excluded.up, note = excluded.note, at = excluded.at`)
      .bind(id, me.key, net, body.up ? 1 : 0, body.up ? null : note, now()).run();
  } catch { throw new Refusal(409, 'someone on this network has voted on it'); }
  return json(await settle(env, id), 200, request, env);
}

// After a vote: 2 thumbs down hold it, enough thumbs up (with fewer than 2 down) publish it.
async function settle(env, id) {
  const row = await getRow(env, id);
  const t = await tally(env, id), needed = await votesNeeded(env);
  let item = null;
  if (t.down >= HOLD_AT) {
    if (row.status === 'waiting') await env.DB.prepare(`UPDATE submissions SET status = 'held' WHERE id = ?1`).bind(id).run();
  } else if (t.up >= needed) {
    item = await publish(env, row, { status: 'tested' });
  } else if (row.status === 'held') {
    await env.DB.prepare(`UPDATE submissions SET status = 'waiting' WHERE id = ?1`).bind(id).run();
  }
  const after = await getRow(env, id);
  return { status: after.status, votes: { ...t, needed }, ...(item ? { item } : {}) };
}

// ---------- publishing ----------

// itemId: the item it's a new version of; otherwise a new item named from it.
async function publish(env, row, { status, itemId, fixes = {}, note } = {}) {
  const f = fields({ ...JSON.parse(row.fields), ...fixes });
  if (!f.by) f.by = row.nickname;
  const ids = (await archiveList(env, 'ids.txt')) || [];
  const { results: addedRows } = await env.DB.prepare('SELECT id FROM added').all();
  const taken = new Set([...ids, ...addedRows.map(r => r.id)]);
  if (itemId !== undefined && itemId !== null) {
    if (typeof itemId !== 'string' || !ID.test(itemId) || !taken.has(itemId)) throw new Refusal(400, 'item.id: no such item');
  } else itemId = slug(f.name, taken);

  const code = GAMES[f.game] || 'tc';
  const obj = await env.PENDING.get(pendingKey(row.id, row.file));
  if (!obj) throw new Error('a waiting file is missing: ' + row.id);
  const path = `archive/${code}/${itemId}/${row.sha256.slice(0, 12)}/${safe(row.file)}`;
  await env.FILES.put(path, obj.body, { sha256: row.sha256, httpMetadata: {
    contentType: 'application/octet-stream', cacheControl: 'public, max-age=31536000, immutable',
    contentDisposition: `attachment; filename*=UTF-8''${encodeURIComponent(row.file)}` } });
  // Published as sent. When it isn't ours already, the launcher converts it on install, and the
  // next release's batch tool adds ours.
  const item = {
    id: itemId, name: f.name, description: f.description, category: f.category, game: f.game, status,
    file: row.file, size: row.size, sha256: row.sha256, path,
    source: { file: row.file, size: row.size, sha256: row.sha256, kind: 'submitted' },
    author: f.by, submitted: { nickname: row.nickname },
  };
  if (f.version) item.version = f.version;
  if (f.credits.length) item.credits = f.credits;

  const t = now();
  for (let tries = 0; ; tries++) {
    const { seq } = await env.DB.prepare('SELECT COALESCE(MAX(seq), 0) + 1 AS seq FROM versions').first();
    item.submitted.seq = seq;
    const text = JSON.stringify(item);
    try {
      await env.DB.batch([
        env.DB.prepare(`INSERT INTO added (id, seq, item, pulled) VALUES (?1, ?2, ?3, 0)
                        ON CONFLICT(id) DO UPDATE SET seq = excluded.seq, item = excluded.item, pulled = 0`).bind(itemId, seq, text),
        env.DB.prepare('INSERT INTO versions (id, seq, submission, item) VALUES (?1, ?2, ?3, ?4)').bind(itemId, seq, row.id, text),
        env.DB.prepare('INSERT INTO owners (item, nick, at) VALUES (?1, ?2, ?3) ON CONFLICT(item) DO NOTHING').bind(itemId, row.nick, t),
        env.DB.prepare(`UPDATE submissions SET status = 'published', note = COALESCE(?2, note), item = ?3, decided = ?4 WHERE id = ?1`)
          .bind(row.id, note || null, itemId, t),
      ]);
      break;
    } catch (e) {
      if (tries >= 3) throw e;           // two went out at once with the same seq: take the next
    }
  }
  await dropPending(env, row.id);
  await writeAdded(env);
  return item;
}

async function added(request, env, ctx) {
  const cache = typeof caches !== 'undefined' ? caches.default : null;
  const hit = cache && await cache.match(request.url);
  if (hit) return hit;
  const res = new Response(await addedText(env), { headers: {
    'Content-Type': 'application/json; charset=utf-8', 'Cache-Control': 'public, max-age=60',
    'Access-Control-Allow-Origin': '*' } });
  if (cache) ctx.waitUntil(cache.put(request.url, res.clone()));
  return res;
}

async function addedText(env) {
  const { results } = await env.DB.prepare('SELECT item FROM added WHERE pulled = 0 ORDER BY seq').all();
  return JSON.stringify({ format: 1, items: results.map(r => JSON.parse(r.item)) });
}

// The R2 copy, for the launcher. Written only over the copy it read, so two publications at once
// can't leave out each other's item.
async function writeAdded(env) {
  for (let i = 0; i < 5; i++) {
    const cur = await env.FILES.head('archive/added.json');
    const opts = { httpMetadata: { contentType: 'application/json; charset=utf-8', cacheControl: 'no-cache' } };
    if (cur) opts.onlyIf = { etagMatches: cur.etag };
    if (await env.FILES.put('archive/added.json', await addedText(env), opts)) return;
  }
  throw new Error('archive/added.json kept changing');
}

// An item's id from its name, as for the archive's unnumbered items (spec: "An item's id").
export function slug(name, taken) {
  let s = name.toLowerCase().replace(/[^a-z0-9]+/g, '-').replace(/^-+|-+$/g, '').slice(0, 56).replace(/-+$/, '');
  if (!/[a-z]/.test(s)) s = 'item-' + (s || '1');
  let out = s;
  for (let n = 2; taken.has(out); n++) out = `${s}-${n}`;
  return out;
}

// ---------- the owner's tools, in the owner's launcher ----------

async function owner(request, env, url, rest, m) {
  let body = {}, hash = EMPTY;
  if (m === 'POST') ({ body, hash } = await jsonBody(request));
  const me = await signed(request, env, url, hash);
  if (!me.owner) throw new Refusal(403, 'only the owner can do that');
  let r;
  const go = (method, re) => m === method && (r = rest.match(new RegExp('^' + re + '$')));
  const ok = obj => json(obj, 200, request, env);
  const undecided = async id => {
    const row = await getRow(env, id);
    if (row.status !== 'waiting' && row.status !== 'held') throw new Refusal(409, 'it isn’t waiting');
    return row;
  };
  const noteOf = () => clean(body.note, 'note', 2000, true) || null;
  const nickOf = v => decodeURIComponent(v).toLowerCase();

  if (go('GET', 'queue')) {
    const { results } = await env.DB.prepare(`SELECT * FROM submissions WHERE status IN ('waiting', 'held') ORDER BY at`).all();
    const items = [];
    for (const row of results) {
      const v = await view(env, row, 'owner');
      const { results: votes } = await env.DB.prepare('SELECT key, up, note, at FROM votes WHERE submission = ?1 ORDER BY at').bind(row.id).all();
      v.all_votes = votes.map(x => ({ key: x.key.slice(0, 8), up: !!x.up, note: x.note, at: x.at }));
      items.push(v);
    }
    return ok({ items });
  }
  if (go('POST', 'submissions/' + SUB + '/publish')) {
    const row = await undecided(r[1]);
    const fixes = body.item && typeof body.item === 'object' ? body.item : {};
    const item = await publish(env, row, { status: body.status === 'tested' ? 'tested' : 'converted', itemId: fixes.id, fixes, note: noteOf() });
    await log(env, me, 'published without the votes', `${item.id} (${item.name})`);
    return ok({ item });
  }
  if (go('POST', 'submissions/' + SUB + '/reject')) {
    const row = await undecided(r[1]);
    const note = noteOf();
    if (!note) throw new Refusal(400, 'say why, for the author');
    await env.DB.prepare(`UPDATE submissions SET status = 'rejected', note = ?2, decided = ?3 WHERE id = ?1`).bind(row.id, note, now()).run();
    await dropPending(env, row.id);
    await log(env, me, 'rejected', JSON.parse(row.fields).name);
    return ok({ submission: await view(env, await getRow(env, row.id), 'owner') });
  }
  if (go('GET', 'items/' + ITEM)) {
    const a = await env.DB.prepare('SELECT seq, pulled FROM added WHERE id = ?1').bind(r[1]).first();
    const { results } = await env.DB.prepare('SELECT seq, submission, item FROM versions WHERE id = ?1 ORDER BY seq').bind(r[1]).all();
    const o = await env.DB.prepare('SELECT authors.nickname FROM owners JOIN authors ON authors.nick = owners.nick WHERE item = ?1').bind(r[1]).first();
    return ok({ id: r[1], current: a ? a.seq : null, pulled: a ? !!a.pulled : null, owner: o ? o.nickname : null,
      versions: results.map(v => { const it = JSON.parse(v.item); return { seq: v.seq, version: it.version || '', file: it.file, status: it.status }; }) });
  }
  if (go('POST', 'items/' + ITEM + '/pull')) {
    if (!(await env.DB.prepare('UPDATE added SET pulled = 1 WHERE id = ?1 RETURNING id').bind(r[1]).first())) throw new Refusal(404, 'no such published item');
    await writeAdded(env);
    await log(env, me, 'pulled', r[1]);
    return ok({ pulled: r[1] });
  }
  if (go('POST', 'items/' + ITEM + '/restore')) {
    // with no seq it's put back as it was; with one, that earlier version becomes the current one
    const id = r[1];
    if (body.seq === undefined) {
      if (!(await env.DB.prepare('UPDATE added SET pulled = 0 WHERE id = ?1 RETURNING id').bind(id).first())) throw new Refusal(404, 'no such item');
    } else {
      const v = await env.DB.prepare('SELECT item FROM versions WHERE id = ?1 AND seq = ?2').bind(id, body.seq).first();
      if (!v) throw new Refusal(404, 'no such version');
      const { seq } = await env.DB.prepare('SELECT COALESCE(MAX(seq), 0) + 1 AS seq FROM versions').first();
      const item = JSON.parse(v.item);
      item.submitted.seq = seq;
      const text = JSON.stringify(item);
      await env.DB.batch([
        env.DB.prepare('UPDATE added SET seq = ?2, item = ?3, pulled = 0 WHERE id = ?1').bind(id, seq, text),
        env.DB.prepare(`INSERT INTO versions (id, seq, submission, item) VALUES (?1, ?2, 'restored', ?3)`).bind(id, seq, text),
      ]);
    }
    await writeAdded(env);
    await log(env, me, 'put back', id + (body.seq !== undefined ? `, version ${body.seq}` : ''));
    return ok({ restored: id });
  }
  if (go('POST', 'items/' + ITEM + '/owner')) {
    const name = nickname(body.nickname);
    if (!(await env.DB.prepare('SELECT 1 AS y FROM authors WHERE nick = ?1').bind(name.toLowerCase()).first())) throw new Refusal(404, 'no such nickname');
    await env.DB.prepare('INSERT INTO owners (item, nick, at) VALUES (?1, ?2, ?3) ON CONFLICT(item) DO UPDATE SET nick = excluded.nick')
      .bind(r[1], name.toLowerCase(), now()).run();
    await log(env, me, 'gave an item', `${r[1]} to ${name}`);
    return ok({ item: r[1], nickname: name });
  }
  if (go('GET', 'key-requests')) {
    const { results } = await env.DB.prepare(`SELECT * FROM key_requests ORDER BY status = 'open' DESC, at DESC LIMIT 100`).all();
    const list = [];
    for (const q of results) {
      // what the service already knows of that nickname, to check the request against
      const a = await env.DB.prepare('SELECT nickname, email FROM authors WHERE nick = ?1').bind(q.nickname.toLowerCase()).first();
      list.push({ ...q, items: JSON.parse(q.items), existing: a ? { nickname: a.nickname, email: a.email || null } : null });
    }
    return ok({ requests: list });
  }
  if (go('POST', 'key-requests/' + SUB + '/(grant|decline)')) {
    const q = await env.DB.prepare('SELECT * FROM key_requests WHERE id = ?1').bind(r[1]).first();
    if (!q) throw new Refusal(404, 'no such request');
    if (q.status !== 'open') throw new Refusal(409, 'it’s been decided already');
    const t = now();
    if (r[2] === 'decline') {
      // the address was only for checking: it goes when the request is decided
      await env.DB.prepare(`UPDATE key_requests SET status = 'declined', note = ?2, email = NULL, decided = ?3 WHERE id = ?1`).bind(q.id, noteOf(), t).run();
      await log(env, me, 'declined a key request', q.nickname);
      return ok({ request: q.id, status: 'declined' });
    }
    const name = body.nickname ? nickname(body.nickname) : q.nickname, nick = name.toLowerCase();
    const k = await env.DB.prepare('SELECT nick FROM keys WHERE key = ?1').bind(q.key).first();
    if (k && k.nick && k.nick !== nick) throw new Refusal(409, 'that key already has another nickname');
    if (body.items !== undefined && !Array.isArray(body.items)) throw new Refusal(400, 'items: archive ids');
    const items = body.items ? body.items.map(String) : JSON.parse(q.items);
    if (items.some(i => !ID.test(i))) throw new Refusal(400, 'items: archive ids');
    await env.DB.batch([
      // the address joins the author's record, unless it has one already: the owner changes that by hand
      env.DB.prepare('INSERT INTO authors (nick, nickname, email, at) VALUES (?1, ?2, ?3, ?4) ON CONFLICT(nick) DO UPDATE SET email = COALESCE(authors.email, excluded.email)')
        .bind(nick, name, q.email, t),
      env.DB.prepare('INSERT INTO keys (key, nick, at) VALUES (?1, ?2, ?3) ON CONFLICT(key) DO UPDATE SET nick = excluded.nick').bind(q.key, nick, t),
      ...items.map(i => env.DB.prepare('INSERT INTO owners (item, nick, at) VALUES (?1, ?2, ?3) ON CONFLICT(item) DO UPDATE SET nick = excluded.nick').bind(i, nick, t)),
      env.DB.prepare(`UPDATE key_requests SET status = 'granted', note = ?2, email = NULL, decided = ?3 WHERE id = ?1`).bind(q.id, noteOf(), t),
    ]);
    await log(env, me, 'granted a key request', name + (items.length ? ': ' + items.join(', ') : ''));
    return ok({ request: q.id, status: 'granted', nickname: name, items });
  }
  if (go('GET', 'authors/([^/]+)')) {
    const nick = nickOf(r[1]);
    const a = await env.DB.prepare('SELECT nickname, email, at FROM authors WHERE nick = ?1').bind(nick).first();
    if (!a) throw new Refusal(404, 'no such nickname');
    const { results: keys } = await env.DB.prepare('SELECT key, at FROM keys WHERE nick = ?1 ORDER BY at').bind(nick).all();
    const { results: items } = await env.DB.prepare('SELECT item FROM owners WHERE nick = ?1 ORDER BY item').bind(nick).all();
    return ok({ nickname: a.nickname, email: a.email || null, keys, items: items.map(i => i.item) });
  }
  if (go('POST', 'authors/([^/]+)/email')) {
    const email = clean(body.email, 'e-mail', 254);
    if (email && !EMAIL.test(email)) throw new Refusal(400, 'that isn’t an e-mail address');
    const res = await env.DB.prepare('UPDATE authors SET email = ?2 WHERE nick = ?1 RETURNING nickname').bind(nickOf(r[1]), email || null).first();
    if (!res) throw new Refusal(404, 'no such nickname');
    await log(env, me, email ? 'changed an author’s address' : 'deleted an author’s address', res.nickname);
    return ok({ nickname: res.nickname, email: email || null });
  }
  if (go('POST', 'keys/([A-Za-z0-9_-]{43})/remove')) {
    // a lost or stolen key stops speaking for its author
    if (r[1] === env.OWNER_KEY) throw new Refusal(409, 'that’s the owner key in the service’s settings; change it there');
    if (!(await env.DB.prepare('UPDATE keys SET nick = NULL WHERE key = ?1 RETURNING key').bind(r[1]).first())) throw new Refusal(404, 'no such key');
    await log(env, me, 'removed a key', r[1].slice(0, 8));
    return ok({ removed: r[1] });
  }
  if (go('GET', 'settings')) return ok({ votes_needed: await votesNeeded(env) });
  if (go('POST', 'settings')) {
    const n = body.votes_needed;
    if (!Number.isInteger(n) || n < 1 || n > 20) throw new Refusal(400, 'votes_needed is 1 to 20');
    await env.DB.prepare(`INSERT INTO settings (name, value) VALUES ('votes_needed', ?1) ON CONFLICT(name) DO UPDATE SET value = excluded.value`)
      .bind(String(n)).run();
    await log(env, me, 'set the thumbs up needed', String(n));
    return ok({ votes_needed: n });
  }
  if (go('GET', 'log')) {
    const { results } = await env.DB.prepare('SELECT at, who, what, detail FROM log ORDER BY at DESC, rowid DESC LIMIT 200').all();
    return ok({ log: results });
  }
  throw new Refusal(404, 'not found');
}
