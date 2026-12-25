"""Build driver (clang, POSIX hosts): the translated game plus the portable runtime.

  python3 tools/build.py boot [--game "<EV Nova folder>"] [--run]   the headless boot test

The translation (generated/c, from crates/recomp) compiles once into build/gen/*.o and is reused;
only stale objects rebuild. Everything under generated/ and build/ is derived from the game: never
commit it.

Memory: the largest translated file takes about 1.6 GB to compile at -O2, so at most GEN_JOBS of
them compile at once (EV_JOBS overrides).
"""
import argparse
import concurrent.futures
import os
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GEN_JOBS = int(os.environ.get('EV_JOBS', '3'))

# the translation: the flags it was first compiled with (build/gen/.flags keeps them)
GEN_FLAGS = ['-std=c11', '-O2', '-fno-strict-aliasing', '-DRT_GUEST_WINDOW', '-I', 'runtime', '-I', 'generated/c',
             '-Wno-unused-label', '-Wno-unused-variable', '-Wno-unused-but-set-variable', '-Wno-unused-function',
             '-Wno-parentheses-equality', '-Wno-unreachable-code']
SDL = '/opt/homebrew'  # SDL3 from Homebrew
RT_FLAGS = ['-std=c11', '-g', '-O1', '-Wall', '-DRT_GUEST_WINDOW', '-fno-strict-aliasing', '-I', 'runtime',
            '-I', 'runtime/portable', '-I', 'third_party/stb', '-I', SDL + '/include']
RUNTIME_PARTS = ('gwin', 'gthread', 'thunk', 'pe', 'k32', 'k32_io', 'k32_misc', 'kobj', 'vfs', 'vfile', 'inflate',
                 'reg', 'user32', 'input', 'overlay_none', 'gfx_null', 'msvcrt', 'evn_misc', 'quicktime', 'gdi32',
                 'fonts', 'gdi_text', 'ddraw', 'present', 'wave', 'dsound', 'gdiplus', 'shell', 'music')


def system_of(target=None):
    """'mac', 'windows' or 'linux': the system a zig target (x86_64-windows-gnu, ...) is for, or this one"""
    name = target or {'darwin': 'macos', 'win32': 'windows'}.get(sys.platform, sys.platform)
    for word, system in (('windows', 'windows'), ('linux', 'linux'), ('macos', 'mac')):
        if word in name:
            return system
    raise SystemExit('which system is %s for? (windows, linux or macos)' % name)


def plat_c(system):
    return 'runtime/portable/plat_win.c' if system == 'windows' else 'runtime/portable/plat_posix.c'


def runtime_sources(system):
    """the runtime for a system: its platform layer, and the movie player it has (AVFoundation on the
    Mac, Media Foundation on Windows, GStreamer on Linux)"""
    movie = {'mac': 'runtime/portable/movie_mac.m', 'windows': 'runtime/portable/movie_win.c',
             'linux': 'runtime/portable/movie_gst.c'}.get(
        system, 'runtime/portable/movie_none.c')
    return (['runtime/runtime.c', plat_c(system)] + ['runtime/portable/%s.c' % f for f in RUNTIME_PARTS] + [movie])


RUNTIME = runtime_sources(system_of())
LIBS = ['-L' + SDL + '/lib', '-lSDL3', '-Wl,-rpath,' + SDL + '/lib', '-lm', '-lpthread']
MAC_LIBS = ['-framework', 'AudioToolbox', '-framework', 'CoreFoundation',  # music.c's decoder
            '-framework', 'AVFoundation', '-framework', 'CoreMedia', '-framework', 'CoreVideo',
            '-framework', 'Foundation']  # movie_mac.m's
if sys.platform == 'darwin':
    LIBS += MAC_LIBS
# No RT_GUEST_FIXED_BASE: the translation reads rt_guest_base, and this macOS ignores mmap's address
# hint for a reservation this size (it answers 0x7000000000 whatever is asked).
if sys.platform.startswith('linux'):
    RT_FLAGS.append('-D_GNU_SOURCE')


