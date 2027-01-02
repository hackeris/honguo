// SPDX-License-Identifier: GPL-3.0-or-later
package main

import (
	"errors"
	"io/fs"
	"os"
	"path/filepath"
	"strings"
	"syscall"

	"golang.org/x/sys/unix"
)

// NativeChildProcess cannot create symlinks in the application's private
// storage. Store the target as an internal attribute on a zero-length file.
// Absolute targets are always interpreted relative to the guest volume.
const linkAttr = "user.idroid.symlink"
const maxTarget = 4095

func installLinks() {
	guestSymlink = putLink
	guestReadlink = getLink
	guestLinkStat = linkStat
	macProgramExists = programExists
}

// Match iDroid's macOS setup. The menu bar and date use /etc/localtime,
// while macOS also records the selected zone under /var/db/timezone.
// The installer lock protects preparation and replacement of the guest links.
func syncMacTimeZone(root, zone string) error {
	if len(zone) >= 128 || zone == "." || !fs.ValidPath(zone) {
		return syscall.EINVAL
	}
	target := "/var/db/timezone/zoneinfo/" + zone
	if !programExists(root, "/private"+target) {
		return fs.ErrNotExist
	}
	guest, err := os.OpenRoot(root)
	if err != nil {
		return err
	}
	defer guest.Close()
	links := [...]string{"private/var/db/timezone/localtime", "private/etc/localtime"}
	for _, name := range links {
		fresh := name + ".honguo-new"
		if err := guest.Remove(fresh); err != nil && !errors.Is(err, fs.ErrNotExist) {
			return err
		}
		if err := putRootLink(guest, target, fresh); err != nil {
			return err
		}
		defer guest.Remove(fresh)
	}
	for _, name := range links {
		if err := guest.Rename(name+".honguo-new", name); err != nil {
			return err
		}
	}
	return nil
}

// The offline launchd pass has to traverse framework directory links too.
// Keep ".." components until each preceding link has been followed. An
// absolute target restarts at the guest root, never at the host's "/".
func programExists(root, program string) bool {
	if len(program) == 0 || len(program) > maxTarget {
		return false
	}
	var names []string
	links := 0
	for program != "" {
		var name string
		name, program, _ = strings.Cut(program, "/")
		switch name {
		case "", ".":
			continue
		case "..":
			if len(names) > 0 {
				names = names[:len(names)-1]
			}
			continue
		}
		path := filepath.Join(root, filepath.Join(names...), name)
		info, err := linkStat(path)
		if err != nil {
			return false
		}
		if info.Mode()&os.ModeSymlink != 0 {
			links++
			if links > 40 {
				return false
			}
			target, err := getLink(path)
			if err != nil {
				return false
			}
			if filepath.IsAbs(target) {
				names = nil
			}
			if program != "" {
				target += "/" + program
			}
			if len(target) > maxTarget {
				return false
			}
			program = target
			continue
		}
		if program == "" {
			return info.Mode().IsRegular()
		}
		if !info.IsDir() {
			return false
		}
		names = append(names, name)
	}
	return false
}

func putLink(target, name string) error {
	return putRootLink(nil, target, name)
}

func putRootLink(root *os.Root, target, name string) error {
	if target == "" || strings.IndexByte(target, 0) >= 0 {
		return syscall.EINVAL
	}
	if len(target) > maxTarget {
		return syscall.ENAMETOOLONG
	}
	open, remove := os.OpenFile, os.Remove
	if root != nil {
		open, remove = root.OpenFile, root.Remove
	}
	f, err := open(name, os.O_WRONLY|os.O_CREATE|os.O_EXCL|syscall.O_NOFOLLOW, 0600)
	if err != nil {
		return err
	}
	err = unix.Fsetxattr(int(f.Fd()), linkAttr, []byte(target), unix.XATTR_CREATE)
	cerr := f.Close()
	if err != nil || cerr != nil {
		remove(name)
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
