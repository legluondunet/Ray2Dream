#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
from pathlib import Path
import sys
root = Path(sys.argv[1])
p = root / 'runtime/boot/boot_main.cpp'
s = p.read_text()
if 'RAY2DREAM_MULTI_REGION' not in s:
    needle = 'int main(int argc, char** argv) {'
    assert s.count(needle) == 1
    s = s.replace(needle, '''#ifdef RAY2DREAM_MULTI_REGION
#include <string_view>
namespace dream::sh4 { bool select_ray2dream_region(std::string_view product); }
#endif
'''+needle)
    needle = '    std::unique_ptr<dream::gdrom::Disc> disc;'
    assert s.count(needle) == 1
    s = s.replace(needle, '''#ifdef RAY2DREAM_MULTI_REGION
    if (!dream::sh4::select_ray2dream_region(cfg.product)) {
        std::fprintf(stderr, "Unsupported Ray2Dream translation product: %s\\n", cfg.product.c_str());
        return 2;
    }
#endif
'''+needle)
    p.write_text(s)
p = root / 'cmake/DreamAddGame.cmake'
s = p.read_text()
if 'RAY2DREAM_MULTI_REGION' not in s:
    needle = '  add_executable(${id}_boot ${DREAM_ROOT}/runtime/boot/boot_main.cpp ${_units})'
    assert s.count(needle) == 1
    s = s.replace(needle, '''  if(RAY2DREAM_MULTI_REGION AND (id STREQUAL "ray2dream_usa" OR id STREQUAL "ray2dream_jap"))
    add_library(${id}_objects OBJECT ${_units})
    target_link_libraries(${id}_objects PRIVATE dream::runtime)
    dream_target_defaults(${id}_objects)
    if(id STREQUAL "ray2dream_jap")
      target_compile_definitions(${id}_objects PRIVATE gen=gen_japan register_functions=register_japan_functions)
    else()
      target_compile_definitions(${id}_objects PRIVATE register_functions=register_west_functions)
    endif()
    if(NOT MSVC)
      set_source_files_properties(${_units} PROPERTIES COMPILE_OPTIONS "-O0")
    endif()
    return()
  endif()
'''+needle)
    p.write_text(s)
