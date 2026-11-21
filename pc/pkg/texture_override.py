# SPDX-License-Identifier: GPL-3.0-or-later
#
# Build a minimal Frostbite Patch layer that fills one game texture with a solid colour (PS4 1.29, Gen4b).
# Reads an extracted Data folder (read-only), writes <out>/layout.toc (copy of Data's), the edited superbundle TOCs
# and <out>/Gen4b/configurations/layout/<package>/cas_NN.cas (raw CAS blocks, location patch=1). NN is the lowest
# archive index Data does not declare for that package, declared in the copied layout.toc: a patch archive with
# an index Data uses (cas_01) hides Data's own file for every read of that index, which left loads waiting forever
# (console, 2026-11-21). Same choice as ReSkate's mod_merge.cpp claim(). A solid fill is the same bytes in every
# block, so GNM tiling and mip padding do not matter. The texture header keeps everything but its two mip offsets
# (positions in the encoded chunk), moved to the raw blocks; the bundles that hold it get it, the pixel chunks and
# their manifest (unframed, sha1s updated) from the patch archive. Validated on console 2026-11-21 (White Tee
# magenta, Summer Camp loads).
# Ports: ReSkate Engine/Resource/toc.cpp (read_toc), binary_bundle.cpp (read/write_bundle_region,
# read_binary_bundle), cas_codec.cpp (encode_cas), texture.cpp (read_texture_header).
# Usage: python3 -I texture_override.py <Data dir> <out dir> <texture name> [RRGGBB]
#        python3 -I texture_override.py            (self-check)
import ctypes, hashlib, os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import tocnames

ENV = 0x22C
TEXTURE = 0x6BDE20BA
OOZ = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'tools', 'ooz', 'libooz.so')
be32 = lambda b, o: struct.unpack_from('>I', b, o)[0]

# --- layout.toc (DbObject), only what is needed to name the install packages ---
def leb(b, o):
    v = s = 0
    while True:
        c = b[o]; o += 1; v |= (c & 0x7F) << s; s += 7
        if c < 0x80: return v, o

def dbobj(b, o=0):
    t = b[o]; o += 1; name = None
    if not t & 0x80:
        e = b.index(b'\0', o); name = b[o:e].decode('latin1'); o = e + 1
    k = t & 0x1F
    if k in (1, 2):
        size, o = leb(b, o); end = o + size; kids = []
        while b[o]:
            n, v, o = dbobj(b, o); kids.append((n, v))
        return name, dict(kids) if k == 2 else [v for _, v in kids], end
    if k == 7: size, o = leb(b, o); return name, b[o:o + size - 1].decode('latin1'), o + size
    if k == 0x13: size, o = leb(b, o); return name, b[o:o + size], o + size
    if k == 6: return name, bool(b[o]), o + 1
    if k == 8: return name, struct.unpack_from('<i', b, o)[0], o + 4
    if k == 9: return name, struct.unpack_from('<q', b, o)[0], o + 8
    if k == 0xF: return name, b[o:o + 16].hex(), o + 16
    if k == 0x10: return name, b[o:o + 20].hex(), o + 20
    if k in (0xA, 0xB): return name, struct.unpack_from('<I', b, o)[0], o + 4
    raise ValueError('dbobject type %#x at %#x' % (t, o - 1))

def enc_leb(v):
    out = bytearray()
    while True:
        out.append((v & 0x7F) | (0x80 if v > 0x7F else 0)); v >>= 7
        if not v: return bytes(out)

