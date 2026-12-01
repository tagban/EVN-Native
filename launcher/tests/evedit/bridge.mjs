// The launcher's window in a browser, on the launcher's real code: serves launcher/ui with a
// stand-in for Tauri whose invoke("evedit", ...) runs the launcher binary's --invoke as a chosen
// key (?as=p3 or ?as=owner), with that key's data and home folders from run.mjs.
// node launcher/tests/evedit/bridge.mjs   (after check.sh or ui-setup.mjs) then open http://127.0.0.1:8799/?as=p3
import { createServer } from 'node:http';
import { readFileSync, existsSync, mkdirSync, writeFileSync } from 'node:fs';
import { execFile } from 'node:child_process';
import { dirname, join, extname } from 'node:path';

import { paths } from './paths.mjs';
const { S, BIN, GAME, UI } = paths();
const dev = JSON.parse(readFileSync(join(S, 'api/generated/api-dev-keys.json'), 'utf8'));
const ips = { owner: '10.0.0.50' };
dev.players.forEach((p, i) => { ips['p' + (i + 1)] = p.ip; });

const STUB = `
window.__TAURI__ = {
  core: { invoke: async (cmd, args) => {
    const r = await fetch('/invoke' + location.search, { method: 'POST', body: JSON.stringify({ cmd, args }) });
    const out = await r.json();
    if (out.error !== undefined) throw out.error;
    return out.ok;
  } },
  event: { listen: async () => () => {} },
  dialog: {
    open: async () => window.__nextPath || null,
    save: async () => window.__nextPath || null,
    message: async (t) => { (window.__said = window.__said || []).push(t); console.log('message:', t); },
    ask: async (t) => { (window.__asked = window.__asked || []).push(t); return window.__answer !== false; },
  },
};
`;

function run(who, req, args) {
  const env = { ...process.env, EV_LAUNCHER_DATA: join(S, 'run', who, 'data'), EVN_HOME: join(S, 'run', who, 'home'), EVEDIT_API: dev.api,
    EVEDIT_KEY: join(S, 'keys', who + '.json'), EVEDIT_DEV_IP: ips[who] || '10.0.0.77', EVEDIT_FILES: 'http://127.0.0.1:8798', EVEDIT_SITE: 'http://127.0.0.1:8798' };
  mkdirSync(join(S, 'run', who, 'data'), { recursive: true });
  mkdirSync(join(S, 'run', who, 'home', 'EV Nova', 'Plugins'), { recursive: true });
  const cfg = join(S, 'run', who, 'data', 'config.json');
  if (!existsSync(cfg)) writeFileSync(cfg, JSON.stringify({ game_dir: GAME, edition: 'EV Nova' }));
  return new Promise((res) => execFile(BIN, ['--invoke', req, JSON.stringify(args || {})], { env }, (err, stdout) => {
    try { res(JSON.parse(stdout)); } catch { res({ error: 'crashed: ' + String(err) }); }
  }));
}

async function handle(who, cmd, args) {
  if (cmd === 'evedit') {
    const v = await run(who, args.cmd, args.args);
    return v && v.error !== undefined && Object.keys(v).length === 1 ? { error: v.error } : { ok: v };
  }
  if (cmd === 'state') {
    const p = await run(who, 'plugins', {});
    return { ok: { version: '0.1.0', home: join(S, 'run', who, 'home'), data: '', game: { dir: GAME, ok: true, error: '', name: 'EV Nova CE', label: 'ce-r4', downloaded: false },
      made: true, outdated: false, compiler: { ok: true, name: 'clang' }, ce_size: 0,
      editions: [{ name: 'EV Nova', about: 'Matt Burch and ATMOS, 2002', installed: true, tc: null, size: 0 }], edition: 'EV Nova',
      plugins: p.plugins, task: null, running: false, display: { window: true, zoom: 1 } } };
  }
  if (cmd === 'set_plugin') {
    const v = await run(who, 'set_plugin', args);
    return v.error !== undefined ? { error: v.error } : { ok: null };
  }
  if (cmd === 'play') return { error: 'Playing is the real launcher\'s (this is the window in a browser).' };
  return { ok: null };
}

const TYPES = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css', '.png': 'image/png' };
createServer(async (req, res) => {
  const url = new URL(req.url, 'http://x');
  const who = url.searchParams.get('as') || 'p3';
  if (req.method === 'POST' && url.pathname === '/invoke') {
    let body = '';
    for await (const c of req) body += c;
    const { cmd, args } = JSON.parse(body);
    const out = await handle(who, cmd, args || {});
    res.writeHead(200, { 'Content-Type': 'application/json' });
    return res.end(JSON.stringify(out));
  }
  const path = url.pathname === '/' ? '/index.html' : url.pathname;
  const file = join(UI, path);
  if (!file.startsWith(UI) || !existsSync(file)) { res.writeHead(404); return res.end(); }
  let data = readFileSync(file);
  if (path === '/index.html') data = Buffer.from(String(data).replace('<script src="main.js">', `<script>${STUB}</script><script src="main.js">`));
  res.writeHead(200, { 'Content-Type': TYPES[extname(file)] || 'application/octet-stream', 'Cache-Control': 'no-store' });
  res.end(data);
}).listen(8799, '127.0.0.1', () => console.log('window on http://127.0.0.1:8799/?as=p3'));
