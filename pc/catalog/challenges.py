# SPDX-License-Identifier: GPL-3.0-or-later
#
# Challenge catalog from a ReSkateCache content cache folder (the live game's HTTP catalogue chunks).
# Port of ReSkate Engine/Vfs/content_catalogs.cpp (add_challenge) and Engine/Resource/protobuf_wire.h.
# Usage: python3 challenges.py <cache folder> [<extracted PS4 Data folder>] > challenges.json
# With the Data folder, challenges whose prefab name (<id>_ecsprefab) appears nowhere in the PS4 data are left out.
import json, os, re, sys

def varint(d, i):
    v = s = 0
    while i < len(d):
        b = d[i]; i += 1; v |= (b & 0x7f) << s; s += 7
        if b < 0x80: return v, i
        if s > 63: break
    return None, i

def frames(d):
    out, i = [], 0
    while i < len(d):
        n, i = varint(d, i)
        if not n or n > len(d) - i: return None
        out.append(d[i:i+n]); i += n
    return out

def parse(d):
    f, i = [], 0
    while i < len(d):
        t, i = varint(d, i)
        if t is None or not (t >> 3): return None
        w = t & 7
        if w == 0:
            v, i = varint(d, i)
            if v is None: return None
        elif w in (1, 5):
            n = 8 if w == 1 else 4
            if len(d) - i < n: return None
            v = int.from_bytes(d[i:i+n], 'little'); i += n
        elif w == 2:
            n, i = varint(d, i)
            if n is None or n > len(d) - i: return None
            v = d[i:i+n]; i += n
        else: return None
        f.append((t >> 3, w, v))
    return f

def text(fields, num):
    for n, w, v in fields:
        if n == num and w == 2:
            try: s = v.decode('utf-8')
            except UnicodeDecodeError: return None
            if any((ord(c) < 0x20 and c not in '\t\n\r') or ord(c) == 0x7f for c in s): return None
            return s
    return None

def msg(fields, num):
    for n, w, v in fields:
        if n == num and w == 2: return parse(v)
    return None

def first_int(fields, num):
    for n, w, v in fields:
        if n == num and w == 0: return v
    return None

def challenge(fields):
    goals = []
    for n, w, v in fields:
        if n != 21 or w != 2: continue
        g = parse(v)
        if g is None: return None
        gid = text(g, 1)
        if gid is None: return None
        val = {"id": gid, "optional": bool(first_int(g, 5) or 0)}
        keys = msg(g, 10)
        if keys:
            for k, name in ((10, "title_key"), (11, "feed_key"), (12, "short_description_key"), (13, "description_key")):
                t = text(keys, k)
                if t is not None: val[name] = t
        goals.append((first_int(g, 2) or 0, val))
    typ = text(fields, 2)
    if not goals or typ is None: return None
    goals.sort(key=lambda x: x[0])
    return typ, [g for _, g in goals], fields

def read(folder):
    out = {}
    for name in sorted(os.listdir(folder)):
        if not name.endswith('.cache'): continue
        recs = frames(open(os.path.join(folder, name), 'rb').read())
        if recs is None: continue
        for r in recs:
            f = parse(r)
            if not f: continue
            rid = text(f, 1)
            if rid is None: continue
            c = challenge(f)
            if not c: continue
            typ, goals, f = c
            e = {"type": typ, "available": True,
                 "asset": "activities/challenges/prefabs/" + typ.lower() + "/" + rid.lower() + "_ecsprefab", "goals": goals}
            p = msg(f, 30)
            if p:
                t = text(p, 10); d = text(p, 12)
                if t is not None: e["title_key"] = t
                if d is not None: e["description_key"] = d
            nb = text(f, 7)
            if nb is not None: e["neighborhood"] = nb
            out[rid] = e
    return out

PREFAB = re.compile(rb'activities/(?:challenges/prefabs|quests/content/questchallenges)/[A-Za-z0-9_/.-]*?([A-Za-z0-9_.-]+)_ecsprefab')

def ps4_prefab_ids(data_folder):
    # Prefab names are stored in clear in the CAS archives.
    ids = set()
    for root, _, names in os.walk(data_folder):
        for name in names:
            if name.endswith('.cas'):
                with open(os.path.join(root, name), 'rb') as f:
                    for m in PREFAB.finditer(f.read()):
                        ids.add(m.group(1).decode().lower())
    return ids

if __name__ == '__main__':
    catalog = read(sys.argv[1])
    if len(sys.argv) > 2:
        known = ps4_prefab_ids(sys.argv[2])
        dropped = sorted(k for k in catalog if k.lower() not in known)
        for k in dropped:
            del catalog[k]
        print('%d challenges kept, %d without a PS4 prefab dropped: %s' % (len(catalog), len(dropped), ', '.join(dropped)),
              file=sys.stderr)
    json.dump(catalog, sys.stdout, indent=1, sort_keys=True)