def run(cmd):
    print('$ ' + ' '.join(cmd[:6]) + (' ...' if len(cmd) > 6 else ''), flush=True)
    return subprocess.call(cmd, cwd=ROOT)


def newest_header(dirs):
    """the newest mtime of the headers in dirs (a header change rebuilds what includes them)"""
    t = 0
    for d in dirs:
        for f in os.listdir(os.path.join(ROOT, d)):
            if f.endswith('.h'):
                t = max(t, os.path.getmtime(os.path.join(ROOT, d, f)))
    return t


def compile_stale(sources, objdir, flags, jobs, header_dirs=(), cc=('clang',)):
    os.makedirs(os.path.join(ROOT, objdir), exist_ok=True)
    todo, objs = [], []
    headers = newest_header(header_dirs)
    for s in sources:
        obj = os.path.join(objdir, os.path.splitext(os.path.basename(s))[0] + '.o')
        objs.append(obj)
        src, dst = os.path.join(ROOT, s), os.path.join(ROOT, obj)
        if not os.path.exists(dst) or os.path.getmtime(dst) < max(os.path.getmtime(src), headers):
            extra = ['-x', 'objective-c', '-fno-objc-arc'] if s.endswith('.m') else []
            todo.append(list(cc) + ['-c'] + flags + extra + [s, '-o', obj])
    if todo:
        t = time.time()
        failed = []
        with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as ex:
            futures = {ex.submit(subprocess.call, cmd, cwd=ROOT): cmd for cmd in todo}
            for n, fut in enumerate(concurrent.futures.as_completed(futures), 1):
                if fut.result():
                    failed.append(futures[fut][-3])
                print('\r%s: %d/%d' % (objdir, n, len(todo)), end='', flush=True)
        print('  (%ds)' % (time.time() - t))
        if failed:
            raise SystemExit('failed: ' + ', '.join(failed))
    return objs


def generated():
    d = os.path.join(ROOT, 'generated', 'c')
    if not os.path.isdir(d):
        raise SystemExit('no generated/c: run the recompiler first (README, Translating)')
    return ['generated/c/%s' % f for f in sorted(os.listdir(d)) if f.endswith('.c')]


def flags_changed(objdir, flags):
    """the compiler flags an object folder was built with: a change rebuilds everything in it"""
    stamp = os.path.join(ROOT, objdir, '.flags')
    now = ' '.join(flags)
    if os.path.exists(stamp) and open(stamp).read() == now:
        return
    if os.path.isdir(os.path.join(ROOT, objdir)):
        for f in os.listdir(os.path.join(ROOT, objdir)):
            if f.endswith('.o'):
                os.remove(os.path.join(ROOT, objdir, f))
    os.makedirs(os.path.join(ROOT, objdir), exist_ok=True)
    open(stamp, 'w').write(now)


def boot(args):
    flags_changed('build/gen', GEN_FLAGS)
    flags_changed('build/obj/boot', RT_FLAGS)
    objs = compile_stale(generated(), 'build/gen', GEN_FLAGS, GEN_JOBS)
    objs += compile_stale(RUNTIME + ['tests/boot.c'], 'build/obj/boot', RT_FLAGS, 6, ('runtime', 'runtime/portable'))
    if run(['clang', '-o', 'build/boot'] + objs + LIBS):
        raise SystemExit('link failed')
    if args.run:
        if not args.game:
            raise SystemExit('--run needs --game "<EV Nova folder>"')
        raise SystemExit(run(['build/boot', args.game]))


def fonts_test(args):
    """fonts.c's lookup, on its own (macOS: it names fonts installed there)"""
    if run(['clang'] + RT_FLAGS + ['-o', 'build/fonts_test', 'tests/fonts_test.c', 'runtime/portable/fonts.c',
                                   'runtime/portable/vfile.c', 'runtime/portable/inflate.c',
                                   plat_c(system_of()), '-lm', '-lpthread']):
        raise SystemExit('build failed')
    raise SystemExit(run(['build/fonts_test', 'build/fonts_test_game']))


