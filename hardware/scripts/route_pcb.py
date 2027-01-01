"""Design rules, Specctra export / import and zone fill around a Freerouting run (KiCad's python).
   route_pcb.py rules BOARD DSN     set rules, export DSN
   route_pcb.py finish BOARD SES    import SES, fill zones, save"""
import sys
import pcbnew
mm = pcbnew.FromMM
mode, path, other = sys.argv[1:4]
board = pcbnew.LoadBoard(path)

if mode == 'rules':
    ds = board.GetDesignSettings()
    ds.m_MinThroughDrill = mm(0.2)
    ds.m_HoleToHoleMin = mm(0.2)
    ns = ds.m_NetSettings
    dflt = ns.GetDefaultNetclass()
    dflt.SetTrackWidth(mm(0.25)); dflt.SetClearance(mm(0.21));   # 0.2 after routing: margin for the router's rounding
    dflt.SetViaDiameter(mm(0.6)); dflt.SetViaDrill(mm(0.3))
    pw = pcbnew.NETCLASS('Power')
    pw.SetTrackWidth(mm(0.8)); pw.SetClearance(mm(0.2)); pw.SetViaDiameter(mm(0.8)); pw.SetViaDrill(mm(0.4))
    ns.SetNetclass('Power', pw)
    gd = pcbnew.NETCLASS('Ground')
    gd.SetTrackWidth(mm(0.5)); gd.SetClearance(mm(0.2)); gd.SetViaDiameter(mm(0.6)); gd.SetViaDrill(mm(0.3))
    ns.SetNetclass('Ground', gd)
    for n in ['+5V', 'VBUS_IN', 'VSYS', '+3V3', '+3V3_IO', 'USB_VBUS']:
        ns.SetNetclassPatternAssignment(n, 'Power')
    ns.SetNetclassPatternAssignment('GND', 'Ground')
    board.SynchronizeNetsAndNetClasses(True)
    # ground fanout: a via beside every SMD ground pad, so the planes carry GND
    gnd = board.FindNet('GND')
    pads = [p for f in board.GetFootprints() for p in f.Pads()]
    def boxes():
        out = []
        for p in pads:
            bb = p.GetBoundingBox(); out.append((p, bb.GetLeft(), bb.GetTop(), bb.GetRight(), bb.GetBottom()))
        return out
    allbox = boxes(); vias = []
    def free(x, y, r, own):
        for p, l, t, rr, bt in allbox:
            if p is own: continue
            if l - r < x < rr + r and t - r < y < bt + r: return False
        for vx, vy in vias:
            if (vx - x) ** 2 + (vy - y) ** 2 < (mm(0.6) + mm(0.3)) ** 2: return False
        if not (mm(1) < x < board.GetBoardEdgesBoundingBox().GetRight() - mm(1)): return False
        if not (mm(1) < y < board.GetBoardEdgesBoundingBox().GetBottom() - mm(1)): return False
        return True
    n = 0
    for p in pads:
        if p.GetNetname() != 'GND' or p.GetAttribute() != pcbnew.PAD_ATTRIB_SMD: continue
        if 'HDMI' in p.GetParentFootprint().GetFPIDAsString(): continue     # its ground vias are placed with its pairs
        c = p.GetPosition(); fc = p.GetParentFootprint().GetPosition()
        bb = p.GetBoundingBox(); hw, hh = bb.GetWidth() // 2, bb.GetHeight() // 2
        dx, dy = c.x - fc.x, c.y - fc.y
        # leave along the pad's long axis, away from the part's centre (never across neighbouring pins)
        if bb.GetHeight() > bb.GetWidth() * 1.2: dirs = [(0, 1 if dy >= 0 else -1), (0, -1 if dy >= 0 else 1)]
        elif bb.GetWidth() > bb.GetHeight() * 1.2: dirs = [(1 if dx >= 0 else -1, 0), (-1 if dx >= 0 else 1, 0)]
        else:
            dirs = [(1 if dx >= 0 else -1, 0), (0, 1 if dy >= 0 else -1)] if abs(dx) > abs(dy) else [(0, 1 if dy >= 0 else -1), (1 if dx >= 0 else -1, 0)]
            dirs += [(-d[0], -d[1]) for d in dirs]
        tw = min(mm(0.4), int(min(bb.GetWidth(), bb.GetHeight()) * 0.8))
        clr = mm(0.2) + mm(0.3)
        for ddx, ddy in dirs:
            for extra in (0.55, 0.9, 1.4):
                x = c.x + ddx * (hw + mm(extra)); y = c.y + ddy * (hh + mm(extra))
                if free(x, y, clr, p): break
            else: continue
            break
        else:
            print('no fanout room for', p.GetParentFootprint().GetReference(), p.GetNumber()); continue
        v = pcbnew.PCB_VIA(board); v.SetPosition(pcbnew.VECTOR2I(int(x), int(y))); v.SetNet(gnd)
        v.SetWidth(mm(0.6)); v.SetDrill(mm(0.3)); v.SetLayerPair(pcbnew.F_Cu, pcbnew.B_Cu); board.Add(v)
        t = pcbnew.PCB_TRACK(board); t.SetStart(c); t.SetEnd(pcbnew.VECTOR2I(int(x), int(y)))
        t.SetWidth(tw); t.SetLayer(pcbnew.F_Cu); t.SetNet(gnd); board.Add(t)
        vias.append((x, y)); n += 1
    print('fanout vias', n)
    for z in board.Zones():
        if not z.GetIsRuleArea(): z.SetPadConnection(pcbnew.ZONE_CONNECTION_FULL)
    pcbnew.SaveBoard(path, board)
    board = pcbnew.LoadBoard(path)
    print('export', pcbnew.ExportSpecctraDSN(board, other))
