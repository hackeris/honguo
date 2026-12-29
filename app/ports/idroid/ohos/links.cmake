# SPDX-License-Identifier: GPL-3.0-or-later
# Only ikernel sees the guest view. The app and installer always operate on
# physical files. Keep the CLI and NativeChildProcess on the same ABI.
function(honguo_link_sockets target)
    target_sources(${target} PRIVATE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/link_socket.cpp")
    target_link_options(${target} PRIVATE "-Wl,--wrap=accept4")
endfunction()

function(honguo_guest_links target)
    honguo_link_sockets(${target})
    target_sources(${target} PRIVATE
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/links.cpp"
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/terminal.cpp")
    foreach(symbol lstat fstat fstatat readlink readlinkat symlink)
        target_link_options(${target} PRIVATE "-Wl,--wrap=${symbol}")
    endforeach()
endfunction()
