// The launcher against a copy of site/api/dev.mjs, end to end, through its own `--invoke` requests:
// players review and vote, the owner uses every tool, keys are saved, used and linked, and the
// Archive reads index.json then added.json and installs (converting what isn't ours).
// sh launcher/tests/evedit/check.sh   (starts a copy of dev.mjs on :8797 and files.evedit.net's stand-in on :8798)
import { execFileSync } from 'node:child_process';
import { readFileSync, writeFileSync, mkdirSync, rmSync, existsSync, copyFileSync, readdirSync } from 'node:fs';
import { createHash } from 'node:crypto';
import { dirname, join } from 'node:path';

import { paths } from './paths.mjs';
const { S, BIN, GAME, ORIGINALS, PLUGINS, HERE } = paths();
const dev = JSON.parse(readFileSync(join(S, 'api/generated/api-dev-keys.json'), 'utf8'));
const API = dev.api, FILES = 'http://127.0.0.1:8798';

let fails = 0, passes = 0;
function check(what, ok, detail) {
  if (ok) { passes++; console.log('  ok   ' + what); }
  else { fails++; console.log('  FAIL ' + what + (detail !== undefined ? ' -- ' + JSON.stringify(detail).slice(0, 400) : '')); }
}
const step = t => console.log('\n' + t);

for (const d of ['keys', 'run']) rmSync(join(S, d), { recursive: true, force: true });
// the plug-ins it sends: real ones from the Ambrosia archive, one of each kind the launcher converts
mkdirSync(join(S, 'in'), { recursive: true });
for (const [from, to] of [['Cheats/1221_Fast_Start.zip', 'Fast Start.zip'], ['Cheats/1177_Alien_Creations.zip', 'Alien Creations.zip'], ['Cheats/1241_Illegal_Drugs_2', 'Illegal Drugs 2.bin'], ['Cheats/1231_Good_trading.zip', 'Good trading.zip']]) copyFileSync(join(ORIGINALS, from), join(S, 'in', to));
mkdirSync(join(S, 'keys'), { recursive: true });
const who = { owner: { ...dev.owner, ip: '10.0.0.50' } };
dev.players.forEach((p, i) => { who['p' + (i + 1)] = p; });
for (const [n, k] of Object.entries(who)) {
  writeFileSync(join(S, 'keys', n + '.json'), JSON.stringify({ format: 1, kind: 'evedit-key', public: k.public, private: k.private }));
  const data = join(S, 'run', n, 'data'), home = join(S, 'run', n, 'home');
  mkdirSync(join(home, 'EV Nova', 'Plugins'), { recursive: true });
  mkdirSync(data, { recursive: true });
  writeFileSync(join(data, 'config.json'), JSON.stringify({ game_dir: GAME, edition: 'EV Nova' }));
}
// player 2 already has the archive's Fast Start, so the waiting one overlaps it
copyFileSync(join(PLUGINS, 'Cheats/1221_Fast_Start.evn'), join(S, 'run/p2/home/EV Nova/Plugins/Fast Start.evn'));

function L(n, cmd, args = {}) {
  const k = who[n];
  const env = { ...process.env, EV_LAUNCHER_DATA: join(S, 'run', n, 'data'), EVN_HOME: join(S, 'run', n, 'home'), EVEDIT_API: API,
    EVEDIT_KEY: join(S, 'keys', n + '.json'), EVEDIT_DEV_IP: k.ip, EVEDIT_FILES: FILES, EVEDIT_SITE: FILES };
  try {
    return JSON.parse(execFileSync(BIN, ['--invoke', cmd, JSON.stringify(args)], { env, encoding: 'utf8' }));
  } catch (e) {
    try { return JSON.parse(e.stdout); } catch { return { error: 'crashed: ' + e.stderr }; }
  }
}
function author(keyArg, nick, ip, file, name, game, category, updates) {
  const out = execFileSync('node', [join(HERE, 'author.mjs'), API, keyArg, nick, ip, file, name, game, category, ...(updates ? [updates] : [])], { encoding: 'utf8' });
  return JSON.parse(out);
}
const owner = (method, path, body) => L('owner', 'call', { method, path, body });
const find = (list, id) => (list.items || []).find(i => i.id === id);

