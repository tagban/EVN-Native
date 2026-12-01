"""Lists a 32-bit PE's imports, DLL by DLL (no dependencies).

  python3 tools/imports.py generated/images/ce-r4/EV_Nova.exe [--slots]

--slots also prints each import's IAT slot address (where the loader writes the function pointer).
"""
import struct
import sys


def sections(data):
    lfanew = struct.unpack_from('<I', data, 0x3C)[0]
    nsec = struct.unpack_from('<H', data, lfanew + 6)[0]
    optsz = struct.unpack_from('<H', data, lfanew + 20)[0]
    opt = lfanew + 24
    base = struct.unpack_from('<I', data, opt + 28)[0]
    out = []
    for i in range(nsec):
        s = opt + optsz + 40 * i
        name = data[s:s + 8].rstrip(b'\0').decode('latin-1')
        vsize, va, rsize, raw = struct.unpack_from('<IIII', data, s + 8)
        out.append((name, va, max(vsize, rsize), raw, rsize))
    return opt, base, out


def rva_to_off(secs, rva):
    for _, va, size, raw, rsize in secs:
        if va <= rva < va + size:
            if rva - va >= rsize:
                return None
            return raw + rva - va
    return None


def cstr(data, off):
    end = data.index(b'\0', off)
    return data[off:end].decode('latin-1')


def imports(data):
    opt, base, secs = sections(data)
    imp_rva, _ = struct.unpack_from('<II', data, opt + 96 + 8 * 1)
    out = []
    d = rva_to_off(secs, imp_rva)
    while True:
        oft, _, _, name_rva, ft = struct.unpack_from('<IIIII', data, d)
        if not name_rva:
            break
        dll = cstr(data, rva_to_off(secs, name_rva))
        thunks = oft or ft
        p = rva_to_off(secs, thunks)
        k = 0
        names = []
        while True:
            v = struct.unpack_from('<I', data, p + 4 * k)[0]
            if not v:
                break
            if v & 0x80000000:
                nm = '#%d' % (v & 0xFFFF)
            else:
                nm = cstr(data, rva_to_off(secs, v) + 2)
            names.append((base + ft + 4 * k, nm))
            k += 1
        out.append((dll, names))
        d += 20
    return out


def main():
    data = open(sys.argv[1], 'rb').read()
    slots = '--slots' in sys.argv
    total = 0
    for dll, names in imports(data):
        print('%s (%d)' % (dll, len(names)))
        for slot, nm in names:
            print(('  %08x %s' % (slot, nm)) if slots else ('  ' + nm))
        total += len(names)
    print('%d imports' % total)


if __name__ == '__main__':
    main()