else:
    print('import', pcbnew.ImportSpecctraSES(board, other))
    board.GetDesignSettings().m_NetSettings.GetDefaultNetclass().SetClearance(mm(0.2))
    filler = pcbnew.ZONE_FILLER(board)
    filler.Fill(board.Zones())
    # stitching vias: every 5 mm where both ground planes have copper with room for a via
    gnd = board.FindNet('GND')
    zf = [z for z in board.Zones() if not z.GetIsRuleArea() and z.IsOnLayer(pcbnew.F_Cu)][0].GetFilledPolysList(pcbnew.F_Cu)
    zb = [z for z in board.Zones() if not z.GetIsRuleArea() and z.IsOnLayer(pcbnew.B_Cu)][0].GetFilledPolysList(pcbnew.B_Cu)
    import math
    bb = board.GetBoardEdgesBoundingBox()
    r = mm(0.3) + mm(0.25)
    holes = [v.GetPosition() for v in board.GetTracks() if v.GetClass() == 'PCB_VIA']
    holes += [p.GetPosition() for f in board.GetFootprints() for p in f.Pads() if p.HasHole()]
    def near_hole(x, y):
        return any((h.x - x) ** 2 + (h.y - y) ** 2 < mm(1.6) ** 2 for h in holes)
    n = 0
    y = bb.GetTop() + mm(3)
    while y < bb.GetBottom() - mm(2):
        x = bb.GetLeft() + mm(3)
        while x < bb.GetRight() - mm(2):
            pts = [pcbnew.VECTOR2I(int(x + r * math.cos(a)), int(y + r * math.sin(a))) for a in [i * math.pi / 4 for i in range(8)]]
            pts.append(pcbnew.VECTOR2I(int(x), int(y)))
            if not near_hole(x, y) and all(zf.Contains(p) and zb.Contains(p) for p in pts):
                v = pcbnew.PCB_VIA(board); v.SetPosition(pcbnew.VECTOR2I(int(x), int(y))); v.SetNet(gnd)
                v.SetWidth(mm(0.6)); v.SetDrill(mm(0.3)); v.SetLayerPair(pcbnew.F_Cu, pcbnew.B_Cu); board.Add(v); n += 1
            x += mm(5)
        y += mm(5)
    print('stitching vias', n)
    filler.Fill(board.Zones())
    # any ground fragment still without a via or a through-hole ground pad gets one
    conn = [v.GetPosition() for v in board.GetTracks() if v.GetClass() == 'PCB_VIA' and v.GetNetname() == 'GND']
    conn += [p.GetPosition() for f in board.GetFootprints() for p in f.Pads() if p.GetNetname() == 'GND' and p.HasHole()]
    zfz = [z for z in board.Zones() if not z.GetIsRuleArea() and z.IsOnLayer(pcbnew.F_Cu)][0]
    zbz = [z for z in board.Zones() if not z.GetIsRuleArea() and z.IsOnLayer(pcbnew.B_Cu)][0]
    extra = 0
    for z, other in ((zfz, zbz), (zbz, zfz)):
        fp = z.GetFilledPolysList(z.GetLayer()); op = other.GetFilledPolysList(other.GetLayer())
        for i in range(fp.OutlineCount()):
            one = fp.UnitSet(i)
            if any(one.Contains(c) for c in conn): continue
            bb = fp.Outline(i).BBox(); done = False
            for yy in range(bb.GetTop(), bb.GetBottom(), mm(0.1)):
                for xx in range(bb.GetLeft(), bb.GetRight(), mm(0.1)):
                    pts = [pcbnew.VECTOR2I(int(xx + r * math.cos(a)), int(yy + r * math.sin(a))) for a in [k * math.pi / 4 for k in range(8)]]
                    pts.append(pcbnew.VECTOR2I(xx, yy))
                    if not near_hole(xx, yy) and all(one.Contains(p) and op.Contains(p) for p in pts):
                        v = pcbnew.PCB_VIA(board); v.SetPosition(pcbnew.VECTOR2I(xx, yy)); v.SetNet(gnd)
                        v.SetWidth(mm(0.6)); v.SetDrill(mm(0.3)); v.SetLayerPair(pcbnew.F_Cu, pcbnew.B_Cu); board.Add(v)
                        extra += 1; done = True; break
                if done: break
            if not done: print('no room for a via in a ground fragment at', pcbnew.ToMM(bb.GetLeft()), pcbnew.ToMM(bb.GetTop()))
    print('fragment vias', extra)
    filler.Fill(board.Zones())

    # ground islands joined only to each other (not to the main plane): a via where one of them
    # overlaps the main group's copper on the other layer
    def islands():
        frags = []
        for z in (zfz, zbz):
            L = z.GetLayer(); fp = z.GetFilledPolysList(L)
            for i in range(fp.OutlineCount()):
                frags.append((L, fp.UnitSet(i), fp.Outline(i).BBox()))
        par = list(range(len(frags)))
        def root(a):
            while par[a] != a: par[a] = par[par[a]]; a = par[a]
            return a
        pts = [t.GetPosition() for t in board.GetTracks() if t.GetClass() == 'PCB_VIA' and t.GetNetname() == 'GND']
        pts += [p.GetPosition() for f in board.GetFootprints() for p in f.Pads() if p.GetNetname() == 'GND' and p.HasHole()]
        for q in pts:
            hit = [i for i, f in enumerate(frags) if f[1].Contains(q)]
            for h in hit[1:]: par[root(h)] = root(hit[0])
        for t in board.GetTracks():
            if t.GetClass() == 'PCB_TRACK' and t.GetNetname() == 'GND':
                hit = [i for i, f in enumerate(frags) if f[0] == t.GetLayer() and (f[1].Contains(t.GetStart()) or f[1].Contains(t.GetEnd()))]
                for h in hit[1:]: par[root(h)] = root(hit[0])
        groups = {}
        for i in range(len(frags)): groups.setdefault(root(i), []).append(i)
        main = max(groups.values(), key=lambda g: sum(frags[i][2].GetArea() for i in g))
        return frags, main, [g for g in groups.values() if g is not main]
    joined = 0
    for _ in range(5):
        frags, main, rest = islands()
        if not rest: break
        progress = False
        for g in rest:
            done = False
            for i in g:
                L, one, bb = frags[i]
                others = [frags[j][1] for j in main if frags[j][0] != L]
                for yy in range(bb.GetTop(), bb.GetBottom(), mm(0.1)):
                    for xx in range(bb.GetLeft(), bb.GetRight(), mm(0.1)):
                        pts = [pcbnew.VECTOR2I(int(xx + r * math.cos(a)), int(yy + r * math.sin(a))) for a in [k * math.pi / 4 for k in range(8)]]
                        pts.append(pcbnew.VECTOR2I(xx, yy))
                        if near_hole(xx, yy) or not all(one.Contains(p) for p in pts): continue
                        if not any(all(o.Contains(p) for p in pts) for o in others): continue
                        v = pcbnew.PCB_VIA(board); v.SetPosition(pcbnew.VECTOR2I(xx, yy)); v.SetNet(gnd)
                        v.SetWidth(mm(0.6)); v.SetDrill(mm(0.3)); v.SetLayerPair(pcbnew.F_Cu, pcbnew.B_Cu); board.Add(v)
                        holes.append(pcbnew.VECTOR2I(xx, yy)); joined += 1; done = True; break
                    if done: break
                if done: break
            progress |= done
        filler.Fill(board.Zones())
        if not progress: break
    frags, main, rest = islands()
    for g in rest:
        for i in g:
            print('ground island still isolated at', [round(pcbnew.ToMM(v), 1) for v in (frags[i][2].GetLeft(), frags[i][2].GetTop())])
    print('island vias', joined)
    pcbnew.SaveBoard(path, board)
    print('saved')
