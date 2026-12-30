// SPDX-License-Identifier: GPL-3.0-or-later
package main

import (
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"strings"
	"syscall"

	"golang.org/x/sys/unix"
)

// appStat is only used while validating a newly written bundle in the
// private staging directory. Resolve each component relative to this .app.
// A link with ".." must not escape, even to another .app on the same DMG.
func appStat(root *os.Root, name string) (os.FileInfo, error) {
	var dirs []string
	links := 0
	if name == "" || filepath.IsAbs(name) {
		return nil, syscall.EINVAL
	}
	for name != "" {
		part, rest, more := strings.Cut(name, "/")
		name = rest
		switch part {
		case "", ".":
			continue
		case "..":
			if len(dirs) == 0 {
				return nil, syscall.EPERM
			}
			dirs = dirs[:len(dirs)-1]
			continue
		}
		path := strings.Join(append(dirs, part), "/")
		info, err := root.Lstat(path)
		if err != nil {
			return nil, err
		}
		if info.Mode()&os.ModeSymlink != 0 {
			return nil, syscall.ELOOP
		}
		if info.Mode().IsRegular() && info.Size() == 0 {
			target, err := appLinkTarget(root, path)
			if err != nil {
				return nil, err
			}
			if target != "" {
				links++
				if links > 40 {
					return nil, syscall.ELOOP
				}
				if more {
					target += "/" + rest
				}
				if len(target) > maxTarget {
					return nil, syscall.ENAMETOOLONG
				}
				name = target
				continue
			}
		}
		if !more {
			return info, nil
		}
		if !info.IsDir() {
			return nil, syscall.ENOTDIR
		}
		dirs = append(dirs, part)
	}
	if len(dirs) == 0 {
		return root.Stat(".")
	}
	return root.Stat(strings.Join(dirs, "/"))
}

func appLinkTarget(root *os.Root, path string) (string, error) {
	file, err := root.OpenFile(path, os.O_RDONLY|syscall.O_NOFOLLOW|syscall.O_NONBLOCK, 0)
	if err != nil {
		return "", err
	}
	defer file.Close()
	var target [maxTarget]byte
	n, err := unix.Fgetxattr(int(file.Fd()), linkAttr, target[:])
	if errors.Is(err, syscall.ENODATA) {
		return "", nil
	}
	if err != nil {
		return "", err
	}
	if n < 1 || target[0] == '/' || strings.IndexByte(string(target[:n]), 0) >= 0 {
		return "", syscall.EINVAL
	}
	return string(target[:n]), nil
}

// Match download_store.cpp after fwprep has opened the image with O_NOFOLLOW.
// A replaced selection must not be mistaken for the image shown to the user.
func imageIdentity(info os.FileInfo) string {
	st, ok := info.Sys().(*syscall.Stat_t)
	if !ok || st.Nlink != 1 {
		return ""
	}
	return fmt.Sprintf("%d/%d/%d/%d", st.Dev, st.Ino, st.Ctim.Sec, st.Ctim.Nsec)
}

func extractApps(dir, name, identity string) syscall.Errno {
	if !filepath.IsAbs(dir) || identity == "" {
		return syscall.EINVAL
	}
	lock, err := lockInstaller(dir)
	if err != nil {
		return appError(err)
	}
	defer lock.Close()
	ops := appFileOps{symlink: putRootLink, stat: appStat, check: func(info os.FileInfo) error {
		if imageIdentity(info) != identity {
			return syscall.ESTALE
		}
		return nil
	}}
	return appError(unpackMacAppsWith(filepath.Join(dir, "macos"), name, ops))
}

// Return only an error category. Never return strings from the disk image.
func appError(err error) syscall.Errno {
	var code syscall.Errno
	switch {
	case err == nil:
		return 0
	case errors.Is(err, errDMGFormat):
		return syscall.ENOTSUP
	case errors.Is(err, errNoApps):
		return syscall.ENODATA
	case errors.Is(err, os.ErrExist):
		return syscall.EEXIST
	case errors.As(err, &code):
		return code
	default:
		return syscall.EBADMSG
	}
}