step('Authors send plug-ins (as the site does)');
const A = author('new:' + join(S, 'keys/ann.json'), 'Ann', '10.0.0.9', join(S, 'in/Fast Start.zip'), 'Fast Start', 'EV Nova', 'Cheats');
const C = author(join(S, 'keys/ann.json'), 'Ann', '10.0.0.9', join(S, 'in/Illegal Drugs 2.bin'), 'Illegal Drugs 2', 'EV Nova', 'Cheats');
const B = author(join(S, 'keys/p1.json'), 'Pilot One', '10.0.0.1', join(S, 'in/Alien Creations.zip'), 'Alien Creations', 'EV Nova', 'Plugins');
check('three waiting', [A, B, C].every(x => x.status === 'waiting'), [A, B, C]);

step('Who the keys are');
const ow = L('owner', 'whoami');
check('the owner key answers owner: true, nickname Tagban', ow.owner === true && ow.nickname === 'Tagban', ow);
const w1 = L('p1', 'whoami');
check('player 1 is Pilot One, not the owner', w1.owner === false && w1.nickname === 'Pilot One', w1);
const ki = L('p2', 'key_info');
check('key_info shows the public key and where it is', ki.public === who.p2.public && ki.file.endsWith('p2.json') && ki.review === false, ki);
check('the review option starts off; turning it on is kept', L('p2', 'set_review', { on: true }).review === true && L('p2', 'key_info').review === true);

step('Waiting plug-ins, for a player');
let pend = L('p2', 'pending');
check('player 2 sees all three, with thumbs 0 of 4', pend.items?.length === 3 && pend.items.every(i => i.votes.up === 0 && i.votes.needed === 4), pend);
check('a day-old key may vote now (votes_from null)', pend.votes_from === null, pend.votes_from);
check('nothing fetched yet', pend.items.every(i => i.fetched === false && i.local.fetched === false));
const p1pend = L('p1', 'pending');
check('player 1 sees their own as "yours"', find(p1pend, B.id)?.yours === true && find(p1pend, A.id)?.yours === false);

step('Voting before trying, and on your own');
let r = L('p2', 'vote', { id: A.id, up: true });
check('a vote before the download is refused', /download it/i.test(r.error || ''), r);
r = L('p1', 'pending_fetch', { submission: find(p1pend, B.id) });
r = L('p1', 'vote', { id: B.id, up: true });
check('a vote on your own is refused', /own/i.test(r.error || ''), r);

step('Trying a waiting plug-in (Mac forks in a zip)');
const fa = L('p2', 'pending_fetch', { submission: find(pend, A.id) });
check('fetched and made into an .evn from its Mac resource forks', fa.evn === 'converted.evn' && fa.report?.from === 'mac-resource-fork' && fa.report.via.includes('appledouble'), fa);
check('it says what it changes in the game', fa.report?.changes && Object.keys(fa.report.changes.replaced).length + Object.keys(fa.report.changes.added).length > 0, fa.report?.changes);
check('it says it overlaps the archive\'s Fast Start already here', fa.report?.overlaps?.[0]?.plugin === 'Fast Start.evn' && fa.report.overlaps[0].count === fa.report.total, fa.report?.overlaps);
const tr = L('p2', 'pending_try', { id: A.id, on: true });
const plugs = L('p2', 'plugins');
check('trying it puts it in the Plugins folder, chosen', tr.length === 1 && plugs.plugins.some(p => p.name === 'Fast Start (waiting).evn' && p.on), plugs);
const rep = L('p2', 'pending_report', { id: A.id });
check('the saved report is compared again, leaving out its own copy', rep.report.overlaps.every(o => o.plugin !== 'Fast Start (waiting).evn'), rep.report.overlaps);
pend = L('p2', 'pending');
check('the list now says fetched, converted and tried', find(pend, A.id).fetched && find(pend, A.id).local.converted && find(pend, A.id).local.tried?.file === 'Fast Start (waiting).evn', find(pend, A.id));

