// The API on this computer, for trying the site's pages against the real Worker code:
//   node site/api/dev.mjs [port]                      (default 8787)
// then open http://127.0.0.1:8765/site/design/mockup/submit.html?api=http://127.0.0.1:8787
// Everything lives in memory and is gone when it stops. The bot check always passes. It writes an
// owner key and four player keys (old enough to vote) to generated/api-dev-keys.json, so a script,
// or a launcher being built, can vote and use the owner's tools. Everything here comes from one
// address, so a request may name a pretend one in X-Dev-IP (each player key has its own).
import { createServer } from 'node:http';
import { writeFileSync, mkdirSync } from 'node:fs';
import worker from './worker.js';
import { database, Bucket } from './local.mjs';

const port = +(process.argv[2] || 8787);
const { DB } = database();
const FILES = new Bucket(), PENDING = new Bucket();
await FILES.put('archive/ids.txt', '1891\n2024\n1183\n1171\n1908\n1590\n1584\n1445\n1567\n1471\n1402\n1441\n2202\n2244\n3216\n1558\nred-cube\n');
await FILES.put('archive/sha256.txt', '');

const b64u = b => Buffer.from(b).toString('base64url');
async function makeKey() {
  const k = await crypto.subtle.generateKey({ name: 'Ed25519' }, true, ['sign', 'verify']);
  return { public: b64u(await crypto.subtle.exportKey('raw', k.publicKey)), private: b64u(await crypto.subtle.exportKey('pkcs8', k.privateKey)) };
}
const owner = await makeKey(), players = [];
for (let i = 1; i <= 4; i++) players.push({ ...(await makeKey()), ip: `10.0.0.${i}` });
const env = {
  DB, FILES, PENDING, NETWORK_KEY: 'dev', TURNSTILE_SECRET: 'dev', OWNER_KEY: owner.public,
  ORIGINS: `http://127.0.0.1:8765,http://localhost:8765`,
};
for (const p of players) await DB.prepare('INSERT INTO keys (key, nick, at) VALUES (?1, NULL, ?2)').bind(p.public, 0).run();
const real = globalThis.fetch;
globalThis.fetch = (url, init) => String(url).startsWith('https://challenges.cloudflare.com/')
  ? Promise.resolve(Response.json({ success: true })) : real(url, init);

mkdirSync(new URL('../../generated/', import.meta.url), { recursive: true });
writeFileSync(new URL('../../generated/api-dev-keys.json', import.meta.url),
  JSON.stringify({ api: `http://127.0.0.1:${port}`, owner, players }, null, 2));

createServer(async (req, res) => {
  const chunks = [];
  for await (const c of req) chunks.push(c);
  const body = chunks.length ? Buffer.concat(chunks) : undefined;
  const headers = new Headers();
  for (const [k, v] of Object.entries(req.headers)) if (typeof v === 'string') headers.set(k, v);
  headers.set('CF-Connecting-IP', headers.get('X-Dev-IP') || req.socket.remoteAddress.replace(/^::ffff:/, ''));
  const r = await worker.fetch(new Request(`http://${req.headers.host}${req.url}`, {
    method: req.method, headers, body: req.method === 'GET' || req.method === 'HEAD' ? undefined : body, duplex: 'half' }),
    env, { waitUntil() {} });
  res.writeHead(r.status, Object.fromEntries(r.headers));
  res.end(Buffer.from(await r.arrayBuffer()));
  console.log(req.method, req.url, r.status);
}).listen(port, '127.0.0.1', () => console.log(`api on http://127.0.0.1:${port}; keys in generated/api-dev-keys.json`));
