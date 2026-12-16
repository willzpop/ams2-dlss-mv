"""Replays recon captures through the add-on's depth-copy rules (old: after every pass; new: just before the depth is lost)."""
import sys, os
import numpy as np
from collections import Counter
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from analyse_snap import parse

def cam_of(b):
    if not b or len(b) < 256: return None
    f = np.frombuffer(b[:256], dtype='<f4').astype(float); P = f[32:48]
    if not (abs(P[11]-1) < 1e-4 and abs(P[15]) < 1e-4 and P[0] > .3 and P[14] < 0 and 1.3 < P[5]/P[0] < 2.3): return None
    return b[192:256], round(P[0], 3), f[:16], P, f[16:32], f[48:64]

def look(c):
    p = np.array([0, 0, .5, 1]) @ np.linalg.inv(c[5].reshape(4, 4)); d = p[:3]/p[3] - c[4][12:15]
    return d/np.linalg.norm(d)

centre = None
def side(c):
    global centre
    V, P = c[2], c[3]
    if abs(np.sqrt(V[0]**2+V[4]**2+V[8]**2)-1) < 1e-3 and abs(P[8]) < 1e-4 and abs(P[9]) < 1e-4:
        centre = look(c); return 'C'
    if centre is None: return '?'
    d = look(c); return 'R' if centre[2]*d[0]-centre[0]*d[2] > 0 else 'L'

for path in sys.argv[1:]:
    recs = parse(path); desc = {r[1]: r[2] for r in recs if r[0] == 'desc'}
    main = None; frame = -1; binds = {}; cont = {}; dsv = 0; cache = {}
    draws = Counter(); old = Counter(); new = []; passn = 0; passcam = None; pend = None; since = 0
    def is_main(h):
        d = desc.get(h); return bool(d) and d['fmt'] == 39 and d['samples'] == 1 and d['w'] >= 1280 and d['w'] >= d['h']
    def finish():
        global passn, pend
        n, passn = passn, 0
        draws[dsv] += n; old[(side(passcam), desc[dsv]['w'])] += 1
        if dsv == main:
            if pend and side(pend) == side(passcam): return   # same screen, camera differs by rounding
            flush('other screen, no clear'); pend = passcam
    def flush(why):
        global pend
        if pend: new.append((side(pend), why)); pend = None
    for r in recs:
        k = r[0]
        if k == 'present':
            if frame >= 0:
                flush('frame end')
                print(f"{os.path.basename(path)} frame {frame}: camera draws", {f"{desc[h]['w']}x{desc[h]['h']}@{h:x}": n for h, n in draws.items()})
                print('   old copies:', dict(old)); print('   new copies:', new)
                main = draws.most_common(1)[0][0] if draws else None
            frame += 1; draws, old, new = Counter(), Counter(), []
        elif k == 'cb': cont[(r[1], r[2])] = r[3]
        elif k == 'bindcb':
            for i, (h, o, s) in enumerate(r[4]):
                if r[1] & 1: binds[r[3]+i] = (h, o)
        elif k == 'rtds':
            if passn: finish()
            dsv = r[2]
        elif k == 'clear' and r[1] == main and r[2] == r[2]:
            if passn and dsv == main: finish()
            flush('before clear')
        elif k == 'draw' and is_main(dsv):
            b = cont.get(binds.get(12)); c = cache.get(b) if b in cache else cache.setdefault(b, cam_of(b))
            if not c: continue
            if passn and c[0] != passcam[0]: finish()
            if not passn:
                passcam = c
            passn += 1
