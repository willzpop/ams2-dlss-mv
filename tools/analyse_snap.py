"""Analyse an ams2-camera recon capture (snap_NNN.bin) and list camera matrix candidates.

usage: python -I analyse_snap.py <snap.bin> [--dump BUFHANDLE]
"""
import struct, sys, math
from collections import defaultdict, Counter

R_CB_WRITE, R_BIND_CB, R_BIND_RTDS, R_VIEWPORTS, R_DRAW, R_CLEAR_DS, R_PRESENT, R_PIPELINE, R_RES_DESC = range(1, 10)


def parse(path):
    data = open(path, 'rb').read()
    assert data[:8] == b'AMS2SNP1', 'not a recon capture'
    p = 8
    out = []
    def rd(fmt):
        nonlocal p
        v = struct.unpack_from(fmt, data, p); p += struct.calcsize(fmt); return v
    def inline_desc(handle):
        # recon v1 wrote a RES_DESC record in the middle of RTDS/BINDCB records,
        # right after the handle it describes. Detect and consume it.
        nonlocal p
        if handle and p + 12 <= len(data) and struct.unpack_from('<I', data, p)[0] == R_RES_DESC \
                and struct.unpack_from('<Q', data, p + 4)[0] == handle:
            p += 4
            res, ty, w, h, fmt, smp, usage, bsz = rd('<QIIIIIIQ')
            out.append(('desc', res, dict(type=ty, w=w, h=h, fmt=fmt, samples=smp, usage=usage, size=bsz)))
    while p < len(data):
        (t,) = rd('<I')
        if t == R_CB_WRITE:
            res, off, size = rd('<QII'); b = data[p:p + size]; p += size
            out.append(('cb', res, off, b))
        elif t == R_BIND_CB:
            stages, param, binding, count = rd('<IIII')
            bufs = []
            for _ in range(count):
                bufs.append(rd('<QQQ')); inline_desc(bufs[-1][0])
            out.append(('bindcb', stages, param, binding, bufs))
        elif t == R_BIND_RTDS:
            (count,) = rd('<I'); rtv = []
            for _ in range(count):
                rtv.append(rd('<Q')[0]); inline_desc(rtv[-1])
            (dsv,) = rd('<Q')
            out.append(('rtds', rtv, dsv))
        elif t == R_VIEWPORTS:
            first, count = rd('<II'); vps = [rd('<6f') for _ in range(count)]
            out.append(('vp', first, vps))
        elif t == R_DRAW:
            out.append(('draw',) + rd('<III'))
        elif t == R_CLEAR_DS:
            res, d, s = rd('<QfI'); out.append(('clear', res, d, s))
        elif t == R_PRESENT:
            out.append(('present', rd('<I')[0]))
        elif t == R_PIPELINE:
            out.append(('pipe',) + rd('<IQ'))
        elif t == R_RES_DESC:
            res, ty, w, h, fmt, smp, usage, bsz = rd('<QIIIIIIQ')
            out.append(('desc', res, dict(type=ty, w=w, h=h, fmt=fmt, samples=smp, usage=usage, size=bsz)))
        else:
            raise ValueError(f'bad record {t} at {p}')
    return out


def mat_at(b, off):
    if off + 64 > len(b):
        return None
    m = struct.unpack_from('<16f', b, off)
    if any(math.isnan(x) or math.isinf(x) or abs(x) > 1e7 for x in m):
        return None
    return [list(m[i * 4:i * 4 + 4]) for i in range(4)]


def T(m):
    return [[m[j][i] for j in range(4)] for i in range(4)]


def norm3(v):
    return math.sqrt(v[0] ** 2 + v[1] ** 2 + v[2] ** 2)


def classify(m):
    """Return a list of labels; tests both memory layouts (rows as stored, and transposed)."""
    labels = []
    for lay, a in (('R', m), ('C', T(m))):
        # a[r][c]; treat a as column-vector convention matrix: clip = a * v   (rows = output components)
        # projection: x,y rows only touch x,y,(z for off-axis); w row = (0,0,+-1,0)
        w = a[3]
        if abs(w[0]) < 1e-4 and abs(w[1]) < 1e-4 and abs(abs(w[2]) - 1) < 1e-3 and abs(w[3]) < 1e-4 \
                and a[0][0] > 0.05 and a[1][1] > 0.05 and abs(a[0][1]) < 1e-4 and abs(a[1][0]) < 1e-4 and abs(a[0][3]) < 1e-4 and abs(a[1][3]) < 1e-4:
            fovy = 2 * math.degrees(math.atan(1 / a[1][1]))
            labels.append(f'PROJ[{lay}] fovy={fovy:.1f} aspect={a[1][1] / a[0][0]:.3f} offx={a[0][2]:+.3f} z=({a[2][2]:+.6f},{a[2][3]:+.4f}) w={w[2]:+.0f}')
            continue
        # affine view: last row 0,0,0,1 and orthonormal 3x3
        if all(abs(x) < 1e-4 for x in w[:3]) and abs(w[3] - 1) < 1e-4:
            r = [a[i][:3] for i in range(3)]
            ortho = all(abs(norm3(r[i]) - 1) < 2e-3 for i in range(3)) and abs(sum(r[0][k] * r[1][k] for k in range(3))) < 2e-3
            t = (a[0][3], a[1][3], a[2][3])
            labels.append(('VIEW' if ortho else 'AFFINE') + f'[{lay}] t=({t[0]:.2f},{t[1]:.2f},{t[2]:.2f})')
            continue
        # view-projection: w row xyz is unit (forward axis), not affine
        if abs(norm3(w) - 1) < 2e-3 and norm3(a[0]) > 0.05 and norm3(a[1]) > 0.05:
            labels.append(f'VIEWPROJ[{lay}] fwd=({w[0]:+.3f},{w[1]:+.3f},{w[2]:+.3f}) w0={w[3]:.2f}')
    return labels


