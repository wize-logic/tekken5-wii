#!/usr/bin/env python3
"""tk5_archive.py - list, extract and verify the data archives of Tekken 5 (PS2, USA, SLUS-21059).

Usage
  tk5_archive.py list    <iso> [--only ARCH] [--depth N] [--flat]
  tk5_archive.py extract <iso> <outdir> [--only ARCH] [--kinds k1,k2] [--depth N]
  tk5_archive.py verify  <iso> [--aot DIR]
  tk5_archive.py modules <iso>          (the EE code modules and where they load)
  tk5_archive.py ee-images <iso> <dir>  (the modules the boot program unpacks, as eerecomp --aot takes them)

ARCH is one of TK5DATA0 TK5DATA1 TK5DATA2 TK5DATA3 TK5DATA4 TK5DATA5 IRXARC IOPRP300.
Python 3 standard library only.  Everything comes from the disc image: the tables
that describe TK5DATA0/1/2 live inside code modules that are themselves packed in
TK5DATA3, so the tool unpacks those first.

Everything below was found in the game's MIPS code (addresses are EE virtual
addresses; "e5" means TK5DATA3 entry 5 once unpacked, loaded at 0x1F0180, etc.).

THE COMPRESSION ("TK5 LZ")
  Decoder: SLUS_210.59 0xD06010; the same routine is in e5 0x1F1250, e6 0x4884D0,
  Tekken 1/2/3 and StarBlade (its 'andi 0x7FF' at 0x10AE04, 0x141FB0, 0x1A5F30,
  0x100998), and in TK5DATA4 at 0x1E73800 (stored XOR 0xFF0FFF0F at 0x1E1C740,
  copied and un-XORed at run time by 0x1E00658).  Devil Within has none.
    loop:  f = next byte;  if f == 0: end
           while f >= 2:                     # bit 7 above the last flag is a sentinel
               if f & 1: copy one literal byte
               else:     v = big-endian u16 (2 bytes)
                         off = v & 0x7FF (0 means 0x800), len = v >> 11 (0 means 32)
                         copy len bytes from out[-off] (byte by byte, may overlap)
               f >>= 1
  So each flag byte carries up to 7 flags, LSB first, and a flag byte of 0 ends the
  stream.  There is no header and no size field: the caller knows what is packed.

THE ENCRYPTION (TK5DATA0, TK5DATA1)
  e5 0x23F510 (a0 = key = the entry's index in its table, a1 = buffer, a2 = size):
  for every 2048-byte sector: k = key; for each u32 w: w ^= k; k = k*5 + 3 (mod 2^32).
  The key restarts at every sector, the last partial sector too.  After decrypting,
  e5 0x23F260 sums the u32 words and compares with the table at e5 0x46E9B8[index]
  (TK5DATA1).

ISO files (root directory)
  SLUS_210.59   boot ELF.  crt0 0x10017C calls 0xD060D0, which opens TK5DATA3,
                reads entry 5 (seek 0x2C) and unpacks it to 0x1F0180, entry 6
                (seek 0x34) to 0x488000 (0xD06298, 0xD06338), then calls main()
                at 0x1F0790 (in e5).  e5/e6 are the rest of the same program (gp
                0x158870 is SLUS's); the ELF's NOBITS segment .dmh (0x488000, phys
                0x72D5F3 = 0x488000 + unpacked size of e6) is the e6 window.
  TK5DATA3.BIN  Header (SLUS 0xD061F4..0xD06290): u32 n=10, n x (u32 offset, u32 size),
                offsets in bytes from the file start.
                  0..4  TK5 LZ packed ELFs (linked at 0x100000): Tekken, Tekken 2,
                        Tekken 3, StarBlade, Devil Within.  Loaded by TK5DATA4.
                  5     TK5 LZ packed raw image, base 0x1F0180 (main module).
                  6     TK5 LZ packed raw image, base 0x488000 (second module: EE
                        code up to ~0x515A3C, then 20 IRX images from 0x58AAC0
                        that the game hands to the IOP from EE memory).
                  7     "NFS": files of Tekken 1/2/3 (all three seek 0x3C = entry 7:
                        e0 0x10C908, e1 0x101530, e2 0x181570): u32 n, then n records
                        u32 reclen, name (NUL padded, reclen-8 bytes), u32 offset,
                        u32 size (offset from the entry start).
                  8     table (format "TBL", below) read by StarBlade (TOC slot
                        0x97AC44 read at e3 0x100DC4; sub-parsers e3 0x100C20,
                        0x100BF0, 0x1009E0, 0x100B80).
                  9     TBL of 10 PCM streams (no reader found in the code here).
  TK5DATA5.BIN  byte-identical copy of TK5DATA3 (same md5); not referenced by name.
  TK5DATA4.BIN  plain ELF linked at 0x1E00000 (entry 0x1E0001C): the arcade launcher.
                e5 0x2ED63C does LoadExecPS2("cdrom0:\\TK5DATA4.BIN;1", argv); the
                launcher maps argv[1][2] '1','2','3','s','d' to TK5DATA3 entry 0..4
                (0x1E003D4..), reads it to 0xA00400 (0x1E005F0), unpacks it with the
                XORed LZ copy, loads the ELF segments (0x1E007C0) and runs it
                (0x1E00848).
  TK5DATA1.BIN  no header.  Table in e5 at 0x46B730: 1571 x (u32 sector, u32 size);
                size 0 = unused, size 0xFFFFFFFF = alias of the next real entry
                (the reader rejects it).  Lookup e5 0x23F378 (archive 1: 0x46B730,
                archive 2: 0x46E848), reader state machine e5 0x23F5C0..0x23F7B0,
                file names "cd:\\TK5DATA1.BIN;1" at 0x46B700.  Entries are encrypted
                (above), except entries 30..71 ("NPSF" sound streams, which the IOP
                streams by sector: e5 0x249078 -> 0x23FDB8, index table 0x3AF798):
                those are stored plain, and the checksum table says which is which
                (sum after decrypting matches for 1309 entries, sum of the raw bytes
                for those 42).  Many entries are TK5 LZ packed (the game unpacks them after
                loading, e.g. e5 0x28AE70, 0x291CDC, 0x29631C, 0x29663C, 0x2A5404,
                0x2EE06C), or TBL containers.
  TK5DATA0.BIN  no header.  Table in e5 at 0x46E848: entries 1..44 (u32 sector,
                u32 size); 0 and 45 are sentinels.  Encrypted with key = index.
                Streams read 9 sectors at a time: chunks of 0x4800 = 0x400 header
                (u32 at +8 = payload bytes used, 0x4400 or 0x4000; u32 at +0x10 a
                hash) + payload (the movies; opened via e5 0x2400C8 -> 0x23FD08).
  TK5DATA2.BIN  "romD" (Devil Within's files).  The directory is in Devil Within's
                ELF (TK5DATA3 entry 4) at 0x362900: 0x146 records of (u32 sum of the
                name's bytes, u32 name offset into the strings at 0x363D60, u32 offset
                in TK5DATA2, u32 size); lookup e4 0x20EEB0, opened as "cd:tk5data2.bin"
                (e4 0x134A00); romD+0xC = 0x4205C0C3 (returned by e4 0x20EE98).
  IRXARC.BIN    IOP modules: u32 n at 0; records from 0x40: +0 u32 size, +4 u32 arg
                size, +0x10 name (a leading '*' or '-' changes how it loads), +0x40
                args, +0x140 module; next record at +0x140+size.  Read whole by e5
                0x331310, parsed and loaded (SifLoadModuleBuffer) by e5 0x334C00.
  IOPRP300.IMG  IOP replacement image: standard ROMDIR (16-byte records name[10],
                u16 extinfo, u32 size; data 16-byte aligned from offset 0).

Nested formats (found by their shape and confirmed by the code that walks them)
  TBL   u32 n, then n x (u32 offset, u32 size), offsets from the container start;
        the header is padded (16, 0x80 or 0x800).  TK5DATA3 itself, its entries 8/9,
        many TK5DATA1 entries, "*.arc", "irx.pak", "romdata.arc".
  BDPK  Devil Within ".pak": 0x80 header ("BDPK", u32 n, u32 total size), then n
        records of 0x80: "BD", u16, u32, u32 size, u32 0, u32 data offset, name.
  Leaf kinds the listing reports: ee-elf, iop-irx, ee-image (raw EE code image),
  mips-code (R3000-style code, e.g. the arcade boards' program ROMs), tim2
  (texture), vif (contains chains of VIF packets: model/DMA data), ipu (movie),
  mpeg-ps (".pss" movie), tk5strm ("TK5STRM0" audio), npsf ("NPSF" sound stream),
  nstream (0x4800-chunk stream),
  adpcm (SPU2 ADPCM body), pcm16 (16-bit PCM), text, tk5resu ("TK5RESU1"), com ("COM" tables), zero,
  unknown.
"""

