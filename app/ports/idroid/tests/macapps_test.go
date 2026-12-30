// SPDX-License-Identifier: GPL-3.0-or-later
package main

import (
	"bytes"
	"errors"
	"os"
	"path/filepath"
	"syscall"
	"testing"

	"golang.org/x/sys/unix"
)

// Reuse upstream's synthetic HFS+ catalog. Its executable is just repeated
// bytes, not a program. The optional test output is for an on-device check.
func TestHonguoExtractApps(t *testing.T) {
	for _, tc := range []struct {
		name, bundle, link string
		code               syscall.Errno
	}{
		{"Example", "示例.app", "MacOS/Test", 0},
		{"Relative", "Sample.app", "../Contents/MacOS/Test", 0},
		{"Empty", "Sample.app", "MacOS/Empty", 0},
		{"Outside", "Sample.app", "../../Sample.app/Contents/Info.plist", syscall.ENOTSUP},
		{"Absolute", "Sample.app", "/etc", syscall.ENOTSUP},
		{"Cycle", "Sample.app", "Alias", syscall.ENOTSUP},
		{"Missing", "Sample.app", "MacOS/Missing", syscall.ENOTSUP},
		{"OnlyDocs", "Sample.txt", "MacOS/Test", syscall.ENODATA},
	} {
		t.Run(tc.name, func(t *testing.T) {
			dir := t.TempDir()
			home := filepath.Join(dir, "macos")
			downloads := filepath.Join(home, "root/Users/darwin/Downloads")
			if err := os.MkdirAll(downloads, 0700); err != nil {
				t.Fatal(err)
			}
			name := tc.name + ".DMG"
			source := filepath.Join(downloads, name)
			image := appFixture(t, tc.bundle, tc.link, nil)
			if err := os.WriteFile(source, image, 0600); err != nil {
				t.Fatal(err)
			}
			if out := os.Getenv("HONGUO_TEST_DMG_DIR"); out != "" {
				if err := os.WriteFile(filepath.Join(out, name), image, 0600); err != nil {
					t.Fatal(err)
				}
			}
			q := []byte("0081;12345678;test;")
			if err := unix.Setxattr(source, quarantineAttr, q, 0); err != nil {
				t.Fatal(err)
			}
			st, err := os.Stat(source)
			if err != nil {
				t.Fatal(err)
			}
			id := imageIdentity(st)
			if got := extractApps(dir, name, id+"9"); got != syscall.ESTALE {
				t.Fatal("stale selection", got)
			}
			if got := extractApps(dir, "../"+name, id); got == 0 {
				t.Fatal("path accepted")
			}
			lock, err := lockInstaller(dir)
			if err != nil {
				t.Fatal(err)
			}
			if got := extractApps(dir, name, id); got != syscall.EWOULDBLOCK {
				t.Fatal("busy installer", got)
			}
			lock.Close()
			stage := filepath.Join(home, "mac-apps.new")
			if err := os.Mkdir(stage, 0700); err != nil {
				t.Fatal(err)
			}
			if err := os.WriteFile(filepath.Join(stage, "partial"), image[:1], 0600); err != nil {
				t.Fatal(err)
			}
			if got := extractApps(dir, name, id); got != tc.code {
				t.Fatalf("got %v, want %v", got, tc.code)
			}
			if _, err := os.Stat(stage); !errors.Is(err, os.ErrNotExist) {
				t.Fatal("staging left over", err)
			}
			dest := filepath.Join(downloads, tc.name)
			if tc.code != 0 {
				if _, err := os.Stat(dest); !errors.Is(err, os.ErrNotExist) {
					t.Fatal("partial app published", err)
				}
				return
			}
			if got := extractApps(dir, name, id); got != syscall.EEXIST {
				t.Fatal("overwrite accepted", got)
			}
			if _, err := os.Stat(filepath.Join(dest, "partial")); !errors.Is(err, os.ErrNotExist) {
				t.Fatal("mixed with interrupted transfer", err)
			}
			contents := filepath.Join(dest, tc.bundle, "Contents")
			if got, err := getLink(filepath.Join(contents, "Alias")); err != nil || got != tc.link {
				t.Fatal("wrong link", got, err)
			}
			program := filepath.Join(contents, "MacOS/Test")
			if data, err := os.ReadFile(program); err != nil || !bytes.Equal(data, bytes.Repeat([]byte("abc"), 1800)) {
				t.Fatal("payload", err)
			}
			if meta, err := os.Stat(program); err != nil || meta.Mode().Perm()&0100 == 0 ||
				meta.Mode()&(os.ModeSetuid|os.ModeSetgid) != 0 {
				t.Fatal("program permissions", meta, err)
			}
			var value [64]byte
			if n, err := unix.Getxattr(program, quarantineAttr, value[:]); err != nil || !bytes.Equal(value[:n], q) {
				t.Fatal("quarantine", err)
			}
		})
	}
}

func TestHonguoAppFrameworkLinks(t *testing.T) {
	dir := t.TempDir()
	app, err := os.OpenRoot(dir)
	if err != nil {
		t.Fatal(err)
	}
	defer app.Close()
	if err := app.MkdirAll("Versions/A", 0755); err != nil {
		t.Fatal(err)
	}
	if err := app.WriteFile("Versions/A/Data", []byte("hello"), 0644); err != nil {
		t.Fatal(err)
	}
	for link, target := range map[string]string{
		"Versions/Current": "A", "Data": "Versions/Current/Data",
		"Bad": "Versions/Current/../../../foo", "Absolute": "/Versions/A", "Loop": "Data/../Data",
	} {
		if err := putRootLink(app, target, link); err != nil {
			t.Fatal(err)
		}
	}
	if st, err := appStat(app, "Data"); err != nil || st.Size() != 5 {
		t.Fatal("framework chain", st, err)
	}
	for _, name := range []string{"Bad", "Absolute", "Loop", "Data/", "../foo", "/Versions"} {
		if _, err := appStat(app, name); err == nil {
			t.Errorf("unexpected success for %q", name)
		}
	}
}
