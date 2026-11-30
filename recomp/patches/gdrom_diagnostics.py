#!/usr/bin/env python3
"""Add bounded GD-ROM counters to the pinned runtime without changing guest state."""
from pathlib import Path
import sys
p=Path(sys.argv[1]) / "runtime/src/hle/bios.cpp"
s=p.read_text(encoding="utf-8")
if 'gdrom.cmd.' not in s:
    changes=[
        ('    gd_.command = c.r[4];','    gd_.command = c.r[4];\n    ++counts["gdrom.cmd." + std::to_string(gd_.command)];'),
        ('    const std::uint32_t fn = c.r[7], a4 = c.r[4], a5 = c.r[5];','    const std::uint32_t fn = c.r[7], a4 = c.r[4], a5 = c.r[5];\n    static const char* const names[] = {"request", "status", "server", "init", "drive_status", "dma_end", "dma_request", "dma_check", "abort", "reset", "data_type", "pio_callback", "pio_request", "pio_check"};\n    ++counts[fn < sizeof(names)/sizeof(names[0]) ? std::string("gdrom.fn.") + names[fn] : "gdrom.fn.other"];'),
        ('        c.r[0] = 0;\n        return;\n    }\n    gd_.command','        ++counts["gdrom.request_busy"];\n        c.r[0] = 0;\n        return;\n    }\n    gd_.command'),
        ('    gd_.last_request = gd_.next_request++;','    gd_.last_request = gd_.next_request++;\n    if (gd_.last_request <= 128) {\n        std::fprintf(stderr, "GD request %u cmd=0x%02x params=%08x,%08x,%08x,%08x\\n", gd_.last_request, gd_.command, gd_.params[0], gd_.params[1], gd_.params[2], gd_.params[3]);\n    }')
    ]
    for old,new in changes:
        if s.count(old)!=1:
            raise RuntimeError("Unexpected upstream GD-ROM source")
        s=s.replace(old,new)
    p.write_text(s, encoding="utf-8")
