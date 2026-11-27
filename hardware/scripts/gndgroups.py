import sys, pcbnew
b = pcbnew.LoadBoard(sys.argv[1]); T = pcbnew.ToMM
frags = []
for z in b.Zones():
    if z.GetIsRuleArea(): continue
    L = z.GetLayer(); fp = z.GetFilledPolysList(L)
    for i in range(fp.OutlineCount()):
        frags.append((b.GetLayerName(L), fp.UnitSet(i), fp.Outline(i).BBox()))
par = list(range(len(frags)))
def find(a):
    while par[a] != a: par[a] = par[par[a]]; a = par[a]
    return a
pts = [t.GetPosition() for t in b.GetTracks() if t.GetClass() == 'PCB_VIA' and t.GetNetname() == 'GND']
pts += [p.GetPosition() for f in b.GetFootprints() for p in f.Pads() if p.GetNetname() == 'GND' and p.HasHole()]
for q in pts:
    hit = [i for i, f in enumerate(frags) if f[1].Contains(q)]
    for h in hit[1:]: par[find(h)] = find(hit[0])
# GND tracks join fragments too
for t in b.GetTracks():
    if t.GetClass() == 'PCB_TRACK' and t.GetNetname() == 'GND':
        L = b.GetLayerName(t.GetLayer())
        hit = [i for i, f in enumerate(frags) if f[0] == L and (f[1].Contains(t.GetStart()) or f[1].Contains(t.GetEnd()))]
        for h in hit[1:]: par[find(h)] = find(hit[0])
groups = {}
for i in range(len(frags)): groups.setdefault(find(i), []).append(i)
main = max(groups.values(), key=len)
for g in groups.values():
    if g is main: continue
    for i in g:
        L, one, bb = frags[i]
        pads = [f'{f.GetReference()}.{p.GetNumber()}' for f in b.GetFootprints() for p in f.Pads() if p.GetNetname() == 'GND' and one.Contains(p.GetPosition())]
        print('isolated', L, [round(T(v), 1) for v in (bb.GetLeft(), bb.GetTop(), bb.GetRight(), bb.GetBottom())], pads)
