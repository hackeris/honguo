cmake_minimum_required(VERSION 3.20)
project(honguo_darling_bootstrap LANGUAGES C CXX ASM)

set(DARLING_CROSS_BUILD ON)
set(APPLE_ARCH_PRIMARY arm64)
set(APPLE_TARGET_TRIPLET_PRIMARY arm64-apple-darwin)
set(CMAKE_INSTALL_PREFIX /usr)
set(CMAKE_INSTALL_LIBDIR lib)

find_package(BISON REQUIRED)
find_package(FLEX REQUIRED)
find_program(HOST_CC NAMES clang clang-18 cc REQUIRED)
include("${DARLING_SOURCE}/cmake/mig.cmake")

# Match the main Darling build's diagnostics for the imported C sources.
add_compile_options(
    "$<$<COMPILE_LANGUAGE:C>:-Wno-error=implicit-function-declaration>"
    "$<$<COMPILE_LANGUAGE:C>:-Wno-error=implicit-int>"
    "$<$<COMPILE_LANGUAGE:C>:-Wno-error=int-conversion>"
    "$<$<COMPILE_LANGUAGE:C>:-Wno-error=incompatible-function-pointer-types>")
add_subdirectory("${DARLING_SOURCE}/src/libsimple" libsimple)
get_directory_property(original_includes INCLUDE_DIRECTORIES)
include_directories("${DARLING_SOURCE}/basic-headers" "${DARLING_SOURCE}/src/include")
add_subdirectory("${DARLING_SOURCE}/src/external/bootstrap_cmds" bootstrap_cmds)
set_directory_properties(PROPERTIES INCLUDE_DIRECTORIES "${original_includes}")

add_custom_command(
    OUTPUT "${CMAKE_BINARY_DIR}/src/startup/rtsig.h"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_BINARY_DIR}/src/startup"
    COMMAND "${HOST_CC}" "${DARLING_SOURCE}/src/startup/rtsig.c" -o "${CMAKE_BINARY_DIR}/host-rtsig"
    COMMAND "${CMAKE_BINARY_DIR}/host-rtsig" "${CMAKE_BINARY_DIR}/src/startup/rtsig.h"
    DEPENDS "${DARLING_SOURCE}/src/startup/rtsig.c"
    VERBATIM)
add_custom_target(rtsig_h DEPENDS "${CMAKE_BINARY_DIR}/src/startup/rtsig.h")

add_subdirectory("${DSERVER_SOURCE}" src/external/darlingserver)
include_directories("${DSERVER_SOURCE}/include" "${CMAKE_BINARY_DIR}/src/external/darlingserver/include")
configure_file("${DARLING_SOURCE}/src/include/darling-config.h.in" include/darling-config.h)
target_include_directories(darlingserver PRIVATE "${CMAKE_BINARY_DIR}/include")

set(startup "${DARLING_SOURCE}/src/startup")
add_executable(darling
    "${startup}/darling.c"
    "${startup}/launcher-env.c"
    "${startup}/launcher-ids.c"
    "${startup}/launcher-locale.c"
    "${startup}/launcher-mode.c"
    "${startup}/launcher-prefix.c"
    "${startup}/launcher-pulse.c"
    "${startup}/launcher-server.c"
    "${startup}/launcher-tmp.c")
target_compile_definitions(darling PRIVATE _GNU_SOURCE MLDR_BUILD INSTALL_PREFIX="/usr")
target_include_directories(darling PRIVATE "${CMAKE_BINARY_DIR}/include")
target_link_libraries(darling PRIVATE util)
set_target_properties(darling PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/src/startup")

add_subdirectory("${DARLING_SOURCE}/src/startup/mldr" src/startup/mldr)
target_compile_definitions(mldr PRIVATE __arm64__=1 _GNU_SOURCE MLDR_BUILD INSTALL_PREFIX="/usr")
target_include_directories(mldr PRIVATE
    "${CMAKE_BINARY_DIR}/include"
    "${DARLING_SOURCE}/src/external/xnu/EXTERNAL_HEADERS"
    "${DARLING_SOURCE}/src/external/xnu/osfmk"
    "${DARLING_SOURCE}/src/external/xnu/libkern"
    "${CMAKE_BINARY_DIR}/src/external/darlingserver/codesign-include")
target_link_libraries(mldr PRIVATE darlingserver_dc_codesign)
