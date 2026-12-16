"""List cbuffer slices bound during draws on a given DSV, grouped by (stage, slot, slice), and dump shared ones."""
import sys, struct, os
from collections import Counter, defaultdict
sys.path.insert(0, __import__("os").path.dirname(__import__("os").path.abspath(__file__)))
from analyse_snap import parse
path, dsv = sys.argv[1], int(sys.argv[2], 16)
frame_wanted = int(sys.argv[3]) if len(sys.argv) > 3 else 1
WANT = {int(x) for x in os.environ.get("WANT", "").split(",") if x}
recs = parse(path)
fi = -1; cur = 0; binds = {}; contents = {}
use = Counter(); vps = defaultdict(set)
cur_vp = None
for r in recs:
    if r[0] == 'present':
        fi += 1; continue
    if fi != frame_wanted: continue
    if r[0] == 'cb': contents[(r[1], r[2])] = r[3]
    elif r[0] == 'bindcb':
        for i, (res, o, s) in enumerate(r[4]): binds[(r[1], r[3] + i)] = (res, o)
    elif r[0] == 'rtds': cur = r[2]
    elif r[0] == 'vp': cur_vp = tuple(round(x) for x in r[2][0][:4]) if r[2] else None
    elif r[0] == 'draw' and cur == dsv:
        for k, v in binds.items():
            if v[0]: use[(k, v)] += 1; vps[(k, v)].add(cur_vp)
per_slot = defaultdict(list)
for ((st, slot), (res, o)), n in use.items(): per_slot[(st, slot)].append((n, res, o))
for (st, slot), lst in sorted(per_slot.items()):
    lst.sort(reverse=True)
    print(f'stage {st:#x} slot {slot}: {len(lst)} distinct slices, top uses {[n for n,_,_ in lst[:6]]}')
print()
for (st, slot), lst in sorted(per_slot.items()):
    if len(lst) > 8 and slot not in WANT: continue   # per-object
    lst = lst[:6]
    for n, res, o in lst:
        b = contents.get((res, o))
        if not b: continue
        f = struct.unpack_from(f'<{len(b)//4}f', b)
        print(f'== stage {st:#x} slot {slot} slice {res:x}+{o} ({len(b)} B) used by {n} draws, viewports {sorted(vps[((st,slot),(res,o))], key=str)[:4]}')
        for row in range(0, min(len(f), 96), 4):
            print(f'   +{row*4:4d} ' + ' '.join(f'{x:+12.5f}' for x in f[row:row+4]))
