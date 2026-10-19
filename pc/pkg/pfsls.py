# SPDX-License-Identifier: GPL-3.0-or-later
#
# List or extract files of a fake PS4 PKG (passcode 32x'0'): outer encrypted PFS -> PFSC -> inner PFS.
# Needs the `cryptography` Python package. Reads only metadata unless a file is extracted.
# Usage: python3 pfsls.py <pkg>                        list every file with its size
#        python3 pfsls.py <pkg> <path in pkg> <out>    extract one file (e.g. Data/Gen4b/items.toc)
import struct, sys, hashlib, hmac, zlib, functools
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes

sha = lambda b: hashlib.sha256(b).digest()

class Raw:
    def __init__(s, f, base, key=None): s.f, s.base, s.key = f, base, key
    def read(s, off, n):
        if not s.key or off + n <= 0x10000:
            s.f.seek(s.base + off); return s.f.read(n)
        a = off & ~0xfff; b = (off + n + 0xfff) & ~0xfff
        s.f.seek(s.base + a); buf = s.f.read(b - a); out = bytearray()
        for i in range(0, len(buf), 0x1000):
            sec = (a + i) // 0x1000
            blk = buf[i:i+0x1000]
            if sec >= 0x10:
                blk = Cipher(algorithms.AES(s.key), modes.XTS(sec.to_bytes(16, 'little'))).decryptor().update(blk)
            out += blk
        return bytes(out[off - a: off - a + n])

class Pfsc:
    def __init__(s, src, off, size):
        s.src, s.off = src, off
        h = src.read(off, 0x30)
        assert h[:4] == b'PFSC', h[:4]
        s.bs = struct.unpack_from('<I', h, 0xc)[0]
        tbl, s.dstart, s.dlen = struct.unpack_from('<QQQ', h, 0x18)
        n = (s.dlen + s.bs - 1) // s.bs
        s.tbl = struct.unpack('<%dQ' % (n + 1), src.read(off + tbl, 8 * (n + 1)))
    @functools.lru_cache(maxsize=256)
    def block(s, i):
        a, b = s.tbl[i], s.tbl[i+1]
        d = s.src.read(s.off + a, b - a)
        if b - a == s.bs: return d
        if b - a == 0: return b'\0' * s.bs
        return zlib.decompress(d)
    def read(s, off, n):
        out = bytearray()
        while n > 0:
            i, o = divmod(off, s.bs); c = s.block(i)[o:o+n]
            out += c; off += len(c); n -= len(c)
            if not c: break
        return bytes(out)

class Pfs:
    def __init__(s, src):
        s.src = src; h = src.read(0, 0x400)
        assert struct.unpack_from('<Q', h, 8)[0] == 20130315
        s.mode = struct.unpack_from('<H', h, 0x1c)[0]
        s.bs = struct.unpack_from('<I', h, 0x20)[0]
        s.signed, s.b64 = s.mode & 1, s.mode & 2
        ptr = (8 if s.b64 else 4) + (32 if s.signed else 0)
        s.ptr = ptr; s.isz = 0x64 + ptr * 17
    def inode(s, ino):
        per = s.bs // s.isz
        b, i = divmod(ino, per)
        d = s.src.read((1 + b) * s.bs + i * s.isz, s.isz)
        mode, nlink, flags, size, csize = struct.unpack_from('<HHIqq', d, 0)
        blocks = struct.unpack_from('<I', d, 0x60)[0]
        po = 32 if s.signed else 0
        fmt = '<Q' if s.b64 else '<I'
        db = [struct.unpack_from(fmt, d, 0x64 + k * s.ptr + po)[0] for k in range(12)]
        return dict(mode=mode, flags=flags, size=size, csize=csize, blocks=blocks, db=db)
    def data(s, ino, n=None, off=0):
        # ponytail: assumes contiguous blocks from db[0] (true for PKG-built PFS images)
        i = s.inode(ino)
        return s.src.read(i['db'][0] * s.bs + off, i['size'] - off if n is None else n)
    def ls(s, ino):
        i = s.inode(ino); d = s.data(ino, i['size']); o = 0; out = []
        while o + 16 <= len(d):
            e_ino, typ, nl, es = struct.unpack_from('<IIII', d, o)
            if es == 0: o = (o // s.bs + 1) * s.bs; continue
            name = d[o+16:o+16+nl].decode(errors='replace')
            if name not in ('.', '..') and nl: out.append((name, e_ino, typ))
            o += es
        return out

def walk(p, ino, path, seen):
    for name, e, typ in p.ls(ino):
        if typ == 3 and e not in seen:
            seen.add(e); walk(p, e, path + name + '/', seen)
        else:
            i = p.inode(e); print('%12d %s%s' % (i['size'], path, name))

def open_pkg(path):
    # EKPFS from content id + passcode, then XTS keys from HMAC(EKPFS, 1 || seed); returns the inner PFS.
    f = open(path, 'rb')
    hdr = f.read(0x1000)
    cid = hdr[0x40:0x64]
    pfs_off = struct.unpack_from('>Q', hdr, 0x410)[0]
    ek = sha(sha(struct.pack('>I', 1)) + sha(cid.ljust(48, b'\0')) + b'0' * 32)
    seed = Raw(f, pfs_off).read(0x370, 16)
    k = hmac.new(ek, struct.pack('<I', 1) + seed, hashlib.sha256).digest()
    outer = Pfs(Raw(f, pfs_off, k[16:] + k[:16]))
    uroot = dict((n, e) for n, e, _ in outer.ls(0))['uroot']
    img = dict((n, e) for n, e, _ in outer.ls(uroot))['pfs_image.dat']; ii = outer.inode(img)
    return Pfs(Pfsc(outer.src, ii['db'][0] * outer.bs, ii['size']))

def lookup(p, path):
    ino = dict((n, e) for n, e, _ in p.ls(0))['uroot']
    for part in filter(None, path.split('/')):
        ino = dict((n, e) for n, e, _ in p.ls(ino))[part]
    return ino

if __name__ == '__main__':
    inner = open_pkg(sys.argv[1])
    if len(sys.argv) == 4:
        open(sys.argv[3], 'wb').write(inner.data(lookup(inner, sys.argv[2])))
    else:
        walk(inner, lookup(inner, ''), '', set())
