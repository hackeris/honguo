// SPDX-License-Identifier: GPL-3.0-or-later
package main

import (
	"errors"
	"os"
	"strings"
	"syscall"

	"golang.org/x/sys/unix"
)

// NativeChildProcess cannot create symlinks in the application's private
// storage. Store the target as an internal attribute on a zero-length file.
// Only the Darwin resolver follows it, including absolute guest paths.
const linkAttr = "user.idroid.symlink"
const maxTarget = 4095

func installLinks() {
	guestSymlink = putLink
	guestReadlink = getLink
	guestLinkStat = linkStat
}

func putLink(target, name string) error {
	if target == "" || strings.IndexByte(target, 0) >= 0 {
		return syscall.EINVAL
	}
	if len(target) > maxTarget {
		return syscall.ENAMETOOLONG
	}
	f, err := os.OpenFile(name, os.O_WRONLY|os.O_CREATE|os.O_EXCL|syscall.O_NOFOLLOW, 0600)
	if err != nil {
		return err
	}
	err = unix.Fsetxattr(int(f.Fd()), linkAttr, []byte(target), unix.XATTR_CREATE)
	cerr := f.Close()
	if err != nil || cerr != nil {
		os.Remove(name)
		if err != nil {
			return &os.PathError{Op: "link-metadata", Path: name, Err: err}
		}
		return cerr
	}
	return nil
}

func getLink(name string) (string, error) {
	var target [maxTarget]byte
	n, err := unix.Lgetxattr(name, linkAttr, target[:])
	if err != nil {
		if errors.Is(err, syscall.ENODATA) {
			return os.Readlink(name)
		}
		return "", &os.PathError{Op: "readlink", Path: name, Err: err}
	}
	if n <= 0 || strings.IndexByte(string(target[:n]), 0) >= 0 {
		return "", syscall.EINVAL
	}
	return string(target[:n]), nil
}

type linkInfo struct {
	os.FileInfo
	n int64
}

func (l linkInfo) Mode() os.FileMode { return os.ModeSymlink | 0777 }
func (l linkInfo) Size() int64       { return l.n }

func linkStat(name string) (os.FileInfo, error) {
	info, err := os.Lstat(name)
	if err != nil || !info.Mode().IsRegular() || info.Size() != 0 {
		return info, err
	}
	n, err := unix.Lgetxattr(name, linkAttr, nil)
	if errors.Is(err, syscall.ENODATA) {
		return info, nil
	}
	if err != nil {
		return nil, &os.PathError{Op: "link-metadata", Path: name, Err: err}
	}
	if n <= 0 || n > maxTarget {
		return nil, syscall.EINVAL
	}
	return linkInfo{info, int64(n)}, nil
}
