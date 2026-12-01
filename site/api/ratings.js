// evedit.net ratings: one rating per item per network, with no accounts. See site/design/spec.md,
// "Ratings".
//
//   GET  /v1/ratings.json        every rated item: {format, updated, items: {id: {average, count}}}
//   GET  /v1/rating/<id>         {item, average, count, mine}: mine is this network's stars, or null
//   POST /v1/rating/<id>         body {"stars": 1-5} rates or changes it, {"stars": 0} takes it back;
//                                answers as GET does
//
// A network is the IPv4 address, or an IPv6 address's first 64 bits (one home gets a whole /64).
// No address is stored: each rating is keyed by HMAC-SHA256(NETWORK_KEY, item + network), so the
// keys can't be turned back into addresses without the secret, and one network's ratings of
// different items can't be linked.

import { Refusal, json, fromUs, requestNetwork, mac, archiveList, now } from './util.js';

const LIMIT_PER_HOUR = 60;
export const ID = /^[a-z0-9][a-z0-9-]{0,63}$/;

export async function ratings(request, env, ctx, url) {
  if (url.pathname === '/v1/ratings.json' && request.method === 'GET') return all(request, env, ctx);
  const m = url.pathname.match(/^\/v1\/rating\/([^/]+)$/);
  if (!m) return null;
  const item = decodeURIComponent(m[1]);
  if (!ID.test(item) || !(await known(item, env))) throw new Refusal(404, 'no such item');
  const net = requestNetwork(request);
  const voter = await mac(env, 'rate\n' + item + '\n' + net);

  if (request.method === 'GET') return json(await one(env, item, voter), 200, request, env);
  if (request.method !== 'POST') throw new Refusal(405, 'method');
  fromUs(request, env);
  if (!(request.headers.get('Content-Type') || '').startsWith('application/json')) throw new Refusal(415, 'send JSON');
  let body;
  try { body = await request.json(); } catch { throw new Refusal(400, 'bad JSON'); }
  const stars = body && body.stars;
  if (!Number.isInteger(stars) || stars < 0 || stars > 5) throw new Refusal(400, 'stars is 0 to 5');

  const t = now();
  const who = await mac(env, 'limit\n' + net);
  const lim = await env.DB.prepare(
    `INSERT INTO limits (who, hour, n) VALUES (?1, ?2, 1)
     ON CONFLICT(who) DO UPDATE SET n = CASE WHEN limits.hour = excluded.hour THEN limits.n + 1 ELSE 1 END,
                                    hour = excluded.hour
     RETURNING n`).bind(who, Math.floor(t / 3600)).first();
  if (lim && lim.n > LIMIT_PER_HOUR) throw new Refusal(429, 'too many ratings this hour');

  const write = stars === 0
    ? env.DB.prepare('DELETE FROM ratings WHERE item = ?1 AND voter = ?2').bind(item, voter)
    : env.DB.prepare(
      `INSERT INTO ratings (item, voter, stars, at) VALUES (?1, ?2, ?3, ?4)
       ON CONFLICT(item, voter) DO UPDATE SET stars = excluded.stars, at = excluded.at`).bind(item, voter, stars, t);
  await env.DB.batch([
    write,
    env.DB.prepare('DELETE FROM totals WHERE item = ?1').bind(item),
    env.DB.prepare(
      `INSERT INTO totals (item, sum, count)
       SELECT item, SUM(stars), COUNT(*) FROM ratings WHERE item = ?1 GROUP BY item`).bind(item),
  ]);
  return json(await one(env, item, voter), 200, request, env);
}

async function one(env, item, voter) {
  const t = await env.DB.prepare('SELECT sum, count FROM totals WHERE item = ?1').bind(item).first();
  const mine = await env.DB.prepare('SELECT stars FROM ratings WHERE item = ?1 AND voter = ?2').bind(item, voter).first();
  return { item, average: t ? round(t.sum / t.count) : null, count: t ? t.count : 0, mine: mine ? mine.stars : null };
}

async function all(request, env, ctx) {
  const cache = typeof caches !== 'undefined' ? caches.default : null;
  const hit = cache && await cache.match(request.url);
  if (hit) return hit;
  const { results } = await env.DB.prepare('SELECT item, sum, count FROM totals ORDER BY item').all();
  const items = {};
  for (const r of results) items[r.item] = { average: round(r.sum / r.count), count: r.count };
  const res = new Response(JSON.stringify({ format: 1, updated: new Date().toISOString(), items }), {
    headers: { 'Content-Type': 'application/json; charset=utf-8', 'Cache-Control': 'public, max-age=300',
      'Access-Control-Allow-Origin': '*' } });
  if (cache) ctx.waitUntil(cache.put(request.url, res.clone()));
  return res;
}

// An item can be rated when it's in the archive (archive/ids.txt) or was published since (added).
async function known(item, env) {
  const ids = await archiveList(env, 'ids.txt');
  if (!ids) throw new Error('archive/ids.txt is missing');
  if (ids.includes(item)) return true;
  return !!(await env.DB.prepare('SELECT 1 AS y FROM added WHERE id = ?1 AND pulled = 0').bind(item).first());
}

function round(x) { return Math.round(x * 100) / 100; }
