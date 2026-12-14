#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# ra-assets-select.py SRC DEST MANIFEST: copy the RetroArch GLSL shader presets from libretro/glsl-shaders (SRC) whose
# every file carries a licence statement. glsl-shaders has no repository-wide licence: each shader states its own
# (GPL, MIT, public domain, ...) or none. A preset (.glslp) is taken only if every shader it lists has a licence
# statement in the file and every texture it lists sits in a folder with its own LICENSE/COPYING/README; the preset
# and exactly those files are copied. MANIFEST lists what was taken and what was left out, and why.
import os, re, shutil, sys

LIC = re.compile(rb'licen[cs]e|public domain|\bGNU\b|\bMIT\b|copyright|\(c\)', re.I)
NOTE = ('license', 'licence', 'copying', 'readme')

def kv(path):
    d = {}
    for line in open(path, encoding='utf-8', errors='replace'):
        line = line.split('#', 1)[0].strip()
        if '=' in line:
            k, v = line.split('=', 1)
            d[k.strip()] = v.strip().strip('"')
    return d

def licensed(f):
    with open(f, 'rb') as h:
        return bool(LIC.search(h.read()))

def has_note(folder, top):
    while True:
        if any(n.lower().startswith(NOTE) for n in os.listdir(folder)):
            return True
        if os.path.samefile(folder, top):
            return False
        folder = os.path.dirname(folder)

def main(src, dest, manifest):
    src = os.path.realpath(src)
    taken, left = [], []
    for root, dirs, files in os.walk(src):
        dirs[:] = [d for d in dirs if not d.startswith('.')]
        for fn in sorted(files):
            if not fn.endswith('.glslp'):
                continue
            p = os.path.join(root, fn); rel = os.path.relpath(p, src); base = os.path.dirname(p)
            d = kv(p); need = []; why = None
            try:
                n = int(d.get('shaders', '0'))
            except ValueError:
                n = 0; why = 'bad shaders count'
            for i in range(n):
                s = d.get('shader%d' % i)
                if not s:
                    why = 'shader%d missing' % i; break
                f = os.path.realpath(os.path.join(base, s))
                if not f.startswith(src + os.sep) or not os.path.isfile(f):
                    why = 'shader%d not in the tree: %s' % (i, s); break
                if not licensed(f):
                    why = 'no licence statement in ' + os.path.relpath(f, src); break
                need.append(f)
            for t in [t for t in d.get('textures', '').split(';') if t] if not why else []:
                f = d.get(t)
                f = os.path.realpath(os.path.join(base, f)) if f else ''
                if not f.startswith(src + os.sep) or not os.path.isfile(f):
                    why = 'texture %s not in the tree' % t; break
                if not has_note(os.path.dirname(f), src):
                    why = 'no licence note for texture ' + os.path.relpath(f, src); break
                need.append(f)
            if why or n == 0:
                left.append((rel, why or 'no shaders')); continue
            for f in [p] + need:
                out = os.path.join(dest, os.path.relpath(f, src))
                os.makedirs(os.path.dirname(out), exist_ok=True)
                shutil.copy2(f, out)
            for f in need:   # copy the licence/readme files next to what we took
                folder = os.path.dirname(f)
                for nfn in os.listdir(folder):
                    if nfn.lower().startswith(NOTE):
                        out = os.path.join(dest, os.path.relpath(os.path.join(folder, nfn), src))
                        if not os.path.exists(out):
                            shutil.copy2(os.path.join(folder, nfn), out)
            taken.append(rel)
    with open(manifest, 'w') as m:
        m.write('# glsl-shaders presets taken (%d) and left out (%d); see tools/ra-assets-select.py\n' % (len(taken), len(left)))
        for r in taken:
            m.write('taken\t%s\n' % r)
        for r, w in left:
            m.write('left\t%s\t%s\n' % (r, w))
    print('presets taken: %d, left out: %d' % (len(taken), len(left)))
    return 0 if taken else 1

if __name__ == '__main__':
    if len(sys.argv) != 4:
        sys.exit('usage: ra-assets-select.py SRC DEST MANIFEST')
    sys.exit(main(*sys.argv[1:]))
