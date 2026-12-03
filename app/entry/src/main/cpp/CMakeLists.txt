cmake_minimum_required(VERSION 3.16)
project(darwin_fixture LANGUAGES C ASM)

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
  host/napi_fixture.c
  $<TARGET_OBJECTS:darwin_fixture_images>
)
target_include_directories(darwin_fixture PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(darwin_fixture PRIVATE c_std_11)
target_compile_options(darwin_fixture PRIVATE -Wall -Wextra)
target_link_libraries(darwin_fixture PRIVATE libace_napi.z.so libchild_process.so)

add_library(darwin_mach_service SHARED host/mach_service.c)
target_include_directories(darwin_mach_service PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(darwin_mach_service PRIVATE c_std_11)
target_compile_options(darwin_mach_service PRIVATE -Wall -Wextra)
