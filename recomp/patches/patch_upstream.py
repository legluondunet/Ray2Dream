#!/usr/bin/env python3
"""Apply narrowly scoped, idempotent development fixes to the pinned upstream tree."""
from pathlib import Path
import sys
root = Path(sys.argv[1])
p = root / "runtime/boot/boot_main.cpp"
s = p.read_text(encoding="utf-8")
if "--present-mode requires the Vulkan renderer" not in s:
    a = '            const char* m = argv[++i];\n            using PM = dream::render::vk::Window::PresentMode;'
    b = '        } else if (!std::strcmp(argv[i], "--bindings")'
    if s.count(a) != 1 or s.count(b) != 1:
        raise RuntimeError("unexpected upstream boot source")
    s = s.replace(a, '            const char* m = argv[++i];\n#ifdef DREAM_WITH_RENDERER\n            using PM = dream::render::vk::Window::PresentMode;')
    s = s.replace(b, '#else\n            (void)m;\n            std::fprintf(stderr, "--present-mode requires the Vulkan renderer\\n");\n            return 2;\n#endif\n' + b)
    p.write_text(s, encoding="utf-8")
p = root / "cmake/DreamAddGame.cmake"
s = p.read_text(encoding="utf-8")
if "split_generated.py" not in s:
    needle = '  add_executable(${id}_boot ${DREAM_ROOT}/runtime/boot/boot_main.cpp ${_units})'
    if s.count(needle) != 1:
        raise RuntimeError("unexpected upstream game build")
    chunk = """  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  set(_split_units "")
  foreach(i RANGE 0 15)
    list(APPEND _split_units "${_gen}/${id}_part_${i}.cpp")
  endforeach()
  list(APPEND _split_units "${_gen}/${id}_registry.cpp")
  add_custom_command(OUTPUT ${_split_units}
    COMMAND ${Python3_EXECUTABLE} "${CMAKE_SOURCE_DIR}/patches/split_generated.py" "${_gen}/${id}.cpp" 16
    DEPENDS "${_gen}/${id}.cpp" "${CMAKE_SOURCE_DIR}/patches/split_generated.py" VERBATIM)
  list(REMOVE_AT _units 0)
  list(APPEND _units ${_split_units})
"""
    s = s.replace(needle, chunk + needle)
    s = s.replace('COMPILE_OPTIONS "-O1"', 'COMPILE_OPTIONS "-O0"')
    p.write_text(s, encoding="utf-8")

# Preserve the actual SH-4 resume address at the entry IRQ poll. Otherwise
# an interrupt can save the function entry in SPC and replay prior code.
p = root / "translator/src/emit/emit.cpp"
s = p.read_text(encoding="utf-8")
a = "            out << \"    if (c.cycles >= c.next_event) { c.pc = \" << hexu(spec_.entry)"
b = "            out << \"    if (c.cycles >= c.next_event) { c.pc = resume_pc ? resume_pc : \" << hexu(spec_.entry)"
if s.count(b) == 1 and s.count(a) == 0:
    pass  # already patched
elif s.count(a) == 1 and s.count(b) == 0:
    p.write_text(s.replace(a, b), encoding="utf-8")
else:
    raise RuntimeError("unexpected upstream SH-4 resume IRQ poll")
