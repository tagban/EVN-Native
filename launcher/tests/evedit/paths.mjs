// Where the evedit.net checks find things. Each can be set in the environment; generated/ and
// inputs/ are taken from the main checkout when a worktree has none.
import { execFileSync } from 'node:child_process';
import { existsSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';

export function paths() {
  const HERE = dirname(new URL(import.meta.url).pathname);
  const REPO = resolve(HERE, '../../..');
  let MAIN = REPO;
  try {
    MAIN = dirname(execFileSync('git', ['-C', REPO, 'rev-parse', '--path-format=absolute', '--git-common-dir'], { encoding: 'utf8' }).trim());
  } catch {}
  const either = (rel) => (existsSync(join(REPO, rel)) ? join(REPO, rel) : join(MAIN, rel));
  const env = process.env;
  return {
    HERE,
    REPO,
    // the work folder: keys, each pretend player's data and home folders, the files server's
    S: env.EVEDIT_TEST_WORK || join(MAIN, 'generated/evedit-test'),
    BIN: env.EV_NOVA_BIN || join(env.CARGO_TARGET_DIR || join(REPO, 'launcher/src-tauri/target'), 'debug/ev-nova'),
    // CE's folder: what a plug-in changes is measured against its Nova Files
    GAME: env.EVN_GAME || either('inputs/ce-full/extracted/EV Nova'),
    // the Ambrosia downloads the plug-ins it sends come from
    ORIGINALS: env.EVN_ORIGINALS || '/Volumes/Nope/EVN_Files',
    // the converted archive (evn-convert's output): index.json and its .evn files
    PLUGINS: env.EVN_PLUGINS || either('generated/plugins'),
    UI: join(REPO, 'launcher/ui'),
  };
}
