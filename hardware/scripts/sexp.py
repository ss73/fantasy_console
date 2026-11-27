"""Minimal S-expression reader/writer for KiCad files."""
import os, re

# KiCad's shared library folder (symbols/, footprints/); override with KICAD_SHARE
KICAD = os.environ.get('KICAD_SHARE', os.path.expanduser('~/Applications/KiCad/KiCad.app/Contents/SharedSupport'))

class Sym(str):
    """An unquoted atom."""

TOK = re.compile(r'\s*(?:(\()|(\))|"((?:[^"\\]|\\.)*)"|([^\s()"]+))', re.S)

def parse(text):
    stack, cur = [], []
    pos = 0
    n = len(text)
    while pos < n:
        m = TOK.match(text, pos)
        if not m:
            if text[pos:].strip() == '': break
            raise ValueError(f'bad token at {pos}: {text[pos:pos+40]!r}')
        pos = m.end()
        if m.group(1): stack.append(cur); cur = []
        elif m.group(2): done = cur; cur = stack.pop(); cur.append(done)
        elif m.group(3) is not None:
            cur.append(m.group(3).replace('\\"', '"').replace('\\\\', '\\'))
        elif m.group(4) is not None: cur.append(Sym(m.group(4)))
    return cur[0]

def q(s):
    return '"' + s.replace('\\', '\\\\').replace('"', '\\"').replace('\n', '\\n') + '"'

def dump(x, ind=0):
    if isinstance(x, list):
        if not any(isinstance(c, list) for c in x):
            return '(' + ' '.join(dump(c) for c in x) + ')'
        parts = [dump(c, ind + 1) for c in x]
        out = '(' + parts[0]
        for c, p in zip(x[1:], parts[1:]):
            out += ('\n' + '\t' * (ind + 1) + p) if isinstance(c, list) else (' ' + p)
        return out + '\n' + '\t' * ind + ')'
    if isinstance(x, Sym): return str(x)
    if isinstance(x, bool): return 'yes' if x else 'no'
    if isinstance(x, (int, float)):
        s = f'{x:.4f}'.rstrip('0').rstrip('.')
        return '0' if s in ('-0', '') else s
    return q(x)

def find(x, key):
    return [c for c in x if isinstance(c, list) and c and c[0] == key]

def first(x, key):
    r = find(x, key)
    return r[0] if r else None

_libs = {}
LIBPATHS = {}           # project libraries: name -> .kicad_sym path
def lib(name):
    if name not in _libs:
        path = LIBPATHS.get(name, f'{KICAD}/symbols/{name}.kicad_sym')
        _libs[name] = parse(open(path, encoding='utf-8').read())
    return _libs[name]

def lib_symbol(lib_id):
    """Return the flattened symbol definition named 'Lib:Name' as it goes in lib_symbols."""
    import copy
    libname, name = lib_id.split(':')
    L = lib(libname)
    syms = {s[1]: s for s in find(L, 'symbol')}
    s = copy.deepcopy(syms[name])
    ext = first(s, 'extends')
    if ext:
        parent = lib_symbol(f'{libname}:{ext[1]}')
        pname = ext[1]
        merged = [Sym('symbol'), lib_id]
        props = {p[1]: p for p in find(s, 'property')}
        for c in parent[2:]:
            if isinstance(c, list) and c[0] == 'property' and c[1] in props:
                merged.append(props.pop(c[1]))
            elif isinstance(c, list) and c[0] == 'symbol':
                c = copy.deepcopy(c); c[1] = c[1].replace(pname.split(':')[-1], name, 1); merged.append(c)
            else:
                merged.append(c)
        for p in props.values(): merged.append(p)
        return merged
    s[1] = lib_id
    return s

def pins(symdef, unit=None):
    """List of dicts: number, name, x, y, rot, type for a flattened symbol (all units or one)."""
    out = []
    for sub in find(symdef, 'symbol'):
        m = re.search(r'_(\d+)_(\d+)$', sub[1])
        u = int(m.group(1))
        if unit is not None and u not in (0, unit): continue
        for p in find(sub, 'pin'):
            at = first(p, 'at')
            out.append(dict(type=str(p[1]), name=first(p, 'name')[1], number=first(p, 'number')[1],
                            x=float(at[1]), y=float(at[2]), rot=int(float(at[3])) if len(at) > 3 else 0,
                            unit=u, hidden=any(c == Sym('hide') or (isinstance(c, list) and c[:2] == [Sym('hide'), Sym('yes')]) for c in p)))
    return out

def model(path, offset=(0, 0, 0), rotate=(0, 0, 0)):
    """A footprint's 3D model entry (offset in mm, y up as in KiCad's 3D viewer)."""
    return [Sym('model'), path, [Sym('offset'), [Sym('xyz'), *offset]], [Sym('scale'), [Sym('xyz'), 1, 1, 1]],
            [Sym('rotate'), [Sym('xyz'), *rotate]]]

