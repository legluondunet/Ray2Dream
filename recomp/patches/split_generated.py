#!/usr/bin/env python3
"""Split the pinned emitter's main generated unit, preserving whole functions."""
import argparse
import re
from pathlib import Path

def split(src, count):
    s = src.read_text(encoding="utf-8")
    markers = list(re.finditer(r"^// fn_[0-9a-f]+: guest ", s, re.M))
    if not markers:
        raise ValueError("unsupported emitter output: no function markers")
    tail = s.find("\nnamespace {", markers[-1].end())
    if tail < 0 or "const FunctionEntry kTable[]" not in s[tail:]:
        raise ValueError("unsupported emitter output: missing registry")
    pattern = r"(?m)^static (?=void fn_[0-9a-f]+__resume\()"
    header = re.sub(pattern, "", s[:markers[0].start()])
    bounds = [m.start() for m in markers] + [tail]
    body = [re.sub(pattern, "", s[bounds[i]:bounds[i+1]]) for i in range(len(markers))]
    footer = "\n}  // namespace dream::gen\n"
    total = sum(map(len, body))
    blocks = [[] for _ in range(count)]
    used = 0
    for part in body:
        j = min(count-1, used * count // total)
        blocks[j].append(part)
        used += len(part)
    for j, block in enumerate(blocks):
        src.with_name(f"{src.stem}_part_{j}.cpp").write_text(header+"".join(block)+footer, encoding="utf-8")
    src.with_name(f"{src.stem}_registry.cpp").write_text(header+s[tail:], encoding="utf-8")

if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("source", type=Path)
    p.add_argument("count", type=int)
    a = p.parse_args()
    split(a.source, a.count)
