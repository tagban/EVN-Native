// This browser's evedit.net key, and signed requests to api.evedit.net (spec: "Keys and nicknames").
// For submit.html and key.html, after site.js. The key is Ed25519, kept in IndexedDB (database
// 'evedit', store 'keys', record 'author') as {pub, priv: CryptoKey, nickname}. A signed request is
// Ed25519 over "evedit-v1 / METHOD / path / time / nonce / SHA-256 of the body", as
// site/api/submissions.js checks it.
const $ = id => document.getElementById(id);
const enc = s => new TextEncoder().encode(s);
const hexOf = b => [...new Uint8Array(b)].map(x => x.toString(16).padStart(2, '0')).join('');
const b64u = b => btoa(String.fromCharCode(...new Uint8Array(b))).replace(/\+/g, '-').replace(/\//g, '_').replace(/=+$/, '');
const unb64u = s => Uint8Array.from(atob(s.replace(/-/g, '+').replace(/_/g, '/') + '==='.slice((s.length + 3) % 4)), c => c.charCodeAt(0));
const esc = s => String(s).replace(/[&<>"]/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c]));
const cap = s => s.charAt(0).toUpperCase() + s.slice(1);
const EMPTY = 'e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855';
const NICK = /^[A-Za-z0-9._-](?:[A-Za-z0-9 ._-]{0,30}[A-Za-z0-9._-])$/;
const ID = /^[a-z0-9][a-z0-9-]{0,63}$/;

/* ---------- the key ---------- */
let KEY = null;
const keyWatchers = [];
const watchKey = fn => keyWatchers.push(fn);
function store(mode, fn) {
  return new Promise((ok, no) => {
    const open = indexedDB.open('evedit', 1);
    open.onupgradeneeded = () => open.result.createObjectStore('keys');
    open.onerror = () => no(open.error);
    open.onsuccess = () => {
      const tx = open.result.transaction('keys', mode), r = fn(tx.objectStore('keys'));
      tx.oncomplete = () => ok(r && r.result); tx.onerror = () => no(tx.error);
    };
  });
}
async function loadKey() {
  try { KEY = await store('readonly', s => s.get('author')) || null; } catch (e) { KEY = null; }
  keyWatchers.forEach(fn => fn());
}
async function saveKeyRecord() {
  try { await store('readwrite', s => s.put(KEY, 'author')); } catch (e) {}
  keyWatchers.forEach(fn => fn());
}
async function makeKey(nickname = null) {
  let k;
  try { k = await crypto.subtle.generateKey({ name: 'Ed25519' }, true, ['sign', 'verify']); }
  catch (e) { throw new Error('This browser can’t make a key. Use a current Firefox, Chrome, Edge or Safari.'); }
  KEY = { pub: b64u(await crypto.subtle.exportKey('raw', k.publicKey)), priv: k.privateKey, nickname };
  await saveKeyRecord();
}
async function setNickname(n) { if (KEY && n && KEY.nickname !== n) { KEY.nickname = n; await saveKeyRecord(); } }
// evedit-key.json: the same file EV Edit loads, so both send as one author.
async function saveKeyFile() {
  const file = { format: 1, kind: 'evedit-key', nickname: KEY.nickname || null, public: KEY.pub,
    private: b64u(await crypto.subtle.exportKey('pkcs8', KEY.priv)),
    note: 'Your evedit.net key. Anyone with this file can send plug-ins as you: keep it private.' };
  const a = document.createElement('a');
  a.href = URL.createObjectURL(new Blob([JSON.stringify(file, null, 2)], { type: 'application/json' }));
  a.download = 'evedit-key.json'; a.click(); setTimeout(() => URL.revokeObjectURL(a.href), 1000);
}
// Answers false when the person keeps this browser's key instead; throws when it isn't a key file.
async function useKeyFile(f) {
  let k, priv;
  try {
    k = JSON.parse(await f.text());
    if (k.kind !== 'evedit-key') throw 0;
    priv = await crypto.subtle.importKey('pkcs8', unb64u(k.private), { name: 'Ed25519' }, true, ['sign']);
    if ((await crypto.subtle.exportKey('jwk', priv)).x !== k.public) throw 0;
  } catch (e) { throw new Error('That isn’t an evedit.net key file.'); }
  if (KEY && KEY.pub !== k.public && !confirm('Replace this browser’s key with the saved one? Save this browser’s key first if you still need it.')) return false;
  KEY = { pub: k.public, priv, nickname: k.nickname || null };
  await saveKeyRecord();
  return true;
}

/* ---------- signed requests ---------- */
async function signed(method, path, { json, sha256 } = {}) {
  const body = json ? JSON.stringify(json) : undefined;
  const hash = json ? hexOf(await crypto.subtle.digest('SHA-256', enc(body))) : sha256 || EMPTY;
  const time = Math.floor(Date.now() / 1000), nonce = b64u(crypto.getRandomValues(new Uint8Array(16)));
  const sig = await crypto.subtle.sign({ name: 'Ed25519' }, KEY.priv, enc(['evedit-v1', method, path, time, nonce, hash].join('\n')));
  const headers = { 'Evedit-Key': KEY.pub, 'Evedit-Time': String(time), 'Evedit-Nonce': nonce, 'Evedit-Signature': b64u(sig) };
  if (json) headers['Content-Type'] = 'application/json';
  return { headers, body };
}
async function api(method, path, opts) {
  const { headers, body } = await signed(method, path, opts);
  let r;
  try { r = await fetch(API.base + path, { method, headers, body }); }
  catch (e) { throw new Error('evedit.net’s service didn’t answer. Try again in a while.'); }
  const out = await r.json().catch(() => ({}));
  if (!r.ok) throw Object.assign(new Error(out.error ? cap(out.error) + '.' : 'Something went wrong (' + r.status + ').'), { out, status: r.status });
  return out;
}

/* ---------- the bot check: Cloudflare Turnstile ---------- */
// Fills `el` and answers {token(), reset()}. On this computer, site/api/dev.mjs passes any token.
function botCheck(el) {
  let token = API.live && !API.turnstile ? 'dev' : null;
  if (API.live && API.turnstile) {
    el.className = 'bot real'; el.textContent = '';
    window.onTurnstile = () => turnstile.render(el, { sitekey: API.turnstile, theme: 'dark',
      callback: t => { token = t; }, 'expired-callback': () => { token = null; } });
    const s = document.createElement('script');
    s.src = 'https://challenges.cloudflare.com/turnstile/v0/api.js?onload=onTurnstile&render=explicit';
    s.async = true; document.head.append(s);
  }
  return {
    token: () => token,
    reset() { if (window.turnstile && API.turnstile) { turnstile.reset(el); token = null; } },
  };
}

function say(kind, html) { const s = $('said'); s.hidden = !html; s.className = 'said ' + (kind || ''); s.innerHTML = html || ''; }
