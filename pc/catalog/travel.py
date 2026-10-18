# SPDX-License-Identifier: GPL-3.0-or-later
#
# Location travel catalog from a ReSkateCache content cache folder. Port of ReSkate Engine/Vfs/content_catalogs.cpp
# (add_travel) and Engine/Game/World/location_travel.h (location_travel_policy).
# Usage: python3 travel.py <cache folder> > travel.json
import json, os, sys
sys.path.insert(0, os.path.dirname(__file__))
from challenges import frames, parse, text, msg

# Level tag -> map that the plugin can load (travel_map); other levels are dropped.
MAPS = {'defaultDsub': 'bam', 'grom': 'grom', 'mpr': 'mpr', 'stadium01': 'stadium_1'}
MEDIUM = {'Water': 1, 'Door': 2}

def texts(fields, num):
    out = []
    for n, w, v in fields:
        if n == num and w == 2:
            try: out.append(v.decode('utf-8'))
            except UnicodeDecodeError: pass
    return out

def read(folder):
    locations, access = {}, {}
    for name in sorted(os.listdir(folder)):
        if not name.endswith('.cache'): continue
        recs = frames(open(os.path.join(folder, name), 'rb').read())
        if recs is None: continue
        for r in recs:
            f = parse(r)
            rid = text(f, 1) if f else None
            if rid is None: continue
            if rid.startswith('accesspoint_'):
                targets = texts(f, 2)
                if targets and rid not in access: access[rid] = targets
            elif rid.startswith('location_') and rid not in locations:
                level, p = text(f, 3), msg(f, 30)
                if level is None or not p: continue
                g = lambda n: text(p, n) or ''
                locations[rid] = {'level': level, 'name': g(2), 'description': g(3), 'image': g(5),
                                  'medium': g(6), 'white_icon': g(7), 'black_icon': g(8)}
    # location_travel_policy: kept destinations (known map, a name, 16 at most), access points to kept ones.
    out = {'locations': {}, 'access_points': {}}
    for rid, l in locations.items():
        m = MAPS.get(l['level'])
        if not m or not l['name'] or len(out['locations']) >= 16: continue
        out['locations'][rid] = {'map': m, 'name': l['name'], 'description': l['description'] or l['name'],
                                 'medium': MEDIUM.get(l['medium'], 0)}
    for rid, targets in access.items():
        kept = [t for i, t in enumerate(targets) if t in out['locations'] and t not in targets[:i]]
        if kept: out['access_points'][rid] = kept
    return out

if __name__ == '__main__':
    json.dump(read(sys.argv[1]), sys.stdout, indent=1, sort_keys=True)
