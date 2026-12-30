// SPDX-License-Identifier: GPL-3.0-or-later
package main

import (
	"bytes"
	"encoding/binary"
	"errors"
	"os"
	"path/filepath"
	"strings"
	"syscall"
	"testing"
)

// appFixture describes links by POSIX mode for mac-apps. The full volume
// reader also expects the HFS+ file type and creator, plus a folder thread
// for the volume label. Populate those records before building the UDIF.
func diskFixture(t *testing.T) []byte {
	t.Helper()
	return volumeFixture(t, "Sample.app", "MacOS/Test", nil)
}

func volumeFixture(t *testing.T, name, target string, fill func([]byte)) []byte {
	t.Helper()
	return appFixture(t, name, target, func(raw []byte) {
		const block = 4096
		be := binary.BigEndian
		links := 0
		for _, index := range []int{4, 2} {
			leaf := raw[index*block:][:block]
			n := int(be.Uint16(leaf[10:]))
			for i := 1; i <= n; i++ {
				key := leaf[be.Uint16(leaf[block-2*i:]):]
				record := key[2+int(be.Uint16(key)):]
				if be.Uint16(record) == 2 && be.Uint16(record[42:])&0170000 == 0120000 {
					copy(record[48:56], "slnkrhap")
					links++
				}
			}
		}
		if links != 2 {
			t.Fatal("app fixture layout changed")
		}
		leaf := raw[2*block : 3*block]
		n := int(be.Uint16(leaf[10:]))
		start := int(be.Uint16(leaf[block-2*(n+1):]))
		thread := leaf[start:]
		be.PutUint16(thread, 6)
		be.PutUint32(thread[2:], 2)
		be.PutUint16(thread[8:], 3)
		const label = "HGVolume"
		be.PutUint16(thread[16:], uint16(len(label)))
		for i, c := range label {
			be.PutUint16(thread[18+2*i:], uint16(c))
		}
		be.PutUint16(leaf[10:], uint16(n+1))
		be.PutUint16(leaf[block-2*(n+2):], uint16(start+18+2*len(label)))
		be.PutUint32(raw[block+20:], be.Uint32(raw[block+20:])+1)
		if fill != nil {
			fill(raw)
		}
	})
}

func TestHonguoAttachDisk(t *testing.T) {
	previous := guestSymlink
	guestSymlink = putLink
	t.Cleanup(func() { guestSymlink = previous })
	home := t.TempDir()
	volumes := filepath.Join(home, "root/Volumes")
	if err := os.MkdirAll(volumes, 0755); err != nil {
		t.Fatal(err)
	}
	img := filepath.Join(home, "test.dmg")
	image := diskFixture(t)
	if out := os.Getenv("HONGUO_TEST_DMG_DIR"); out != "" {
		if err := os.WriteFile(filepath.Join(out, "Finder.DMG"), image, 0600); err != nil {
			t.Fatal(err)
		}
	}
	if err := os.WriteFile(img, image, 0600); err != nil {
		t.Fatal(err)
	}
	source, err := os.Open(img)
	if err != nil {
		t.Fatal(err)
	}
	defer source.Close()
	if err := os.Remove(img); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(img, []byte("replaced"), 0600); err != nil {
		t.Fatal(err)
	}
	reply, code := attachDisk(home, 54321, source, "test.dmg")
	if code != 0 || reply != "capacity 49152 0\nvolume HGVolume\n" {
		t.Fatalf("reply %q, %v", reply, code)
	}
	where := filepath.Join(volumes, ".idroid-attach-54321")
	if target, err := getLink(filepath.Join(where, "Applications")); err != nil || target != "/Applications" {
		t.Fatal("volume link", target, err)
	}
	if data, err := os.ReadFile(filepath.Join(where, "Sample.app/Contents/MacOS/Test")); err != nil ||
		!bytes.Equal(data, bytes.Repeat([]byte("abc"), 1800)) {
		t.Fatal("volume contents", err)
	}
	if _, code := attachDisk(home, 54321, source, "test.dmg"); code != syscall.EEXIST {
		t.Fatal("reused staging", code)
	}
	if _, code := attachDisk(home, 54322, source, "../other.dmg"); code != syscall.EINVAL {
		t.Fatal("accepted pathname", code)
	}
	if err := os.Rename(volumes, volumes+".saved"); err != nil {
		t.Fatal(err)
	}
	if err := os.Symlink(home, volumes); err != nil {
		t.Fatal(err)
	}
	if _, code := attachDisk(home, 54322, source, "test.dmg"); code == 0 {
		t.Fatal("accepted symlink destination")
	}
	if _, err := os.Stat(filepath.Join(home, ".idroid-attach-54322")); !errors.Is(err, os.ErrNotExist) {
		t.Fatal("escape", err)
	}
}

func TestHonguoUnsupportedDisk(t *testing.T) {
	home := t.TempDir()
	if err := os.MkdirAll(filepath.Join(home, "root/Volumes"), 0755); err != nil {
		t.Fatal(err)
	}
	path := filepath.Join(home, "secret.dmg")
	if err := os.WriteFile(path, []byte("encrcdsa"), 0600); err != nil {
		t.Fatal(err)
	}
	f, err := os.Open(path)
	if err != nil {
		t.Fatal(err)
	}
	defer f.Close()
	reply, code := attachDisk(home, 2, f, "secret.dmg")
	if code != syscall.EINVAL || !strings.Contains(reply, "encrypted") || strings.Contains(reply, home) {
		t.Fatal(reply, code)
	}
}
