"""Small STEP (AP214) writer for simple part models: solids made by extruding outlines, each in one colour.

The same frame as vrml.py: footprint mm, x right, y down the screen (as in the PCB editor), z up from the board.
STEP models in KiCad are in mm with y pointing up, which write() converts to. Each part is a closed B-rep solid
(a MANIFOLD_SOLID_BREP of planar faces), so CAD programs open the file as real solids a case can be designed
against, and kicad-cli's STEP export of the board includes them (VRML models it leaves out)."""
import math

def colour(r, g, b):
    return (r, g, b)

PCB_GREEN = colour(0.05, 0.36, 0.17)
SOLDER_MASK_BLACK = colour(0.06, 0.06, 0.07)
BLACK = colour(0.08, 0.08, 0.08)
GREY = colour(0.42, 0.42, 0.44)
NICKEL = colour(0.72, 0.72, 0.74)
GOLD = colour(0.83, 0.68, 0.22)
WHITE = colour(0.9, 0.9, 0.88)

def prism(outline, axis, a0, a1, rgb, holes=()):
    """Extrudes an outline (and the holes through it). axis 'x': outline in (y, z), from x = a0 to a1;
    'y': outline in (x, z); 'z': (x, y). The outline may be concave; holes are outlines inside it."""
    def p(u, v, a):
        return (a, u, v) if axis == 'x' else (u, a, v) if axis == 'y' else (u, v, a)
    return ([[p(u, v, a0) for u, v in loop] for loop in [outline, *holes]],
            p(0, 0, a1 - a0) if axis != 'x' else (a1 - a0, 0, 0), rgb)

def tube(outer, inner, axis, a0, a1, rgb):
    return prism(outer, axis, a0, a1, rgb, holes=[inner])

def box(x0, x1, y0, y1, z0, z1, rgb):
    return prism([(x0, y0), (x1, y0), (x1, y1), (x0, y1)], 'z', z0, z1, rgb)

def circle(r, cu=0.0, cv=0.0, sides=24):
    return [(cu + r * math.cos(2 * math.pi * k / sides), cv + r * math.sin(2 * math.pi * k / sides)) for k in range(sides)]

def rounded_rect(u0, u1, v0, v1, r, steps=4):
    pts = []
    for cu, cv, a in ((u1 - r, v0 + r, -90), (u1 - r, v1 - r, 0), (u0 + r, v1 - r, 90), (u0 + r, v0 + r, 180)):
        for k in range(steps + 1):
            t = math.radians(a + 90 * k / steps)
            pts.append((cu + r * math.cos(t), cv + r * math.sin(t)))
    return pts


def _sub(a, b): return (a[0] - b[0], a[1] - b[1], a[2] - b[2])
def _add(a, b): return (a[0] + b[0], a[1] + b[1], a[2] + b[2])
def _dot(a, b): return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
def _cross(a, b): return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])
def _unit(a):
    n = math.sqrt(_dot(a, a))
    return (a[0] / n, a[1] / n, a[2] / n)
def _newell(loop):
    n = [0.0, 0.0, 0.0]
    for i in range(len(loop)):
        a, b = loop[i], loop[(i + 1) % len(loop)]
        n[0] += (a[1] - b[1]) * (a[2] + b[2]); n[1] += (a[2] - b[2]) * (a[0] + b[0]); n[2] += (a[0] - b[0]) * (a[1] + b[1])
    return tuple(n)


class _Writer:
    def __init__(self):
        self.lines = []

    def add(self, text):
        self.lines.append(text)
        return f'#{len(self.lines)}'

    def point(self, p):
        return self.add('CARTESIAN_POINT(\'\',(%s));' % ','.join(_real(c) for c in p))

    def direction(self, d):
        return self.add('DIRECTION(\'\',(%s));' % ','.join(_real(c) for c in d))

    def placement(self, origin, axis, ref):
        return self.add(f'AXIS2_PLACEMENT_3D(\'\',{self.point(origin)},{self.direction(axis)},{self.direction(ref)});')


