# SPDX-License-Identifier: GPL-3.0-or-later
# python3 pc/catalog/test_challenges.py — one synthetic cache record through challenges.read().
import os, sys, tempfile
sys.path.insert(0, os.path.dirname(__file__))
import challenges

def vi(n):
    out = b''
    while True:
        b = n & 0x7f; n >>= 7
        if n: out += bytes([b | 0x80])
        else: return out + bytes([b])

def s(num, data):
    data = data.encode() if isinstance(data, str) else data
    return vi(num << 3 | 2) + vi(len(data)) + data

def v(num, n): return vi(num << 3) + vi(n)

goal_b = s(1, 'B') + v(2, 2) + v(5, 1)
goal_a = s(1, 'A') + v(2, 1) + s(10, s(10, 'T_A'))
record = s(1, 'Plot-009-OTS-01') + s(2, 'OTS') + s(7, 'neighbourhood_rank_historic') + s(21, goal_b) + s(21, goal_a) + s(30, s(10, 'TITLE'))
other = s(1, 'not_a_challenge') + s(3, 'entitlement')
with tempfile.TemporaryDirectory() as d:
    open(os.path.join(d, '01.cache'), 'wb').write(vi(len(record)) + record + vi(len(other)) + other)
    open(os.path.join(d, '02.cache'), 'wb').write(b'\x89PNG garbage')
    c = challenges.read(d)
assert list(c) == ['Plot-009-OTS-01'], c
e = c['Plot-009-OTS-01']
assert e['asset'] == 'activities/challenges/prefabs/ots/plot-009-ots-01_ecsprefab'
assert [g['id'] for g in e['goals']] == ['A', 'B'] and e['goals'][1]['optional'] and e['goals'][0]['title_key'] == 'T_A'
assert e['title_key'] == 'TITLE' and e['neighborhood'] == 'neighbourhood_rank_historic'
print('ok')
