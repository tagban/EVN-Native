"""EV Nova.app (M4): the launcher, Universal (Apple silicon and Intel), with the game host inside it.

  python3 tools/package_mac.py [--sdl-framework DIR] [--sign IDENTITY | --adhoc] [--notarize PROFILE]

What it makes, in build/:
  EV Nova.app                                  the launcher (Tauri; launcher/)
    Contents/Helpers/EV Nova Game.app          the game host (ev-host: tools/build.py host), its own app
                                               so the game has its own name and icon in the Dock
      Contents/Frameworks/SDL3.framework       SDL3, Universal, from SDL's own macOS release
  EV Nova.zip                                  the app zipped with ditto (what notarization takes)

No game code is in it: the launcher makes the game module on the player's Mac (launcher/src-tauri/
src/setup.rs). Signing: --sign names a Developer ID Application identity (default: the keychain's
first), with the hardened runtime and a secure timestamp, inside out; the host alone gets one
entitlement, library validation off, because the game module it loads is compiled on the player's
Mac and so signed by no team. --adhoc signs for this Mac only. --notarize sends the zip to Apple's
notary service with that notarytool keychain profile and staples the ticket (an upload to Apple).

--sdl-framework: the folder holding SDL3.framework (macos-arm64_x86_64 in SDL's
SDL3-<version>.xcframework, from SDL3-<version>.dmg on github.com/libsdl-org/SDL/releases); default
build/deps.
"""
import argparse
import os
import plistlib
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.path.join(ROOT, 'build')
APP = os.path.join(BUILD, 'EV Nova.app')
HELPER = 'EV Nova Game.app'
MACOS_MIN = '11.0'


def run(cmd, **kw):
    print('$ ' + ' '.join(str(c) for c in cmd[:8]) + (' ...' if len(cmd) > 8 else ''), flush=True)
    subprocess.check_call(cmd, **kw)


def version():
    import json
    with open(os.path.join(ROOT, 'launcher', 'src-tauri', 'tauri.conf.json')) as f:
        return json.load(f)['version']


def helper_plist():
    return {
        'CFBundleDevelopmentRegion': 'en',
        'CFBundleExecutable': 'ev-host',
        'CFBundleIconFile': 'icon.icns',
        'CFBundleIdentifier': 'net.evedit.evnova.game',
        'CFBundleInfoDictionaryVersion': '6.0',
        'CFBundleName': 'EV Nova',
        'CFBundleDisplayName': 'EV Nova',
        'CFBundlePackageType': 'APPL',
        'CFBundleShortVersionString': version(),
        'CFBundleVersion': version(),
        'LSApplicationCategoryType': 'public.app-category.games',
        'LSMinimumSystemVersion': MACOS_MIN,
        'NSHighResolutionCapable': True,
        'NSSupportsAutomaticGraphicsSwitching': True,
    }


def identity(arg):
    if arg:
        return arg
    out = subprocess.run(['security', 'find-identity', '-v', '-p', 'codesigning'], capture_output=True, text=True).stdout
    for line in out.splitlines():
        if '"Developer ID Application:' in line:
            return line.split('"')[1]
    raise SystemExit('no Developer ID Application identity in the keychain: pass --sign or --adhoc')


