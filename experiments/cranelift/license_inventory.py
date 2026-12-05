#!/usr/bin/env python3
"""Inventory the metadata-declared package licenses. Not a compliance certification."""
import collections
import hashlib
import json
import shutil
import pathlib
import re
import sys

# Exact upstream release notices, stored with their original attribution.
# These supplement (not replace) the package's own bundled notices.
UPSTREAM = {
    ('cranelift-bitset', '0.116.1'): ('wasmtime-29.0.1-LICENSE.txt', '58282df898d79a787a726d829b166272dde155b9'),
    ('cranelift-isle', '0.116.1'): ('wasmtime-29.0.1-LICENSE.txt', '58282df898d79a787a726d829b166272dde155b9'),
    ('wasmtime-jit-icache-coherence', '29.0.1'): ('wasmtime-29.0.1-LICENSE.txt', '58282df898d79a787a726d829b166272dde155b9'),
    ('r-efi', '5.3.0'): ('r-efi-5.3.0-AUTHORS.txt', '97b55bed1c2c91dcbf787674849f05337ff80b33'),
}

metadata = json.loads(pathlib.Path(sys.argv[1]).read_text(encoding='utf-8'))
packages = sorted(metadata['packages'], key=lambda p: (p['name'], p['version']))
host_packages = None
if len(sys.argv) > 3:
    host_packages = set()
    for line in pathlib.Path(sys.argv[3]).read_text(encoding='utf-8-sig').splitlines():
        match = re.match(r'^([A-Za-z0-9_-]+) v(\S+)', line.strip())
        if match:
            host_packages.add(match.groups())
        elif line.strip() not in ('', '[build-dependencies]'):
            raise ValueError(f'Unrecognized host dependency row: {line!r}')
    known = {(p['name'], p['version']) for p in packages}
    if not host_packages or not host_packages <= known:
        raise ValueError(f'Invalid host package inventory: {host_packages - known}')
    print(f'{len(host_packages)} host normal/build dependency packages (not a linked-object proof)')
counts = collections.Counter(p.get('license') or 'REVIEW: no declared license' for p in packages)
print(f'{len(packages)} resolved packages (all metadata platforms and build dependencies)')
for license, count in sorted(counts.items()):
    print(f'{count:3}  {license}')
print('\nExact package/version/declared license:')
for p in packages:
    print(f"{p['name']} {p['version']}  {p.get('license') or 'REVIEW'}" +
          (f"  [{'HOST' if (p['name'], p['version']) in host_packages else 'OTHER TARGET'}]" if host_packages is not None else ''))
print('\nInventory only: inspect upstream license texts, selected alternatives, actual linked code, and notices before distributing a combined binary.')

# Preserve the actual upstream notices, not only the SPDX declarations. This
# does not establish which individual object files enter the final binary.
if len(sys.argv) > 2:
    destination = pathlib.Path(sys.argv[2])
    destination.mkdir(parents=True, exist_ok=True)
    total_bytes = 0
    missing_host = []
    missing_other = []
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
            upstream = UPSTREAM.get((p['name'], p['version']))
            if upstream:
                filename, revision = upstream
                source = pathlib.Path(__file__).resolve().parent / 'upstream-notices' / filename
                vcs = root / '.cargo_vcs_info.json'
                actual = None
                if vcs.is_file():
                    actual = json.loads(vcs.read_text(encoding='utf-8')).get('git', {}).get('sha1')
                if actual == revision and source.is_file():
                    package_dir.mkdir(exist_ok=True)
                    data = source.read_bytes()
                    shutil.copyfile(source, package_dir / filename)
                    total_bytes += len(data)
                    count += 1
                    print(f'{package_dir.name}/{filename}  sha256={hashlib.sha256(data).hexdigest()} upstream={revision}')
                else:
                    print(f'REVIEW {p["name"]}: upstream revision differs or unavailable; actual={actual} expected={revision}')
            if not count:
                print(f'REVIEW {p["name"]} {p["version"]}: no root notice collected')
                identifier = f"{p['name']} {p['version']}"
                if host_packages is None or (p['name'], p['version']) in host_packages:
                    missing_host.append(identifier)
                else:
                    missing_other.append(identifier)
    print(f'Collected {total_bytes} bytes. Missing or embedded notices require manual review.')

    print('Host missing notices: ' + (', '.join(missing_host) or 'none collected as missing'))
    print('Other-target missing notices: ' + (', '.join(missing_other) or 'none collected as missing'))
    print('A notice collection is not proof of GPL compliance, source completeness or exact binary linkage.')