def zip_fixture(d):
    """build/vfs_test_files: a zip with each kind of member, and the same files unzipped to compare"""
    import random
    import shutil
    import zipfile
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d + '/plain')
    rnd = random.Random(7)
    words = [''.join(rnd.choice('abcdefghij') for _ in range(rnd.randint(2, 9))) for _ in range(300)]
    files = {
        'a.txt': b'Escape Velocity Nova\n',  # short: fixed Huffman codes
        'big.txt': ' '.join(rnd.choice(words) for _ in range(60000)).encode(),  # dynamic codes
        'rand.bin': bytes(rnd.getrandbits(8) for _ in range(70000)),  # deflate stores it
        'empty.txt': b'',
        'Plug/Inner/x.rez': b'BRGR' + bytes(range(256)) * 40,  # its folders implied
    }
    with zipfile.ZipFile(d + '/Test.zip', 'w') as z:
        for name, data in files.items():
            z.writestr(zipfile.ZipInfo(name), data, zipfile.ZIP_DEFLATED, 9)
            os.makedirs(os.path.dirname(d + '/plain/' + name), exist_ok=True)
            with open(d + '/plain/' + name, 'wb') as f:
                f.write(data)
        z.writestr('stored.txt', b'kept as it is\n', zipfile.ZIP_STORED)
        z.writestr('__MACOSX/Plug/Inner/._x.rez', b'AppleDouble')
        z.writestr('Plug/._x.rez', b'AppleDouble')
        z.writestr('Caf\u00e9/n.txt', b'utf-8 name')
    with open(d + '/plain/stored.txt', 'wb') as f:
        f.write(b'kept as it is\n')
    with open(d + '/NotAZip.zip', 'wb') as f:
        f.write(b'just bytes')


def vfs_test(args):
    """vfs.c's mount table and vfile.c's zips, on their own"""
    if run(['clang'] + RT_FLAGS + ['-o', 'build/vfs_test', 'tests/vfs_test.c', 'runtime/portable/vfs.c',
                                   'runtime/portable/vfile.c', 'runtime/portable/inflate.c',
                                   plat_c(system_of()), '-lm', '-lpthread']):
        raise SystemExit('build failed')
    zip_fixture('build/vfs_test_files')
    # EVN_CS_DIR: a folder on a disk that tells cases apart, for the any-case names
    cs = os.environ.get('EVN_CS_DIR')
    raise SystemExit(run(['build/vfs_test', 'build/vfs_test_files'] + ([cs] if cs else [])))


MACOS_MIN = '11.0'  # the oldest macOS the app runs on (SDL3's own floor is 10.13)


DEPS = 'build/deps'  # other systems' SDL3 (not in git): build/deps/sdl3-<target>/ with include/, lib/ (bin/ on Windows)


def zig(target):
    return ['zig', 'cc', '-target', target]


def target_sdl(args):
    d = args.sdl or os.path.join(DEPS, 'sdl3-' + args.target)
    if not os.path.isdir(os.path.join(ROOT, d, 'include', 'SDL3')):
        raise SystemExit('no SDL3 for %s in %s (--sdl: a folder with include/SDL3 and lib/)' % (args.target, d))
    return d