def _real(x):
    s = f'{x:.6f}'.rstrip('0')
    return s if s != '-0.' else '0.'


def _solid(w, loops, extrude):
    """One MANIFOLD_SOLID_BREP: the loops (outline first, then holes) as the bottom face, swept by extrude."""
    up = _unit(extrude)
    fixed = []
    for i, loop in enumerate(loops):
        n = _newell(loop)
        ccw = _dot(n, up) > 0                          # counter-clockwise seen from the extrude direction
        fixed.append(loop if ccw == (i == 0) else list(reversed(loop)))   # outline CCW, holes CW
    verts, edges = {}, {}
    def vertex(p):
        key = tuple(round(c, 6) for c in p)
        if key not in verts:
            verts[key] = w.add(f'VERTEX_POINT(\'\',{w.point(p)});')
        return verts[key]
    def edge(a, b):                                    # the edge a -> b, and whether it is used that way
        ka, kb = tuple(round(c, 6) for c in a), tuple(round(c, 6) for c in b)
        if (kb, ka) in edges:
            return edges[(kb, ka)], False
        if (ka, kb) not in edges:
            d = _sub(b, a)
            line = w.add(f'LINE(\'\',{w.point(a)},'
                         f'{w.add(f"VECTOR(\'\',{w.direction(_unit(d))},{_real(math.sqrt(_dot(d, d)))});")});')
            edges[(ka, kb)] = w.add(f'EDGE_CURVE(\'\',{vertex(a)},{vertex(b)},{line},.T.);')
        return edges[(ka, kb)], True
    def face(points_loops, normal, ref):
        bounds = []
        for k, pts in enumerate(points_loops):
            oriented = []
            for i in range(len(pts)):
                e, same = edge(pts[i], pts[(i + 1) % len(pts)])
                oriented.append(w.add(f'ORIENTED_EDGE(\'\',*,*,{e},{".T." if same else ".F."});'))
            loop = w.add(f'EDGE_LOOP(\'\',({",".join(oriented)}));')
            kind = 'FACE_OUTER_BOUND' if k == 0 else 'FACE_BOUND'
            bounds.append(w.add(f'{kind}(\'\',{loop},.T.);'))
        plane = w.add(f'PLANE(\'\',{w.placement(points_loops[0][0], normal, ref)});')
        return w.add(f'ADVANCED_FACE(\'\',({",".join(bounds)}),{plane},.T.);')

    tops = [[_add(p, extrude) for p in loop] for loop in fixed]
    ref0 = _unit(_sub(fixed[0][1], fixed[0][0]))
    faces = [face(tops, up, ref0),
             face([list(reversed(loop)) for loop in fixed], (-up[0], -up[1], -up[2]), ref0)]
    for loop, top in zip(fixed, tops):
        for i in range(len(loop)):
            j = (i + 1) % len(loop)
            along = _unit(_sub(loop[j], loop[i]))
            faces.append(face([[loop[i], loop[j], top[j], top[i]]], _unit(_cross(along, up)), along))
    shell = w.add(f'CLOSED_SHELL(\'\',({",".join(faces)}));')
    return w.add(f'MANIFOLD_SOLID_BREP(\'\',{shell});')