def declare_archive(d, chunk, archive):
    """layout.toc bytes with (archive, chunk) added to layeredInstallChunkFiles, inside its install chunk group in
    archive order (ReSkate mod_merge.cpp declare()); the envelope is kept as is."""
    env = ENV if d[:4] == b'\0\xd1\xce\x01' else 0
    b = bytearray(d[env:]); o = 1
    if not b[0] & 0x80: o = b.index(b'\0', o) + 1
    root_at = o; root_size, o = leb(b, o)
    while b[o]:
        start, t = o, b[o]; o += 1
        name = None
        if not t & 0x80: e = b.index(b'\0', o); name = b[o:e].decode('latin1'); o = e + 1
        if name == 'layeredInstallChunkFiles' and t & 0x1F == 0x13:
            size, p = leb(b, o); table = b[p:p + size]; key = struct.pack('<I', chunk)
            at = first = None
            for i in range(0, len(table), 8):
                if table[i + 2:i + 6] != key: continue
                a = struct.unpack_from('<H', table, i)[0]
                assert a != archive, 'archive already declared'
                if first is None: first = i
                if a < archive: at = i + 8
            assert first is not None, 'install chunk %d has no layered archives' % chunk
            if at is None: at = first
            table[at:at] = struct.pack('<HIH', archive, chunk, 0)
            field = enc_leb(len(table)) + table
            grow = len(field) - (p + size - o)
            b[o:p + size] = field
            b[root_at:root_at + len(enc_leb(root_size))] = enc_leb(root_size + grow)
            return d[:env] + bytes(b)
        o = dbobj(b, start)[2]
    raise ValueError('layout.toc has no layeredInstallChunkFiles')

