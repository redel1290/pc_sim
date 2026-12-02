#!/usr/bin/env python3
"""Build modded split APKs (unsigned) from the original XAPK parts.
usage: repack.py <base.apk> <arm64.apk> <python_prefix_dir> <libpymod.so> <libmain_patched.so> <outdir>
"""
import sys, os, re, glob, tarfile, zipfile, shutil, io

base_apk, arm_apk, pyprefix, libpymod, libmain, outdir = sys.argv[1:7]
os.makedirs(outdir, exist_ok=True)

# --- locate python pieces
cands = glob.glob(os.path.join(pyprefix, '**', 'libpython3*.so'), recursive=True)
print('libpython candidates:', cands)
libpy = [c for c in cands if re.search(r'libpython3\.\d+\.so$', os.path.basename(c))]
assert libpy, 'versioned libpython3.NN.so not found in python tarball'
libpy = os.path.realpath(libpy[0]) if False else libpy[0]
stdlib = [d for d in glob.glob(os.path.join(pyprefix, '**', 'lib', 'python3.*'), recursive=True) if os.path.isdir(d)]
stdlib = sorted(stdlib, key=len)[0]
pyver = os.path.basename(stdlib)  # python3.14
print('libpython:', libpy, ' stdlib:', stdlib)

SKIP_DIRS = {'__pycache__', 'test', 'tests', 'idlelib', 'tkinter', 'turtledemo', 'lib2to3', 'site-packages', 'lib-dynload', 'config-' }
ext_mods = {}   # name -> path
for root, dirs, files in os.walk(os.path.join(stdlib, 'lib-dynload')):
    for f in files:
        if f.endswith('.so'):
            ext_mods[f.split('.')[0]] = os.path.join(root, f)
print('extension modules:', len(ext_mods))

# --- stdlib tar (pure python + data), paths relative to pyhome: lib/pythonX.Y/...
tarpath = os.path.join(outdir, 'libpystdlib.so')
with tarfile.open(tarpath, 'w', format=tarfile.GNU_FORMAT) as tf:
    n = 0
    for root, dirs, files in os.walk(stdlib):
        dirs[:] = [d for d in dirs if d not in SKIP_DIRS and not d.startswith('config-')]
        for f in files:
            if f.endswith(('.pyc', '.so', '.a')): continue
            full = os.path.join(root, f)
            if os.path.islink(full) or not os.path.isfile(full): continue
            arc = os.path.join('lib', pyver, os.path.relpath(full, stdlib))
            tf.add(full, arcname=arc, recursive=False); n += 1
    # site-packages placeholder so sys.path entry exists
    ti = tarfile.TarInfo(os.path.join('lib', pyver, 'site-packages')); ti.type = tarfile.DIRTYPE; ti.mode = 0o755; tf.addfile(ti)
print('stdlib files:', n, 'tar size', os.path.getsize(tarpath))

def strip_sig(name):
    return name.startswith('META-INF/') and name.lower().endswith(('.sf', '.rsa', '.dsa', '.ec', '.mf')) or name == 'stamp-cert-sha256'

# --- base: just strip signature
def copy_zip(src, dst, replace=None, add=None):
    replace = replace or {}; add = add or {}
    with zipfile.ZipFile(src) as zi, zipfile.ZipFile(dst, 'w') as zo:
        for it in zi.infolist():
            if strip_sig(it.filename): continue
            data = replace.get(it.filename)
            if data is None: data = zi.read(it.filename)
            zo.writestr(zipfile.ZipInfo(it.filename, (1981,1,1,1,1,1)), data,
                        compress_type=it.compress_type)
        for name, data in add.items():
            zo.writestr(zipfile.ZipInfo(name, (1981,1,1,1,1,1)), data, compress_type=zipfile.ZIP_DEFLATED)

copy_zip(base_apk, os.path.join(outdir, 'base_unsigned.apk'))

abi = 'lib/arm64-v8a/'
rd = lambda p: open(p, 'rb').read()
add = {abi + 'libpymod.so': rd(libpymod), abi + os.path.basename(libpy): rd(libpy), abi + 'libpystdlib.so': rd(tarpath)}
for name, path in ext_mods.items():
    add[abi + 'libpyext_%s.so' % name] = rd(path)
copy_zip(arm_apk, os.path.join(outdir, 'arm64_unsigned.apk'), replace={abi + 'libmain.so': rd(libmain)}, add=add)
print('done')