step('A vote, a note, a change of mind');
r = L('p2', 'vote', { id: A.id, up: false, note: '' });
check('a thumbs down needs a note', /what's wrong/i.test(r.error || ''), r);
r = L('p2', 'vote', { id: A.id, up: false, note: 'The escape pod is free.' });
check('thumbs down with a note', r.status === 'waiting' && r.votes.down === 1, r);
check('the note shows, and the player\'s own vote', find(L('p2', 'pending'), A.id).notes.includes('The escape pod is free.') && find(L('p2', 'pending'), A.id).mine.up === false);
r = L('p2', 'vote', { id: A.id, up: true });
check('changed to a thumbs up', r.votes.up === 1 && r.votes.down === 0, r);

step('Four thumbs up publish it');
for (const n of ['p1', 'p3', 'p4']) {
  const s = find(L(n, 'pending'), A.id);
  L(n, 'pending_fetch', { submission: s });
  r = L(n, 'vote', { id: A.id, up: true });
}
check('published as tested at the fourth', r.status === 'published' && r.item?.status === 'tested' && r.item.id === 'fast-start', r);
check('it leaves the waiting list', !find(L('p3', 'pending'), A.id));

step('Two thumbs down hold one');
for (const n of ['p1', 'p2']) {
  L(n, 'pending_fetch', { submission: find(L(n, 'pending'), C.id) });
  r = L(n, 'vote', { id: C.id, up: false, note: `Crashes for ${n}.` });
}
check('held at two downs', r.status === 'held', r);
check('player 3, who didn\'t vote, no longer sees it', !find(L('p3', 'pending'), C.id));
check('player 2, who did, still sees it, to change the vote', find(L('p2', 'pending'), C.id)?.status === 'held');

step('The owner: the queue');
let q = owner('GET', '/v1/owner/queue');
const qc = (q.items || []).find(i => i.id === C.id);
check('the queue has the held one with every vote and note', qc?.status === 'held' && qc.all_votes.length === 2 && qc.all_votes.every(v => !v.up && /Crashes/.test(v.note)), qc);
const fo = L('owner', 'pending_fetch', { submission: qc });
check('the owner can download a held one (MacBinary, made into an .evn)', fo.report?.from === 'mac-resource-fork' && fo.report.via.includes('macbinary'), fo);
r = owner('POST', `/v1/owner/submissions/${C.id}/publish`, { item: { name: 'Illegal Drugs II' }, note: 'Fine on my Mac.' });
check('publish without the votes, with a fix to its name', r.item?.name === 'Illegal Drugs II' && r.item.status === 'converted', r);
r = owner('POST', `/v1/owner/submissions/${B.id}/reject`, {});
check('a reject needs a note', /say why/i.test(r.error || ''), r);
r = owner('POST', `/v1/owner/submissions/${B.id}/reject`, { note: 'Ships without descriptions.' });
check('rejected with a note', r.submission?.status === 'rejected', r);
const mine = L('p1', 'whoami').submissions.find(s => s.id === B.id);
check('the author sees the rejection and its note', mine?.status === 'rejected' && mine.note === 'Ships without descriptions.', mine);

step('The owner: published items');
const itemC = r = owner('GET', '/v1/owner/items/illegal-drugs-ii');
check('an item: versions, whose it is', r.owner === 'Ann' && r.versions.length === 1 && r.pulled === false, r);
r = owner('POST', '/v1/owner/items/illegal-drugs-ii/pull');
check('pulled', r.pulled === 'illegal-drugs-ii');
const added1 = JSON.parse(execFileSync('curl', ['-s', API + '/v1/added.json'], { encoding: 'utf8' }));
check('it leaves added.json', !added1.items.some(i => i.id === 'illegal-drugs-ii') && added1.items.some(i => i.id === 'fast-start'), added1.items.map(i => i.id));
r = owner('POST', '/v1/owner/items/illegal-drugs-ii/restore', {});
check('put back as it was', r.restored === 'illegal-drugs-ii' && owner('GET', '/v1/owner/items/illegal-drugs-ii').pulled === false);
const v2 = author(join(S, 'keys/ann.json'), 'Ann', '10.0.0.9', join(S, 'in/Good trading.zip'), 'Illegal Drugs II', 'EV Nova', 'Cheats', 'illegal-drugs-ii');
check('the author\'s new version of their own goes out at once', v2.status === 'published', v2);
let it = owner('GET', '/v1/owner/items/illegal-drugs-ii');
check('the item has two versions now', it.versions.length === 2 && it.current === it.versions[1].seq, it);
r = owner('POST', '/v1/owner/items/illegal-drugs-ii/restore', { seq: it.versions[0].seq });
it = owner('GET', '/v1/owner/items/illegal-drugs-ii');
check('an earlier version put back becomes the current one', r.restored && it.versions.length === 3 && it.current === it.versions[2].seq, it);
r = owner('POST', '/v1/owner/items/illegal-drugs-ii/owner', { nickname: 'Pilot One' });
check('given to another nickname', r.nickname === 'Pilot One' && owner('GET', '/v1/owner/items/illegal-drugs-ii').owner === 'Pilot One', r);

step('The owner: key requests');
const kim = JSON.parse(execFileSync('node', [join(HERE, 'author.mjs'), API, 'new:' + join(S, 'keys/kim.json'), 'Kim', '10.0.0.10', 'key-request', 'kim@example.com', 'claim', 'fast-start'], { encoding: 'utf8' }));
const lee = JSON.parse(execFileSync('node', [join(HERE, 'author.mjs'), API, 'new:' + join(S, 'keys/lee.json'), 'Lee', '10.0.0.11', 'key-request', 'lee@example.com', 'lost', ''], { encoding: 'utf8' }));
let kr = owner('GET', '/v1/owner/key-requests');
const krKim = kr.requests?.find(x => x.id === kim.request.id);
check('requests listed with their private e-mail', krKim?.email === 'kim@example.com' && krKim.items[0] === 'fast-start' && krKim.status === 'open', kr);
r = owner('POST', `/v1/owner/key-requests/${kim.request.id}/grant`, { note: 'Readme checks out.' });
check('granted: the key gets the nickname and the plug-in', r.status === 'granted' && r.nickname === 'Kim' && r.items[0] === 'fast-start', r);
r = owner('POST', `/v1/owner/key-requests/${lee.request.id}/decline`, { note: 'Nothing to check it against.' });
check('declined with a note', r.status === 'declined', r);

step('The owner: authors');
let au = owner('GET', '/v1/owner/authors/Kim');
check('author lookup: keys, plug-ins, the address from the request', au.email === 'kim@example.com' && au.keys.length === 1 && au.items.includes('fast-start'), au);
r = owner('POST', '/v1/owner/authors/Kim/email', { email: 'kim@new.example.com' });
check('address changed', r.email === 'kim@new.example.com', r);
r = owner('POST', '/v1/owner/authors/Kim/email', { email: '' });
check('address deleted', r.email === null && owner('GET', '/v1/owner/authors/Kim').email === null, r);
r = owner('POST', `/v1/owner/keys/${au.keys[0].key}/remove`, {});
check('a key removed', r.removed === au.keys[0].key && owner('GET', '/v1/owner/authors/Kim').keys.length === 0, r);
r = owner('POST', `/v1/owner/keys/${who.owner.public}/remove`, {});
check('the OWNER_KEY can\'t be removed from the launcher', /owner key/i.test(r.error || ''), r);

step('The owner: settings and log');
check('votes_needed is 4', owner('GET', '/v1/owner/settings').votes_needed === 4);
r = owner('POST', '/v1/owner/settings', { votes_needed: 3 });
check('set to 3', r.votes_needed === 3 && owner('GET', '/v1/owner/settings').votes_needed === 3);
check('players see 3 needed', L('p3', 'pending').items.every(i => i.votes.needed === 3));
const lg = owner('GET', '/v1/owner/log');
const whats = lg.log.map(l => l.what);
check('the log has every override', ['published without the votes', 'rejected', 'pulled', 'put back', 'gave an item', 'granted a key request', 'declined a key request', 'changed an author’s address', 'deleted an author’s address', 'removed a key', 'set the thumbs up needed'].every(w => whats.includes(w)), whats);
const pl = L('p1', 'call', { method: 'GET', path: '/v1/owner/queue' });
check('a player\'s key is refused the owner\'s tools', /only the owner/i.test(pl.error || ''), pl);

step('The key: save, link, use');
const saved = join(S, 'run/p3/saved-key.json');
L('p3', 'key_save', { path: saved });
const sk = JSON.parse(readFileSync(saved, 'utf8'));
check('saved as evedit-key.json, the site\'s format', sk.kind === 'evedit-key' && sk.public === who.p3.public && sk.private === who.p3.private, sk);
// a second owner key: made by "the site" (author.mjs makes keys as the browser does), linked from the launcher
execFileSync('node', ['-e', `
  const { webcrypto: c } = require('node:crypto'); const b = x => Buffer.from(x).toString('base64url');
  c.subtle.generateKey({ name: 'Ed25519' }, true, ['sign']).then(async k => require('fs').writeFileSync(process.argv[1],
    JSON.stringify({ format: 1, kind: 'evedit-key', nickname: null, public: b(await c.subtle.exportKey('raw', k.publicKey)), private: b(await c.subtle.exportKey('pkcs8', k.privateKey)) })));
`, join(S, 'keys/owner2.json')]);
r = L('owner', 'key_link', { path: join(S, 'keys/owner2.json') });
check('another key linked to the owner\'s nickname (POST /v1/keys)', r.nickname === 'Tagban', r);
who.owner2 = { ...JSON.parse(readFileSync(join(S, 'keys/owner2.json'), 'utf8')), ip: '10.0.0.51' };
for (const d of ['data', 'home']) mkdirSync(join(S, 'run/owner2', d), { recursive: true });
const w2 = L('owner2', 'whoami');
check('the linked key is the owner\'s too', w2.owner === true && w2.nickname === 'Tagban', w2);
check('it can use the owner\'s tools', Array.isArray(L('owner2', 'call', { method: 'GET', path: '/v1/owner/log' }).log));
r = L('p4', 'key_link', { path: join(S, 'keys/lee.json') });
check('linking two keys with no nickname says why not', /neither key/i.test(r.error || ''), r);
// player 4 uses a brand-new key: too new to vote
copyFileSync(join(S, 'keys/p4.json'), join(S, 'keys/p4-old.json'));
execFileSync('node', ['-e', `
  const { webcrypto: c } = require('node:crypto'); const b = x => Buffer.from(x).toString('base64url');
  c.subtle.generateKey({ name: 'Ed25519' }, true, ['sign']).then(async k => require('fs').writeFileSync(process.argv[1],
    JSON.stringify({ format: 1, kind: 'evedit-key', public: b(await c.subtle.exportKey('raw', k.publicKey)), private: b(await c.subtle.exportKey('pkcs8', k.privateKey)) })));
`, join(S, 'run/p4/new-key.json')]);
r = L('p4', 'key_use', { path: join(S, 'run/p4/new-key.json') });
const newPub = JSON.parse(readFileSync(join(S, 'run/p4/new-key.json'), 'utf8')).public;
check('a saved key used instead; the old one kept beside it', r.public === newPub && existsSync(join(S, 'keys', `evedit-key-${who.p4.public.slice(0, 8)}.json`)), r);
const D = author(join(S, 'keys/ann.json'), 'Ann', '10.0.0.9', join(S, 'in/Alien Creations.zip'), 'Alien Creations', 'EV Nova', 'Plugins');
const p4p = L('p4', 'pending');
check('a new key is told when it may vote', typeof p4p.votes_from === 'number' && p4p.votes_from > p4p.now, p4p.votes_from);
L('p4', 'pending_fetch', { submission: find(p4p, D.id) });
r = L('p4', 'vote', { id: D.id, up: true });
check('and its vote is refused until then', /day old/i.test(r.error || ''), r);

step('The Archive: index.json, then added.json; installs convert what isn\'t ours');
const F = join(S, 'files');
rmSync(join(F, 'archive'), { recursive: true, force: true });
const full = JSON.parse(readFileSync(join(PLUGINS, 'index.json'), 'utf8'));
const pick = full.items.filter(i => ['1177', '1221'].includes(i.id));
const index = { format: 1, game: 'EV Nova', added_through: 0, items: pick };
mkdirSync(join(F, 'archive'), { recursive: true });
writeFileSync(join(F, 'archive/index.json'), JSON.stringify(index));
for (const i of pick) {
  mkdirSync(join(F, dirname(i.path)), { recursive: true });
  copyFileSync(join(PLUGINS, i.category, i.file), join(F, i.path));
}
// the published files, as the service put them on R2 (dev.mjs keeps them in memory)
const added = JSON.parse(execFileSync('curl', ['-s', API + '/v1/added.json'], { encoding: 'utf8' }));
const bySha = {};
for (const f of readdirSync(join(S, 'in'))) bySha[createHash('sha256').update(readFileSync(join(S, 'in', f))).digest('hex')] = join(S, 'in', f);
for (const i of added.items) {
  if (!bySha[i.sha256]) continue;
  mkdirSync(join(F, dirname(i.path)), { recursive: true });
  copyFileSync(bySha[i.sha256], join(F, i.path));
}
const ar = L('p3', 'archive', { refresh: true });
const ids = (ar.items || []).map(i => i.id);
check('index.json\'s items, then the added ones in the order published', ids.join(',') === ['1177', '1221', ...added.items.map(i => i.id)].join(','), { ids, notes: ar.notes });
check('each item names the edition it goes into: the current one, for EV Nova plug-ins', ar.current === 'EV Nova' && ar.items.length && ar.items.every(i => i.edition === 'EV Nova'), { current: ar.current, editions: ar.items.map(i => i.edition) });
{
  // a player on EV Override sees them as EV Nova's (they go into EV Nova's plug-ins, not Override's)
  const cfg = join(S, 'run/p4/data/config.json');
  writeFileSync(cfg, JSON.stringify({ game_dir: GAME, edition: 'EV Override' }));
  const o = L('p4', 'archive', {});
  check('on another edition, they\'re still EV Nova\'s', o.current === 'EV Override' && o.items.length && o.items.every(i => i.edition === 'EV Nova'), { current: o.current, editions: o.items?.map(i => i.edition) });
  writeFileSync(cfg, JSON.stringify({ game_dir: GAME, edition: 'EV Nova' }));
}
check('added items are marked, with who sent them', ar.items.find(i => i.id === 'fast-start')?.added === true && ar.items.find(i => i.id === 'fast-start').submitted.nickname === 'Ann');
r = L('p3', 'archive_install', { id: '1221' });
check('an .evn of ours installs as it is, chosen', r.file === 'Fast Start.evn' && r.converted === false && L('p3', 'plugins').plugins.some(p => p.name === 'Fast Start.evn' && p.on), r);
r = L('p3', 'archive_install', { id: 'fast-start' });
check('an added .zip of Mac forks is converted on install', r.converted === true && r.report.from === 'mac-resource-fork' && /\.evn$/.test(r.file), r);
const inst = join(S, 'run/p3/home/EV Nova/Plugins', r.file);
check('what\'s installed is an .evn with plugin.json', existsSync(inst) && readFileSync(inst).subarray(0, 2).toString() === 'PK');
r = L('p3', 'archive_install', { id: 'illegal-drugs-ii' });
check('an added MacBinary is converted on install', r.converted === true && r.report?.via.includes('macbinary'), r);
const ar2 = L('p3', 'archive', {});
check('installed ones are marked', ar2.items.filter(i => i.installed).length === 3, ar2.items.map(i => [i.id, i.installed]));
r = L('p3', 'archive_remove', { id: 'fast-start' });
check('removed again', r.removed === 'fast-start' && !L('p3', 'plugins').plugins.some(p => p.name === 'Fast Start 2.evn'));
// a newer added version of a released item wins over it
const index2 = { ...index, added_through: 0, items: [...pick, { ...added.items.find(i => i.id === 'fast-start'), submitted: { nickname: 'Ann', seq: 0 }, name: 'Old Fast Start' }] };
writeFileSync(join(F, 'archive/index.json'), JSON.stringify(index2));
const ar3 = L('p3', 'archive', { refresh: true });
check('when both have an item, the added one with a later seq wins', ar3.items.filter(i => i.id === 'fast-start').length === 1 && ar3.items.find(i => i.id === 'fast-start').name === 'Fast Start', ar3.items.map(i => i.name));

step('Forgetting a tried plug-in');
r = L('p2', 'pending_forget', { id: A.id });
check('taken out of the Plugins folder', !L('p2', 'plugins').plugins.some(p => p.name === 'Fast Start (waiting).evn'), L('p2', 'plugins'));

console.log(`\n${passes} passed, ${fails} failed`);
process.exit(fails ? 1 : 0);
