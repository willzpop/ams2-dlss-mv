import sys, os, struct
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from analyse_snap import parse
recs = parse(sys.argv[1]); want = int(sys.argv[2]) if len(sys.argv) > 2 else 1; fi = -1
descs = {r[1]: r[2] for r in recs if r[0] == 'desc'}
fmt = lambda h: (lambda d: f"{d['w']}x{d['h']}f{d['fmt']}" if d else ('-' if not h else '?'))(descs.get(h))
binds = {}; cur = (None, 0); vp = None; runs = []; contents = {}
for r in recs:
    if r[0] == 'present': fi += 1; continue
    if fi != want: continue
    if r[0] == 'cb': contents[(r[1], r[2])] = r[3]
    elif r[0] == 'bindcb':
        for i, (res, o, s) in enumerate(r[4]): binds[(r[1], r[3] + i)] = (res, o)
    elif r[0] == 'rtds': cur = (tuple(fmt(x) for x in r[1]), fmt(r[2]))
    elif r[0] == 'vp': vp = tuple(round(x) for x in r[2][0][:4]) if r[2] else None
    elif r[0] == 'draw':
        v = binds.get((1, 12), (0, 0)); b = contents.get(v); cam = None
        if b and len(b) >= 256:
            f = struct.unpack_from('<64f', b)
            cam = (round(f[28], 2), round(f[29], 2), round(f[30], 2), 'P', round(f[32], 3), round(f[37], 3))
        key = (cur, vp, v[1], cam)
        if runs and runs[-1][0] == key: runs[-1][1] += 1
        else: runs.append([key, 1])
for k, n in runs:
    if n >= 3: print(n, k)
