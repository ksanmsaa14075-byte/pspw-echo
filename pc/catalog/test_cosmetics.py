# SPDX-License-Identifier: GPL-3.0-or-later
# python3 pc/catalog/test_cosmetics.py — synthetic cache records through cosmetics.read().
import os, sys, tempfile
sys.path.insert(0, os.path.dirname(__file__))
import cosmetics
from test_travel import vi, s

def v(num, n): return vi(num << 3) + vi(n)

paid = s(1, 'a') + s(6, s(10, 'Own_Shirt') + s(2, 'Shirt')) + s(23, 'epic')
free = s(1, 'b') + s(6, s(10, 'Own_Hat')) + v(10, 1)
dev = s(1, 'c') + s(6, s(10, 'own_dev_board'))
granted = s(1, 'd') + s(6, s(10, 'Own_Pants'))
ramp = s(1, 'e') + s(6, s(10, 'Own_Ramp') + s(5, 'g1')) + v(10, 1)
quest = s(1, 'q') + s(3, 'progression-item') + s(7, s(1, s(1, 'own-create') + s(2, 'Own_Pants')))
cat = s(1, 'category_ramp') + v(2, 3) + s(5, s(1, 'g1') + s(6, s(1, 'Group'))) + s(6, 'buildkit') + s(7, s(1, 'Ramps'))
with tempfile.TemporaryDirectory() as d:
    open(os.path.join(d, '01.cache'), 'wb').write(b''.join(vi(len(r)) + r for r in (paid, free, dev, granted, quest, cat, ramp)))
    c = cosmetics.read(d)
assert c['items']['own_shirt'] == {'title': 'Shirt', 'rarity_id': 'epic'}, c
assert c['items']['own_ramp'] == {'group': 'g1', 'browser_category': 'category_ramp'}, c
assert c['reserved'] == ['own_shirt'], c
assert c['object_categories'] == [{'id': 'category_ramp', 'title': 'Ramps', 'priority': 3, 'quick_drop': False,
                                   'groups': [{'id': 'g1', 'title': 'Group', 'priority': 0}]}], c
print('ok')
