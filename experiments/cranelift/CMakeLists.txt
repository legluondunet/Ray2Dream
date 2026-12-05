cmake_minimum_required(VERSION 3.24)
project(Ray2DreamCraneliftOracle LANGUAGES C CXX)
set(DREAM_DEV_INTERPRETER ON CACHE BOOL "" FORCE)
option(RAY2DREAM_CRANELIFT_RENDERER "Build the experimental Vulkan/SDL3 frontend" OFF)
set(DREAM_RENDERER ${RAY2DREAM_CRANELIFT_RENDERER} CACHE BOOL "" FORCE)
set(DREAM_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(DREAM_WERROR OFF CACHE BOOL "" FORCE)
add_subdirectory(../../native/vendor/dream-recomp dream-recomp)
add_executable(sh4-oracle oracle.cpp)
target_compile_features(sh4-oracle PRIVATE cxx_std_20)
target_link_libraries(sh4-oracle PRIVATE dream::runtime dream::sh4dec)

set(RAY2DREAM_BOOT_PATCHES "${CMAKE_CURRENT_SOURCE_DIR}/../../native/patches")
set(RAY2DREAM_BRIDGE_SOURCES runtime_bridge.cpp bridge_runtime.cpp block_plan.cpp multi_plan.cpp boot_probe.cpp
  "${RAY2DREAM_BOOT_PATCHES}/direct_boot.cpp")
add_executable(runtime-bridge-test ${RAY2DREAM_BRIDGE_SOURCES})
target_include_directories(runtime-bridge-test PRIVATE "${RAY2DREAM_BOOT_PATCHES}")
target_compile_features(runtime-bridge-test PRIVATE cxx_std_20)
target_link_libraries(runtime-bridge-test PRIVATE dream::runtime dream::translator dream::sh4dec ${CMAKE_DL_LIBS})

# Link the Rust backend into the executable instead of loading a shared library.
set(RAY2DREAM_BRIDGE_STATIC_LIBRARY "" CACHE FILEPATH "Rust static archive built by Cargo")
set(RAY2DREAM_BRIDGE_NATIVE_LIBS "" CACHE STRING "Native libraries reported by rustc")
if(RAY2DREAM_BRIDGE_STATIC_LIBRARY)
  if(NOT EXISTS "${RAY2DREAM_BRIDGE_STATIC_LIBRARY}")
    message(FATAL_ERROR "Rust static archive not found")
  endif()
  add_executable(runtime-bridge-static-test ${RAY2DREAM_BRIDGE_SOURCES})
  target_include_directories(runtime-bridge-static-test PRIVATE "${RAY2DREAM_BOOT_PATCHES}")
  target_compile_definitions(runtime-bridge-static-test PRIVATE RAY2DREAM_BRIDGE_STATIC=1)
  dream_target_defaults(runtime-bridge-static-test)
  # MSVC /DEFAULTLIB directives are linker options, not library filenames.
  set(_rust_libraries)
  set(_rust_link_options)
  foreach(_item IN LISTS RAY2DREAM_BRIDGE_NATIVE_LIBS)
    if(MSVC AND _item MATCHES "^/[^/]+:")
      list(APPEND _rust_link_options "${_item}")
    else()
      list(APPEND _rust_libraries "${_item}")
    endif()
  endforeach()
  target_link_libraries(runtime-bridge-static-test PRIVATE dream::runtime dream::translator dream::sh4dec
    "${RAY2DREAM_BRIDGE_STATIC_LIBRARY}" ${_rust_libraries})
  target_link_options(runtime-bridge-static-test PRIVATE ${_rust_link_options})

  # Full existing Test 56 device/runtime boot path, no generated game C++.
  # CI builds this headless and never includes original game data or uploads it.
  add_executable(ray2dream-cranelift-boot
    "${DREAM_ROOT}/runtime/boot/boot_main.cpp"
    bridge_runtime.cpp block_plan.cpp multi_plan.cpp boot_probe.cpp
    "${RAY2DREAM_BOOT_PATCHES}/direct_boot.cpp")
  target_include_directories(ray2dream-cranelift-boot PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}" "${RAY2DREAM_BOOT_PATCHES}")
  target_compile_definitions(ray2dream-cranelift-boot PRIVATE
    RAY2DREAM_DIRECT_BOOT RAY2DREAM_CRANELIFT RAY2DREAM_BRIDGE_STATIC=1)
  dream_target_defaults(ray2dream-cranelift-boot)
  target_link_libraries(ray2dream-cranelift-boot PRIVATE dream::runtime dream::translator dream::sh4dec
    "${RAY2DREAM_BRIDGE_STATIC_LIBRARY}" ${_rust_libraries})
  target_link_options(ray2dream-cranelift-boot PRIVATE ${_rust_link_options})
  if(RAY2DREAM_CRANELIFT_RENDERER)
    if(NOT TARGET dream_render_vk OR NOT TARGET dream_audio)
      message(FATAL_ERROR "Cranelift frontend requires Vulkan, glslc and SDL3 (renderer and audio targets)")
    endif()
    target_link_libraries(ray2dream-cranelift-boot PRIVATE dream::render_vk dream::audio)
    target_compile_definitions(ray2dream-cranelift-boot PRIVATE DREAM_WITH_RENDERER DREAM_WITH_AUDIO)
  endif()
endif()
