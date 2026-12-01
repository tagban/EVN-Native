// Stand-ins for Cloudflare's D1 (node:sqlite) and R2 (a Map), for test.mjs and dev.mjs.
import { DatabaseSync } from 'node:sqlite';
import { readFileSync } from 'node:fs';

const enc = s => new TextEncoder().encode(s);
const hex = b => [...new Uint8Array(b)].map(x => x.toString(16).padStart(2, '0')).join('');
const sha = async b => hex(await crypto.subtle.digest('SHA-256', b));

export function database() {
  const sqlite = new DatabaseSync(':memory:');
  sqlite.exec(readFileSync(new URL('schema.sql', import.meta.url), 'utf8'));
  // The part of D1's API the Worker uses.
  class Stmt {
    constructor(sql, args = []) { this.sql = sql; this.args = args; }
    bind(...args) { return new Stmt(this.sql, args); }
    async first() { return this.exec()[0] ?? null; }
    async all() { return { results: this.exec() }; }
    async run() { this.exec(); return { success: true }; }
    exec() {
      const st = sqlite.prepare(this.sql.replace(/\?(\d+)/g, '?'));
      const args = [...this.sql.matchAll(/\?(\d+)/g)].map(m => this.args[+m[1] - 1] ?? null);
      if (/^\s*SELECT/i.test(this.sql) || /\bRETURNING\b/i.test(this.sql)) return st.all(...args);
      st.run(...args); return [];
    }
  }
  const DB = {
    prepare: sql => new Stmt(sql),
    async batch(stmts) {
      sqlite.exec('BEGIN');
      try { const out = stmts.map(s => ({ results: s.exec() })); sqlite.exec('COMMIT'); return out; }
      catch (e) { sqlite.exec('ROLLBACK'); throw e; }
    },
  };
  return { DB, sqlite };
}

// The part of R2's API the Worker uses.
async function bytesOf(body) {
  if (body == null) return new Uint8Array();
  if (typeof body === 'string') return enc(body);
  if (body instanceof Uint8Array) return body;
  if (body instanceof ArrayBuffer) return new Uint8Array(body);
  return new Uint8Array(await new Response(body).arrayBuffer());
}
export class Bucket {
  constructor() { this.m = new Map(); }
  async put(key, body, opts = {}) {
    const bytes = await bytesOf(body);
    if (opts.onlyIf && 'etagMatches' in opts.onlyIf) {
      const cur = this.m.get(key);
      if (!cur || cur.etag !== opts.onlyIf.etagMatches) return null;
    }
    if (opts.sha256 && await sha(bytes) !== opts.sha256) throw new Error('sha256 mismatch');
    const o = { key, bytes, etag: (await sha(bytes)).slice(0, 32), http: opts.httpMetadata || {} };
    this.m.set(key, o);
    return { key, etag: o.etag };
  }
  async get(key, opts = {}) {
    const o = this.m.get(key);
    if (!o) return null;
    const b = opts.range ? o.bytes.subarray(opts.range.offset, opts.range.offset + opts.range.length) : o.bytes;
    return { key, etag: o.etag, size: o.bytes.length, get body() { return new Response(b).body; },
      arrayBuffer: async () => b.slice().buffer, text: async () => new TextDecoder().decode(b) };
  }
  async head(key) { const o = this.m.get(key); return o ? { key, etag: o.etag } : null; }
  async delete(keys) { for (const k of [].concat(keys)) this.m.delete(k); }
  async list({ prefix = '' } = {}) { return { objects: [...this.m.keys()].filter(k => k.startsWith(prefix)).map(key => ({ key })) }; }
}