def sign(app, ident, adhoc):
    helper = os.path.join(app, 'Contents', 'Helpers', HELPER)
    if adhoc:
        base = ['codesign', '--force', '--sign', '-']
    else:
        base = ['codesign', '--force', '--timestamp', '--options', 'runtime', '--sign', ident]
    ent = tempfile.NamedTemporaryFile('wb', suffix='.plist', delete=False)
    plistlib.dump({'com.apple.security.cs.disable-library-validation': True}, ent)
    ent.close()
    try:
        run(base + [os.path.join(helper, 'Contents', 'Frameworks', 'SDL3.framework')])
        run(base + ['--entitlements', ent.name, helper])
        run(base + [app])
    finally:
        os.unlink(ent.name)
    run(['codesign', '--verify', '--deep', '--strict', '--verbose=2', app])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--sdl-framework', default=os.path.join(BUILD, 'deps'))
    ap.add_argument('--sign', help='a Developer ID Application identity (default: the keychain\'s first)')
    ap.add_argument('--adhoc', action='store_true', help='sign for this Mac only')
    ap.add_argument('--notarize', metavar='PROFILE', help='a notarytool keychain profile: send the app to Apple and staple it')
    ap.add_argument('--skip-launcher', action='store_true', help='reuse the last Tauri build (host changes only)')
    args = ap.parse_args()
    if sys.platform != 'darwin':
        raise SystemExit('macOS only')
    fw = os.path.abspath(args.sdl_framework)
    if not os.path.isdir(os.path.join(fw, 'SDL3.framework')):
        raise SystemExit('no SDL3.framework in %s (see --sdl-framework)' % fw)
    ident = None if args.adhoc else identity(args.sign)

    # the host, both architectures, against SDL3.framework
    run([sys.executable, os.path.join(ROOT, 'tools', 'build.py'), 'host', '--arch', 'arm64,x86_64', '--sdl-framework', fw], cwd=ROOT)

    # the launcher, both architectures
    target = os.path.join(BUILD, 'launcher-target')
    tauri_dir = os.path.join(ROOT, 'launcher', 'src-tauri')
    built = os.path.join(target, 'universal-apple-darwin', 'release', 'bundle', 'macos', 'EV Nova.app')
    if not args.skip_launcher:
        env = dict(os.environ, CARGO_TARGET_DIR=target, MACOSX_DEPLOYMENT_TARGET=MACOS_MIN)
        run(['cargo', 'tauri', 'build', '--target', 'universal-apple-darwin', '--bundles', 'app', '--', '--offline'],
            cwd=tauri_dir, env=env)
    shutil.rmtree(APP, ignore_errors=True)
    shutil.copytree(built, APP, symlinks=True)

    # the host as an app of its own inside it
    contents = os.path.join(APP, 'Contents', 'Helpers', HELPER, 'Contents')
    for d in ('MacOS', 'Resources', 'Frameworks'):
        os.makedirs(os.path.join(contents, d), exist_ok=True)
    shutil.copy(os.path.join(BUILD, 'ev-host'), os.path.join(contents, 'MacOS', 'ev-host'))
    shutil.copytree(os.path.join(fw, 'SDL3.framework'), os.path.join(contents, 'Frameworks', 'SDL3.framework'), symlinks=True)
    shutil.copy(os.path.join(tauri_dir, 'icons', 'icon.icns'), os.path.join(contents, 'Resources', 'icon.icns'))
    with open(os.path.join(contents, 'Info.plist'), 'wb') as f:
        plistlib.dump(helper_plist(), f)

    sign(APP, ident, args.adhoc)
    run(['lipo', '-info', os.path.join(APP, 'Contents', 'MacOS', 'ev-nova')])
    run(['lipo', '-info', os.path.join(contents, 'MacOS', 'ev-host')])

    z = os.path.join(BUILD, 'EV Nova.zip')
    if os.path.exists(z):
        os.remove(z)
    run(['ditto', '-c', '-k', '--sequesterRsrc', '--keepParent', APP, z])
    if args.notarize:
        run(['xcrun', 'notarytool', 'submit', z, '--keychain-profile', args.notarize, '--wait', '--timeout', '60m'])
        run(['xcrun', 'stapler', 'staple', APP])
        os.remove(z)
        run(['ditto', '-c', '-k', '--sequesterRsrc', '--keepParent', APP, z])
        run(['spctl', '--assess', '--type', 'execute', '--verbose', APP])
    print('built %s (%s)' % (APP, 'ad hoc' if args.adhoc else ident))


if __name__ == '__main__':
    main()
