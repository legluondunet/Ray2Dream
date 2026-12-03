#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Local-only CHD verification, build and launch; no network requests."""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

WIN = os.name == 'nt'
EXE = '.exe' if WIN else ''
KNOWN = {
    'USA': ('ray2dream_usa', '9e34357880d5fbbca1559ce8797baed66c6b4370e967b2af23f07cba9b3a7099'),
    'EUR': ('ray2dream_usa', 'a6e06cf4ffb054b39d5efe8b728b6a3f009feca27b31c3c232a415b19114e1ce'),
    'JAP': ('ray2dream_jap', '33ed9660aba617ae09bfe83a542f69d3c0215bd7fe3d9805e29ad60e3a5758f3'),
}

def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

def run(args, **kw):
    return subprocess.run([str(x) for x in args], check=True, **kw)

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--root', type=Path, default=Path(__file__).resolve().parent.parent)
    p.add_argument('--disc', type=Path)
    p.add_argument('--build-only', action='store_true')
    p.add_argument('--rebuild', action='store_true', help='force regeneration of the locally compiled game')
    p.add_argument('--jobs', type=int, default=2)
    a = p.parse_args()
    root = a.root.resolve()
    src = root / 'native'
    if not (src / 'CMakeLists.txt').is_file():
        raise RuntimeError('Missing native source tree')
    if not 1 <= a.jobs <= 32:
        raise RuntimeError('--jobs must be 1..32')
    discs = [x for x in root.iterdir() if x.is_file() and x.suffix.lower() == '.chd'] if not a.disc else [a.disc.resolve()]
    if len(discs) != 1 or not discs[0].is_file() or discs[0].suffix.lower() != '.chd':
        raise RuntimeError('Place exactly one original CHD beside Ray2Dream, or use --disc FILE')
    disc = discs[0]
    for tool in ('cmake', 'ninja', 'g++', 'gcc', 'glslc', 'pkg-config'):
        if shutil.which(tool) is None:
            raise RuntimeError(f'Missing local build dependency: {tool}; see native/README.md')
    run(['pkg-config', '--atleast-version=3.4.18', 'sdl3'])
    run(['pkg-config', '--exists', 'vulkan'])
    state = root / 'state' / 'native-build'
    state.mkdir(parents=True, exist_ok=True)
    # Refuse original files in the distributable source tree.
    for region_id in {v[0] for v in KNOWN.values()}:
        if (src / 'local' / region_id / 'BOOT.BIN').exists():
            raise RuntimeError('Keep original BOOT.BIN outside the distributable source tree')
    base = ['-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release', '-DDREAM_DEV_INTERPRETER=ON', '-DDREAM_BUILD_TESTS=OFF', '-DDREAM_WERROR=OFF']
    tools = state / 'extractor'
    run(['cmake','-S',src,'-B',tools,*base,'-DDREAM_RENDERER=OFF','-DRAY2DREAM_MULTI_REGION=OFF'])
    run(['cmake','--build',tools,'--target','Ray2DreamExtractBoot','--parallel',a.jobs])
    with tempfile.TemporaryDirectory(dir=state) as d:
        boot = Path(d) / 'BOOT.BIN'
        region = run([tools / ('Ray2DreamExtractBoot'+EXE),disc,boot],stdout=subprocess.PIPE,text=True).stdout.strip()
        if region not in KNOWN or sha(boot) != KNOWN[region][1]:
            raise RuntimeError('Original boot verification failed')
        # Separate source/build trees for each region. Preserve unchanged timestamps
        # so repeated launches do not retranslate/recompile the original game.
        work = state / ('source-' + region)
        shutil.copytree(src, work, dirs_exist_ok=True, ignore=shutil.ignore_patterns('BOOT.BIN','*.chd','*.CHD','*.vmu','*.r2state','build*','__pycache__','.git','state'))
        dest = work / 'local' / KNOWN[region][0] / 'BOOT.BIN'
        for region_id in {v[0] for v in KNOWN.values()} - {KNOWN[region][0]}:
            (work / 'local' / region_id / 'BOOT.BIN').unlink(missing_ok=True)
        if not dest.is_file() or sha(dest) != KNOWN[region][1]:
            shutil.copy2(boot,dest)
    build = state / ('build-' + region)
    if a.rebuild and build.exists():
        shutil.rmtree(build)
    print(f'Verified original edition: {region}. Building locally; no upload.',flush=True)
    run(['cmake','-S',work,'-B',build,*base,'-DDREAM_RENDERER=ON','-DRAY2DREAM_MULTI_REGION=ON'])
    run(['cmake','--build',build,'--target','Ray2Dream','--parallel',a.jobs])
    # Place the locally built game beside the public launcher to preserve portable paths.
    game = root / ('Ray2DreamGame'+EXE)
    tmp = root / ('Ray2DreamGame.new'+EXE)
    shutil.copy2(build / ('Ray2Dream'+EXE),tmp)
    # Validate selected CHD before promoting the new binary.
    try:
        run([tmp,'--disc',disc,'--check-disc'],cwd=root)
        os.replace(tmp,game)
    finally:
        tmp.unlink(missing_ok=True)
    if a.build_only:
        print(f'Local playable executable: {game}')
        return 0
    env = os.environ.copy()
    for key in ('PIXEL_SORT','SHADOW_VOLUMES','STRICT_SCANOUT','GPU_PRESENT','COALESCE_PRESENT','DESKTOP_FULLSCREEN'):
        env['RAY2DREAM_'+key] = '1'
    return subprocess.call([str(game),'--disc',str(disc),'--window','--adaptive-resolution','--display-aspect','auto'],cwd=root,env=env)

if __name__ == '__main__':
    try:
        sys.exit(main())
    except (OSError, RuntimeError, subprocess.CalledProcessError) as e:
        print(f'Ray2Dream: {e}',file=sys.stderr)
        sys.exit(2)
