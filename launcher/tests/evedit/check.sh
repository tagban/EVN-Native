#!/bin/sh
# The launcher's evedit.net parts against site/api's own code, end to end (run.mjs): players try and
# vote on waiting plug-ins, the owner uses every tool, keys are saved, linked and used, and the
# Archive reads index.json then added.json and installs, converting what isn't ours.
#
#   (cd launcher/src-tauri && cargo build)          the launcher, run as --invoke <request>
#   sh launcher/tests/evedit/check.sh
#
# It runs a copy of site/api (dev.mjs) on :8797, so the repository's generated/api-dev-keys.json
# and any dev.mjs already on :8787 are left alone, and a stand-in for files.evedit.net on :8798.
# Set EVEDIT_SITE_API for another site/api, and see paths.mjs for the rest. Both are stopped at
# the end; with EVEDIT_TEST_KEEP=1 they're left running, and `node launcher/tests/evedit/bridge.mjs`
# then shows the window in a browser on the same service, as any of its keys (?as=p3, ?as=owner).
# `sh …/check.sh ui` runs ui-setup.mjs instead (three waiting plug-ins, some thumbs, a note, a key
# request) and leaves both running, for looking at the window that way.
set -e
SCRIPT=run.mjs
if [ "$1" = ui ]; then SCRIPT=ui-setup.mjs; EVEDIT_TEST_KEEP=1; fi
HERE=$(cd "$(dirname "$0")" && pwd)
WORK=$(node -e "import('$HERE/paths.mjs').then(m => console.log(m.paths().S))")
REPO=$(cd "$HERE/../../.." && pwd)
SITE_API=${EVEDIT_SITE_API:-$REPO/site/api}
[ -f "$SITE_API/dev.mjs" ] || SITE_API=$(dirname "$(git -C "$REPO" rev-parse --path-format=absolute --git-common-dir)")/site/api
[ -f "$SITE_API/dev.mjs" ] || { echo "no site/api/dev.mjs (set EVEDIT_SITE_API)"; exit 1; }
for port in 8797 8798; do
  if lsof -t -iTCP:$port -sTCP:LISTEN >/dev/null 2>&1; then
    pid=$(cat "$WORK/$port.pid" 2>/dev/null || true)
    if [ -n "$pid" ] && kill "$pid" 2>/dev/null; then sleep 1; else echo "port $port is in use by something else"; exit 1; fi
  fi
done
mkdir -p "$WORK/files"
rm -rf "$WORK/api" && mkdir -p "$WORK/api/site" && cp -R "$SITE_API" "$WORK/api/site/api"
(cd "$WORK/api" && exec node site/api/dev.mjs 8797 > "$WORK/dev.log" 2>&1) & echo $! > "$WORK/8797.pid"
python3 -m http.server 8798 --bind 127.0.0.1 --directory "$WORK/files" > "$WORK/files.log" 2>&1 & echo $! > "$WORK/8798.pid"
for i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20; do
  lsof -t -iTCP:8797 -sTCP:LISTEN >/dev/null 2>&1 && lsof -t -iTCP:8798 -sTCP:LISTEN >/dev/null 2>&1 && break
  sleep 0.3
done
status=0
node "$HERE/$SCRIPT" || status=$?
if [ -z "$EVEDIT_TEST_KEEP" ]; then
  { kill "$(cat "$WORK/8797.pid")" "$(cat "$WORK/8798.pid")"; wait; } 2>/dev/null || true
  rm -f "$WORK/8797.pid" "$WORK/8798.pid"
fi
exit $status
