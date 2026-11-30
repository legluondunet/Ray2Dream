#!/usr/bin/env python3
"""Prepare a private local development target from an identified original CHD and probe output."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil

ROOT = Path(__file__).resolve().parents[1]
ED = {
    "EUR": ("17707D", "a6e06cf4ffb054b39d5efe8b728b6a3f009feca27b31c3c232a415b19114e1ce", "5b6f1f5a9af95ba58b65a265e89b3ccf092e86868493e85768d566a7248591bd", 0),
    "USA": ("17707N", "9e34357880d5fbbca1559ce8797baed66c6b4370e967b2af23f07cba9b3a7099", "7af200eaa5a84c42dea3df08d90cb0568a3a33b333015502cbd3ddbfa3685d5b", 0),
    "JAP": ("T17703M", "33ed9660aba617ae09bfe83a542f69d3c0215bd7fe3d9805e29ad60e3a5758f3", "5dcdbef1690785eeaec05a9a7626a6935e86ff83b7b3c574467955f1e23e0514", -0xAC0),
}
RELOC = [(0x0C0E3974, 0x34, 0x8C000000),
         (0x0C0E38E0, 0x3C, 0x8C000100),
         (0x0C0E38E0, 0x3C, 0x8C000400),
         (0x0C0E3918, 0x60, 0x8C000600)]

def sha(data):
    return hashlib.sha256(data).hexdigest()

def config(region, disc):
    product, _, _, shift = ED[region]
    game = "ray2dream_" + region.lower()
    title = "RAYMAN THE GREAT ESCAPE" if region == "JAP" else "RAYMAN 2 THE GREAT ESCAPE"
    locale = {"EUR": "Europe", "USA": "USA", "JAP": "Japan"}[region]
    result = f'''[game]
id = "{game}"
title = "{title}"
region = "{locale}"
product = "{product}"

[disc]
image = {json.dumps(disc.as_posix(), ensure_ascii=False)}

[binary]
path = "BOOT.BIN"
load_address = 0x8C010000
link_address = 0x0C010000
entry = 0x8C010000
'''
    for source, size, dest in RELOC:
        result += f'''
[[relocations]]
source = 0x{source + shift:08X}
size = 0x{size:X}
dest = 0x{dest:08X}
entries = [0x{dest:08X}]
'''
    seed = "0x0C01D532, 0x0C038D20, 0x0C0E618E, 0x0C0E6198, 0x0C0E6260, 0x0C0E6272, 0x0C0E6276, 0x0C0E6292" if region in ("USA", "EUR") else ""
    return result + f"\n[functions]\npointers = true\nsweep = true\nextra = [{seed}]\n"

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("chd", type=Path)
    parser.add_argument("probe_dir", type=Path)
    args = parser.parse_args()
    disc = args.chd.resolve(strict=True)
    if not disc.is_file() or disc.suffix.lower() != ".chd":
        parser.error("CHD file required")
    with disc.open("rb") as f:
        if f.read(8) != b"MComprHD":
            parser.error("Invalid CHD signature")
    boot = (args.probe_dir / "BOOT.BIN").read_bytes()
    ip = (args.probe_dir / "IP.BIN").read_bytes()
    matches = [r for r, (_, b, i, _) in ED.items() if sha(boot) == b and sha(ip) == i]
    if len(matches) != 1:
        parser.error("Unsupported or mismatched probe binaries")
    region = matches[0]
    game = "ray2dream_" + region.lower()
    target = ROOT / "recomp" / "local" / game
    if target.exists():
        if (target / "BOOT.BIN").read_bytes() == boot and (target / f"{game}.toml").read_text(encoding="utf-8") == config(region, disc):
            print(f"Reusing {game}")
            return
        parser.error(f"Target already exists with different inputs: {target}; remove manually if replacing")
    target.mkdir(parents=True)
    try:
        (target / "BOOT.BIN").write_bytes(boot)
        (target / f"{game}.toml").write_text(config(region, disc), encoding="utf-8")
        (target / "CMakeLists.txt").write_text(f'dream_add_game({game} TITLE "Ray2Dream {region}")\n', encoding="utf-8")
    except Exception:
        shutil.rmtree(target)
        raise
    print(f"Prepared {game} from {region} probe files.")
    print("The CHD itself has NOT been matched to the probe files; use the same disc.")
    print(f"Config: {target / (game + '.toml')}")

if __name__ == "__main__":
    main()
