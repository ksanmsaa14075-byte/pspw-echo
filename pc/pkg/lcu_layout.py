# SPDX-License-Identifier: GPL-3.0-or-later
#
# Make an LCU layout.toc from Data/layout.toc: head + 1 and base = Data head. The game's LCU service wipes /LCU
# unless base == game head, and only uses the layer when head > game head (notes/re/mods_layout_mount.md).
# Usage: python3 lcu_layout.py <Data/layout.toc> <out> [head bump, default 1; 0 keeps the layer mounted but not 'active']
import struct, sys

ENVELOPE = 0x22C

def leb(b, o):
    v = s = 0
    while True:
        c = b[o]; o += 1; v |= (c & 0x7F) << s; s += 7
        if c < 0x80: return v, o

def enc(v):
    out = bytearray()
    while True:
        c = v & 0x7F; v >>= 7
        out.append(c | (0x80 if v else 0))
        if not v: return bytes(out)

def lcu_layout(data, bump=1):
    env, body = data[:ENVELOPE], bytearray(data[ENVELOPE:])
    assert body[0] & 0x1F == 2, 'root is not a DbObject'
    size, start = leb(body, 1)
    i = body.index(b'\x08head\x00')  # type 8 = int32
    assert start <= i < start + size and b'\x08base\x00' not in body
    head = struct.unpack_from('<i', body, i + 6)[0]
    struct.pack_into('<i', body, i + 6, head + bump)
    content = body[start:start + size]
    j = i - start + 10
    content[j:j] = b'\x08base\x00' + struct.pack('<i', head)
    return env + bytes([body[0]]) + enc(len(content)) + bytes(content) + bytes(body[start + size:]), head

if __name__ == '__main__':
    if len(sys.argv) in (3, 4):
        bump = int(sys.argv[3]) if len(sys.argv) == 4 else 1
        out, head = lcu_layout(open(sys.argv[1], 'rb').read(), bump)
        open(sys.argv[2], 'wb').write(out)
        print('head %d -> %d, base %d' % (head, head + bump, head))
    else:  # self-check on a tiny DbObject
        obj = b'\x08head\x00' + struct.pack('<i', 7)
        src = bytes(ENVELOPE) + b'\x82' + enc(len(obj)) + obj
        out, head = lcu_layout(src)
        assert head == 7 and out[ENVELOPE + 2:] == b'\x08head\x00' + struct.pack('<i', 8) + b'\x08base\x00' + struct.pack('<i', 7)
        assert out[ENVELOPE + 1] == 20
        print('ok')
