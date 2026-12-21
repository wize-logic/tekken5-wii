#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""shader_kinds.py - what each of Tekken 5's model shaders computes, from its micro code (docs/tekken5-shaders.md).

  shader_kinds.py <vu1 images dir> <out dir> [--json families.json]

Reads the VU1 code memory images vu_static.py writes (<key>_<entry>.bin), runs every program at 0x2800 or 0x2810
symbolically along each of its paths (wii/tools/vu_sym.py) and classifies what its packet's words are made of. The
engine's model shaders all come from one generator: the same transform, clip tests and fog word, and a few options
(the colour, the alpha, the texture's coordinates, cull, more lights, a highlight, an edit of the packet's TEX0).
Writes <out dir>/tekken5_shader_kinds.inc: a t5::ShaderKind initializer (wii/games/tekken5/shader_kind.hpp) for
every model shader, ordered by key. Effects, the sprite and screen-copy programs and the skinning routines that land
at 0x2800 are not model shaders and get no row. --json: every image with its family, parameters and paths.

Python 3 standard library only; the output depends only on the images (the same twice).
"""
import argparse
import collections
import json
import os
import re
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', '..', 'tools'))
import vu_sym  # noqa: E402

LANES = 'xyzw'
TOP, OUT, OUT2 = 400, 700, 850


# ---- names: what the setup program (0x0128's routines) puts where ----------------------------------------------------
def names(kind, n, l):
    """VF28-31 = M0-3 the matrix to the GS; VF21-23 = M25-27 the lights' rows; VF24-26.xyz = M32-34 their colours;
    VF27.xyz = M31 the ambient; VF24-27.w = M46 the fog's numbers; M24.w the far depth"""
    if kind == 'R':
        if 28 <= n <= 31: return f'MAT{n-28}.{LANES[l]}'
        if 21 <= n <= 23: return f'LROW{n-21}.{LANES[l]}'
        if 24 <= n <= 26 and l < 3: return f'LCOL{n-24}.{LANES[l]}'
        if n == 27 and l < 3: return f'AMB.{LANES[l]}'
        if l == 3 and 24 <= n <= 27: return ('FOGMIN', 'FOGMAX', 'FOGSCALE', 'FOGOFF')[n - 24]
        return None
    if 0 <= n <= 3: return f'MAT{n}.{LANES[l]}'
    if 25 <= n <= 27: return f'LROW{n-25}.{LANES[l]}'
    if 32 <= n <= 34 and l < 3: return f'LCOL{n-32}.{LANES[l]}'
    if n == 31 and l < 3: return f'AMB.{LANES[l]}'
    if n == 46: return ('FOGMIN', 'FOGMAX', 'FOGSCALE', 'FOGOFF')[l]
    if n == 24 and l == 3: return 'FAR'
    return None


Q = 'div(1, MAT0[v+0.q0].w+)'
SIX = 'fcand 010A85: S(v+0) vs 4095.94: +x,+y ; S(v+0) vs 0: -x,-y,-z ; S(v+0) vs FAR: +z'


# ---- a path's parameters from its vertex's words -----------------------------------------------------------------------
def colour_params(s):
    if s in ('v+0.q2.x', 'ftoi(0x0, itof(0x0, v+0.q2.x))', 'max(0, v+0.q2.x)'):
        return {'rgb': 'vertex'}
    if s in ('ftoi(0x0, 128)', '1.79366e-43'):  # (the second: 128 as an integer's bits)
        return {'rgb': 'const128'}
    m = re.fullmatch(r'ftoi\(0x0, (.*)\)', s)
    body = m.group(1) if m else s
    m = re.fullmatch(r'min\((.*), (\d+)\)', body) or re.fullmatch(r'min\((\d+), (.*)\)', body)
    clamp = None
    if m:
        a, b = m.groups()
        if a.isdigit(): a, b = b, a
        body, clamp = a, int(b)
    p = {'rgb': 'lit', 'clamp': clamp}
    p['dir3'] = 'LROW0[v+0.q1]' in body
    p['dir4'] = 'M28[v+0.q1]' in body           # four more directional lights, rows in 28-30
    p['point4'] = 'sub(M28.x, v+0.q0.x)' in body  # four point lights at 28-30
    p['spec'] = ('M53' if 'M53' in body else 'M52' if 'M52' in body else None) if 'M39' in body else None
    p['ambient'] = 'AMB.x' in body
    p['vcol'] = 'mod' if '0.0078125*itof(0x0, v+0.q2.x)' in body else 'add' if 'itof(0x0, v+0.q2.x)' in body else None
    if not (p['dir3'] or p['dir4'] or p['point4'] or p['spec']):
        p['rgb'] = 'other'
        p['expr'] = s[:300]
    if 'sub(1, ((-1 + 0.0078125' in body:  # (the vertex colour as a tangent: hair)
        p['rgb'] = 'other'
        p['expr'] = s[:300]
    return p


