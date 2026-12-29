cmake_minimum_required(VERSION 3.16)
project(honguo LANGUAGES C CXX ASM)

add_subdirectory(macos)

add_subdirectory(fixtures)

add_library(darwin_fixture SHARED
  runtime/macho_binding.c
  runtime/macho_loader.c
  runtime/macho_fixups.c
  runtime/macho_program.c
  bridges/cli.c
  bridges/cocoa.c
  bridges/cocoa_abi.S
  bridges/gui.c
  bridges/mach.c
  fixtures/runner.c
  host/napi_cocoa.c
  host/napi_darling.c
  host/napi_fixture.c
  host/napi_memory_probe.c
  $<TARGET_OBJECTS:darwin_fixture_images>
)
target_include_directories(darwin_fixture PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(darwin_fixture PRIVATE c_std_11)
target_compile_options(darwin_fixture PRIVATE -Wall -Wextra)
target_link_libraries(darwin_fixture PRIVATE libace_napi.z.so libchild_process.so)

file(GLOB idroid_active CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../../../../.generated/idroid/active")
option(HONGUO_WITH_DARLING_PROBES "Build legacy Sandbox probes alongside iDroid" OFF)
set(sandbox_engine_dir "${CMAKE_CURRENT_SOURCE_DIR}/../../../../.local/darling-sandbox/engine/entry/src/main/cpp")
file(GLOB sandbox_engine_cmake CONFIGURE_DEPENDS "${sandbox_engine_dir}/CMakeLists.txt")
if(CMAKE_BUILD_TYPE STREQUAL "Debug" AND sandbox_engine_cmake AND (NOT idroid_active OR HONGUO_WITH_DARLING_PROBES))
  add_subdirectory("${sandbox_engine_dir}" sandbox_engine)
  target_sources(darwin_fixture PRIVATE "${sandbox_engine_dir}/sandbox/guest_external_entry.c")
  target_include_directories(darwin_fixture PRIVATE "${sandbox_engine_dir}")
  target_compile_definitions(darwin_fixture PRIVATE HONGUO_DARLING_SANDBOX)
  target_link_libraries(darwin_fixture PRIVATE sandbox_engine)
endif()

add_library(darwin_mach_service SHARED host/mach_service.c)
target_include_directories(darwin_mach_service PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(darwin_mach_service PRIVATE c_std_11)
target_compile_options(darwin_mach_service PRIVATE -Wall -Wextra)

if(CMAKE_BUILD_TYPE STREQUAL "Debug")
  target_sources(darwin_mach_service PRIVATE host/ikernel_probe.c host/ikernel_probe_entry.S)
  foreach(probe_target darwin_fixture darwin_mach_service)
    target_compile_definitions("${probe_target}" PRIVATE HONGUO_IKERNEL_PROBE)
  endforeach()
endif()

# prepare-memory-probe.sh stages the pinned Sandbox sources for this diagnostic.
set(memory_probe_sandbox "${CMAKE_CURRENT_SOURCE_DIR}/../../../../.local/darling-memory-probe/sandbox")
file(GLOB memory_probe_revision CONFIGURE_DEPENDS "${memory_probe_sandbox}/revision")
if(CMAKE_BUILD_TYPE STREQUAL "Debug" AND memory_probe_revision AND EXISTS "${memory_probe_sandbox}/guest_memory.c"
   AND (NOT idroid_active OR HONGUO_WITH_DARLING_PROBES))
  add_library(darwin_memory_probe OBJECT fixtures/memory_probe.c "${memory_probe_sandbox}/guest_memory.c")
  set_target_properties(darwin_memory_probe PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)
  target_include_directories(darwin_memory_probe PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${memory_probe_sandbox}")
  target_compile_features(darwin_memory_probe PRIVATE c_std_11)
  target_compile_options(darwin_memory_probe PRIVATE -Wall -Wextra)
  foreach(probe_target darwin_fixture darwin_mach_service)
    target_sources("${probe_target}" PRIVATE $<TARGET_OBJECTS:darwin_memory_probe>)
    target_compile_definitions("${probe_target}" PRIVATE HONGUO_MEMORY_PROBE)
  endforeach()
endif()
