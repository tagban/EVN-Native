#!/bin/sh
# Sets up api.evedit.net (site/api: ratings, plug-in submissions and keys) on Cloudflare: the owner's
# steps from site/api/wrangler.toml, in order, safe to run again. Run it yourself, in a terminal:
#
#   sh tools/setup_api.sh
#
# It signs in to Cloudflare in your browser (once), and asks you to paste the Turnstile secret,
# which goes straight to Cloudflare. Nothing secret is written to the repository or shown:
# NETWORK_KEY is made here at random and sent to Cloudflare without being printed.
# It writes two public values into site/api/wrangler.toml: the database's id, and your launcher's
# public key as OWNER_KEY. Set EV_NOVA_APP to use a launcher other than build/EV Nova.app.
set -e
cd "$(dirname "$0")/.."
CONF=site/api/wrangler.toml
APP="${EV_NOVA_APP:-build/EV Nova.app}/Contents/MacOS/ev-nova"
w() { npx --yes wrangler "$@"; }
say() { printf '\n== %s\n' "$1"; }

say "1/7 Signing in to Cloudflare"
if w whoami 2>&1 | grep -qi "not authenticated"; then
  w login
fi
w whoami | grep -i "account" | head -3 || true

say "2/7 The database (D1: evedit-api)"
id() { w d1 list --json 2>/dev/null | python3 -c 'import json,sys; print(next((d["uuid"] for d in json.load(sys.stdin) if d["name"] == "evedit-api"), ""))'; }
ID=$(id)
NEW=
if [ -z "$ID" ]; then
  w d1 create evedit-api
  ID=$(id)
  NEW=1
fi
[ -n "$ID" ] || { echo "couldn't find the evedit-api database after making it"; exit 1; }
sed -i '' "s/^database_id = \".*\"/database_id = \"$ID\"/" "$CONF"
echo "database_id = $ID (in $CONF)"
if [ -n "$NEW" ] || [ "$1" = schema ]; then
  w d1 execute evedit-api --remote --file site/api/schema.sql
fi

say "3/7 The private bucket for plug-ins waiting for votes (R2: evedit-pending)"
if ! w r2 bucket list 2>/dev/null | grep -q "evedit-pending"; then
  w r2 bucket create evedit-pending
fi
echo "evedit-pending is there (it has no public address)"

say "4/7 Your key, as the owner (OWNER_KEY)"
[ -x "$APP" ] || { echo "no launcher at $APP (set EV_NOVA_APP)"; exit 1; }
PUB=$("$APP" --invoke key_info 2>/dev/null | python3 -c 'import json,sys; print(json.load(sys.stdin)["public"])')
[ -n "$PUB" ] || { echo "the launcher didn't give its public key"; exit 1; }
sed -i '' "s/^OWNER_KEY = \".*\"/OWNER_KEY = \"$PUB\"/" "$CONF"
echo "OWNER_KEY = $PUB (public; in $CONF)"

say "5/7 Deploying the service to api.evedit.net"
w deploy --config "$CONF"

say "6/7 Its secrets"
SECRETS=$(w secret list --config "$CONF" 2>/dev/null || true)
if ! echo "$SECRETS" | grep -q NETWORK_KEY; then
  openssl rand -base64 48 | tr -d '\n' | w secret put NETWORK_KEY --config "$CONF"
  echo "NETWORK_KEY set (random, never shown)"
else
  echo "NETWORK_KEY is already set"
fi
if ! echo "$SECRETS" | grep -q TURNSTILE_SECRET; then
  cat <<'EOF'
The bot check (Turnstile): in the Cloudflare dashboard, open Turnstile, Add widget:
  name evedit.net; hostnames evedit.net and www.evedit.net; mode Managed.
It shows a Site key (public: tell Claude, it goes in the site) and a Secret key.
Paste the Secret key at the prompt below.
EOF
  w secret put TURNSTILE_SECRET --config "$CONF"
else
  echo "TURNSTILE_SECRET is already set"
fi

say "7/7 Checking it answers"
sleep 5
code=$(curl -s -o /dev/null -w '%{http_code}' https://api.evedit.net/v1/ratings.json || true)
echo "https://api.evedit.net/v1/ratings.json answered $code (200 is right)"
echo
echo "Done. Next: tell Claude the Turnstile site key, so the site and launcher go live."
