// SPDX-License-Identifier: GPL-3.0-or-later
package main

import (
	"bytes"
	"errors"
	"fmt"
	"os"
	"strings"
	"syscall"

	"golang.org/x/sys/unix"
)

// The sender's host PID selects the same hidden location as diskimage.cpp.
// Only the opened image crosses the socket. Label is for APFS's fallback
// volume name and never used to open a path.
func attachDisk(home string, pid int, source *os.File, label string) (string, syscall.Errno) {
	if pid <= 0 || home == "" || home[0] != '/' || label == "" || strings.ContainsAny(label, "/\x00") {
		return "invalid disk image request", syscall.EINVAL
	}
	const flags = unix.O_RDONLY | unix.O_DIRECTORY | unix.O_NOFOLLOW | unix.O_CLOEXEC
	dir, err := unix.Open(home, flags, 0)
	if err != nil {
		return "no Mac home", syscall.ENOENT
	}
	for _, part := range []string{"root", "Volumes"} {
		next, err := unix.Openat(dir, part, flags, 0)
		unix.Close(dir)
		if err != nil {
			return "no Volumes directory", syscall.ENOENT
		}
		dir = next
	}
	defer unix.Close(dir)
	stage := fmt.Sprintf(".idroid-attach-%d", pid)
	if err := unix.Mkdirat(dir, stage, 0755); err != nil {
		return "cannot create disk image folder", appError(err)
	}
	// Use the pinned Volumes directory even if the guest changes a parent.
	// On failure the caller removes the hidden tree, as it does for the CLI.
	dest := fmt.Sprintf("/proc/self/fd/%d/%s", dir, stage)
	var out bytes.Buffer
	if err := unpackDisk(source, label, dest, &out); err != nil {
		switch {
		case errors.Is(err, syscall.ENOSPC), strings.Contains(err.Error(), "not enough space"):
			return "not enough space to open the disk image", syscall.ENOSPC
		case strings.Contains(err.Error(), "encrypted disk images are not supported"):
			return "encrypted disk images are not supported", syscall.EINVAL
		default:
			// Do not pass storage paths, raw parser output or image-controlled
			// diagnostics into the reply protocol.
			return "the disk image could not be read", syscall.EINVAL
		}
	}
	return out.String(), 0
}
