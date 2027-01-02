get_filename_component(app_dir "${CMAKE_CURRENT_SOURCE_DIR}/../../../../.." ABSOLUTE)
set(port "${app_dir}/ports/idroid")
set(store "${app_dir}/.generated/idroid")
file(GLOB active CONFIGURE_DEPENDS "${store}/active")
add_library(honguo SHARED client.cpp panel.cpp audio_link.cpp download_store.cpp download_bridge.cpp app_extractor.cpp disk_broker.cpp)
target_include_directories(honguo PRIVATE "${port}")
target_compile_features(honguo PRIVATE cxx_std_17)
target_compile_options(honguo PRIVATE -Wall -Wextra -fvisibility=hidden)
target_link_libraries(honguo PRIVATE libace_napi.z.so libchild_process.so libnative_window.so libnative_buffer.so libohaudio.so)
if(active)
  target_compile_definitions(honguo PRIVATE HONGUO_IKERNEL)
  find_package(Python3 COMPONENTS Interpreter REQUIRED)
  file(GLOB patches CONFIGURE_DEPENDS "${port}/patches/*.patch")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${active}" "${port}/upstream.lock" "${port}/patches/series" "${port}/upstream.py" ${patches})
  execute_process(COMMAND "${Python3_EXECUTABLE}" "${port}/upstream.py" resolve
    RESULT_VARIABLE result OUTPUT_VARIABLE ikernel_source OUTPUT_STRIP_TRAILING_WHITESPACE)
  if(NOT result EQUAL 0)
    message(FATAL_ERROR "Run python3 app/ports/idroid/upstream.py prepare and configure again")
  endif()
  set(HONGUO_EMBED_IKERNEL ON)
  set(HONGUO_HOST_INCLUDE "${port}")
  add_subdirectory("${ikernel_source}" ikernel)
  target_compile_options(ikernel PRIVATE -O2)
  target_compile_definitions(ikernel PRIVATE HONGUO_DISK_WORKER)
  add_custom_target(check_idroid
    COMMAND "${Python3_EXECUTABLE}" "${port}/upstream.py" resolve VERBATIM)
  add_dependencies(ikernel check_idroid)
  add_library(honguo_ikernel SHARED child.cpp supervisor.cpp $<TARGET_OBJECTS:ikernel>)
  include("${port}/ohos/links.cmake")
  honguo_guest_links(honguo_ikernel)
  target_compile_features(honguo_ikernel PRIVATE cxx_std_17)
  target_compile_options(honguo_ikernel PRIVATE -Wall -Wextra -fvisibility=hidden)
  # Keep assembly labels local as well. In particular, a conditional branch to
  # idroid_cancel_syscall_eintr must target the adjacent label, never the PLT.
  set(exports "${CMAKE_CURRENT_SOURCE_DIR}/exports.map")
  target_link_options(honguo_ikernel PRIVATE "-Wl,--version-script=${exports}")
  set_property(TARGET honguo_ikernel APPEND PROPERTY LINK_DEPENDS "${exports}")
  target_include_directories(honguo_ikernel PRIVATE .. "${port}")
  if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    target_compile_definitions(honguo PRIVATE HONGUO_TEST_ROOT)
    target_link_libraries(honguo PRIVATE libhilog_ndk.z.so)
    target_compile_definitions(ikernel PRIVATE HONGUO_DEBUG_FAULTS)
    target_compile_definitions(honguo_ikernel PRIVATE HONGUO_TEST_ROOT)
    target_sources(honguo_ikernel PRIVATE ../fixtures/ikernel_guest.S ../fixtures/ikernel_root.c)
  endif()
  include("${CMAKE_CURRENT_SOURCE_DIR}/graphics.cmake")

  set(fwprep "${CMAKE_CURRENT_BINARY_DIR}/libhonguo_fwprep.a")
  file(GLOB guest_archive CONFIGURE_DEPENDS "${store}/guest.zip")
  file(GLOB input_stubs CONFIGURE_DEPENDS "${port}/ohos/mac-input/*.tbd.in")
  add_custom_command(OUTPUT "${fwprep}"
    COMMAND "${CMAKE_COMMAND}" -E env "OHOS_SDK_NATIVE=${OHOS_SDK_NATIVE}"
            bash "${port}/build-installer.sh" "${ikernel_source}" "${fwprep}"
    DEPENDS "${active}" "${port}/build-installer.sh" "${port}/ohos/installer/adapter.go"
            "${ikernel_source}/guest/panel/mac-input.c" "${port}/ohos/mac-input/mac_input_abi.h" ${input_stubs}
            "${port}/ohos/installer/macapps.go" "${port}/ohos/installer/disk.go"
            "${port}/ohos/installer/links.go" "${port}/ohos/installer/tls_arm64.s"
            "${port}/ohos/installer/guest.go" "${port}/ohos/installer/services.go" "${port}/ohos/installer/dock.go"
            "${port}/guest.py" "${port}/guest.lock" ${guest_archive}
            "${port}/macos.json" "${port}/upstream.lock" "${port}/patches/series" ${patches}
    VERBATIM)
  add_custom_target(build_fwprep DEPENDS "${fwprep}")
  add_dependencies(build_fwprep check_idroid)
  add_library(honguo_installer SHARED installer.cpp disk_worker.cpp "${port}/ohos/installer/tls_slot.S")
  add_dependencies(honguo_installer build_fwprep)
  target_include_directories(honguo_installer PRIVATE "${port}")
  target_compile_features(honguo_installer PRIVATE cxx_std_17)
  target_compile_options(honguo_installer PRIVATE -Wall -Wextra -fvisibility=hidden)
  # fwprep owns Go scheduler threads until this one-shot NCP terminates.
  # Keep their code mapped if the ability framework dlcloses the entry library.
  target_link_options(honguo_installer PRIVATE "-Wl,--exclude-libs,ALL" "-Wl,-z,nodelete")
  target_link_libraries(honguo_installer PRIVATE "${fwprep}" libz.so libtime_service_ndk.so)
endif()
