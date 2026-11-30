#!/usr/bin/env python3
"""Correct the effective AICA register width and add periodic boot screenshots."""
from pathlib import Path
import sys
root = Path(sys.argv[1])
def replace(path, old, new):
    p = root / path
    s = p.read_text(encoding="utf-8")
    if new in s:
        return
    if s.count(old) != 1:
        raise RuntimeError(f"Unexpected upstream source: {path}")
    p.write_text(s.replace(old, new), encoding="utf-8")

replace("runtime/src/aica/aica.cpp",
    "        mixer.channel_reg_written(offset >> 7, offset & 0x7Fu, size);",
    """        // AICA slots are 16-bit registers even for a 32-bit bus write.
        mixer.channel_reg_written(offset >> 7, (offset & 0x7Fu) & (size == 1 ? ~0u : ~1u),
                                  size == 1 ? 1u : 2u);""")
replace("runtime/boot/boot_main.cpp",
    "        if (screenshot_at && presented == screenshot_at)",
    """        // A diagnostic run can request repeated captures without changing normal --screenshot-at.
        if (screenshot_at && (presented == screenshot_at ||
            (std::getenv("RAY2DREAM_PERIODIC_SCREENSHOTS") && presented % screenshot_at == 0)))""")

p = root / "runtime/tests/test_mixer.cpp"
s = p.read_text(encoding="utf-8")
if 'mixer: ARM word and halfword writes have identical key-on semantics' not in s:
    s += '''
TEST_CASE("mixer: ARM word and halfword writes have identical key-on semantics") {
    Rig a, b;
    for (Rig* r : {&a, &b}) {
        r->square_wave(0x1000, 64, 8000);
        r->program_channel(0x1000, 64);
    }
    a.key_on();
    b.aica.arm_reg_write(0, b.ctrl | (1u << 14) | (1u << 15), 4);
    REQUIRE(b.aica.mixer.key_ons == 1);
    for (int i = 0; i < 4000; ++i) {
        a.aica.sample_tick(); b.aica.sample_tick();
        REQUIRE(a.aica.last_left == b.aica.last_left);
        REQUIRE(a.aica.last_right == b.aica.last_right);
    }
    CHECK(b.aica.mixer.nonzero_samples > 3000);
    b.aica.arm_reg_write(0, b.ctrl | (1u << 15), 4);
    CHECK(b.aica.mixer.key_offs == 1);
}
'''
    p.write_text(s, encoding="utf-8")
