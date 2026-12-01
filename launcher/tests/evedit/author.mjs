// Sends plug-ins as authors would from the site (the launcher doesn't send): signed, as keys.js does.
// node author.mjs <api> <keyfile|new:out.json> <nickname> <ip> <file> <name> <game> <category> [updates]
import { readFileSync, writeFileSync } from 'node:fs';
import { createHash, webcrypto as crypto } from 'node:crypto';
const [api, keyArg, nickname, ip, file, name, game, category, updates] = process.argv.slice(2);
const b64u = b => Buffer.from(b).toString('base64url');
let pub, priv;
if (keyArg.startsWith('new:')) {
  const k = await crypto.subtle.generateKey({ name: 'Ed25519' }, true, ['sign', 'verify']);
  pub = b64u(await crypto.subtle.exportKey('raw', k.publicKey)); priv = k.privateKey;
  writeFileSync(keyArg.slice(4), JSON.stringify({ format: 1, kind: 'evedit-key', nickname, public: pub, private: b64u(await crypto.subtle.exportKey('pkcs8', priv)) }, null, 2));
} else {
  const k = JSON.parse(readFileSync(keyArg, 'utf8'));
  pub = k.public; priv = await crypto.subtle.importKey('pkcs8', Buffer.from(k.private, 'base64url'), { name: 'Ed25519' }, false, ['sign']);
}
async function req(method, path, body, rawHash) {
  const hash = rawHash || createHash('sha256').update(body || '').digest('hex');
  const time = Math.floor(Date.now() / 1000), nonce = b64u(crypto.getRandomValues(new Uint8Array(16)));
  const sig = b64u(await crypto.subtle.sign({ name: 'Ed25519' }, priv, new TextEncoder().encode(['evedit-v1', method, path, time, nonce, hash].join('\n'))));
  const headers = { 'Evedit-Key': pub, 'Evedit-Time': String(time), 'Evedit-Nonce': nonce, 'Evedit-Signature': sig, 'X-Dev-IP': ip };
  if (!rawHash && body) headers['Content-Type'] = 'application/json';
  const r = await fetch(api + path, { method, headers, body });
  const out = await r.json().catch(() => ({}));
  if (!r.ok) { console.error(method, path, r.status, JSON.stringify(out)); process.exit(1); }
  return out;
}
if (file === 'key-request') {
  // node author.mjs <api> <key> <nickname> <ip> key-request <email> <kind> <items,...>
  const out = await req('POST', '/v1/key-requests', JSON.stringify({ nickname, email: name, kind: game, items: category ? category.split(',') : [], proof: 'my readme names me', turnstile: 'dev' }));
  console.log(JSON.stringify(out));
  process.exit(0);
}
const bytes = readFileSync(file);
const sha256 = createHash('sha256').update(bytes).digest('hex');
const base = file.split('/').pop();
const s = await req('POST', '/v1/submissions', JSON.stringify({ name, version: '1.0', game, category, description: `${name}, sent for testing the launcher.`, nickname, by: '',
  credits: [{ what: 'graphics', from: 'EV Nova', by: 'ATMOS' }], updates: updates || null, rights: true, turnstile: 'dev', file: { name: base, size: bytes.length, sha256 } }));
const up = await req('PUT', s.upload, bytes, sha256);
console.log(JSON.stringify({ id: s.submission.id, status: up.submission.status, reason: up.submission.reason || null, file: base, sha256, size: bytes.length }));