def cross_host(args):
    """ev-host for another system (--target, a zig target such as x86_64-windows-gnu or
    x86_64-linux-gnu), built with zig cc into build/<target>/ beside that system's SDL3 library."""
    target, system = args.target, system_of(args.target)
    sdl = target_sdl(args)
    i = RT_FLAGS.index(SDL + '/include')
    flags = RT_FLAGS[:i - 1] + RT_FLAGS[i + 1:] + ['-I', sdl + '/include', '-DXI_SPLIT']
    if system == 'linux' and '-D_GNU_SOURCE' not in flags:
        flags.append('-D_GNU_SOURCE')
    objdir = 'build/obj/host-' + target
    flags_changed(objdir, flags)
    objs = compile_stale(runtime_sources(system) + ['runtime/portable/xi_load.c', 'tests/boot.c'], objdir, flags, 6,
                         ('runtime', 'runtime/portable'), zig(target))
    out_dir = os.path.join('build', target)
    os.makedirs(os.path.join(ROOT, out_dir), exist_ok=True)
    import glob
    import shutil
    if system == 'windows':
        # its manifest (runtime/portable/ev-host.manifest: UTF-8, DPI aware), as a COFF object
        res = os.path.join(objdir, 'ev-host-res.o')
        if run(['zig', 'rc', '/:output-format', 'coff', '/:target', target.split('-')[0].replace('x86_64', 'x64'),
                '/fo', res, 'runtime/portable/ev-host.rc']):
            raise SystemExit('the resources failed')
        objs = objs + [res]
        out = os.path.join(out_dir, 'ev-host.exe')
        # zig's linker doesn't look for .dll.a. Nothing else is named: zig on Windows doesn't find
        # import libraries the way it does cross-building (-lsynchronization failed on GitHub's
        # Windows machine), so WaitOnAddress (plat_win.c) and Media Foundation (mf_common.h) are
        # looked up when they're first used
        libs = [os.path.join(sdl, 'lib', 'libSDL3.dll.a')]
        beside = glob.glob(os.path.join(ROOT, sdl, 'bin', 'SDL3.dll'))
    else:
        out = os.path.join(out_dir, 'ev-host')
        # an SDL3 built against a newer glibc than zig's target (a CI machine's) asks for symbols
        # zig's glibc stubs don't have: the system's glibc answers them when it runs
        libs = ['-L', sdl + '/lib', '-lSDL3', '-Wl,-rpath,$ORIGIN', '-Wl,--allow-shlib-undefined', '-lm',
                '-lpthread', '-ldl']
        beside = glob.glob(os.path.join(ROOT, sdl, 'lib', 'libSDL3.so.0'))
    if run(zig(target) + ['-o', out] + objs + libs):
        raise SystemExit('link failed')
    for f in beside:
        shutil.copy(f, os.path.join(ROOT, out_dir, os.path.basename(f)))
    print('built %s (%s)' % (out, target))


def host(args):
    """The launcher's game host (ev-host): the runtime and boot.c built with XI_SPLIT, no translation
    in it; it loads the game module the launcher makes (runtime/xi_game.h). --arch: one or more of
    arm64, x86_64 (more than one: a Universal binary, lipo'd). --sdl-framework: link SDL3.framework
    from that folder (what the app bundles) instead of Homebrew's libSDL3. --target: for another
    system (cross_host)."""
    if args.target:
        return cross_host(args)
    archs = (args.arch or os.uname().machine).split(',')
    outs = []
    for arch in archs:
        i = RT_FLAGS.index(SDL + '/include')  # the -I before it goes too: SDL's headers come below
        flags = RT_FLAGS[:i - 1] + RT_FLAGS[i + 1:]
        libs = [l for l in LIBS if not l.startswith(('-L' + SDL, '-Wl,-rpath,' + SDL)) and l != '-lSDL3']
        if args.sdl_framework:
            fw = os.path.abspath(args.sdl_framework)
            flags += ['-F', fw]
            libs += ['-F', fw, '-framework', 'SDL3', '-Wl,-rpath,@executable_path/../Frameworks']
        else:
            flags += ['-I', SDL + '/include']
            libs += ['-L' + SDL + '/lib', '-lSDL3', '-Wl,-rpath,' + SDL + '/lib']
        flags += ['-DXI_SPLIT', '-arch', arch]
        if sys.platform == 'darwin':
            flags += ['-mmacosx-version-min=' + MACOS_MIN]
        objdir = 'build/obj/host-' + arch
        flags_changed(objdir, flags)
        objs = compile_stale(RUNTIME + ['runtime/portable/xi_load.c', 'tests/boot.c'], objdir, flags, 6,
                             ('runtime', 'runtime/portable'))
        out = 'build/ev-host-' + arch
        link = ['clang', '-arch', arch, '-o', out] + objs + libs
        if sys.platform == 'darwin':
            link += ['-mmacosx-version-min=' + MACOS_MIN]
        if run(link):
            raise SystemExit('link failed')
        outs.append(out)
    if len(outs) > 1:
        if run(['lipo', '-create', '-output', 'build/ev-host'] + outs):
            raise SystemExit('lipo failed')
    else:
        import shutil
        shutil.copy(os.path.join(ROOT, outs[0]), os.path.join(ROOT, 'build/ev-host'))
    print('built build/ev-host (%s)' % ', '.join(archs))


