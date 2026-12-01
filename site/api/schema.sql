-- api.evedit.net (D1). Apply with:
--   npx wrangler d1 execute evedit-api --remote --file site/api/schema.sql
-- No IP addresses are stored: where a network matters, it's an HMAC-SHA256 keyed with NETWORK_KEY. The
-- only personal detail kept is the e-mail address in a key request, for the owner alone.

-- ---------- ratings ----------

CREATE TABLE IF NOT EXISTS ratings (
  item  TEXT    NOT NULL,                                   -- the item's id in index.json or added.json
  voter TEXT    NOT NULL,                                   -- keyed hash of the item and the network
  stars INTEGER NOT NULL CHECK (stars BETWEEN 1 AND 5),
  at    INTEGER NOT NULL,                                   -- when it was last set, Unix seconds
  PRIMARY KEY (item, voter)
);
CREATE INDEX IF NOT EXISTS ratings_at ON ratings (at);

-- each item's sum and count, rewritten from `ratings` whenever that item's ratings change
CREATE TABLE IF NOT EXISTS totals (
  item  TEXT    PRIMARY KEY,
  sum   INTEGER NOT NULL,
  count INTEGER NOT NULL
);

-- ratings per network per hour; `who` is a keyed hash of the network alone
CREATE TABLE IF NOT EXISTS limits (
  who  TEXT    PRIMARY KEY,
  hour INTEGER NOT NULL,
  n    INTEGER NOT NULL
);

-- ---------- submissions ----------

-- every key that has signed a request; `at` is when it was first seen (a key votes once it's a day
-- old). `nick` is its author's nickname in lowercase, once it has one.
CREATE TABLE IF NOT EXISTS keys (
  key  TEXT    PRIMARY KEY,                                 -- Ed25519 public key, base64url
  nick TEXT,
  at   INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS keys_nick ON keys (nick);

-- a nickname belongs to the first key that uses it; more keys are linked to it. `email` is private:
-- from a granted key request, shown only in the owner's tools, never published.
CREATE TABLE IF NOT EXISTS authors (
  nick     TEXT    PRIMARY KEY,                             -- the nickname in lowercase
  nickname TEXT    NOT NULL,
  email    TEXT,
  at       INTEGER NOT NULL
);

-- whose plug-in each item is: the nickname that first published it, or the one the owner gave it to
CREATE TABLE IF NOT EXISTS owners (
  item TEXT    PRIMARY KEY,
  nick TEXT    NOT NULL,
  at   INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS owners_nick ON owners (nick);

-- status: uploading, waiting, held (2 thumbs down), published, rejected, refused (failed the
-- checks), withdrawn
CREATE TABLE IF NOT EXISTS submissions (
  id       TEXT    PRIMARY KEY,                             -- 32 hex digits, random
  key      TEXT    NOT NULL,                                -- the key that sent it
  nick     TEXT    NOT NULL,
  nickname TEXT    NOT NULL,
  status   TEXT    NOT NULL,
  fields   TEXT    NOT NULL,                                -- JSON: name, version, game, category, description, by, credits, updates
  file     TEXT    NOT NULL,                                -- the file's name as sent
  size     INTEGER NOT NULL,
  sha256   TEXT    NOT NULL,
  net      TEXT    NOT NULL,                                -- keyed hash of this submission and the network it came from
  checks   TEXT,                                            -- JSON: what inspect.js found
  reason   TEXT,                                            -- why the checks refused it
  note     TEXT,                                            -- the owner's note to the author
  item     TEXT,                                            -- the archive id it became
  at       INTEGER NOT NULL,
  decided  INTEGER
);
CREATE INDEX IF NOT EXISTS submissions_key ON submissions (key, at);
CREATE INDEX IF NOT EXISTS submissions_nick ON submissions (nick, at);
CREATE INDEX IF NOT EXISTS submissions_status ON submissions (status, at);
CREATE INDEX IF NOT EXISTS submissions_sha256 ON submissions (sha256);

-- players' thumbs: one per key and one per network for each submission. `net` is a keyed hash of
-- the submission and the network, as in submissions.net.
CREATE TABLE IF NOT EXISTS votes (
  submission TEXT    NOT NULL,
  key        TEXT    NOT NULL,
  net        TEXT    NOT NULL,
  up         INTEGER NOT NULL CHECK (up IN (0, 1)),
  note       TEXT,                                          -- a thumbs down's note to the author
  at         INTEGER NOT NULL,
  PRIMARY KEY (submission, key),
  UNIQUE (submission, net)
);

-- which keys have downloaded a waiting file: only they can vote on it
CREATE TABLE IF NOT EXISTS fetched (
  submission TEXT    NOT NULL,
  key        TEXT    NOT NULL,
  at         INTEGER NOT NULL,
  PRIMARY KEY (submission, key)
);

-- published items, as added.json lists them (the current version of each), and every version
CREATE TABLE IF NOT EXISTS added (
  id     TEXT    PRIMARY KEY,
  seq    INTEGER NOT NULL UNIQUE,                           -- order of publishing; a new version takes a new one
  item   TEXT    NOT NULL,                                  -- JSON, in index.json's item shape
  pulled INTEGER NOT NULL DEFAULT 0                         -- 1: the owner took it out of added.json
);
CREATE TABLE IF NOT EXISTS versions (
  id         TEXT    NOT NULL,
  seq        INTEGER NOT NULL,
  submission TEXT    NOT NULL,                              -- or 'restored'
  item       TEXT    NOT NULL,
  PRIMARY KEY (id, seq)
);

-- asking the owner for a key. `email` is private, for checking it's the author; it moves to the
-- author's record when granted and is cleared when the request is decided.
CREATE TABLE IF NOT EXISTS key_requests (
  id       TEXT    PRIMARY KEY,
  key      TEXT    NOT NULL,                                -- the browser's key, which gets the nickname if granted
  nickname TEXT    NOT NULL,
  email    TEXT,
  kind     TEXT    NOT NULL,                                -- lost, claim, other
  items    TEXT    NOT NULL,                                -- JSON: archive ids claimed
  proof    TEXT    NOT NULL,
  status   TEXT    NOT NULL,                                -- open, granted, declined
  note     TEXT,                                            -- the owner's answer
  at       INTEGER NOT NULL,
  decided  INTEGER
);
CREATE INDEX IF NOT EXISTS key_requests_key ON key_requests (key, status);

-- the owner's settings: votes_needed
CREATE TABLE IF NOT EXISTS settings (
  name  TEXT PRIMARY KEY,
  value TEXT NOT NULL
);

-- the owner's private log: every override, grant and address change
CREATE TABLE IF NOT EXISTS log (
  at     INTEGER NOT NULL,
  who    TEXT    NOT NULL,
  what   TEXT    NOT NULL,
  detail TEXT    NOT NULL
);

-- signatures seen in the last 10 minutes, so none can be used twice
CREATE TABLE IF NOT EXISTS seen (
  sig TEXT    PRIMARY KEY,
  at  INTEGER NOT NULL
);

-- submissions per network per day; `who` is a keyed hash of the network alone
CREATE TABLE IF NOT EXISTS daily (
  who TEXT    PRIMARY KEY,
  day INTEGER NOT NULL,
  n   INTEGER NOT NULL
);
