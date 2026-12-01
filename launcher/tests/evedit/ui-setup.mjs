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


// A starting point for looking at the window: three waiting, some thumbs, a note, a key request.
const A = author('new:' + join(S, 'keys/ann.json'), 'Ann', '10.0.0.9', join(S, 'in/Fast Start.zip'), 'Fast Start', 'EV Nova', 'Cheats');
const C = author(join(S, 'keys/ann.json'), 'Ann', '10.0.0.9', join(S, 'in/Illegal Drugs 2.bin'), 'Illegal Drugs 2', 'EV Nova', 'Cheats');
const B = author(join(S, 'keys/p1.json'), 'Pilot One', '10.0.0.1', join(S, 'in/Alien Creations.zip'), 'Alien Creations', 'EV Nova', 'Plugins');
for (const n of ['p1', 'p2']) { L(n, 'pending_fetch', { submission: find(L(n, 'pending'), A.id) }); console.log(n, 'A', JSON.stringify(L(n, 'vote', { id: A.id, up: true }))); }
L('p2', 'pending_fetch', { submission: find(L('p2', 'pending'), C.id) });
console.log('p2 C', JSON.stringify(L('p2', 'vote', { id: C.id, up: false, note: 'It gives you drugs for free at Earth.' })));
for (const n of ['p1', 'p3', 'owner']) L(n, 'set_review', { on: true });
execFileSync('node', [join(HERE, 'author.mjs'), API, 'new:' + join(S, 'keys/kim.json'), 'Kim', '10.0.0.10', 'key-request', 'kim@example.com', 'claim', 'fast-start'], { encoding: 'utf8' });
console.log('ready', A.id, B.id, C.id);