def alpha_params(s):
    table = {
        'ftoi(0x0, 128*M48.w)': 'material',
        'ftoi(0x0, M48.w*itof(0x0, v+0.q2.w))': 'vertex*material',
        'ftoi(0x0, 128*M48.w*itof(0x0, v+0.q2.w))': 'vertex*material*128',
        'ftoi(0x0, min(255, M48.w*itof(0x0, v+0.q2.w)))': 'vertex*material, max 255',
        'ftoi(0x0, min(128*M48.w*itof(0x0, v+0.q2.w), 255))': 'vertex*material*128, max 255',
        'ftoi(0x0, M48.z*itof(0x0, v+0.q2.w))': 'vertex*M48.z',
    }
    if s in table: return {'alpha': table[s]}
    if 'M53' in s or 'M52' in s:
        own = '0.03125*itof(0x0, v+0.q2.w)' in s
        f = re.match(r'ftoi\(0x0, min\(\((\d+)\*', s)
        return {'alpha': 'highlight', 'eye': 'M53' if 'M53' in s else 'M52', 'own': own, 'factor': int(f.group(1)) if f else (None if own else 1)}
    return {'alpha': 'other', 'aexpr': s[:200]}


def st_params(s, q):
    if s == f'{Q}*v+0.q3.x': return {'st': 'q3'}
    if s == f'{Q}*v+0.q4.x': return {'st': 'q4'}
    if s == f'(0.5 + 0.5*M8[v+0.q1].x)*{Q}': return {'st': 'env M8-10'}
    if s == f'(0.5 + 0.5*M4[v+0.q1].x)*{Q}': return {'st': 'env M4-6'}
    if 'M54' in s and 'M4[v+0.q1]' in s and 'eatanxy' in s: return {'st': 'reflect M4-7, eye M54'}
    if 'M8[v+0.q1]' in s and 'neg(M8[v+0.q0]' in s: return {'st': 'reflect M8-11'}
    if 'LCOL0[v+0.q0]' in s: return {'st': 'projected M32-35' + (' (q too)' if q != Q else '')}
    if 'M54' in s and 'v+0.q3.x' in s: return {'st': 'sky'}
    return {'st': 'other', 'sexpr': s[:200]}


def fog_params(s):
    if s == 'ior(iand(lo16(v+0.q0.w), 0x8000), lo16(ftoi(0x4, min(FOGMAX, max((FOGOFF + FOGSCALE*MAT0[v+0.q0].w+), FOGMIN)))))':
        return {'fog': 'depth'}
    if s == 'ior(iand(lo16(v+0.q0.w), 0x8000), lo16(M47.w))': return {'fog': 'fixed 47.w'}
    m = re.fullmatch(r'ior\(iand\(lo16\(v\+0\.q0\.w\), 0x8000\), (0x[0-9a-f]+)\)', s)
    if m: return {'fog': 'const ' + m.group(1)}
    if 'FOGSCALE' in s and 'fcand' in s: return {'fog': 'depth', 'adc': 'in the word'}
    if 'FOGSCALE' in s: return {'fog': 'depth'}  # (clamped twice: the same numbers)
    return {'fog': 'other', 'fexpr': s[:200]}


def cond_params(p):
    r = {'clip': None, 'cull': None}
    for a in p.get('atoms', []):
        if a.startswith(SIX): r['clip'] = 'six'
        elif a.startswith('fcand'): r['clip'] = r['clip'] or ('other: ' + a[:160])
        # (the no-draw bit depends on the sign of z of the cross product of the last two edges on the screen)
        if a.startswith('fmand 0x20'): r['cull'] = 'cross z sign'
        elif a.startswith('fm'): r['cull'] = 'other: ' + a[:120]
    return r


def head_edit(p):
    h = p.get('head') or {}
    if h.get('O2.y') == 'ior(lo16(PKT2.y), 0x18)': return 'TEX0.TFX=HIGHLIGHT2'
    if h.get('O2.y') == 'iand(lo16(PKT2.y), 0xfffb)': return 'TEX0.TCC=0'
    if h.get('O1.x', '').startswith('iadd(iand(0x7e8'): return 'PRIM=line strip'
    if any(k[:2] in ('O0', 'O1', 'O2', 'O3') for k in h): return 'other'
    return None


KEYP = ['st', 'rgb', 'clamp', 'dir3', 'dir4', 'point4', 'spec', 'ambient', 'vcol', 'alpha', 'eye', 'own', 'factor', 'fog', 'adc', 'clip', 'cull']


