cmake_minimum_required(VERSION 3.16)
project(darwin_fixture LANGUAGES C ASM)

set(llvm_bin "${OHOS_SDK_NATIVE}/llvm/bin")
function(build_macho_fixture name)
  cmake_parse_arguments(FIXTURE "" "INSTALL_NAME" "LINK_WITH" ${ARGN})
  set(source "${CMAKE_CURRENT_SOURCE_DIR}/fixture/${name}.s")
  set(object "${CMAKE_CURRENT_BINARY_DIR}/${name}-macos.o")
  if(FIXTURE_INSTALL_NAME)
    get_filename_component(dylib_name "${FIXTURE_INSTALL_NAME}" NAME)
    set(image "${CMAKE_CURRENT_BINARY_DIR}/${dylib_name}")
    set(link_options -dylib -install_name "${FIXTURE_INSTALL_NAME}")
  else()
    set(image "${CMAKE_CURRENT_BINARY_DIR}/${name}.macho")
    set(link_options -e _darwin_fixture)
  endif()
  add_custom_command(
    OUTPUT "${image}"
    BYPRODUCTS "${object}"
    COMMAND "${llvm_bin}/clang" --target=arm64-apple-macos11 -c "${source}" -o "${object}"
    COMMAND "${llvm_bin}/ld64.lld" -arch arm64 -platform_version macos 11.0 11.0
            ${link_options} -o "${image}" "${object}" ${FIXTURE_LINK_WITH}
    DEPENDS "${source}" ${FIXTURE_LINK_WITH}
    VERBATIM
  )
  set(${name}_image "${image}" PARENT_SCOPE)
endfunction()

build_macho_fixture(compute)
build_macho_fixture(counter)
build_macho_fixture(dylib_add INSTALL_NAME @loader_path/libhonguo_fixture.dylib)
build_macho_fixture(dylib_client LINK_WITH "${dylib_add_image}")
build_macho_fixture(cli_io INSTALL_NAME /usr/lib/libSystem.B.dylib)
build_macho_fixture(cli_echo LINK_WITH "${cli_io_image}")
build_macho_fixture(mach_kernel INSTALL_NAME /usr/lib/system/libsystem_kernel.dylib)
build_macho_fixture(mach_client LINK_WITH "${mach_kernel_image}")
build_macho_fixture(gui_coregraphics INSTALL_NAME /System/Library/Frameworks/CoreGraphics.framework/Versions/A/CoreGraphics)
build_macho_fixture(gui_client LINK_WITH "${gui_coregraphics_image}")

configure_file(fixture/blob.S.in fixture_blob.S @ONLY)
set(fixture_blob "${CMAKE_CURRENT_BINARY_DIR}/fixture_blob.S")
set_source_files_properties("${fixture_blob}" PROPERTIES OBJECT_DEPENDS
  "${compute_image};${counter_image};${dylib_add_image};${dylib_client_image};${cli_io_image};${cli_echo_image};${mach_kernel_image};${mach_client_image};${gui_coregraphics_image};${gui_client_image}")
add_library(darwin_fixture SHARED
  fixture_binding.c fixture_cli.c fixture_gui.c fixture_mach.c fixture_runner.c napi_fixture.c "${fixture_blob}")
target_compile_features(darwin_fixture PRIVATE c_std_11)
target_compile_options(darwin_fixture PRIVATE $<$<COMPILE_LANGUAGE:C>:-Wall;-Wextra>)
target_link_libraries(darwin_fixture PRIVATE libace_napi.z.so libchild_process.so)

add_library(darwin_mach_service SHARED fixture_mach_service.c)
target_compile_features(darwin_mach_service PRIVATE c_std_11)
target_compile_options(darwin_mach_service PRIVATE -Wall -Wextra)
