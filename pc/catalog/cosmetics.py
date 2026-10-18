# SPDX-License-Identifier: GPL-3.0-or-later
#
# Cosmetic and object catalog from a ReSkateCache content cache folder. Port of ReSkate Engine/Vfs/content_catalogs.cpp
# (add_item, add_source, add_object_category, Catalogs::reserved).
# Usage: python3 cosmetics.py <cache folder> > cosmetics.json
# Output: items (lower-case own_ key -> title, description, rarity_id, object_type, and for a placed object group and
# browser_category), reserved (keys a new profile
# does not own: bought or granted live) and object_categories (the Object Browser's build-kit categories).
import json, os, sys
sys.path.insert(0, os.path.dirname(__file__))
from challenges import frames, parse, text, msg, first_int

def texts(fields, num):
    out = []
    for n, w, v in fields:
        if n == num and w == 2:
            try: out.append(v.decode('utf-8'))
            except UnicodeDecodeError: pass
    return out

def grants(fields, num):
    out = []
    for n, w, v in fields:
        if n != num or w != 2: continue
        lst = parse(v)
        for en, ew, ev in lst or []:
            if en != 1 or ew != 2: continue
            g = parse(ev)
            kind, gid = (text(g, 1), text(g, 2)) if g else (None, None)
            if kind and gid: out.append((kind, gid))
    return out

def free_offer(offer):
    price = msg(offer, 4)
    costs = grants(price, 2) if price else []
    if not costs or not all(k == 'res' and i in ('influence', 'skatepass_currency') for k, i in costs): return False
    return not any('premium' in i.lower() for _, i in grants(offer, 8))

def add_source(open_items, rid, f):
    def open_grants(num):
        for kind, gid in grants(f, num):
            if kind == 'own-create' and gid[:4].lower() == 'own_': open_items.add(gid.lower())
    if rid.endswith('Price'):
        if free_offer(f): open_grants(11)
        return
    open_grants(8)
    kind = text(f, 3) or ''
    if kind == 'progression-item': open_grants(7)
    if '-event-' in kind: open_grants(4)
    if (text(f, 4) or '').startswith('neighbourhood_rank'): open_grants(20)

def add_item(items, open_items, f):
    p = msg(f, 6)
    asset = text(p, 10) if p else None
    if not asset or asset[:4].lower() != 'own_': return
    key = asset.lower()
    if key in items: return
    if first_int(f, 10) == 1: open_items.add(key)
    entry = {}
    for num, name in ((3, 'description'), (2, 'title'), (5, 'group'), (6, 'object_type')):
        t = text(p, num)
        if t is not None: entry[name] = t
    rarity = text(f, 23)
    if rarity is not None: entry['rarity_id'] = rarity
    items[key] = entry

def add_object_category(cats, rid, f):
    tags = texts(f, 6)
    p = msg(f, 7)
    if 'buildkit' not in tags or not p or any(c['id'] == rid for c in cats): return
    groups = []
    for n, w, v in f:
        if n != 5 or w != 2: continue
        g = parse(v)
        gid = text(g, 1) if g else None
        if gid is None: return
        t = msg(g, 6)
        groups.append({'id': gid, 'title': (text(t, 1) if t else None) or gid, 'priority': first_int(g, 2) or 0})
    cats.append({'id': rid, 'title': text(p, 1) or rid, 'priority': first_int(f, 2) or 0,
                 'quick_drop': 'qdbuildkit' in tags, 'groups': groups})

def reserved(items, open_items, key):
    if key not in items or key in open_items: return False
    return not key.startswith('dev_') and '_dev_' not in key and not key.endswith('_dev')

def read(folder):
    items, open_items, cats = {}, set(), []
    for name in sorted(os.listdir(folder)):
        if not name.endswith('.cache'): continue
        with open(os.path.join(folder, name), 'rb') as fh:
            records = frames(fh.read())
        for r in records or []:
            f = parse(r)
            rid = text(f, 1) if f else None
            if rid is None: continue
            add_item(items, open_items, f)
            add_object_category(cats, rid, f)
            add_source(open_items, rid, f)
    # ReSkate objects::object_placement: an object's tile is its group when a build-kit category lists that group
    # (Object Browser categories first), and its category that one; otherwise the plugin uses the item itself.
    placed = {}
    for browser in (True, False):
        for c in cats:
            if c['quick_drop'] == browser:
                for g in c['groups']: placed.setdefault(g['id'], c['id'])
    for entry in items.values():
        group = entry.pop('group', None)
        if group in placed: entry['group'], entry['browser_category'] = group, placed[group]
    return {'items': items, 'reserved': sorted(k for k in items if reserved(items, open_items, k)),
            'object_categories': cats}

if __name__ == '__main__':
    json.dump(read(sys.argv[1]), sys.stdout, indent=1, sort_keys=True, ensure_ascii=False)