def path_params(p):
    f = p.get('form')
    if f == 'unknown' or not f or (f['out_stride'], f['in_stride']) != (3, 5):
        return None
    o = p['out']
    if o.get('o2.x') != 'ftoi(0x4, MAT0[v+0.q0].x+*div(1, MAT0[v+0.q0].w+))':
        return None
    r = {}
    r.update(st_params(o.get('o0.x', ''), o.get('o0.z', '')))
    r.update(colour_params(o.get('o1.x', '')))
    r.update(alpha_params(o.get('o1.w', '')))
    r.update(fog_params(o.get('o2.w', '')))
    r.update(cond_params(p))
    r['head'] = head_edit(p)
    return r


def look(pp):
    st = pp['st']
    if st.startswith('projected'): return 'projected'
    if pp['rgb'] == 'other':
        e = pp.get('expr', '')
        if 'sub(1, ((-1 + 0.0078125' in e: return 'hair'
        if e == 'ftoi(0x0, (AMB.x + itof(0x0, v+0.q2.x)))': return 'coloured_ambient'
        return 'other'
    if pp['rgb'] == 'vertex': return 'coloured'
    if pp['rgb'] == 'const128': return 'flat'
    if pp['alpha'] == 'highlight': return 'highlight'
    if pp.get('spec'): return 'specular'
    if st.startswith('env') or st.startswith('reflect'): return 'lit_env'
    return 'lit'


def inputs(p):
    toks = set()
    for v in (p.get('out') or {}).values():
        toks |= set(re.findall(r'v\+0\.q(\d)\.([xyzw])', v))
    q = collections.defaultdict(str)
    for a, b in sorted(toks): q['q' + a] += b
    return dict(q)


def when(p):
    return ','.join(f'{k}={v}' for k, v in sorted(p['ints'].items())) or 'default'


def fixed_fog_same(paths):
    """with 47.z set, only the fog word differs (and it is 47.w as the game left it): for every path, the one that
    differs from it only by 47.z has the same parameters but the fog"""
    by = {tuple(sorted((k, v) for k, v in p['ints'].items() if k != '47.z')): p for p in paths if '47.z' not in p['ints']}
    pairs = 0
    for p in paths:
        if '47.z' not in p['ints']: continue
        other = by.get(tuple(sorted((k, v) for k, v in p['ints'].items() if k != '47.z')))
        if other is None: continue
        a, b = dict(p['params']), dict(other['params'])
        if a.get('fog') != 'fixed 47.w': return False
        a.pop('fog'); b.pop('fog')
        a.pop('adc', None); b.pop('adc', None)
        if a != b or p['look'] != other['look']: return False
        pairs += 1
    return pairs > 0


# ---- the table row ------------------------------------------------------------------------------------------------------
ST = {'q3': 'Q3', 'q4': 'Q4', 'env M8-10': 'Env8', 'env M4-6': 'Env4', 'reflect M8-11': 'Sphere8', 'reflect M4-7, eye M54': 'Angular4',
      'projected M32-35': 'Projected32', 'projected M32-35 (q too)': 'Projected32', 'sky': 'Sky'}
LOOK = {'lit': 'Lit', 'highlight': 'Lit', 'specular': 'Lit', 'lit_env': 'Lit', 'coloured': 'Coloured', 'coloured_ambient': 'ColouredAmbient',
        'flat': 'Flat', 'hair': 'Hair', 'projected': 'Projected'}
ALPHA = {'material': 'Material', 'vertex*material': 'VertexMaterial', 'vertex*M48.z': 'VertexM48z', 'highlight': 'Highlight',
         'vertex*material*128': 'VertexMaterial', 'vertex*material, max 255': 'VertexMaterial', 'vertex*material*128, max 255': 'VertexMaterial'}
HEAD = {None: 'None', 'TEX0.TCC=0': 'TccOff', 'TEX0.TFX=HIGHLIGHT2': 'Highlight2'}


def row(rec):
    p = rec['params']
    notes = []
    st = ST.get(p['st'])
    if p['st'] == 'projected M32-35 (q too)': notes.append('q is the GS\'s Q')
    if p['st'] == 'projected M32-35': notes.append('s,t divided by q in the program, Q = 1/w')
    alpha = ALPHA.get(p['alpha'])
    if p['alpha'] not in ('material', 'vertex*material', 'vertex*M48.z', 'highlight'): notes.append('alpha ' + p['alpha'])
    vcol = {'mod': 'Mod', 'add': 'Add', None: 'None'}[p.get('vcol')] if rec['look'] in ('Lit',) else 'None'
    hl_alpha = p['alpha'] == 'highlight'
    if hl_alpha and p.get('eye') == 'M52': notes.append('highlight eye: place M52')
    if p.get('spec') and rec['look'] != 'Hair' and not hl_alpha and p['spec'] == 'M52': notes.append('specular eye: place M52')
    factor = 0.0
    if hl_alpha:
        factor = float(p['factor']) if p.get('factor') else 1.0
    if rec['family'] == 'hair':
        notes.append('hair: highlight lights stored to 31.w by the program')
    fields = [f"0x{rec['key']}ull", f"0x{int(rec['entry'], 16):04X}", f"t5::ShaderLook::{rec['look']}", f"t5::ShaderSt::{st}",
              f"t5::ShaderVcol::{vcol}", f"t5::ShaderAlpha::{alpha}", f"t5::ShaderHead::{HEAD[p.get('head')]}",
              b(p.get('cull')), b(p.get('clamp') == 128), b(p.get('dir4')), b(rec['point31']), b(bool(p.get('spec'))),
              b(hl_alpha), b(bool(p.get('own'))), f'{factor:.1f}f', b(rec['fixed_fog_same'])]
    comment = f"{rec['family']}, code {rec['hash']}" + ('; ' + '; '.join(notes) if notes else '')
    return '{' + ', '.join(fields) + '},  // ' + comment


