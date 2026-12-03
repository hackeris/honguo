cmake_minimum_required(VERSION 3.16)
project(darwin_fixture LANGUAGES C ASM)

set(llvm_bin "${OHOS_SDK_NATIVE}/llvm/bin")
function(build_macho_fixture name)
  set(source "${CMAKE_CURRENT_SOURCE_DIR}/fixture/${name}.s")
  set(object "${CMAKE_CURRENT_BINARY_DIR}/${name}-macos.o")
  set(image "${CMAKE_CURRENT_BINARY_DIR}/${name}.macho")
  add_custom_command(
    OUTPUT "${image}"
    BYPRODUCTS "${object}"
    COMMAND "${llvm_bin}/clang" --target=arm64-apple-macos11 -c "${source}" -o "${object}"
    COMMAND "${llvm_bin}/ld64.lld" -arch arm64 -platform_version macos 11.0 11.0
            -e _darwin_fixture -o "${image}" "${object}"
    DEPENDS "${source}"
    VERBATIM
  )
  set(${name}_image "${image}" PARENT_SCOPE)
endfunction()

build_macho_fixture(compute)
build_macho_fixture(counter)

configure_file(fixture/blob.S.in fixture_blob.S @ONLY)
set(fixture_blob "${CMAKE_CURRENT_BINARY_DIR}/fixture_blob.S")
set_source_files_properties("${fixture_blob}" PROPERTIES OBJECT_DEPENDS "${compute_image};${counter_image}")
add_library(darwin_fixture SHARED fixture_runner.c napi_fixture.c "${fixture_blob}")
target_compile_features(darwin_fixture PRIVATE c_std_11)
target_compile_options(darwin_fixture PRIVATE $<$<COMPILE_LANGUAGE:C>:-Wall;-Wextra>)
target_link_libraries(darwin_fixture PRIVATE libace_napi.z.so)