def module(args):
    """The game module for this machine (build/ev_game.dylib), as the launcher makes it on a
    player's machine but from build/gen's objects (the boot test's), plus runtime/xi_module.c.
    --arch: arm64, x86_64, or both (comma-separated: a Universal dylib, lipo'd). --target: for
    another system, with zig cc (build/<target>/ev_game.dll or .so)."""
    system = system_of(args.target)
    cc = zig(args.target) if args.target else ['clang']
    if args.target and args.arch:
        raise SystemExit('module: --target already sets the architecture; do not combine with --arch')
    archs = args.arch.split(',') if args.arch else [None]
    for a in archs:
        if a not in (None, 'arm64', 'x86_64'):
            raise SystemExit('module --arch: arm64 or x86_64, comma-separated for a Universal dylib')
    build_name = 'ce-r4'
    ext = {'mac': 'dylib', 'windows': 'dll', 'linux': 'so'}[system]
    out_dir = os.path.join('build', args.target) if args.target else 'build'
    os.makedirs(os.path.join(ROOT, out_dir), exist_ok=True)
    out = os.path.join(out_dir, 'ev_game.' + ext)
    outs = []
    for arch in archs:
        # the host architecture needs no -arch flag: it reuses build/gen's objects as they are
        native = not args.target and (arch is None or arch == os.uname().machine)
        base = 'build/gen' if not args.target else 'build/gen-' + args.target
        modbase = 'build/obj/module' if not args.target else 'build/obj/module-' + args.target
        gen_dir, mod_dir = (base, modbase) if native else (base + '-' + arch, modbase + '-' + arch)
        af = [] if native else ['-arch', arch]
        gen_flags = GEN_FLAGS + af
        flags_changed(gen_dir, gen_flags)
        objs = compile_stale(generated(), gen_dir, gen_flags, GEN_JOBS, (), cc)
        mod_flags = gen_flags + ['-fvisibility=hidden', '-DXI_GAME_BUILD="%s"' % build_name]
        flags_changed(mod_dir, mod_flags)
        objs += compile_stale(['runtime/xi_module.c'], mod_dir, mod_flags, 1, ('runtime',), cc)
        piece = out if len(archs) == 1 else out + '.' + arch
        link = cc + af + ['-o', piece] + objs + (['-lm'] if system != 'windows' else [])
        link[len(cc):len(cc)] = ['-dynamiclib', '-Wl,-install_name,@rpath/ev_game.dylib'] if system == 'mac' else ['-shared']
        if run(link):
            raise SystemExit('link failed')
        outs.append(piece)
    if len(outs) > 1:
        if run(['lipo', '-create', '-output', out] + outs):
            raise SystemExit('lipo failed')
    print('built ' + out + (' (%s)' % args.arch if args.arch else ''))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('what', metavar='target', choices=['boot', 'fonts-test', 'vfs-test', 'host', 'module'])
    ap.add_argument('--game')
    ap.add_argument('--run', action='store_true')
    ap.add_argument('--arch', help='host, module: arm64, x86_64, or both (comma-separated: Universal)')
    ap.add_argument('--sdl-framework', help='host: the folder holding SDL3.framework (the app bundles it)')
    ap.add_argument('--target', help='host, module: build for another system with zig cc '
                                     '(x86_64-windows-gnu, x86_64-linux-gnu, aarch64-linux-gnu)')
    ap.add_argument('--sdl', help='host --target: that system\'s SDL3 (include/, lib/); default build/deps/sdl3-<target>')
    args = ap.parse_args()
    {'boot': boot, 'fonts-test': fonts_test, 'vfs-test': vfs_test, 'host': host, 'module': module}[args.what](args)


if __name__ == '__main__':
    main()
