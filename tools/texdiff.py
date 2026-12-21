"""Textures whose address or contents change between frames of a capture's draw list, draw by draw (same shaders, same index count, same occurrence).
usage: py -3 tools\\texdiff.py <draws file> [from] [to]"""
import sys, collections
lo, hi = (int(x) for x in (sys.argv[2:4] if len(sys.argv) > 3 else (0, 1 << 60)))
prev = None; cur = None; n = None; tot = collections.Counter()
def done(f, c):
    global prev
    if prev:
        ch = collections.Counter()
        for k, v in c.items():
            o = prev.get(k)
            if not o: continue
            for s, (a, b) in enumerate(zip(o, v)):
                if a != b: ch[(k[0], k[1], s, a, b)] += 1
        if ch and lo <= f <= hi:
            print(f, len(ch), 'changes:', '; '.join(f'{k[0]}/{k[1]} s{k[2]} {k[3]}>{k[4]}' for k in list(ch)[:6]))
    prev = c
for l in open(sys.argv[1]):
    p = l.split()
    if p[0] == 'F':
        if cur is not None: done(n, cur)
        n = int(p[1]); cur = {}; occ = collections.Counter(); continue
    k = (p[0], p[2]); occ[k] += 1; cur[k + (occ[k],)] = p[-1][2:].split(',')
done(n, cur)