def write(path, title, parts):
    """parts from prism/tube/box, in the footprint frame (y down); written with y up, as KiCad expects."""
    w = _Writer()
    app = w.add('APPLICATION_CONTEXT(\'core data for automotive mechanical design processes\');')
    w.add(f'APPLICATION_PROTOCOL_DEFINITION(\'international standard\',\'automotive_design\',2000,{app});')
    pctx = w.add(f'PRODUCT_CONTEXT(\'\',{app},\'mechanical\');')
    name = title.replace("'", '')
    prod = w.add(f'PRODUCT(\'{name}\',\'{name}\',\'\',({pctx}));')
    w.add(f'PRODUCT_RELATED_PRODUCT_CATEGORY(\'part\',$,({prod}));')
    form = w.add(f'PRODUCT_DEFINITION_FORMATION(\'\',\'\',{prod});')
    dctx = w.add(f'PRODUCT_DEFINITION_CONTEXT(\'part definition\',{app},\'design\');')
    pdef = w.add(f'PRODUCT_DEFINITION(\'design\',\'\',{form},{dctx});')
    pds = w.add(f'PRODUCT_DEFINITION_SHAPE(\'\',\'\',{pdef});')
    mm = w.add('(LENGTH_UNIT()NAMED_UNIT(*)SI_UNIT(.MILLI.,.METRE.));')
    rad = w.add('(NAMED_UNIT(*)PLANE_ANGLE_UNIT()SI_UNIT($,.RADIAN.));')
    sr = w.add('(NAMED_UNIT(*)SI_UNIT($,.STERADIAN.)SOLID_ANGLE_UNIT());')
    unc = w.add(f'UNCERTAINTY_MEASURE_WITH_UNIT(LENGTH_MEASURE(1.E-06),{mm},\'distance_accuracy_value\',\'\');')
    ctx = w.add(f'(GEOMETRIC_REPRESENTATION_CONTEXT(3)GLOBAL_UNCERTAINTY_ASSIGNED_CONTEXT(({unc}))'
                f'GLOBAL_UNIT_ASSIGNED_CONTEXT(({mm},{rad},{sr}))REPRESENTATION_CONTEXT(\'\',\'\'));')
    solids, styled, styles = [], [], {}
    for loops, extrude, rgb in parts:
        flip = lambda p: (p[0], -p[1], p[2])
        sol = _solid(w, [[flip(p) for p in loop] for loop in loops], flip(extrude))
        solids.append(sol)
        if rgb not in styles:
            c = w.add(f'COLOUR_RGB(\'\',{_real(rgb[0])},{_real(rgb[1])},{_real(rgb[2])});')
            fill = w.add(f'FILL_AREA_STYLE(\'\',({w.add(f"FILL_AREA_STYLE_COLOUR(\'\',{c});")}));')
            side = w.add(f'SURFACE_SIDE_STYLE(\'\',({w.add(f"SURFACE_STYLE_FILL_AREA({fill});")}));')
            styles[rgb] = w.add(f'PRESENTATION_STYLE_ASSIGNMENT(({w.add(f"SURFACE_STYLE_USAGE(.BOTH.,{side});")}));')
        styled.append(w.add(f'STYLED_ITEM(\'color\',({styles[rgb]}),{sol});'))
    origin = w.placement((0, 0, 0), (0, 0, 1), (1, 0, 0))
    rep = w.add(f'ADVANCED_BREP_SHAPE_REPRESENTATION(\'{name}\',({",".join(solids)},{origin}),{ctx});')
    w.add(f'SHAPE_DEFINITION_REPRESENTATION({pds},{rep});')
    w.add(f'MECHANICAL_DESIGN_GEOMETRIC_PRESENTATION_REPRESENTATION(\'\',({",".join(styled)}),{ctx});')
    head = ('ISO-10303-21;\nHEADER;\n'
            f'FILE_DESCRIPTION((\'{name}\'),\'2;1\');\n'
            f'FILE_NAME(\'{name}\',\'\',(\'\'),(\'\'),\'hardware/scripts/step.py\',\'\',\'\');\n'
            'FILE_SCHEMA((\'AUTOMOTIVE_DESIGN { 1 0 10303 214 1 1 1 1 }\'));\nENDSEC;\nDATA;\n')
    body = '\n'.join(f'#{i + 1}={line}' for i, line in enumerate(w.lines))
    open(path, 'w').write(head + body + '\nENDSEC;\nEND-ISO-10303-21;\n')
    print('wrote', path, f'({len(parts)} solids)')
