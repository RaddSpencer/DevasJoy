"""Compares the frames of an F9 capture's draw list (draws_<frame>.txt): draws that vanish for a few frames and come back, and what each change of
the scene starts and ends. usage: py -3 tools\\drawdiff.py <draws file> [from] [to] [--steps]   (--steps: every frame's added and removed draws)"""
import sys, collections
a = [x for x in sys.argv[1:] if x[0] != '-']; steps = '--steps' in sys.argv
lo = int(a[1]) if len(a) > 1 else 0; hi = int(a[2]) if len(a) > 2 else 1 << 60
fr = {}; cur = None
for l in open(a[0]):
    p = l.split()
    if p[0] == 'F': cur = fr[int(p[1])] = []
    else: cur.append(p)
fs = [f for f in sorted(fr) if lo <= f <= hi]
cnt = {f: collections.Counter((p[0], p[1], p[2], p[4]) for p in fr[f]) for f in fs}
keys = set().union(*cnt.values()); gaps = []
for k in keys:
    v = [cnt[f][k] for f in fs]; i = 0
    while i < len(v):
        j = i
        while j < len(v) and v[j] < v[i-1 if i else 0]: j += 1
        if i and j > i and j < len(v) and j - i <= 6: gaps.append((fs[i], fs[j-1], k, v[i-1], v[i], v[j]))
        i = max(j, i + 1)
print(len(fs), 'frames', fs[0], '-', fs[-1], 'draws', min(len(fr[f]) for f in fs), '-', max(len(fr[f]) for f in fs))
by = collections.defaultdict(list)
for g in gaps: by[g[:2]].append(g)
print('gaps of up to 6 frames:', len(gaps), 'at', len(by), 'places')
for (s, e), g in sorted(by.items())[:60]: print(f'  {s}-{e}:', '; '.join(f'{"/".join(x[2][:3])}@{x[2][3]} {x[3]}>{x[4]}>{x[5]}' for x in g[:6]), f'(+{len(g)-6})' if len(g) > 6 else '')
if steps:
    for p, f in zip(fs, fs[1:]):
        ad, rm = cnt[f] - cnt[p], cnt[p] - cnt[f]
        if ad or rm: print(f, '+', [('/'.join(k[:3]), n) for k, n in list(ad.items())[:8]], '-', [('/'.join(k[:3]), n) for k, n in list(rm.items())[:8]])
