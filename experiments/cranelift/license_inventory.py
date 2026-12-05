#!/usr/bin/env python3
"""Inventory the metadata-declared package licenses. Not a compliance certification."""
import collections
import json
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
