// What a submitted file is, from its contents rather than its name (spec: "Checks before a reviewer
// sees it"). It takes what the launcher's own converter reads: our .evn/.evo/.ev (a zip holding
// plugin.json), a Windows .rez, a zip, BinHex and MacBinary. It refuses programs, StuffIt, Compact
// Pro and disk images, encrypted zips, and paths that climb out of their folder.
//
// inspect(read, size) where read(offset, length) gives those bytes (a range read from R2).
// Answers {ok: true, kind, ...} or {ok: false, reason}.

const UNPACK = 'It’s a StuffIt, Compact Pro or disk image file. Unpack it and zip what’s inside.';
const PROGRAM = 'It holds a program or a script. Plug-ins can’t include those.';
// Programs and scripts, by name: Windows, Mac and Linux.
const PROGRAM_NAME = /\.(exe|dll|com|scr|msi|bat|cmd|ps1|vbs|vbe|js|jse|wsf|jar|sh|command|tool|app|dylib|so|pkg|mpkg|apk|ipa|deb|rpm|appimage|lnk|reg|hta|py|pl|rb)$/i;
const MAC_ARCHIVE_NAME = /\.(sit|sitx|sea|cpt|dmg|img|smi)$/i;
// Finder types for StuffIt and Compact Pro, as BinHex and MacBinary carry them.
const MAC_ARCHIVE_TYPE = new Set(['SIT!', 'SITD', 'SIT5', 'SITX', 'SIT7', 'PIT ', 'PACT', 'CPCT', 'dimg', 'udif', 'rohd']);
const MAC_PROGRAM_TYPE = new Set(['APPL', 'APPC', 'APPD', 'appe', 'cdev', 'INIT', 'dfil']);
// The game a Mac plug-in's Finder type names (MacRoman: ï is 0x95).
const GAME_TYPE = { 'Np\x95f': 'EV Nova', 'Op\x95f': 'EV Override', 'Mp\x95f': 'Escape Velocity' };

export async function inspect(read, size) {
  if (size <= 0) return no('It’s empty.');
  const head = await read(0, Math.min(size, 4096));
  const prog = programMagic(head);
  if (prog) return no(PROGRAM);
  if (startsWith(head, 'PK\x03\x04') || startsWith(head, 'PK\x05\x06')) return zip(read, size);
  if (startsWith(head, 'BRGR')) return { ok: true, kind: 'rez' };
  if (startsWith(head, 'SIT!') || startsWith(head, 'StuffIt (c)1997') || startsWith(head, 'StuffIt!')) return no(UNPACK);
  if (size > 512) {
    const tail = await read(size - 512, 512);
    if (latin(tail.subarray(0, 4)) === 'koly') return no(UNPACK);
  }
  const hqx = binhex(head);
  if (hqx) return hqx;
  const mb = macbinary(head, size);
  if (mb) return mb;
  return no('It isn’t a kind of file the launcher can read: .evn, .rez, .zip, BinHex or MacBinary.');
}

function no(reason) { return { ok: false, reason }; }

function latin(bytes) { let s = ''; for (const b of bytes) s += String.fromCharCode(b); return s; }
function startsWith(bytes, text) { return bytes.length >= text.length && latin(bytes.subarray(0, text.length)) === text; }
const u16 = (b, o) => b[o] | b[o + 1] << 8;
const u32 = (b, o) => (b[o] | b[o + 1] << 8 | b[o + 2] << 16 | b[o + 3] << 24) >>> 0;
const be32 = (b, o) => (b[o] << 24 | b[o + 1] << 16 | b[o + 2] << 8 | b[o + 3]) >>> 0;

// Windows (MZ), Linux (ELF), Mac (Mach-O, thin and fat) and scripts (#!).
function programMagic(b) {
  if (b.length < 4) return false;
  if (b[0] === 0x4d && b[1] === 0x5a) return true;
  if (b[0] === 0x7f && latin(b.subarray(1, 4)) === 'ELF') return true;
  const m = be32(b, 0);
  if ([0xfeedface, 0xfeedfacf, 0xcefaedfe, 0xcffaedfe, 0xcafebabe, 0xbebafeca].includes(m)) return true;
  return b[0] === 0x23 && b[1] === 0x21;
}

