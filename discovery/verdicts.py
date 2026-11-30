# The manual verdicts, per module and per build. Imported by Discover2.py, Switches.py, NoReturn.py
# and BogusCheck.py (Jython), and read by tools/discover.py (CPython): keep it plain data, no Ghidra
# imports at module level. A build is recognised by the PE TimeDateStamp of the imported image; the
# module by the image's name (EV_Nova.exe -> 'ev_nova').
#
# The discovery scripts come from ffxi-native and xivlegacy-launcher (the xi-on-mac recompiler); the
# pipeline reports anything these lists miss (Conflicts, BogusCheck, SwitchAudit).
BUILDS = {
    # EV Nova.exe, EV Nova Community Edition r4 (EV Nova 1.0.10 + CE patches, petool), linked 2024-10-16
    0x67101812: 'ce-r4',
}

# NOT_CODE: false function starts (data records decoded as code, or aligned starts inside a real
# instruction). REDECODE: the real decode points those false starts were hiding. CLEAR: bytes to
# undefine. NO_FALLTHROUGH: calls that never return. KEEP: odd-looking code that is real.
# SWITCHES: switches whose case count cannot be read from a guard in their own function.
VERDICTS = {
    ('ev_nova', 'ce-r4'): {
        'NOT_CODE': [],
        'REDECODE': [],
        'CLEAR': [],
        'NO_FALLTHROUGH': [],
        'KEEP': [],
        'SWITCHES': {
            # `test reg,reg / ja default / jmp [reg*4+table]`: ja is taken for every reg != 0, so
            # only case 0 reaches the table (a one-case switch after `sub reg,N`); 1 entry each
            0x004b8612: 1,  # mov eax,[esp+0x48]; test eax,eax; ja 0x4b8647; table 0x56dc9c
            0x004d048f: 1,  # mov ecx,[edi]; sub ecx,4; test ecx,ecx; ja 0x4d03b7; table 0x56f264
            0x004ffcdb: 1,  # mov edx,[ebx]; sub edx,2; test edx,edx; ja 0x4ffcf3; table 0x570b4c
        },
    },
}


def build_of(prog):
    mem = prog.getMemory()
    base = prog.getImageBase()
    lfanew = mem.getInt(base.add(0x3c))
    ts = mem.getInt(base.add(lfanew + 8)) & 0xFFFFFFFF
    if ts not in BUILDS:
        raise Exception('unknown build: PE timestamp 0x%08x; add it to discovery/verdicts.py' % ts)
    return BUILDS[ts]


def verdicts(prog):
    module = prog.getName().split('.')[0].lower()
    key = (module, build_of(prog))
    if key not in VERDICTS:
        raise Exception('no manual verdicts for %s %s; add them to discovery/verdicts.py' % key)
    return VERDICTS[key]