def main():
    path = sys.argv[1]
    recs = parse(path)
    descs = {}
    for r in recs:
        if r[0] == 'desc':
            descs[r[1]] = r[2]
    print(f'{path}: {len(recs)} records')
    tex = lambda h: descs.get(h, {})
    fmt_tex = lambda h: (lambda d: f"{d.get('w')}x{d.get('h')} fmt{d.get('fmt')} s{d.get('samples')}" if d else '?')(tex(h))

    # frames
    frames = [[]]
    for r in recs:
        if r[0] == 'present':
            if frames[-1]:
                frames.append([])
        else:
            frames[-1].append(r)
    frames = [f for f in frames if f]
    print(f'frames captured: {len(frames)}')

    # per frame: DSV usage
    for fi, fr in enumerate(frames):
        dsv_draws = Counter(); cur = 0; clears = []
        vps_main = Counter(); cur_vp = None
        for r in fr:
            if r[0] == 'rtds':
                cur = r[2]
            elif r[0] == 'vp':
                cur_vp = tuple(round(x) for x in r[2][0][:4]) if r[2] else None
            elif r[0] == 'draw':
                dsv_draws[cur] += 1
                if cur:
                    vps_main[(cur, cur_vp)] += 1
            elif r[0] == 'clear':
                clears.append((r[1], r[2], r[3]))
        print(f'\n== frame {fi}: {len(fr)} records, {sum(dsv_draws.values())} draws')
        for h, n in dsv_draws.most_common(8):
            print(f'   DSV {h:x} {fmt_tex(h) if h else "(none)"}: {n} draws')
        print('   depth clears:', ', '.join(f'{h:x}({fmt_tex(h)})={d:g}' for h, d, s in clears[:20]))
        for (h, vp), n in vps_main.most_common(12):
            print(f'   viewport {vp} on DSV {h:x}: {n} draws')

    # Track CB contents and bindings; for draws on the biggest DSV, collect matrices in bound CBs.
    forced = [a for a in sys.argv[2:] if a.startswith('--dsv=')]
    big = int(forced[0][6:], 16) if forced else max((h for h in descs if descs[h]['type'] != 0 and descs[h]['w'] * descs[h]['h'] > 0 and (descs[h]['usage'] & 0x30)),
              key=lambda h: descs[h]['w'] * descs[h]['h'], default=None)
    if forced: pass
    print(f'\nlargest depth-stencil: {big and hex(big)} {fmt_tex(big) if big else ""}')

    for fi, fr in enumerate(frames):
        contents = {}
        binds = {}  # (stages, binding) -> (res, off, size)
        cur = 0; cur_vp = None
        seen = defaultdict(list)  # (stages,binding,res,cboff,matoff) -> list of (label tuple, values)
        main_draws = 0
        for r in fr:
            if r[0] == 'cb':
                _, res, off, b = r
                contents[(res, off)] = b
            elif r[0] == 'bindcb':
                _, stages, param, binding, bufs = r
                for i, (res, o, s) in enumerate(bufs):
                    binds[(stages, binding + i)] = (res, o, s)
            elif r[0] == 'rtds':
                cur = r[2]
            elif r[0] == 'vp':
                cur_vp = tuple(round(x) for x in r[2][0][:4]) if r[2] else None
            elif r[0] == 'draw' and cur == big:
                main_draws += 1
                for (stages, slot), (res, o, s) in binds.items():
                    b = contents.get((res, o if o != 2 ** 64 - 1 else 0))
                    if not b:
                        continue
                    base, end = 0, len(b)
                    for mo in range(base, end - 63, 16):
                        m = mat_at(b, mo)
                        if not m:
                            continue
                        lab = classify(m)
                        if lab:
                            seen[(stages, slot, res, mo - base, cur_vp)].append((tuple(lab), tuple(round(x, 5) for row in m for x in row)))
        print(f'\n== frame {fi}: {main_draws} draws on largest DSV; matrix candidates in bound CBs:')
        rows = []
        for key, lst in seen.items():
            vals = Counter(v for _, v in lst)
            rows.append((key, lst[0][0], len(lst), len(vals), lst[0][1]))
        rows.sort(key=lambda x: (x[3] != 1, -x[2]))
        for (stages, slot, res, mo, vp), lab, n, nv, v in rows[:int(next((a[7:] for a in sys.argv if a.startswith('--rows=')), 60))]:
            print(f'  stage{stages:#x} slot{slot} cb {res:x} +{mo:4d} vp={vp} draws={n} distinct={nv}  {" | ".join(lab)}')
            if nv == 1:
                for i in range(4):
                    print('       ' + ' '.join(f'{x:+11.5f}' for x in v[i * 4:i * 4 + 4]))


if __name__ == '__main__':
    main()
