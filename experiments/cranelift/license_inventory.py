#!/usr/bin/env python3
"""Inventory the metadata-declared package licenses. Not a compliance certification."""
import collections
import hashlib
import json
import shutil
import pathlib
import sys

metadata = json.loads(pathlib.Path(sys.argv[1]).read_text(encoding='utf-8'))
packages = sorted(metadata['packages'], key=lambda p: (p['name'], p['version']))
counts = collections.Counter(p.get('license') or 'REVIEW: no declared license' for p in packages)
print(f'{len(packages)} resolved packages (all metadata platforms and build dependencies)')
for license, count in sorted(counts.items()):
    print(f'{count:3}  {license}')
print('\nExact package/version/declared license:')
for p in packages:
    print(f"{p['name']} {p['version']}  {p.get('license') or 'REVIEW'}")
print('\nInventory only: inspect upstream license texts, selected alternatives, actual linked code, and notices before distributing a combined binary.')

# Preserve the actual upstream notices, not only the SPDX declarations. This
# does not establish which individual object files enter the final binary.
if len(sys.argv) > 2:
    destination = pathlib.Path(sys.argv[2])
    destination.mkdir(parents=True, exist_ok=True)
    total_bytes = 0
    print('\nCollected package license and notice files:')
    for p in packages:
        # Project source is covered by the repository's root LICENSE; collect
        # registry packages here without following arbitrary local paths.
        if not (p.get('source') or '').startswith('registry+'):
            continue
        root = pathlib.Path(p['manifest_path']).resolve().parent
        candidates = set()
        for item in root.iterdir():
            if item.is_file() and item.name.upper().startswith(('LICENSE', 'COPYING', 'NOTICE', 'COPYRIGHT')):
                candidates.add(item)
        if p.get('license_file'):
            candidates.add(root / p['license_file'])
        count = 0
        package_dir = destination / (p['name'] + '-' + p['version'])
        for item in sorted(candidates):
            resolved = item.resolve()
            if not resolved.is_relative_to(root) or not resolved.is_file():
                print(f'REVIEW {p["name"]}: invalid notice path {item.name}')
                continue
            size = resolved.stat().st_size
            if size > 1024 * 1024 or total_bytes + size > 32 * 1024 * 1024:
                print(f'REVIEW {p["name"]}: notice exceeds collection bounds {item.name}')
                continue
            data = resolved.read_bytes()
            # Collect text only, not arbitrary package assets or binaries.
            if b'\x00' in data:
                print(f'REVIEW {p["name"]}: non-text notice {item.name}')
                continue
            package_dir.mkdir(exist_ok=True)
            out = package_dir / item.name
            if out.exists():
                print(f'REVIEW {p["name"]}: duplicate notice basename {item.name}')
                continue
            shutil.copyfile(resolved, out)
            count += 1
            total_bytes += len(data)
            print(f'{package_dir.name}/{item.name}  sha256={hashlib.sha256(data).hexdigest()}')
        if not count:
            print(f'REVIEW {p["name"]} {p["version"]}: no root notice collected')
    print(f'Collected {total_bytes} bytes. Missing or embedded notices require manual review.')
