"""For each main-depth pass in a frame: which camera (slot 12 slice) it used, and its left/centre/right classification."""
import sys, os, struct
import numpy as np
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from analyse_snap import parse
recs = parse(sys.argv[1]); want = int(sys.argv[2]) if len(sys.argv) > 2 else 1
descs = {r[1]: r[2] for r in recs if r[0] == 'desc'}
fi = -1; binds = {}; contents = {}; dsv = 0; passes = []
for r in recs:
    if r[0] == 'present': fi += 1; continue
    if fi != want: continue
    if r[0] == 'cb': contents[(r[1], r[2])] = r[3]
    elif r[0] == 'bindcb':
        for i, (res, o, s) in enumerate(r[4]): binds[(r[1], r[3] + i)] = (res, o)
    elif r[0] == 'rtds': dsv = r[2]; passes.append([dsv, {}])
    elif r[0] == 'draw':
        d = descs.get(dsv)
        if not d or d['fmt'] != 39 or d['w'] < 2560: continue
        b = contents.get(binds.get((1, 12), (0, 0)))
        if b and len(b) >= 256:
            passes[-1][1][bytes(b[:256])] = passes[-1][1].get(bytes(b[:256]), 0) + 1
cams = []
for dsvh, cs in passes:
    for b, n in cs.items():
        f = np.frombuffer(b, dtype='<f4').astype(np.float64)
        V, IV, P, VP = (f[i:i + 16].reshape(4, 4) for i in (0, 16, 32, 48))
        cams.append((n, V, IV, P, VP))
def centre_dir(VP, campos):
    p = np.array([0, 0, 0.5, 1.0]) @ np.linalg.inv(VP); p = p[:3] / p[3]
    d = p - campos; return d / np.linalg.norm(d)
seen = []
for n, V, IV, P, VP in cams:
    key = round(VP[0, 0], 4), round(VP[2, 0], 4)
    if key in [s[0] for s in seen]: continue
    campos = IV[3, :3]
    sym = abs(P[2, 0]) < 1e-4 and abs(np.linalg.norm(V[:3, 0]) - 1) < 1e-3
    seen.append((key, centre_dir(VP, campos), sym, P[0, 0], P[1, 1], n, campos))
c = next((s for s in seen if s[2]), None)
for key, d, sym, p00, p11, n, campos in seen:
    side = 'CENTRE' if sym else ('RIGHT' if np.dot(np.cross(c[1], d), [0, 1, 0]) > 0 else 'LEFT')
    ang = np.degrees(np.arccos(np.clip(np.dot(c[1], d), -1, 1)))
    print(f'{side:6s} draws={n:4d} P00={p00:.3f} P11={p11:.3f} yaw_from_centre={ang:5.1f} dir={np.round(d,3)} cam={np.round(campos,2)}')
# check VP == V @ P
n, V, IV, P, VP = cams[0]
print('VP == V@P ?', np.allclose(V @ P, VP, atol=1e-2), ' V@IV == I ?', np.allclose(V @ IV, np.eye(4), atol=1e-3))
