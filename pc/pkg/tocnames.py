# SPDX-License-Identifier: GPL-3.0-or-later
#
# Print bundle names of a Frostbite superbundle TOC (port of ReSkate Engine/Resource/toc.cpp read_toc,
# Huffman-compressed names included). Not for Data/layout.toc, which is not a superbundle TOC.
# Usage: python3 tocnames.py <file.toc>...
import struct, sys

def names(data):
    d = data[0x22C:]
    u = lambda o: struct.unpack_from('>I', d, o)[0]
    bh, bd, bc = u(0), u(4), u(8)
    names_off, flags = u(32), u(44)
    if not flags & 4:
        for i in range(bc):
            no = u(bd + i * 16); e = d.index(b'\0', names_off + no)
            yield d[names_off + no:e].decode()
        return
    ncount, tcount, toff = u(48), u(52), u(56)
    words = struct.unpack_from('>%dI' % ncount, d, names_off)
    nodes = []; by = {}; left = None; counter = 0; root = None
    for i in range(tcount):
        v = u(toff + i * 4)
        if v in by: n = by[v]
        else: n = len(nodes); nodes.append((v, None, None)); by[v] = n
        if left is None: left = n; continue
        p = len(nodes); nodes.append((counter, left, n)); by.setdefault(counter, p)
        root = p; counter += 1; left = None
    nbits = len(words) * 32
    for i in range(bc):
        bit = u(bd + i * 16); s = ''
        while True:
            n = root
            while nodes[n][1] is not None:
                one = (words[bit >> 5] >> (bit & 31)) & 1
                n = nodes[n][2] if one else nodes[n][1]; bit += 1
            c = (~nodes[n][0]) & 0xffff
            if c == 0: break
            s += chr(c)
        yield s

if __name__ == '__main__':
    for p in sys.argv[1:]:
        for n in names(open(p, 'rb').read()): print(n)
