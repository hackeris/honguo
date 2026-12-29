// SPDX-License-Identifier: GPL-3.0-or-later
package main

import (
	"bytes"
	"embed"
	"io/fs"
	"os"
	"path/filepath"
	"strings"
	"syscall"
)

// go:embed normally omits directories starting with an underscore, including
// a bundle's _CodeSignature. Keep the original signed bundle intact.
//
//go:embed all:honguo-guest
var guestFiles embed.FS

// Only the fixed paths selected by guest.py enter this read-only filesystem.
// Refresh the app-owned guest files individually before starting launchd.
func syncGuestFiles(root string, source fs.FS) error {
	return fs.WalkDir(source, ".", func(rel string, item fs.DirEntry, err error) error {
		if err != nil || rel == "." || rel == ".empty" {
			return err
		}
		if !fs.ValidPath(rel) {
			return syscall.EINVAL
		}
		dest := filepath.Join(root, rel)
		info, err := linkStat(dest)
		if err != nil && !os.IsNotExist(err) {
			return err
		}
		if item.IsDir() {
			if os.IsNotExist(err) {
				return os.Mkdir(dest, 0755)
			}
			if !info.IsDir() {
				return syscall.ENOTDIR
			}
			return nil
		}
		if !item.Type().IsRegular() || info != nil && !info.Mode().IsRegular() {
			return syscall.EINVAL
		}
		data, err := fs.ReadFile(source, rel)
		if err != nil {
			return err
		}
		mode := os.FileMode(0444)
		if strings.HasPrefix(rel, "usr/libexec/") || strings.Contains(rel, "/Contents/MacOS/") {
			mode = 0555
		}
		if info != nil && info.Mode().Perm() == mode && info.Size() == int64(len(data)) {
			if current, err := os.ReadFile(dest); err == nil && bytes.Equal(current, data) {
				return nil
			}
		}
		return writeFileAtomicMode(dest, data, mode)
	})
}
