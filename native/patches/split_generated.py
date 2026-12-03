#!/usr/bin/env python3
"""Split dream-recomp generated main unit into bounded translation units."""
import argparse
import re
from pathlib import Path

def instrument_engine_flow(part, western):
    if not western:
        return part
    import re
    # Match exact labels in the verified western engine dispatcher; fail if output changes.
    if part.startswith('// fn_0c010940: guest '):
        part=part.replace('    [[maybe_unused]] const std::uint32_t entry_pr = c.pr;', '    dream::sh4::ray2dream_engine_flow(c, m, 0x0c010940u, resume_pc);\n    [[maybe_unused]] const std::uint32_t entry_pr = c.pr;',1)
        for addr in ('010948','010962','010964','010968','01096e','010974','01097a','010980','010986'):
            pattern=r'(?m)^L_0c'+addr+r':;?$'
            part,n=re.subn(pattern,lambda m:m.group(0)+'\n    dream::sh4::ray2dream_engine_flow(c, m, 0x0c'+addr+'u, 0);',part)
            if n!=1: raise ValueError('engine flow label '+addr+' missing or ambiguous')
    elif part.startswith('// fn_0c0135b6: guest '):
        for addr in ('0135b6','013752'):
            pattern=r'(?m)^L_0c'+addr+r':;?$'
            part,n=re.subn(pattern,lambda m:m.group(0)+'\n    dream::sh4::ray2dream_engine_flow(c, m, 0x0c'+addr+'u, 0);',part)
            if n!=1: raise ValueError('engine flow label '+addr+' missing or ambiguous')
    # The original VMU query indexes an eight-entry device table with -2
    # (a special selection accepted by fn_0c04dca0). Use its existing
    # false/not-ready result path for indices outside the table.
    if part.startswith('// fn_0c06ba0e: guest '):
        marker = 'L_0c06bab2:;\n    // 0x0c06bab2: mov r0,r4'
        if part.count(marker) != 1 or part.count('L_0c06bad6:') != 1:
            raise ValueError('VMU query labels missing or ambiguous')
        part = part.replace(marker, 'L_0c06bab2:;\n    if (c.r[0] >= 8u) goto L_0c06bad6;\n    // 0x0c06bab2: mov r0,r4', 1)
    return part

def split(src, count):
    s = src.read_text(encoding='utf-8')
    markers = list(re.finditer(r'^// fn_[0-9a-f]+: guest ', s, re.M))
    if not markers:
        raise ValueError('unsupported emitter output: no function markers')
    tail = s.find('\nnamespace {', markers[-1].end())
    if tail < 0 or 'const FunctionEntry kTable[]' not in s[tail:]:
        raise ValueError('unsupported emitter output: missing registry')
    header = s[:markers[0].start()]
    # Resume functions are referenced by the shared registry. Give them external linkage.
    pattern = r'(?m)^static (?=void fn_[0-9a-f]+__resume\()'
    header = re.sub(pattern, '', header)
    body = []
    bounds = [m.start() for m in markers] + [tail]
    for i in range(len(markers)):
        part = s[bounds[i]:bounds[i+1]]
        body.append(re.sub(pattern, '', part))
    footer = '\n}  // namespace dream::gen\n'
    # Split by approximate character size, preserving complete functions.
    total = sum(map(len, body)); blocks = [[] for _ in range(count)]; used = 0
    for part in body:
        j = min(count-1, used * count // total)
        blocks[j].append(part); used += len(part)
    for j, block in enumerate(blocks):
        content = ''.join(instrument_engine_flow(part, src.stem == 'ray2dream_usa') for part in block)
        h = header
        if 'dream::sh4::ray2dream_engine_flow(c, m,' in content:
            h = h.replace('namespace dream::gen {', 'namespace dream::sh4 { void ray2dream_engine_flow(Ctx&, ::dream::Memory&, std::uint32_t, std::uint32_t); }\nnamespace dream::gen {', 1)
        out = src.with_name(f'{src.stem}_part_{j}.cpp')
        data = h + content + footer
        if not out.exists() or out.read_text(encoding='utf-8') != data:
            out.write_text(data, encoding='utf-8')
    out = src.with_name(f'{src.stem}_registry.cpp')
    data = header+s[tail:]
    if not out.exists() or out.read_text(encoding='utf-8') != data:
        out.write_text(data, encoding='utf-8')

if __name__ == '__main__':
    p=argparse.ArgumentParser(); p.add_argument('source',type=Path);p.add_argument('count',type=int);a=p.parse_args();split(a.source,a.count)
