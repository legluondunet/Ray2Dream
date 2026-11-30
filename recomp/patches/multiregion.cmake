# SPDX-License-Identifier: GPL-2.0-only
if(RAY2DREAM_MULTI_REGION)
  if(NOT TARGET ray2dream_usa_objects OR NOT TARGET ray2dream_jap_objects)
    message(FATAL_ERROR "Prepare USA and JAP original boot binaries before enabling RAY2DREAM_MULTI_REGION")
  endif()
  add_executable(Ray2Dream "${DREAM_ROOT}/runtime/boot/boot_main.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/region_registry.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/direct_boot.cpp"
    $<TARGET_OBJECTS:ray2dream_usa_objects> $<TARGET_OBJECTS:ray2dream_jap_objects>)
  target_compile_definitions(Ray2Dream PRIVATE RAY2DREAM_MULTI_REGION RAY2DREAM_DIRECT_BOOT)
  target_include_directories(Ray2Dream PRIVATE "${CMAKE_CURRENT_LIST_DIR}" "${CMAKE_CURRENT_LIST_DIR}/../../src")
  target_link_libraries(Ray2Dream PRIVATE dream::runtime dream::translator)
  if(TARGET dream_render_vk)
    target_link_libraries(Ray2Dream PRIVATE dream::render_vk)
    target_compile_definitions(Ray2Dream PRIVATE DREAM_WITH_RENDERER)
  endif()
  if(TARGET dream_audio)
    target_link_libraries(Ray2Dream PRIVATE dream::audio)
    target_compile_definitions(Ray2Dream PRIVATE DREAM_WITH_AUDIO)
  endif()
  dream_target_defaults(Ray2Dream)
endif()