def packages(layout):
    """persistentIndex (u32, the installChunk of CAS ids) -> package folder, and the declared (archive, chunk) pairs."""
    d = open(layout, 'rb').read()
    L = dbobj(d[ENV:] if d[:4] == b'\0\xd1\xce\x01' else d)[1]
    dirs = {c['persistentIndex'] & 0xFFFFFFFF: c['name'] for c in L['installManifest']['installChunks']}
    t = L['layeredInstallChunkFiles'] + L.get('unlayeredInstallChunkFiles', b'')
    return dirs, {struct.unpack_from('<HI', t, 8 * i) for i in range(len(t) // 8)}

# --- superbundle TOC ---
def toc_bundles(d):
    b = d[ENV:]; bd, bc = be32(b, 4), be32(b, 8)
    names = list(tocnames.names(d))
    for i in range(bc):
        no, sf, ro = struct.unpack_from('>IIQ', b, bd + 16 * i)
        yield i, names[i], sf, ro

def toc_chunk(d, guid):
    """Byte offset (in the file) of the 4 data words of chunk `guid`, or None."""
    b = d[ENV:]; chg, cc, cdata = be32(b, 16), be32(b, 20), be32(b, 36)
    want = bytes.fromhex(guid)[::-1]
    for i in range(cc):
        o = chg + 20 * i
        if b[o:o + 16] == want:
            idx = struct.unpack_from('>i', b, o + 16)[0]
            return None if idx == -1 else ENV + cdata + 4 * (idx & 0xFFFFFF)
    return None

def cas_id(patch, chunk, archive): return (patch << 48) | (chunk << 16) | archive
def split_id(v): return (v >> 48) & 0xFF, (v >> 16) & 0xFFFFFFFF, v & 0xFFFF

# --- bundle region (binary_bundle.cpp) ---
def read_region(r):
    mo, ms, lo, total, do = struct.unpack_from('>iiIiI', r, 0)
    files, p, cur = [], do, None
    for i in range(total):
        f = r[lo + i]
        if f == 1:
            e = be32(r, p); p += 4; cur = cas_id(1 if e & 0xFF0000 else 0, (e >> 8) & 0xFF, e & 0xFF)
        elif f:
            cur = struct.unpack_from('>Q', r, p)[0]; p += 8
        off, size = struct.unpack_from('>II', r, p); p += 8
        files.append([cur, off, size])
    return files, r[mo:mo + ms] if ms else b''

def write_region(files, inline=b''):
    table, flags, prev = bytearray(), bytearray(), None
    for loc, off, size in files:
        if loc == prev: flags.append(0)
        else: flags.append(0x80); table += struct.pack('>Q', loc); prev = loc
        table += struct.pack('>II', off, size)
    if flags: flags[0] |= 0x04
    mo = 0x24 + len(table) if inline else 0
    lo = (mo + len(inline)) if inline else 0x24 + len(table)
    head = struct.pack('>iiIiIIIIi', mo, len(inline), lo, len(files), 0x24, 0x24, 0x24, 0, len(files))
    return head + bytes(table) + inline + bytes(flags)

# --- binary bundle manifest and texture header ---
def is_manifest(m): return len(m) > 8 and struct.unpack_from('<I', m, 4)[0] ^ 0x7065636E == 0xED1CEDB8

def manifest(m):
    total, ne, nr, nc, strings = struct.unpack_from('<5I', m, 8)
    assert is_manifest(m), 'not a little-endian binary bundle'
    strings += 4; p = 36 + 20 * total
    s = lambda off: m[strings + off:m.index(b'\0', strings + off)].decode('latin1')
    p += 8 * ne
    res = []
    for i in range(nr): res.append({'name': s(struct.unpack_from('<I', m, p)[0])}); p += 8
    for r in res: r['type'] = struct.unpack_from('<I', m, p)[0]; p += 4
    p += 24 * nr  # meta (16) and rid (8)
    chunks = []
    for i in range(nc):
        lo, ls = struct.unpack_from('<II', m, p + 16)
        chunks.append((m[p:p + 16].hex(), lo, ls)); p += 24
    return ne, res, chunks

def texture_header(h):
    fmt = struct.unpack_from('<i', h, 12)[0]
    o = 32 + (8 if len(h) == 180 else 4)
    sizes = struct.unpack_from('<15I', h, o + 16)
    return fmt, h[o:o + 16].hex(), struct.unpack_from('<I', h, o + 76)[0], h[30], sizes

# --- CAS blocks (cas_codec.cpp) ---
_ooz = None
def cas_decode(d):
    global _ooz
    out, o = bytearray(), 0
    while o < len(d):
        dec, comp, enc = be32(d, o) & 0xFFFFFF, d[o + 4], be32(d, o + 4) & 0xFFFFF; o += 8
        src = d[o:o + enc]; o += enc
        if comp == 0: out += src; continue
        if _ooz is None: _ooz = ctypes.CDLL(OOZ)
        buf = ctypes.create_string_buffer(dec + 0x40000)
        n = _ooz.Ooz_Decompress(src, len(src), buf, dec, 0, 0, 0, None, 0, None, None, None, 0, 0)
        if n != dec: raise ValueError('Oodle decode failed (%d != %d)' % (n, dec))
        out += buf.raw[:dec]
    return bytes(out)

def cas_raw(data):
    out = bytearray()
    for i in range(0, max(len(data), 1), 0x10000):
        blk = data[i:i + 0x10000]
        out += struct.pack('>Q', (len(blk) << 32) | (0x7 << 20) | len(blk)) + blk
    return bytes(out)

def decoded_at(enc, at):
    """Decoded position of the block that starts at byte `at` of an encoded chunk, or None."""
    o = dec = 0
    while o < at and o + 8 <= len(enc):
        dec += be32(enc, o) & 0xFFFFFF; o += 8 + (be32(enc, o + 4) & 0xFFFFF)
    return dec if o == at else None

# --- solid BC blocks ---
def bc1_block(r, g, b):
    c = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
    return struct.pack('<HHI', c, c, 0)

def bc7_block(r, g, b, a=255):
    # Mode 6: both endpoints = colour (7 bits + shared p-bit), all indices 0. The p-bit follows red's low bit.
    v, pos, p = 1 << 6, 7, r & 1
    for ch in (r, g, b, a):
        for _ in range(2): v |= (ch >> 1) << pos; pos += 7
    v |= p << pos | p << (pos + 1)
    return v.to_bytes(16, 'little')

def solid(fmt, size, rgb):
    if fmt in (54, 55): blk = bc1_block(*rgb)
    elif fmt in (66, 67): blk = bc7_block(*rgb)
    else: raise SystemExit('texture format %d not handled (BC1 54/55 and BC7 66/67 only)' % fmt)
    assert size % len(blk) == 0
    return blk * (size // len(blk))

# --- build ---
def build(data_dir, out, name, rgb):
    dirs, declared = packages(os.path.join(data_dir, 'layout.toc'))
    gen = os.path.join(data_dir, 'Gen4b')
    tocs = {f: open(os.path.join(gen, f), 'rb').read() for f in sorted(os.listdir(gen)) if f.endswith('.toc')}
    cas = lambda loc: os.path.join(gen, dirs[split_id(loc)[1]], 'cas_%02d.cas' % split_id(loc)[2])
    def read(loc, off, size):
        with open(cas(loc), 'rb') as f: f.seek(off); return f.read(size)

    header, users, skipped = None, [], []   # users: (toc, bundle index, region files, index of the first chunk file - 1, chunks)
    for tname, d in tocs.items():
        b = d[ENV:]
        for i, bname, sf, ro in toc_bundles(d):
            if sf >> 30 != 1: continue
            files, inline = read_region(b[ro:ro + (sf & 0x3FFFFFFF)])
            if inline or not files: continue
            m = read(*files[0])
            try:
                if not is_manifest(m): skipped.append(bname); continue   # the game stores manifests unframed
                ne, res, chunks = manifest(m)
            except (ValueError, AssertionError, struct.error):
                skipped.append(bname); continue
            tex = [k for k, r in enumerate(res) if r['name'] == name and r['type'] == TEXTURE]
            if tex and header is None:
                header = cas_decode(read(*files[1 + ne + tex[0]]))
                fmt, guid, csize, mips, sizes = texture_header(header)
                assert sum(sizes[:mips]) == csize, 'mip sizes do not add up to the chunk size'
            users.append((tname, i, files, m, [ne + k for k in tex], ne + len(res), chunks))
    if skipped: print('bundles with an unreadable manifest, not searched: %d (%s, ...)' % (len(skipped), skipped[0]))
    if header is None: raise SystemExit('texture %r not found' % name)
    print('texture %s: format %d, chunk %s, %d bytes, %d mips' % (name, fmt, guid, csize, mips))

    pixels = solid(fmt, csize, rgb)
    blob, where, loc = bytearray(), {}, None
    def put(data, framed=True):
        """(offset, size, sha1 of the stored bytes) of `data` stored once in the patch archive, in raw CAS blocks
        or, `framed` False, as is: the game stores every bundle manifest unframed (a framed one left the bundle
        unloaded, a crash at 0x7cb047a, 2026-11-21)."""
        if (data, framed) not in where:
            enc = cas_raw(data) if framed else data
            where[(data, framed)] = (len(blob), len(enc), hashlib.sha1(enc).digest()); blob.extend(enc)
        return where[(data, framed)]

    edited = {}
    for tname, d in tocs.items():
        w = toc_chunk(d, guid)
        if w is None: continue
        old = (struct.unpack_from('>Q', d, w)[0],) + struct.unpack_from('>II', d, w + 8)
        p, chunk, archive = split_id(old[0])
        # Free in the whole folder: other install chunks share it (initialinstallpackage holds an undeclared cas_02).
        taken = {a for a, c in declared if dirs.get(c) == dirs[chunk]}
        archive = min(a for a in range(1, 0x10000)
                      if a not in taken and not os.path.exists(os.path.join(gen, dirs[chunk], 'cas_%02d.cas' % a)))
        loc = cas_id(1, chunk, archive)
        off, size, _ = put(pixels)
        assert off == 0, 'the full chain must open the patch archive'
        # The header's two mip offsets are byte positions in the encoded chunk (where mips 1 and 2 start in the
        # Kraken stream); the streamer seeks there, so they must name the same blocks in the raw one.
        offsets = []
        for at in struct.unpack_from('<II', header, 0):
            dec = decoded_at(read(*old), at)
            assert dec is not None and dec % 0x10000 == 0, 'mip offset %d is not on a 64 KiB block' % at
            offsets.append(dec // 0x10000 * (0x10000 + 8))
        header = struct.pack('<II', *offsets) + header[8:]
        e = edited.setdefault(tname, bytearray(d))
        struct.pack_into('>QII', e, w, loc, off, size)
        print('%s: chunk table %s -> patch archive %d at %d (%d bytes), was %s at %d (%d)' %
              (tname, guid, archive, off, size, split_id(old[0]), old[1], old[2]))
    if loc is None: raise SystemExit('chunk %s is in no TOC chunk table' % guid)

    n = 0
    for tname, i, files, m, texs, first, chunks in users:
        hits = [k for k, c in enumerate(chunks) if c[0] == guid]
        if not hits and not texs: continue
        d = tocs[tname]; b = d[ENV:]; bd = be32(b, 4)
        _, sf, ro = struct.unpack_from('>IIQ', b, bd + 16 * i)
        orig = b[ro:ro + (sf & 0x3FFFFFFF)]
        assert write_region(files) == orig, 'region writer does not round-trip bundle %d of %s' % (i, tname)
        m = bytearray(m)
        def swap(entry, data):   # files[0] is the manifest; entry j has its sha1 at 36 + 20 * (j - 1)
            off, size, sha = put(data); files[entry] = [loc, off, size]; m[16 + 20 * entry:36 + 20 * entry] = sha
        for k in hits: swap(first + 1 + k, pixels[chunks[k][1]:chunks[k][1] + chunks[k][2]])
        for j in texs: swap(1 + j, header)
        off, size, _ = put(bytes(m), framed=False); files[0] = [loc, off, size]
        e = edited.setdefault(tname, bytearray(d))
        e += b'\0' * (-(len(e) - ENV) % 4)
        region = write_region(files); at = len(e) - ENV; e += region
        struct.pack_into('>IQ', e, ENV + bd + 16 * i + 4, (sf & 0xC0000000) | len(region), at)
        n += 1
    print('bundle regions rewritten: %d' % n)

    pkg = os.path.join(out, 'Gen4b', dirs[split_id(loc)[1]])
    os.makedirs(pkg, exist_ok=True)
    p, chunk, archive = split_id(loc)
    blob += b'\0' * (-len(blob) % 0x1000)  # every game CAS file is a multiple of 4 KiB
    open(os.path.join(pkg, 'cas_%02d.cas' % archive), 'wb').write(blob)
    layout = declare_archive(open(os.path.join(data_dir, 'layout.toc'), 'rb').read(), chunk, archive)
    open(os.path.join(out, 'layout.toc'), 'wb').write(layout)
    assert packages(os.path.join(out, 'layout.toc')) == (dirs, declared | {(archive, chunk)}), 'layout.toc did not read back'
    print('layout.toc: declared patch archive %d of install chunk %d' % (archive, chunk))
    for tname, e in edited.items(): open(os.path.join(out, 'Gen4b', tname), 'wb').write(e)
    for root, _, fs in os.walk(out):
        for f in fs: print('%10d %s' % (os.path.getsize(os.path.join(root, f)), os.path.relpath(os.path.join(root, f), out)))

def selfcheck():
    files = [[cas_id(0, 3162564249, 45), 10, 20], [cas_id(0, 3162564249, 45), 30, 5], [cas_id(1, 3162564249, 1), 0, 7]]
    r = write_region(files)
    assert read_region(r) == (files, b'') and r[r[11]:][:3] == b'\x84\x00\x80'
    raw = cas_raw(bytes(range(256)) * 600)
    assert cas_decode(raw) == bytes(range(256)) * 600
    assert decoded_at(raw, 0x10008) == 0x10000 and decoded_at(raw, 0x10000) is None
    try: from PIL import Image
    except ImportError: print('selfcheck: Pillow missing, BC decode not checked'); return
    px = lambda blk, n: Image.frombytes('RGBA', (4, 4), blk, 'bcn', n).getpixel((2, 1))
    assert px(bc7_block(255, 0, 255), 7) == (255, 1, 255, 255)
    assert px(bc1_block(255, 0, 255), 1) == (255, 0, 255, 255)
    print('selfcheck ok')

if __name__ == '__main__':
    if len(sys.argv) < 4: selfcheck(); sys.exit(0)
    rgb = bytes.fromhex(sys.argv[4]) if len(sys.argv) > 4 else bytes.fromhex('ff00ff')
    build(sys.argv[1], sys.argv[2], sys.argv[3], tuple(rgb))
