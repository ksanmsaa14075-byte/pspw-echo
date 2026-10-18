# SPDX-License-Identifier: GPL-3.0-or-later
# python3 pc/catalog/test_travel.py — synthetic cache records through travel.read().
import os, sys, tempfile
sys.path.insert(0, os.path.dirname(__file__))
import travel

def vi(n):
    out = b''
    while True:
        b = n & 0x7f; n >>= 7
        if n: out += bytes([b | 0x80])
        else: return out + bytes([b])

def s(num, data):
    data = data.encode() if isinstance(data, str) else data
    return vi(num << 3 | 2) + vi(len(data)) + data

loc = s(1, 'location_bam') + s(3, 'defaultDsub') + s(30, s(2, 'Downtown') + s(6, 'Water'))
far = s(1, 'location_moon') + s(3, 'moon') + s(30, s(2, 'Moon'))
ap = s(1, 'accesspoint_x') + s(2, 'location_moon') + s(2, 'location_bam') + s(2, 'location_bam')
with tempfile.TemporaryDirectory() as d:
    open(os.path.join(d, '01.cache'), 'wb').write(b''.join(vi(len(r)) + r for r in (loc, far, ap)))
    c = travel.read(d)
assert c['locations'] == {'location_bam': {'map': 'bam', 'name': 'Downtown', 'description': 'Downtown', 'medium': 1}}, c
assert c['access_points'] == {'accesspoint_x': ['location_bam']}, c
print('ok')
