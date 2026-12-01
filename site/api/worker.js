// api.evedit.net: the site's one piece of server code, a Cloudflare Worker with a D1 database.
// It needs nothing from DreamHost, like the downloads on R2.
//
//   ratings.js      players rate items, with no accounts (spec: "Ratings")
//   submissions.js  anyone sends a plug-in; players vote on it in the launcher; the owner's tools
//                   (spec: "Submitting a plug-in")
//
// Bindings (wrangler.toml): DB (D1), FILES (the public bucket behind files.evedit.net), PENDING
// (the private bucket for files waiting for votes). Secrets: NETWORK_KEY (keys the hashes that
// stand in for addresses) and TURNSTILE_SECRET. Settings: ORIGINS (the web origins allowed to
// change things) and OWNER_KEY (the owner's first key, from their launcher).

import { Refusal, json, origins } from './util.js';
import { ratings } from './ratings.js';
import { submissions } from './submissions.js';
export { network } from './util.js';

export default {
  async fetch(request, env, ctx) {
    try {
      return await route(request, env, ctx);
    } catch (e) {
      if (e instanceof Refusal) return json({ error: e.message, ...(e.extra || {}) }, e.status, request, env);
      console.error(e && e.stack || e);
      return json({ error: 'server' }, 500, request, env);
    }
  },
};

async function route(request, env, ctx) {
  const url = new URL(request.url);
  if (request.method === 'OPTIONS') {
    const origin = request.headers.get('Origin');
    if (!origin || !origins(env).includes(origin)) return new Response(null, { status: 403 });
    return new Response(null, { status: 204, headers: {
      Vary: 'Origin', 'Access-Control-Allow-Origin': origin,
      'Access-Control-Allow-Methods': 'GET, POST, PUT, DELETE',
      'Access-Control-Allow-Headers': 'Content-Type, Evedit-Key, Evedit-Time, Evedit-Nonce, Evedit-Signature',
      'Access-Control-Max-Age': '86400' } });
  }
  const res = url.pathname.startsWith('/v1/rating') ? await ratings(request, env, ctx, url)
    : await submissions(request, env, ctx, url);
  return res || json({ error: 'not found' }, 404, request, env);
}
