#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Usage: package.py <version>   (after build.sh)
# Builds the LhA archive for the Amiga: texts in Latin-1, icons, commented source code.
import os, shutil, subprocess, sys
V = sys.argv[1]; N = 'ZEmby'; A = N + '-' + V; D = 'build/' + N; I = 'build/icons/'
if '"%s"' % V not in open('src/common.h', encoding='utf-8').read(): sys.exit('The version in src/common.h is a different one.')
shutil.rmtree(D, ignore_errors=True); os.makedirs(D)
subprocess.check_call([sys.executable, 'tools/make_icons.py', 'build/icons'])
shutil.copy('bin/ZEmby', D); shutil.copy(I + 'ZEmby.info', D)
for f in ('Install', 'ReadMe.txt'):
    open(D + '/' + f, 'wb').write(open('pkg/' + f, encoding='utf-8').read().replace('ZEMBY_VERSION', V).encode('cp1252'))
for f in ('LICENSE', 'NOTICE', 'fonts/OFL-JetBrainsMono.txt', 'fonts/OFL-PressStart2P.txt'): shutil.copy(f, D)
shutil.copy(I + 'install.info', D + '/Install.info')
shutil.copy(I + 'doc.info', D + '/ReadMe.txt.info')
# the complete source tree, so that build.sh works there unchanged
for d in ('src', 'lang', 'fonts', 'tools', 'pkg'):
    shutil.copytree(d, D + '/source/' + d, ignore=shutil.ignore_patterns('__pycache__'))
for f in ('build.sh', 'package.py', 'LICENSE', 'NOTICE'): shutil.copy(f, D + '/source')
shutil.copy(I + 'drawer.info', 'build/' + N + '.info')
sys.path.insert(0, 'tools'); import lha
files = [(N + '.info', 'build/' + N + '.info', 0)]
for root, _, names in os.walk(D):
    for f in sorted(names):
        p = os.path.join(root, f)
        files.append((os.path.relpath(p, 'build'), p, 0))
z = 'build/' + A + '.lha'
lha.pack(z, sorted(files))
print(z, os.path.getsize(z))
