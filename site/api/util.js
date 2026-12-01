// Helpers shared by ratings.js and submissions.js.

// A refusal the caller should see: thrown anywhere, answered by worker.js as {error} with its status.
export class Refusal extends Error {
  constructor(status, message, extra) { super(message); this.status = status; this.extra = extra; }
}

export function origins(env) {
  return (env.ORIGINS || 'https://evedit.net').split(',').map(s => s.trim()).filter(Boolean);
}

export function cors(request, env, extra = {}) {
  const origin = request.headers.get('Origin');
  const h = { Vary: 'Origin', ...extra };
  if (origin && origins(env).includes(origin)) h['Access-Control-Allow-Origin'] = origin;
  return h;
}

export function json(obj, status, request, env, extra = {}) {
  return new Response(JSON.stringify(obj), { status, headers: cors(request, env, {
    'Content-Type': 'application/json; charset=utf-8', 'Cache-Control': 'no-store', ...extra }) });
}

// Browsers may change things only from our own pages. A browser always sends Origin on a
// cross-site POST, PUT or DELETE, and JSON forces a preflight. The launcher and EV Edit send none.
export function fromUs(request, env) {
  const origin = request.headers.get('Origin');
  if (origin && !origins(env).includes(origin)) throw new Refusal(403, 'origin');
}

// IPv4 as it is; IPv6 cut to its /64; IPv4-mapped IPv6 back to IPv4.
export function network(ip) {
  ip = ip.trim().toLowerCase();
  if (/^\d{1,3}(\.\d{1,3}){3}$/.test(ip)) return ip;
  if (!ip.includes(':')) return '';
  const mapped = ip.match(/^::ffff:(\d{1,3}(\.\d{1,3}){3})$/);
  if (mapped) return mapped[1];
  const [head, tail] = ip.split('::');
  const h = head ? head.split(':') : [], t = tail !== undefined && tail ? tail.split(':') : [];
  const groups = tail === undefined ? h : [...h, ...Array(8 - h.length - t.length).fill('0'), ...t];
  if (groups.length !== 8 || !groups.every(g => /^[0-9a-f]{1,4}$/.test(g))) return '';
  return groups.slice(0, 4).map(g => parseInt(g, 16).toString(16)).join(':') + '::/64';
}

export function requestNetwork(request) {
  const net = network(request.headers.get('CF-Connecting-IP') || '');
  if (!net) throw new Refusal(400, 'no address');
  return net;
}

// A keyed hash, so no address is ever stored (NETWORK_KEY is a secret only the service has).
let macKey = null;
export async function mac(env, text) {
  if (!env.NETWORK_KEY) throw new Error('NETWORK_KEY is not set');
  if (!macKey || macKey.secret !== env.NETWORK_KEY) {
    macKey = { secret: env.NETWORK_KEY, key: await crypto.subtle.importKey(
      'raw', new TextEncoder().encode(env.NETWORK_KEY), { name: 'HMAC', hash: 'SHA-256' }, false, ['sign']) };
  }
  return hex(await crypto.subtle.sign('HMAC', macKey.key, new TextEncoder().encode(text)));
}

export function hex(buf) {
  return [...new Uint8Array(buf)].map(b => b.toString(16).padStart(2, '0')).join('');
}

export async function sha256hex(bytes) {
  return hex(await crypto.subtle.digest('SHA-256', bytes));
}

export function b64u(bytes) {
  let s = '';
  for (const b of new Uint8Array(bytes)) s += String.fromCharCode(b);
  return btoa(s).replace(/\+/g, '-').replace(/\//g, '_').replace(/=+$/, '');
}

export function unb64u(str) {
  if (typeof str !== 'string' || !/^[A-Za-z0-9_-]*$/.test(str)) return null;
  const s = atob(str.replace(/-/g, '+').replace(/_/g, '/') + '==='.slice((str.length + 3) % 4));
  return Uint8Array.from(s, c => c.charCodeAt(0));
}

export const now = () => Math.floor(Date.now() / 1000);

// The archive's lists, written to R2 beside index.json by the uploader, re-read every 10 minutes:
// archive/ids.txt (every item's id) and archive/sha256.txt ("<sha256> <id>" for every file of
// ours and every original).
const lists = {};
export async function archiveList(env, name) {
  const l = lists[name];
  if (l && Date.now() - l.at < 600e3) return l.value;
  const obj = await env.FILES.get('archive/' + name);
  const value = obj ? (await obj.text()).split('\n').map(s => s.trim()).filter(Boolean) : null;
  lists[name] = { at: Date.now(), value };
  return value;
}
export function forgetLists() { for (const k of Object.keys(lists)) delete lists[k]; }
