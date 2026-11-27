"""Small VRML 2.0 writer for simple 3D part models that KiCad can render.

Coordinates are in the footprint frame, in mm: x right, y down the screen (as in the PCB editor), z up from the
board. KiCad's VRML units are 0.1 inch with y pointing up, which these helpers convert to. Every solid is an
IndexedFaceSet with its faces turned outward (KiCad's VRML reader ignores Cylinder nodes and shades inward faces
dark)."""
import math

MM = 1 / 2.54

def material(r, g, b, shine=0.2):
    return (f'appearance Appearance {{ material Material {{ diffuseColor {r} {g} {b} '
            f'specularColor {shine} {shine} {shine} shininess {shine} }} }}')

BLACK = material(0.08, 0.08, 0.08, 0.1)
GREY = material(0.42, 0.42, 0.44, 0.15)
DARK = material(0.03, 0.03, 0.03, 0.0)
NICKEL = material(0.72, 0.72, 0.74, 0.6)
PIN = material(0.85, 0.85, 0.87, 0.7)

def _solid(pts, faces, colour, inside=None):
    """pts in footprint mm; faces as index lists. Turns each face to point away from a point inside the solid: the
    solid's centre, or inside[i] for face i (for shapes with a hole, whose centre is not inside them)."""
    cx = sum(p[0] for p in pts) / len(pts); cy = sum(p[1] for p in pts) / len(pts); cz = sum(p[2] for p in pts) / len(pts)
    out = []
    for i, f in enumerate(faces):
        if inside:
            cx, cy, cz = inside[i]
        nx = ny = nz = 0.0                                   # Newell normal
        for i in range(len(f)):
            a, b = pts[f[i]], pts[f[(i + 1) % len(f)]]
            nx += (a[1] - b[1]) * (a[2] + b[2]); ny += (a[2] - b[2]) * (a[0] + b[0]); nz += (a[0] - b[0]) * (a[1] + b[1])
        fx = sum(pts[i][0] for i in f) / len(f) - cx; fy = sum(pts[i][1] for i in f) / len(f) - cy
        fz = sum(pts[i][2] for i in f) / len(f) - cz
        # the footprint frame is left-handed once y points down, so outward faces have a negative dot product here
        out.append(f if nx * fx + ny * fy + nz * fz < 0 else list(reversed(f)))
    coords = ', '.join(f'{x*MM:.4f} {-y*MM:.4f} {z*MM:.4f}' for x, y, z in pts)
    idx = ', '.join(' '.join(str(i) for i in f) + ' -1' for f in out)
    return f'Shape {{ {colour} geometry IndexedFaceSet {{ solid FALSE coord Coordinate {{ point [ {coords} ] }} coordIndex [ {idx} ] }} }}'

def prism(outline, axis, a0, a1, colour):
    """Extrudes a convex outline. axis 'x': outline in (y, z), from x = a0 to a1; 'y': outline in (x, z); 'z': (x, y)."""
    n = len(outline)
    def p(u, v, a):
        return (a, u, v) if axis == 'x' else (u, a, v) if axis == 'y' else (u, v, a)
    pts = [p(u, v, a0) for u, v in outline] + [p(u, v, a1) for u, v in outline]
    faces = [[k, (k + 1) % n, n + (k + 1) % n, n + k] for k in range(n)]
    faces += [list(range(n)), list(range(n, 2 * n))]
    return _solid(pts, faces, colour)

def tube(outer, inner, axis, a0, a1, colour):
    """A ring-shaped prism: the area between two outlines with the same number of points (see resample), from
    a0 to a1 along axis, with its outer and inner walls."""
    n = len(outer)
    assert len(inner) == n
    def p(uv, a):
        u, v = uv
        return (a, u, v) if axis == 'x' else (u, a, v) if axis == 'y' else (u, v, a)
    pts = [p(q, a0) for q in outer] + [p(q, a1) for q in outer] + [p(q, a0) for q in inner] + [p(q, a1) for q in inner]
    faces, inside = [], []
    for k in range(n):
        j = (k + 1) % n
        ring = [k, j, n + k, n + j, 2 * n + k, 2 * n + j, 3 * n + k, 3 * n + j]
        mid = tuple(sum(pts[i][c] for i in ring) / 8 for c in range(3))        # inside the wall between k and j
        for f in ([k, j, n + j, n + k], [2 * n + k, 2 * n + j, 3 * n + j, 3 * n + k],
                  [k, j, 2 * n + j, 2 * n + k], [n + k, n + j, 3 * n + j, 3 * n + k]):
            faces.append(f); inside.append(mid)
    return _solid(pts, faces, colour, inside)

def resample(outline, n):
    """The closed outline as n points evenly spaced along its length (so two similar outlines pair up)."""
    segs = [(outline[i], outline[(i + 1) % len(outline)]) for i in range(len(outline))]
    lens = [math.dist(a, b) for a, b in segs]
    total = sum(lens)
    out, i, acc = [], 0, 0.0
    for k in range(n):
        t = total * k / n
        while acc + lens[i] < t:
            acc += lens[i]; i += 1
        a, b = segs[i]
        f = (t - acc) / lens[i] if lens[i] else 0
        out.append((a[0] + (b[0] - a[0]) * f, a[1] + (b[1] - a[1]) * f))
    return out

def port_outline(x0, x1, z0, z1, rc, steps=12):
    """Outline in (u, v): a rounded-corner square end at u = x0 (corner radius rc) and a fully round end at u = x1,
    counter-clockwise from the bottom-left corner."""
    r = (z1 - z0) / 2
    pts = []
    def arc(cu, cv, rad, a0, a1):
        for k in range(steps + 1):
            a = math.radians(a0 + (a1 - a0) * k / steps)
            pts.append((cu + rad * math.cos(a), cv + rad * math.sin(a)))
    arc(x0 + rc, z0 + rc, rc, 180, 270)
    arc(x1 - r, z0 + r, r, -90, 90)
    arc(x0 + rc, z1 - rc, rc, 90, 180)
    return pts

def box(x0, x1, y0, y1, z0, z1, colour):
    return prism([(x0, y0), (x1, y0), (x1, y1), (x0, y1)], 'z', z0, z1, colour)

def circle(r, cu=0.0, cv=0.0, sides=32):
    return [(cu + r * math.cos(2 * math.pi * k / sides), cv + r * math.sin(2 * math.pi * k / sides)) for k in range(sides)]

def write(path, title, parts):
    open(path, 'w').write(f'#VRML V2.0 utf8\n# {title}\n' + '\n'.join(parts) + '\n')
    print('wrote', path)
