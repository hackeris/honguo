# SPDX-License-Identifier: GPL-3.0-or-later
file(GLOB gpu_active CONFIGURE_DEPENDS "${store}/gpu/active")
if(gpu_active OR CMAKE_BUILD_TYPE STREQUAL "Debug")
  target_sources(honguo PRIVATE graphics_launcher.cpp)
  target_link_libraries(honguo PRIVATE libipc_capi.so)
  add_library(honguo_graphics SHARED graphics_child.cpp graphics_probe.cpp)
  target_compile_features(honguo_graphics PRIVATE cxx_std_17)
  target_compile_options(honguo_graphics PRIVATE -O2 -Wall -Wextra -fvisibility=hidden)
  target_link_libraries(honguo_graphics PRIVATE libipc_capi.so libvulkan.so libnative_buffer.so)
  if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    target_compile_definitions(honguo_graphics PRIVATE HONGUO_TEST_ROOT)
    target_link_libraries(honguo_graphics PRIVATE libhilog_ndk.z.so)
  endif()
endif()

if(gpu_active)
  file(GLOB_RECURSE gpu_patches CONFIGURE_DEPENDS "${port}/gpu/patches/*")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${gpu_active}" "${port}/gpu/trees.json" "${port}/gpu/build.py" "${port}/gpu/spirv.rs" ${gpu_patches})
  execute_process(COMMAND "${Python3_EXECUTABLE}" "${port}/gpu/build.py" resolve
    RESULT_VARIABLE result OUTPUT_VARIABLE gpu_dir OUTPUT_STRIP_TRAILING_WHITESPACE)
  if(NOT result EQUAL 0)
    message(FATAL_ERROR "Run python3 app/ports/idroid/gpu/build.py and configure again")
  endif()
  add_custom_target(check_gpu COMMAND "${Python3_EXECUTABLE}" "${port}/gpu/build.py" resolve VERBATIM)
  add_dependencies(honguo_graphics check_gpu check_idroid)
  foreach(target honguo honguo_ikernel honguo_graphics)
    target_compile_definitions(${target} PRIVATE HONGUO_VGPU)
  endforeach()
  add_library(reims_vgpu SHARED IMPORTED)
  set_target_properties(reims_vgpu PROPERTIES IMPORTED_LOCATION "${gpu_dir}/libreims_vgpu.so")
  target_link_libraries(honguo_graphics PRIVATE reims_vgpu libnative_window.so)
  honguo_link_sockets(honguo_graphics)
  if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    set(fixture "${CMAKE_CURRENT_SOURCE_DIR}/../fixtures")
    set(llvm "${OHOS_SDK_NATIVE}/llvm/bin")
    set(metal_probe "${CMAKE_CURRENT_BINARY_DIR}/metal-probe.macho")
    configure_file("${fixture}/metal_probe.tbd.in" metal_probe.tbd COPYONLY)
    configure_file("${fixture}/metal_probe.S.in" embed_metal.S @ONLY)
    add_custom_command(OUTPUT "${metal_probe}"
      BYPRODUCTS "${CMAKE_CURRENT_BINARY_DIR}/metal-probe.o"
      COMMAND "${llvm}/clang" --target=arm64-apple-macos13 -O2 -ffreestanding -fno-stack-protector
        -c "${fixture}/metal_probe.c" -o metal-probe.o
      COMMAND "${llvm}/ld64.lld" -arch arm64 -platform_version macos 13.0 13.0
        -o "${metal_probe}" metal-probe.o metal_probe.tbd
      DEPENDS "${fixture}/metal_probe.c" "${CMAKE_CURRENT_BINARY_DIR}/metal_probe.tbd" VERBATIM)
    set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/embed_metal.S" PROPERTIES OBJECT_DEPENDS "${metal_probe}")
    target_sources(honguo_ikernel PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/embed_metal.S")
  endif()
  set(host "${ikernel_source}/gpu/host")
  set(reims "${gpu_dir}/reims-vgpu")
  target_include_directories(honguo_graphics PRIVATE "${port}" "${ikernel_source}/kernel" "${host}"
    "${reims}/crates/reims-vgpu-graphics/include" "${reims}/crates/reims-vgpu-c/include"
    "${reims}/guest/kext/src")
  target_sources(honguo_graphics PRIVATE "${host}/gpu-host.cpp")
  set_source_files_properties("${host}/gpu-host.cpp" PROPERTIES COMPILE_OPTIONS "-Wno-unused-parameter")
endif()