def b(v):
    return 'true' if v else 'false'


def classify(path_dir):
    strip = vu_sym.Strip(TOP, OUT, 6, {(55, 3): OUT, (56, 3): OUT2}, names)
    recs = []
    for name in sorted(os.listdir(path_dir)):
        m = re.fullmatch(r'([0-9A-F]{16})_([0-9A-F]{4})\.bin', name)
        if not m: continue
        entry = int(m.group(2), 16)
        if entry not in (0x2800, 0x2810): continue
        code = open(os.path.join(path_dir, name), 'rb').read()
        if len(code) != 16384: continue
        paths = []
        for p in strip.paths(code, entry):
            pp = path_params(p)
            paths.append(dict(ints=p['ints'], form=p.get('form'), cpv=p.get('cpv'), kicks=p['kicks'],
                              look=look(pp) if pp else None, params=pp, inputs=inputs(p) if pp else None, stores=p.get('stores', {})))
        base = next((p for p in paths if not p['ints']), paths[0] if paths else None)
        rec = dict(key=m.group(1), entry=m.group(2), hash=f'{vu_sym.code_hash(code, entry):08X}')
        model = base is not None and base['look'] not in (None, 'other') and all(p['look'] for p in paths)
        if not model:
            # (not a model shader: what it is by its form)
            if base is None or not base['kicks']: fam = 'routine (no packet)'
            elif base['form'] in (None, 'unknown'): fam = 'special (sprite, copy, billboard)'
            else: fam = f"effect (vertex of {base['form']['in_stride']} quadwords)"
            rec.update(family=fam, model=False, paths=[dict(when=when(p), cpv=p['cpv'], form=p['form']) for p in paths])
            recs.append(rec)
            continue
        pr = dict(base['params'])
        pr.pop('fog', None)
        rec.update(family=base['look'], model=True, look=LOOK[base['look']], params=pr, inputs=base['inputs'],
                   selectors=sorted({k for p in paths for k in p['ints']}),
                   point31=any(p['params'].get('point4') for p in paths), fixed_fog_same=fixed_fog_same(paths),
                   stores=base['stores'],
                   paths={when(p): dict(look=p['look'], cpv=p['cpv'], **{k: v for k, v in p['params'].items() if v not in (None, False)}) for p in paths})
        recs.append(rec)
    return recs


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('images', help='the VU1 images (vu_static.py\'s <out>/vu1)')
    ap.add_argument('out', help='where tekken5_shader_kinds.inc goes')
    ap.add_argument('--json', help='every image with its family and parameters')
    a = ap.parse_args()
    recs = classify(a.images)
    models = [r for r in recs if r['model']]
    lines = ['// Generated by wii/games/tekken5/tools/shader_kinds.py from the VU1 programs found on the disc; do not edit.',
             '// t5::ShaderKind rows (wii/games/tekken5/shader_kind.hpp), one a model shader, by key; see docs/tekken5-shaders.md.']
    lines += [row(r) for r in models]
    os.makedirs(a.out, exist_ok=True)
    path = os.path.join(a.out, 'tekken5_shader_kinds.inc')
    text = '\n'.join(lines) + '\n'
    old = open(path).read() if os.path.exists(path) else None
    if old != text:  # (left alone when the same: no rebuild)
        with open(path, 'w') as f: f.write(text)
    if a.json:
        with open(a.json, 'w') as f: json.dump(recs, f, indent=1, sort_keys=True)
    by = collections.Counter(r['look'] for r in models)
    fam = collections.Counter(r['family'] for r in models)
    print(f"shader_kinds: {len(models)} rows of {len(recs)} programs to {path} (" + ', '.join(f'{k} {v}' for k, v in sorted(by.items())) +
          '; ' + ', '.join(f'{k} {v}' for k, v in sorted(fam.items())) + ')')
    return 0


if __name__ == '__main__':
    sys.exit(main())
