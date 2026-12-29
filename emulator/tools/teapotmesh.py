#!/usr/bin/env python3
"""teapotmesh: cuts the Utah teapot into triangles for demos/teapot.lua.

  teapotmesh.py [demos/teapot.lua]

Reads the Bezier patches from firmware/src/teapot_data.h (FreeGLUT's, MIT licence), cuts each into
an N x N grid as firmware/src/teapot_geom.c does, merges the corners the patches share, drops the
triangles that close up to a point (the lid's knob and the bottom's centre) and turns all of them
to face outwards. Rewrites the lines between "-- MESH BEGIN" and "-- MESH END" in the Lua file
with two strings: VERTS, every vertex's x, then every y, then every z, as little-endian int16 in
1/4096ths (model space, z up, centred on the origin), and TRIS, each triangle's three 1-based vertex numbers packed as
a | b << 10 | c << 20 in a little-endian int32, counter-clockwise seen from outside."""
import os, re, struct, sys

N = 4
SCALE = 4096
HERE = os.path.dirname(os.path.abspath(__file__))


def read_patches():
    src = open(os.path.join(HERE, '..', '..', 'firmware', 'src', 'teapot_data.h')).read()
    pd = src[src.index('patchdata_teapot'):src.index('cpdata_teapot')]
    patches = [list(map(int, re.findall(r'-?\d+', row))) for row in re.findall(r'\{([^{}]*)\}', pd)]
    cd = src[src.index('cpdata_teapot'):]
    cd = cd[:cd.index('};')]
    points = [[float(v.rstrip('f')) for v in re.findall(r'-?[\d.]+(?:e-?\d+)?f?', row)]
              for row in re.findall(r'\{([^{}]*)\}', cd)]
    assert len(patches) == 10 and all(len(p) == 16 for p in patches) and all(len(p) == 3 for p in points)
    return patches, points


def bern(t):
    s = 1 - t
    return [s * s * s, 3 * t * s * s, 3 * t * t * s, t * t * t]


def mesh():
    patches, points = read_patches()
    verts, seen, tris = [], {}, []

    def vertex(x, y, z):
        q = (round(x * SCALE), round(y * SCALE), round(z * SCALE))
        if q not in seen:
            verts.append(q)
            seen[q] = len(verts)                         # 1-based, as Lua counts
        return seen[q]

    b = [bern(i / N) for i in range(N + 1)]
    for p, patch in enumerate(patches):
        # rim, body, lid and bottom go round all four quadrants; handle and spout are mirrored
        for c in range(4 if p < 6 else 2):
            cp = []
            for k in patch:
                x, y, z = points[k]
                if p < 6:
                    for _ in range(c):
                        x, y = -y, x                     # 90 degrees about z
                elif c == 1:
                    y = -y
                cp.append((x, y, z))
            grid = {}
            for i in range(N + 1):
                for j in range(N + 1):
                    pt = [0.0, 0.0, 0.0]
                    for a in range(4):
                        for bb in range(4):
                            w = b[i][a] * b[j][bb]
                            for d in range(3):
                                pt[d] += w * cp[a * 4 + bb][d]
                    grid[i, j] = vertex(pt[0] - 0.2, pt[1], pt[2] - 1.55)   # centred
            mirrored = p >= 6 and c == 1
            for i in range(N):
                for j in range(N):
                    a, bq, e, d = grid[i, j], grid[i + 1, j], grid[i + 1, j + 1], grid[i, j + 1]
                    for t in ((a, bq, e), (a, e, d)):
                        if len(set(t)) == 3:
                            tris.append((t[0], t[2], t[1]) if mirrored else t)

    def normal_out(t):                                   # +1 if it faces away from the axis
        (ax, ay, az), (bx, by, bz), (cx, cy, cz) = (verts[v - 1] for v in t)
        ux, uy, uz, wx, wy, wz = bx - ax, by - ay, bz - az, cx - ax, cy - ay, cz - az
        nx, ny = uy * wz - uz * wy, uz * wx - ux * wz
        return 1 if nx * (ax + 0.2 * SCALE) + ny * ay > 0 else -1

    if sum(normal_out(t) for t in tris) < 0:
        tris = [(a, c, bq) for a, bq, c in tris]
    assert len(verts) < 1024 and len(tris) < 2048
    return verts, tris


def lua_string(name, data):
    body = ''.join('\\x%02X' % ch for ch in data)
    lines = [body[i:i + 96] for i in range(0, len(body), 96)]
    return f'local {name} = "\\z\n  ' + '\\z\n  '.join(lines) + '"\n'


def main():
    path = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, '..', 'demos', 'teapot.lua')
    verts, tris = mesh()
    vdata = b''.join(struct.pack(f'<{len(verts)}h', *(v[d] for v in verts)) for d in range(3))
    tdata = b''.join(struct.pack('<i', a | bq << 10 | c << 20) for a, bq, c in tris)
    block = (f'-- {len(verts)} vertices and {len(tris)} triangles, written by tools/teapotmesh.py\n'
             + lua_string('VERTS', vdata) + lua_string('TRIS', tdata))
    src = open(path).read()
    start = src.index('-- MESH BEGIN\n') + len('-- MESH BEGIN\n')
    end = src.index('-- MESH END')
    open(path, 'w').write(src[:start] + block + src[end:])
    print(f'teapotmesh: {len(verts)} vertices, {len(tris)} triangles')


if __name__ == '__main__':
    main()