import hashlib
import os
import re
import struct
import sys

SECTOR = 2048

# ---------------------------------------------------------------------------
# TK5 LZ

_FLAGBITS = []
for _f in range(256):
    bits = []
    g = _f
    while g >= 2:
        bits.append(g & 1)
        g >>= 1
    _FLAGBITS.append(tuple(bits))


def lz_unpack(src, pos=0, end=None):
    """Decode one TK5 LZ stream starting at src[pos].  Returns (bytes, end_pos)."""
    out = bytearray()
    n = len(src) if end is None else end
    fb = _FLAGBITS
    app = out.append
    while pos < n:
        f = src[pos]
        pos += 1
        if f == 0:
            break
        if f == 0xFF:                      # 7 literals
            out += src[pos:pos + 7]
            pos += 7
            continue
        for bit in fb[f]:
            if bit:
                app(src[pos])
                pos += 1
            else:
                v = (src[pos] << 8) | src[pos + 1]
                pos += 2
                off = (v & 0x7FF) or 0x800
                ln = (v >> 11) or 32
                s = len(out) - off
                if s < 0:
                    raise ValueError('back reference before the start')
                if off >= ln:
                    out += out[s:s + ln]
                else:                       # overlapping: repeat the period
                    out += (bytes(out[s:]) * (ln // off + 1))[:ln]
    return bytes(out), pos


def lz_probe(src, maxout=1 << 28):
    """Strict test that the whole of src is one TK5 LZ stream (trailing zero padding
    allowed).  Returns the unpacked size or None.  Cheap: it does not build output."""
    n = len(src)
    if n < 3:
        return None
    pos = 0
    o = 0
    fb = _FLAGBITS
    try:
        while pos < n:
            f = src[pos]
            pos += 1
            if f == 0:
                rest = src[pos:]
                # padding after the end: zeros up to a sector, or a few filler bytes (0xAB in Tekken 3)
                pad_ok = (len(rest) < SECTOR and not rest.strip(b'\0')) or (len(rest) < 16 and len(set(rest)) == 1)
                if pad_ok and o > n:
                    return o
                return None
            for bit in fb[f]:
                if bit:
                    o += 1
                    pos += 1
                else:
                    v = (src[pos] << 8) | src[pos + 1]
                    pos += 2
                    off = (v & 0x7FF) or 0x800
                    if off > o:
                        return None
                    o += (v >> 11) or 32
            if o > maxout:
                return None
    except IndexError:
        return None
    return None


# ---------------------------------------------------------------------------
# TK5DATA0/1 encryption

_KS = {}


def _keystream(key):
    ks = _KS.get(key)
    if ks is None:
        w = []
        k = key & 0xFFFFFFFF
        for _ in range(SECTOR // 4):
            w.append(k)
            k = (k * 5 + 3) & 0xFFFFFFFF
        ks = struct.pack('<512I', *w)
        _KS[key] = ks
    return ks


def decrypt(data, key):
    """data must start on a sector boundary of the entry."""
    n = len(data)
    if n == 0:
        return b''
    ks = _keystream(key)
    full = ks * (n // SECTOR) + ks[:n % SECTOR]
    return (int.from_bytes(data, 'little') ^ int.from_bytes(full, 'little')).to_bytes(n, 'little')


def word_sum(data):
    """e5 0x23F260: sum of the size/4 whole words (a partial last word is not counted)."""
    n = len(data) // 4
    return (sum(struct.unpack_from('<%dI' % n, data)) if n else 0) & 0xFFFFFFFF


# ---------------------------------------------------------------------------
# ISO9660 (root directory only is needed)

class Disc:
    def __init__(self, path):
        self.fd = os.open(path, os.O_RDONLY)
        pvd = self._pread(16 * SECTOR, SECTOR)
        if pvd[1:6] != b'CD001':
            raise SystemExit('%s: not an ISO9660 image' % path)
        root = pvd[156:156 + 34]
        lba, size = struct.unpack_from('<I', root, 2)[0], struct.unpack_from('<I', root, 10)[0]
        self.files = {}
        d = self._pread(lba * SECTOR, size)
        p = 0
        while p < len(d):
            ln = d[p]
            if ln == 0:
                p = (p // SECTOR + 1) * SECTOR
                continue
            ext, sz = struct.unpack_from('<I', d, p + 2)[0], struct.unpack_from('<I', d, p + 10)[0]
            nl = d[p + 32]
            name = d[p + 33:p + 33 + nl].decode('ascii', 'replace').split(';')[0]
            if name not in ('\0', '\1'):
                self.files[name.upper()] = (ext, sz)
            p += ln

    def file(self, name):
        if name not in self.files:
            raise SystemExit('no %s on the disc' % name)
        return self.files[name]

    def read(self, name, off, n):
        lba, size = self.file(name)
        off = max(0, off)
        n = max(0, min(n, size - off))
        return self._pread(lba * SECTOR + off, n)

    def _pread(self, a, n):
        out = []
        while n > 0:
            b = os.pread(self.fd, min(n, 1 << 30), a)
            if not b:
                break
            out.append(b)
            a += len(b)
            n -= len(b)
        return b''.join(out) if len(out) != 1 else out[0]


# ---------------------------------------------------------------------------
# Classification

def _printable(b):
    if not b:
        return False
    good = sum(1 for c in b if 32 <= c < 127 or c in (9, 10, 13) or c >= 0x80)
    return good >= 0.97 * len(b)


_VIF_RE = re.compile(rb'[\x01-\x10][\x01-\x10]\x00\x01..[\x01-\xff][\x60-\x7f\xe0-\xff]', re.S)
_SP_RE = re.compile(rb'[\x00-\xff][\x80-\xff]\xbd\x27', re.S)


def _vif_chain(w, i, n):
    """Number of well-formed VIF codes in a row starting at word i (stops at 64)."""
    count = 0
    unpack = other = False
    while i < n and count < 64:
        x = w[i]
        cmd = (x >> 24) & 0x7F
        num = (x >> 16) & 0xFF
        imm = x & 0xFFFF
        if cmd in (0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x10, 0x11, 0x13, 0x14, 0x15, 0x17):
            if cmd in (0x00, 0x10, 0x11, 0x13) and x & 0x00FFFFFF:
                break
            if cmd in (0x14, 0x15, 0x17, 0x10, 0x11, 0x13):
                other = True
            i += 1
        elif cmd == 0x20:
            i += 2
        elif cmd in (0x30, 0x31):
            i += 5
            other = True
        elif cmd == 0x4A:
            i += 1 + 2 * (num or 256)
        elif cmd in (0x50, 0x51):
            i += 1 + 4 * (imm or 65536)
            other = True
        elif cmd >= 0x60:
            vn, vl = (cmd >> 2) & 3, cmd & 3
            if vl == 3 and vn != 3:
                break
            bits = (num or 256) * (vn + 1) * (32 >> vl)
            i += 1 + (bits + 31) // 32
            unpack = True
        else:
            break
        count += 1
    return count if unpack and other else 0


def _vif_score(d, limit=1 << 24):
    """Chains of at least 6 well-formed VIF codes that start with STCYCL and include
    an UNPACK and an MSCAL/FLUSH/STROW/DIRECT: the shape of PS2 VIF1 packets."""
    n = min(len(d), limit) // 4
    if n < 16:
        return 0
    w = struct.unpack_from('<%dI' % n, d)
    chains = 0
    tried = 0
    for m in _VIF_RE.finditer(d, 0, n * 4):
        if m.start() & 3:
            continue
        tried += 1
        if _vif_chain(w, m.start() // 4, n) >= 6:
            chains += 1
        if tried >= 400:
            break
    return chains


def _pcm16(d):
    """Smooth 16-bit samples (mono or interleaved stereo): neighbouring samples close."""
    n = min(len(d), 1 << 17) // 2
    if n < 4096:
        return False
    x = struct.unpack_from('<%dh' % n, d)
    mag = sum(abs(v) for v in x) / n
    if mag < 24:
        return False
    for step in (1, 2):
        dif = sum(abs(x[i] - x[i - step]) for i in range(step, n)) / (n - step)
        if dif < 0.35 * mag:
            return True
    return False


def _code_score(d):
    """jr ra and 'addiu sp, sp, -N' counts: dense in MIPS code, rare elsewhere."""
    jr = sum(1 for m in re.finditer(rb'\x08\x00\xe0\x03', d) if not m.start() & 3)
    sp = sum(1 for m in _SP_RE.finditer(d) if not m.start() & 3)
    return jr, sp


def _adpcm(d):
    if len(d) < 64 or d[:16].strip(b'\0'):
        return False
    ok = 0
    for o in range(16, min(len(d), 16 * 33), 16):
        sh, fl = d[o] & 0x0F, d[o] >> 4
        if sh <= 12 and fl <= 4 and d[o + 1] in (0, 1, 2, 3, 4, 6, 7):
            ok += 1
    return ok >= 0.9 * ((min(len(d), 16 * 33) - 16) // 16)


def is_irx(d):
    if d[:4] != b'\x7fELF':
        return False
    et = struct.unpack_from('<H', d, 16)[0]
    if et == 0xFF80:
        return True
    phoff, phnum = struct.unpack_from('<I', d, 28)[0], struct.unpack_from('<H', d, 44)[0]
    for i in range(min(phnum, 16)):
        if phoff + 32 * i + 4 <= len(d) and struct.unpack_from('<I', d, phoff + 32 * i)[0] == 0x70000080:
            return True
    return False


def elf_info(d):
    entry = struct.unpack_from('<I', d, 24)[0]
    phoff, phnum = struct.unpack_from('<I', d, 28)[0], struct.unpack_from('<H', d, 44)[0]
    segs = []
    for i in range(phnum):
        t, off, va, pa, fs, ms = struct.unpack_from('<6I', d, phoff + 32 * i)
        if t == 1 and ms:
            segs.append((va, fs, ms))
    return entry, segs


def classify_leaf(d):
    """kind, note for bytes that are not a container."""
    if not d:
        return 'empty', ''
    h = d[:16]
    if h[:4] == b'\x7fELF':
        if is_irx(d):
            return 'iop-irx', ''
        entry, segs = elf_info(d)
        return 'ee-elf', 'entry %08X load %s' % (entry, ' '.join('%08X+%X' % (a, m) for a, _, m in segs))
    if h[:4] == b'TIM2':
        return 'tim2', ''
    if h[:4] == b'ipum':
        return 'ipu', ''
    if h[:4] == b'\x00\x00\x01\xba':
        return 'mpeg-ps', ''
    if h[:8] == b'TK5STRM0':
        return 'tk5strm', ''
    if h[:8] == b'TK5RESU1':
        return 'tk5resu', ''
    if h[:4] == b'VAGp':
        return 'vag', ''
    if h[:4] in (b'COM ', b'COM\0') or h[4:8] in (b'COM ', b'COM\0'):
        return 'com', ''
    if h[:4] == b'NPSF':
        return 'npsf', ''
    if len(d) >= 0x4810 and h[4:8] == bytes(4) and h[12:16] == bytes(4) and struct.unpack_from('<I', d, 0)[0] < 16 \
            and 0 < struct.unpack_from('<I', d, 8)[0] <= 0x4400 and d[0x4804:0x4808] == bytes(4) \
            and 0 < struct.unpack_from('<I', d, 0x4808)[0] <= 0x4400:
        return 'nstream', '0x4800-byte chunks: 0x400 header (u32 +8 = 0x%X bytes used) + payload' % struct.unpack_from('<I', d, 8)[0]
    if not d.strip(b'\0'):
        return 'zero', ''
    jr, sp = _code_score(d)
    if jr >= 16 and sp >= 16 and jr * 4096 >= len(d):
        sd = sum(1 for m in re.finditer(rb'..\xbf\xff', d, re.S) if not m.start() & 3)
        sw = sum(1 for m in re.finditer(rb'..\xbf\xaf', d, re.S) if not m.start() & 3)
        if sd > sw:
            return 'ee-image', 'EE code (%d jr ra, ra saved with sd)' % jr
        return 'mips-code', 'R3000-style code (%d jr ra, ra saved with sw)' % jr
    v = _vif_score(d)
    if v >= 2:
        return 'vif', '%d VIF packet chains' % v
    if _printable(d[:4096]):
        return 'text', ''
    if _adpcm(d):
        return 'adpcm', ''
    if _pcm16(d):
        return 'pcm16', ''
    if all(48 <= c < 123 for c in h[:4]):
        return 'unknown', 'magic %r' % h[:4].decode()
    return 'unknown', h.hex()


# ---------------------------------------------------------------------------
# Container parsers.  Each returns a list of (name, offset, size) or None.

def parse_tbl(d, minfill=0.5):
    if len(d) < 12:
        return None
    n = struct.unpack_from('<I', d)[0]
    if not 1 <= n <= 20000 or 4 + 8 * n > len(d):
        return None
    ents = [struct.unpack_from('<II', d, 4 + 8 * i) for i in range(n)]
    hdr = 4 + 8 * n
    prev = hdr
    used = 0
    for off, size in ents:
        if size == 0:
            continue
        if off < prev or off + size > len(d) or off - prev >= 0x800 + 0x800 * (prev == hdr):
            return None
        prev = off + size
        used += size
    if used == 0 or used < minfill * (len(d) - hdr) or len(d) - prev >= 0x800:
        return None
    first = next(off for off, size in ents if size)
    if first > max(0x800, ((hdr + 0x7FF) & ~0x7FF)):
        return None
    return [('%03d' % i, off, size) for i, (off, size) in enumerate(ents)]


def parse_nfs(d):
    if len(d) < 32:
        return None
    n = struct.unpack_from('<I', d)[0]
    if not 1 <= n <= 4096:
        return None
    p = 4
    out = []
    for i in range(n):
        if p + 4 > len(d):
            return None
        ln = struct.unpack_from('<I', d, p)[0]
        if not 12 <= ln <= 0x108 or p + 4 + ln > len(d):
            return None
        raw = d[p + 4:p + 4 + ln - 8]
        name = raw.split(b'\0')[0]
        if not name or not all(32 < c < 127 for c in name):
            return None
        off, size = struct.unpack_from('<II', d, p + 4 + ln - 8)
        if off + size > len(d):
            return None
        out.append(('%03d_%s' % (i, name.decode()), off, size))
        p += 4 + ln
    return out


def parse_bdpk(d):
    if d[:4] != b'BDPK' or len(d) < 0x80:
        return None
    n, total = struct.unpack_from('<II', d, 4)
    out = []
    for i in range(n):
        r = 0x80 + 0x80 * i
        if r + 0x80 > len(d) or d[r:r + 2] != b'BD':
            return None
        size, zero, off = struct.unpack_from('<III', d, r + 8)
        name = d[r + 0x14:r + 0x80].split(b'\0')[0].decode('ascii', 'replace')
        if off + size > len(d):
            return None
        out.append(('%03d_%s' % (i, name.replace('/', '_')), off, size))
    return out


def parse_irxarc(d):
    n = struct.unpack_from('<I', d)[0]
    p = 0x40
    out = []
    for i in range(n):
        size = struct.unpack_from('<I', d, p)[0]
        name = d[p + 0x10:p + 0x40].split(b'\0')[0].decode('ascii', 'replace')
        out.append(('%03d_%s' % (i, name.lstrip('*-')), p + 0x140, size))
        p += 0x140 + size
    return out


def parse_romdir(d):
    if d[:5] != b'RESET':
        return None
    out = []
    p = 0
    off = 0
    i = 0
    while p + 16 <= len(d):
        name = d[p:p + 10].split(b'\0')[0]
        if not name:
            break
        size = struct.unpack_from('<I', d, p + 12)[0]
        out.append(('%03d_%s' % (i, name.decode('ascii', 'replace')), off, size))
        off += (size + 15) & ~15
        p += 16
        i += 1
    return out


# ---------------------------------------------------------------------------
# Nodes

class Node:
    """One file in the tree.  data() gives its unpacked bytes (decrypted, unpacked)."""
    __slots__ = ('arch', 'path', 'offset', 'packed', 'size', 'comp', 'kind', 'note', 'children', '_data', 'stream')

    def __init__(self, arch, path, offset, packed, data=None, comp='', kind='', note='', stream=None):
        self.arch, self.path, self.offset, self.packed = arch, path, offset, packed
        self.comp, self.kind, self.note = comp, kind, note
        self.children = []
        self._data = data
        self.size = len(data) if data is not None else packed
        self.stream = stream            # for huge leaves: a function yielding chunks


BIG = 48 << 20        # leaves larger than this are streamed and only classified by their head


def expand(node, data, depth, maxdepth, known=None):
    """Classify `data` (the node's bytes) and recurse into containers."""
    node._data = data
    node.size = len(data)
    if known:
        node.kind, node.note = known
        return
    if depth < maxdepth and len(data) >= 3 and data[0] != 0:
        u = lz_probe(data)
        if u:
            out, _ = lz_unpack(data)
            node.comp = (node.comp + '+lz') if node.comp else 'lz'
            node.size = len(out)
            node._data = out
            data = out
    for kind, parser in (('bdpk', parse_bdpk), ('nfs', parse_nfs), ('tbl', parse_tbl)):
        if depth >= maxdepth:
            break
        try:
            ents = parser(data)
        except (struct.error, ValueError):
            ents = None
        if ents:
            node.kind = kind
            node.note = '%d entries' % len(ents)
            for name, off, size in ents:
                c = Node(node.arch, node.path + '/' + name, off, size)
                node.children.append(c)
                if size in (0, 0xFFFFFFFF):
                    c.kind = 'empty'
                    c.size = 0
                    continue
                expand(c, data[off:off + size], depth + 1, maxdepth)
            return
    node.kind, node.note = classify_leaf(data)


class Game:
    """Reads everything once: TK5DATA3 TOC and the code modules that hold the other tables."""

    def __init__(self, iso, maxdepth=6):
        self.disc = Disc(iso)
        self.maxdepth = maxdepth
        h = self.disc.read('TK5DATA3.BIN', 0, SECTOR)
        n = struct.unpack_from('<I', h)[0]
        self.d3toc = [struct.unpack_from('<II', h, 4 + 8 * i) for i in range(n)]
        self._mods = {}

    def d3entry(self, i):
        off, size = self.d3toc[i]
        return self.disc.read('TK5DATA3.BIN', off, size)

    def module(self, i):
        """TK5DATA3 entry i unpacked."""
        if i not in self._mods:
            self._mods[i] = lz_unpack(self.d3entry(i))[0]
        return self._mods[i]

    # e5 tables ------------------------------------------------------------
    E5_BASE = 0x1F0180
    D1_TOC, D1_COUNT, D0_TOC, D0_COUNT, D1_SUM = 0x46B730, 1571, 0x46E848, 46, 0x46E9B8

    def _e5(self, a, n):
        m = self.module(5)
        return m[a - self.E5_BASE:a - self.E5_BASE + n]

    def d1_table(self):
        if self._e5(0x46B700, 18) != b'cd:\\TK5DATA1.BIN;1':
            raise SystemExit('main module does not look like SLUS-21059\'s (TK5DATA1 name not at 0x46B700)')
        t = self._e5(self.D1_TOC, 8 * self.D1_COUNT)
        s = self._e5(self.D1_SUM, 4 * self.D1_COUNT)
        return [struct.unpack_from('<II', t, 8 * i) + (struct.unpack_from('<I', s, 4 * i)[0],) for i in range(self.D1_COUNT)]

    def d0_table(self):
        t = self._e5(self.D0_TOC, 8 * self.D0_COUNT)
        return [struct.unpack_from('<II', t, 8 * i) for i in range(self.D0_COUNT)]

    # e4 table ---------------------------------------------------------------
    def d2_table(self):
        e4 = self.module(4)
        B = 0xFF000                     # ELF file offset = address - 0xFF000 (one LOAD at 0x1000 -> 0x100000)
        ents = []
        for i in range(0x146):
            h, no, off, size = struct.unpack_from('<4I', e4, 0x362900 - B + 16 * i)
            s = 0x363D60 - B + no
            name = e4[s:e4.index(b'\0', s)].decode('latin1')
            if sum(name.encode('latin1')) != h:
                raise SystemExit('TK5DATA2 directory in Devil Within does not check out at %d' % i)
            ents.append((name, off, size))
        return ents

    # archives -----------------------------------------------------------------
    ARCHS = ('TK5DATA3', 'TK5DATA5', 'TK5DATA4', 'TK5DATA1', 'TK5DATA0', 'TK5DATA2', 'IRXARC', 'IOPRP300')

    MODULE_INFO = {
        0: 'Tekken (1): ELF, run by TK5DATA4 for argv "..1"',
        1: 'Tekken 2: ELF, run by TK5DATA4 for argv "..2"',
        2: 'Tekken 3: ELF, run by TK5DATA4 for argv "..3"',
        3: 'StarBlade: ELF, run by TK5DATA4 for argv "..s"',
        4: 'Devil Within: ELF, run by TK5DATA4 for argv "..d"',
        5: 'main module, raw image at 0x1F0180 (SLUS 0xD06298), main() 0x1F0790',
        6: 'second module, raw image at 0x488000 (SLUS 0xD06338)',
        7: 'Tekken 1/2/3 files',
        8: 'StarBlade files',
        9: 'PCM streams',
    }

    def archive(self, name):
        """Yields top-level Nodes of one archive (expanded)."""
        md = self.maxdepth
        if name in ('TK5DATA3', 'TK5DATA5'):
            fname = name + '.BIN'
            if name == 'TK5DATA5':
                same = self.disc.read('TK5DATA5.BIN', 0, SECTOR) == self.disc.read('TK5DATA3.BIN', 0, SECTOR) \
                    and self.disc.file('TK5DATA5.BIN')[1] == self.disc.file('TK5DATA3.BIN')[1]
                yield Node(name, name, 0, self.disc.file(fname)[1], kind='copy',
                           note='same TOC and size as TK5DATA3 (verify: same md5)' if same else 'DIFFERS from TK5DATA3')
                return
            for i, (off, size) in enumerate(self.d3toc):
                nd = Node(name, '%s/%02d' % (name, i), off, size)
                info = self.MODULE_INFO.get(i, '')
                if i <= 6:
                    data = self.module(i)
                    nd.comp = 'lz'
                    expand(nd, data, 1, md, None if i <= 4 else ('ee-image', ''))
                    nd.note = (nd.note + '; ' if nd.note else '') + info
                else:
                    expand(nd, self.disc.read(fname, off, size), 1, md)
                    nd.note = info + '; ' + nd.note
                yield nd
        elif name == 'TK5DATA4':
            d = self.disc.read('TK5DATA4.BIN', 0, 1 << 30)
            nd = Node(name, name, 0, len(d))
            expand(nd, d, md, md)
            nd.note += '; arcade launcher (LoadExecPS2 from e5 0x2ED63C)'
            yield nd
        elif name == 'TK5DATA1':
            tab = self.d1_table()
            lba, fsize = self.disc.file('TK5DATA1.BIN')
            for i, (sec, size, csum) in enumerate(tab):
                off = sec * SECTOR
                nd = Node(name, '%s/%04d' % (name, i), off, size if size != 0xFFFFFFFF else 0, comp='enc')
                if size in (0, 0xFFFFFFFF):
                    nd.kind = 'empty' if size == 0 else 'alias'
                    nd.size = 0
                    nd.note = 'unused' if size == 0 else 'size -1: alias at sector 0x%X (reader rejects it)' % sec
                    nd.comp = ''
                    yield nd
                    continue
                yield self._encrypted(nd, 'TK5DATA1.BIN', off, size, i, csum)
        elif name == 'TK5DATA0':
            tab = self.d0_table()
            for i, (sec, size) in enumerate(tab):
                if size in (0, 0xFFFFFFFF) or i == 0:
                    continue
                off = sec * SECTOR
                nd = Node(name, '%s/%02d' % (name, i), off, size, comp='enc')
                yield self._encrypted(nd, 'TK5DATA0.BIN', off, size, i, None)
        elif name == 'TK5DATA2':
            for i, (fn, off, size) in enumerate(self.d2_table()):
                nd = Node(name, '%s/%03d_%s' % (name, i, fn.replace('/', '_') or 'noname'), off, size)
                expand(nd, self.disc.read('TK5DATA2.BIN', off, size), 1, md)
                yield nd
        elif name == 'IRXARC':
            d = self.disc.read('IRXARC.BIN', 0, 1 << 30)
            for nm, off, size in parse_irxarc(d):
                nd = Node(name, '%s/%s' % (name, nm), off, size)
                expand(nd, d[off:off + size], md, md)
                yield nd
        elif name == 'IOPRP300':
            d = self.disc.read('IOPRP300.IMG', 0, 1 << 30)
            for nm, off, size in parse_romdir(d):
                nd = Node(name, '%s/%s' % (name, nm), off, size)
                expand(nd, d[off:off + size], md, md)
                yield nd
        else:
            raise SystemExit('unknown archive ' + name)

    def _encrypted(self, nd, fname, off, size, key, csum):
        if size > BIG:
            head = decrypt(self.disc.read(fname, off, 0x10000), key)
            nd.kind, nd.note = classify_leaf(head)
            nd.note = ('%s; streamed, %d MB' % (nd.note, size >> 20)).lstrip('; ')

            def stream(fname=fname, off=off, size=size, key=key):
                step = 8 << 20
                for p in range(0, size, step):
                    yield decrypt(self.disc.read(fname, off + p, min(step, size - p)), key)
            nd.stream = stream
            return nd
        raw = self.disc.read(fname, off, size)
        data = decrypt(raw, key)
        if csum is not None:
            if word_sum(data) == csum:
                nd.note = 'sum ok'
            elif word_sum(raw) == csum:          # stored plain (NPSF sound, streamed by the IOP)
                data = raw
                nd.comp = ''
                nd.note = 'plain, sum ok'
            else:
                nd.note = 'SUM MISMATCH'
        note = nd.note
        expand(nd, data, 1, self.maxdepth)
        nd.note = '; '.join(x for x in (note, nd.note) if x)
        return nd


# ---------------------------------------------------------------------------
# commands

EXT = {'ee-elf': 'elf', 'iop-irx': 'irx', 'ee-image': 'bin', 'tim2': 'tm2', 'ipu': 'ipu', 'mpeg-ps': 'pss',
       'tk5strm': 'strm', 'text': 'txt', 'vag': 'vag', 'adpcm': 'adpcm', 'nstream': 'nstr', 'vif': 'vif', 'pcm16': 'pcm',
       'tk5resu': 'resu', 'com': 'com', 'tbl': 'tbl', 'nfs': 'nfs', 'bdpk': 'pak', 'npsf': 'npsf', 'mips-code': 'bin'}


def walk(node, depth=0):
    yield node, depth
    for c in node.children:
        yield from walk(c, depth + 1)


def args_opt(argv, flag, default=None):
    if flag in argv:
        i = argv.index(flag)
        v = argv[i + 1]
        del argv[i:i + 2]
        return v
    return default


def cmd_list(argv):
    only = args_opt(argv, '--only')
    depth = int(args_opt(argv, '--depth', '6'))
    flat = '--flat' in argv
    if flat:
        argv.remove('--flat')
    g = Game(argv[0], depth)
    stats = {}
    print('%-9s %-44s %10s %10s %10s %-7s %-9s %s' % ('archive', 'path', 'offset', 'packed', 'size', 'comp', 'kind', 'note'))
    for arch in Game.ARCHS:
        if only and arch != only:
            continue
        for top in g.archive(arch):
            for nd, dep in walk(top):
                if not flat or not nd.children:
                    print('%-9s %-44s %10X %10X %10X %-7s %-9s %s' % (arch, ('  ' * dep if not flat else '') + nd.path,
                                                                     nd.offset, nd.packed, nd.size, nd.comp or '-', nd.kind, nd.note))
                if not nd.children and arch != 'TK5DATA5':
                    k = stats.setdefault(nd.kind, [0, 0])
                    k[0] += 1
                    k[1] += nd.size
                nd._data = None
            sys.stdout.flush()
    print()
    print('leaf kinds (count, bytes unpacked):')
    for k, (c, b) in sorted(stats.items(), key=lambda kv: -kv[1][1]):
        print('  %-10s %6d %14d  (%.1f MB)' % (k, c, b, b / 1048576))


def cmd_extract(argv):
    only = args_opt(argv, '--only')
    kinds = args_opt(argv, '--kinds')
    kinds = set(kinds.split(',')) if kinds else None
    depth = int(args_opt(argv, '--depth', '6'))
    iso, outdir = argv[0], argv[1]
    g = Game(iso, depth)
    total = 0
    files = 0
    for arch in Game.ARCHS:
        if only and arch != only:
            continue
        if arch == 'TK5DATA5' and only != 'TK5DATA5':
            print('TK5DATA5: skipped, a copy of TK5DATA3 (use --only TK5DATA5 to write it anyway)')
            continue
        for top in g.archive(arch):
            if arch == 'TK5DATA5':
                top.path = 'TK5DATA5'
                fn = os.path.join(outdir, 'TK5DATA5.BIN')
                os.makedirs(outdir, exist_ok=True)
                with open(fn, 'wb') as f:
                    f.write(g.disc.read('TK5DATA5.BIN', 0, 1 << 31))
                continue
            for nd, dep in walk(top):
                if nd.kind in ('empty', 'alias'):
                    continue
                if kinds and nd.kind not in kinds:
                    continue
                # containers are written too (games load the whole thing), except big
                # archive-level ones (TK5DATA3 entries 7 and 9) whose children are the content
                if nd.children and nd.size > (64 << 20):
                    continue
                parts = nd.path.split('/')
                d = os.path.join(outdir, *[p + '.d' for p in parts[:-1]])
                os.makedirs(d, exist_ok=True)
                fn = os.path.join(d, parts[-1] + '.' + EXT.get(nd.kind, 'dat'))
                with open(fn, 'wb') as f:
                    if nd.stream:
                        for chunk in nd.stream():
                            f.write(chunk)
                    else:
                        f.write(nd._data if nd._data is not None else b'')
                total += nd.size
                files += 1
            for nd, _ in walk(top):
                nd._data = None
        print('%s done: %d files, %.1f MB so far' % (arch, files, total / 1048576))
        sys.stdout.flush()


def cmd_modules(argv):
    g = Game(argv[0])
    rows = []
    d4 = g.disc.read('TK5DATA4.BIN', 0, 1 << 30)
    e, segs = elf_info(d4)
    rows.append(('TK5DATA4.BIN', 'ELF', e, segs, 'arcade launcher; LoadExecPS2 by e5 0x2ED63C'))
    for i in range(7):
        m = g.module(i)
        if m[:4] == b'\x7fELF':
            e, segs = elf_info(m)
            rows.append(('TK5DATA3/%02d' % i, 'ELF (lz)', e, segs, Game.MODULE_INFO[i]))
        else:
            base = 0x1F0180 if i == 5 else 0x488000
            rows.append(('TK5DATA3/%02d' % i, 'image (lz)', None, [(base, len(m), len(m))], Game.MODULE_INFO[i]))
    for r in rows:
        print('%-14s %-11s entry %-8s %s  %s' % (r[0], r[1], '%08X' % r[2] if r[2] is not None else '-',
                                                ' '.join('%08X..%08X(file %X)' % (a, a + ms, fs) for a, fs, ms in r[3]), r[4]))


def cmd_ee_images(argv):
    """The translator's input for the code modules the boot program unpacks (eerecomp --aot <outdir>): each module's
    image as it lies in memory once unpacked, <base>_TK5DATA3_<entry>.bin, and beside it a .req with its base, sparse checks,
    and main() as an entry (the rest of its code eerecomp finds by searching the whole image)."""
    g = Game(argv[0])
    out = argv[1]
    os.makedirs(out, exist_ok=True)
    for i, base, entries in ((5, 0x1F0180, [0x1F0790]), (6, 0x488000, [])):
        m = bytes(g.module(i))
        m += bytes(-len(m) % 4)
        name = '%08X_TK5DATA3_%02d' % (base, i)  # (eerecomp's units are named a_<name>_..., and the natives lists by it)
        with open(os.path.join(out, name + '.bin'), 'wb') as f:
            f.write(m)
        with open(os.path.join(out, name + '.req'), 'w') as f:
            f.write('base %x\nsparse 1\n' % base + ''.join('entry %x\n' % e for e in entries))
        print('%s: TK5DATA3/%02d, %d bytes at %08X' % (name, i, len(m), base))


def cmd_verify(argv):
    aot = args_opt(argv, '--aot')
    g = Game(argv[0])
    ok = True
    # TK5DATA5 == TK5DATA3
    h = []
    for nm in ('TK5DATA3.BIN', 'TK5DATA5.BIN'):
        m = hashlib.md5()
        lba, size = g.disc.file(nm)
        for p in range(0, size, 64 << 20):
            m.update(g.disc.read(nm, p, 64 << 20))
        h.append(m.hexdigest())
    print('TK5DATA3 md5 %s, TK5DATA5 md5 %s: %s' % (h[0], h[1], 'identical' if h[0] == h[1] else 'DIFFERENT'))
    # TK5DATA1 checksums: decrypted, or plain
    bad = []
    nenc = nplain = 0
    for i, (sec, size, csum) in enumerate(g.d1_table()):
        if size in (0, 0xFFFFFFFF):
            continue
        se = sr = 0
        for p in range(0, size, 32 << 20):
            raw = g.disc.read('TK5DATA1.BIN', sec * SECTOR + p, min(32 << 20, size - p))
            if len(raw) & 3 and p + len(raw) < size:
                raise SystemExit('chunk not word aligned')
            se += word_sum(decrypt(raw, i))
            sr += word_sum(raw)
        if se & 0xFFFFFFFF == csum:
            nenc += 1
        elif sr & 0xFFFFFFFF == csum:
            nplain += 1
        else:
            bad.append(i)
            print('  TK5DATA1/%04d checksum %08X (raw %08X) != table %08X' % (i, se & 0xFFFFFFFF, sr & 0xFFFFFFFF, csum))
    print('TK5DATA1: checksums (table e5 0x46E9B8): %d match after decrypting, %d match stored plain, %d match neither'
          % (nenc, nplain, len(bad)))
    ok &= not bad
    # LZ streams of TK5DATA3 end exactly at their packed size
    for i in range(7):
        d = g.d3entry(i)
        out, end = lz_unpack(d)
        print('TK5DATA3/%02d: packed %X, stream ends at %X, unpacked %X' % (i, len(d), end, len(out)))
    if aot:
        mem = bytearray(0x800000)
        for i, base in ((5, 0x1F0180), (6, 0x488000)):
            m = g.module(i)
            mem[base:base + len(m)] = m
        for fn in sorted(os.listdir(aot)):
            if not fn.endswith('.bin'):
                continue
            try:
                base = int(fn[:8], 16)
            except ValueError:
                continue
            cap = open(os.path.join(aot, fn), 'rb').read()
            diff = [base + j for j in range(len(cap)) if cap[j] != mem[base + j]]
            print('%s: base %08X..%08X, %d bytes differ from TK5DATA3 05@1F0180 + 06@488000%s' % (
                fn, base, base + len(cap), len(diff), (' (%08X..%08X)' % (diff[0], diff[-1])) if diff else ''))
    print('verify', 'ok' if ok else 'FAILED')


def main():
    if len(sys.argv) < 3 or sys.argv[1] not in ('list', 'extract', 'verify', 'modules', 'ee-images'):
        print(__doc__.split('\n\n')[0] + '\n' + __doc__.split('\n\n')[1])
        sys.exit(2)
    argv = sys.argv[2:]
    {'list': cmd_list, 'extract': cmd_extract, 'verify': cmd_verify, 'modules': cmd_modules, 'ee-images': cmd_ee_images}[sys.argv[1]](argv)


if __name__ == '__main__':
    main()