// A zip: its central directory lists every file. Ours holds plugin.json at the top.
async function zip(read, size) {
  const tailLen = Math.min(size, 65557);
  const tail = await read(size - tailLen, tailLen);
  let e = -1;
  for (let i = tail.length - 22; i >= 0; i--) {
    if (tail[i] === 0x50 && tail[i + 1] === 0x4b && tail[i + 2] === 5 && tail[i + 3] === 6) { e = i; break; }
  }
  if (e < 0) return no('The zip is damaged: its list of files is missing.');
  const count = u16(tail, e + 10), cdSize = u32(tail, e + 12), cdOff = u32(tail, e + 16);
  if (count === 0xffff || cdOff === 0xffffffff) return no('Zip64 files aren’t taken. Zip it again with a usual zip tool.');
  if (count === 0) return no('The zip is empty.');
  if (cdOff + cdSize > size || cdSize > 4 << 20) return no('The zip is damaged.');
  const cd = await read(cdOff, cdSize);
  const names = [];
  let p = 0, rez = 0, forks = 0, nested = 0, plugin = false;
  for (let i = 0; i < count; i++) {
    if (p + 46 > cd.length || u32(cd, p) !== 0x02014b50) return no('The zip is damaged.');
    const flags = u16(cd, p + 8), madeBy = cd[p + 5], nlen = u16(cd, p + 28), xlen = u16(cd, p + 30), clen = u16(cd, p + 32);
    const attrs = u32(cd, p + 38);
    const raw = cd.subarray(p + 46, p + 46 + nlen);
    const name = flags & 0x800 ? new TextDecoder().decode(raw) : macRoman(raw);
    p += 46 + nlen + xlen + clen;
    if (flags & 1) return no('The zip is encrypted. Send it without a password.');
    const parts = name.replace(/\\/g, '/').split('/');
    if (name.startsWith('/') || name.startsWith('\\') || /^[A-Za-z]:/.test(name) || parts.includes('..')) {
      return no('The zip has a path that climbs out of its folder: ' + name);
    }
    const dir = name.endsWith('/');
    const file = parts.filter(Boolean).pop() || '';
    if (parts.some(s => /\.app$/i.test(s)) || (!dir && PROGRAM_NAME.test(file))) return no(PROGRAM + ' (' + name + ')');
    // a Unix file marked as a program
    if (madeBy === 3 && !dir && (attrs >>> 16 & 0o170000) === 0o100000 && (attrs >>> 16 & 0o111)) return no(PROGRAM + ' (' + name + ')');
    if (!dir && MAC_ARCHIVE_NAME.test(file) && !file.startsWith('._')) return no(UNPACK + ' (' + name + ')');
    if (dir) continue;
    names.push(name);
    if (name === 'plugin.json') plugin = true;
    if (file.startsWith('._')) forks++;
    else if (/\.rez$/i.test(file)) rez++;
    else if (/\.(hqx|bin)$/i.test(file)) nested++;
  }
  if (!names.length) return no('The zip holds only folders.');
  return { ok: true, kind: plugin ? 'ours' : 'zip', files: names.length, rez, forks, nested };
}

// BinHex 4.0: the header, decoded, gives the file's name and Finder type.
const HQX = '!"#$%&\'()*+,-012345689@ABCDEFGHIJKLMNPQRSTUVXYZ[`abcdefhijklmpqr';
function binhex(head) {
  const text = latin(head);
  const at = text.indexOf('(This file must be converted with BinHex');
  if (at < 0) return null;
  const colon = text.indexOf(':', text.indexOf(')', at));
  if (colon < 0) return no('The BinHex file is damaged.');
  const six = [];
  for (let i = colon + 1; i < text.length && six.length < 400; i++) {
    const c = text[i];
    if (c === ':') break;
    const v = HQX.indexOf(c);
    if (v >= 0) six.push(v);
    else if (c !== '\r' && c !== '\n' && c !== '\t' && c !== ' ') return no('The BinHex file is damaged.');
  }
  const packed = [];
  for (let i = 0; i + 3 < six.length; i += 4) {
    const n = six[i] << 18 | six[i + 1] << 12 | six[i + 2] << 6 | six[i + 3];
    packed.push(n >> 16 & 255, n >> 8 & 255, n & 255);
  }
  const out = [];
  for (let i = 0; i < packed.length; i++) {
    if (packed[i] === 0x90 && i + 1 < packed.length) {
      const n = packed[++i];
      if (n === 0) out.push(0x90);
      else for (let k = 1; k < n; k++) out.push(out[out.length - 1]);
    } else out.push(packed[i]);
  }
  const nlen = out[0];
  if (!nlen || out.length < 1 + nlen + 1 + 8) return no('The BinHex file is damaged.');
  const type = latin(Uint8Array.from(out.slice(2 + nlen, 6 + nlen)));
  return finder(type, macRoman(Uint8Array.from(out.slice(1, 1 + nlen))), 'binhex');
}

// MacBinary I, II or III: a 128-byte header, then the data and resource forks.
function macbinary(h, size) {
  if (h.length < 128 || h[0] !== 0 || h[74] !== 0 || h[82] !== 0) return null;
  const nlen = h[1];
  if (nlen < 1 || nlen > 63) return null;
  const data = be32(h, 83), rsrc = be32(h, 87);
  if (128 + data + rsrc > size) return null;
  return finder(latin(h.subarray(65, 69)), macRoman(h.subarray(2, 2 + nlen)), 'macbinary');
}

function finder(type, name, kind) {
  if (MAC_PROGRAM_TYPE.has(type)) return no(PROGRAM);
  if (MAC_ARCHIVE_TYPE.has(type) || MAC_ARCHIVE_NAME.test(name)) return no(UNPACK);
  return { ok: true, kind, name, type, game: GAME_TYPE[type] || null };
}

// Mac file names in old zips and Mac headers are MacRoman. The part that matters here is ASCII;
// the rest keeps its byte as a Latin-1 character, which is enough for names shown to reviewers.
function macRoman(bytes) {
  const MR = 'ÄÅÇÉÑÖÜáàâäãåçéèêëíìîïñóòôöõúùûü†°¢£§•¶ß®©™´¨≠ÆØ∞±≤≥¥µ∂∑∏π∫ªºΩæø¿¡¬√ƒ≈∆«»… ÀÃÕŒœ–—“”‘’÷◊ÿŸ⁄€‹›ﬁﬂ‡·‚„‰ÂÊÁËÈÍÎÏÌÓÔÒÚÛÙıˆ˜¯˘˙˚¸˝˛ˇ';
  let s = '';
  for (const b of bytes) s += b < 128 ? String.fromCharCode(b) : MR[b - 128];
  return s;
}
