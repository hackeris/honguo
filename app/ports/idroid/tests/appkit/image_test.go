// SPDX-License-Identifier: GPL-3.0-or-later
package main

import (
	"bytes"
	"debug/macho"
	"encoding/binary"
	"hash/crc32"
	"os"
	"path/filepath"
	"testing"
)

// Keep the upstream synthetic HFS+ catalog, but give Info.plist and the
// executable their own contiguous extents after the original small volume.
// The test runs without the SDK too, using multi-block placeholder data.
func counterImage(t *testing.T, info, exe []byte) []byte {
	t.Helper()
	const block = 4096
	be := binary.BigEndian
	var raw []byte
	volumeFixture(t, "HGCT.app", "MacOS/HGCT", func(template []byte) {
		var extra []byte
		leaf := template[2*block : 3*block]
		added := 0
		for i := 1; i <= int(be.Uint16(leaf[10:])); i++ {
			key := leaf[be.Uint16(leaf[block-2*i:]):]
			rec := key[2+int(be.Uint16(key)):]
			if be.Uint16(rec) != 2 {
				continue
			}
			data := info
			mode := uint16(0100644)
			switch be.Uint32(rec[8:]) {
			case 19: // Contents/Info.plist
			case 22: // Contents/MacOS/Test
				if be.Uint16(key[6:]) != 4 || !bytes.Equal(key[8:16], []byte("\x00T\x00e\x00s\x00t")) {
					t.Fatal("unexpected catalog executable")
				}
				copy(key[8:16], "\x00H\x00G\x00C\x00T")
				mode = 0100755
				data = exe
			default:
				continue
			}
			if len(data) == 0 || len(data) > 1<<20 {
				t.Fatal("unexpected test file size")
			}
			start, blocks := len(template)+len(extra), (len(data)+block-1)/block
			be.PutUint16(rec[42:], mode)
			fork := rec[88:168]
			clear(fork)
			be.PutUint64(fork, uint64(len(data)))
			be.PutUint32(fork[12:], uint32(blocks))
			be.PutUint32(fork[16:], uint32(start/block))
			be.PutUint32(fork[20:], uint32(blocks))
			extra = append(extra, data...)
			extra = append(extra, make([]byte, blocks*block-len(data))...)
			added++
		}
		if added != 2 {
			t.Fatal("missing application records")
		}
		raw = append(template, extra...)
	})
	be.PutUint32(raw[1024+44:], uint32(len(raw)/block))
	img := buildSyntheticUDIF(t, []synthChunk{{
		kind: udifZlib, sectors: uint64(len(raw) / 512), payload: compressZlib(t, raw),
	}})
	tail := img[len(img)-512:]
	end := be.Uint64(tail[216:])
	be.PutUint64(tail[32:], end)
	be.PutUint32(tail[80:], 2)
	be.PutUint32(tail[84:], 32)
	be.PutUint32(tail[88:], crc32.ChecksumIEEE(img[:end]))
	return img
}

func TestHonguoAppKitImage(t *testing.T) {
	input := os.Getenv("HONGUO_TEST_APPKIT_DIR")
	info := []byte("metadata")
	exe := bytes.Repeat([]byte("arm64"), 12345)
	read := func(name string) []byte {
		t.Helper()
		b, err := os.ReadFile(name)
		if err != nil {
			t.Fatal(err)
		}
		return b
	}
	if input != "" {
		info = read(filepath.Join(input, "Info.plist"))
		exe = read(filepath.Join(input, "HGCT"))
		program, err := macho.NewFile(bytes.NewReader(exe))
		if err != nil {
			t.Fatal(err)
		}
		defer program.Close()
		if program.Type != macho.TypeExec || program.Cpu != macho.CpuArm64 ||
			program.Section("__text") == nil || program.Section("__objc_classrefs") == nil {
			t.Fatal("expected a macOS arm64 Objective-C executable")
		}
		// Verify that the build options changed the actual Mach-O inputs.
		for name, want := range map[string]string{
			"__cfstring": "HG_LITERAL_STRINGS", "__objc_classlist": "HG_CUSTOM_CLASS",
		} {
			if (program.Section(name) != nil) != (os.Getenv(want) == "1") {
				t.Fatalf("unexpected %s with %s=%q", name, want, os.Getenv(want))
			}
		}
	}
	dmg := counterImage(t, info, exe)
	dir := t.TempDir()
	home := filepath.Join(dir, "macos")
	downloads := filepath.Join(home, "root/Users/darwin/Downloads")
	if err := os.MkdirAll(downloads, 0700); err != nil {
		t.Fatal(err)
	}
	if err := os.MkdirAll(filepath.Join(home, "root/Volumes"), 0755); err != nil {
		t.Fatal(err)
	}
	const name = "HGCT.dmg"
	src := filepath.Join(downloads, name)
	if err := os.WriteFile(src, dmg, 0600); err != nil {
		t.Fatal(err)
	}
	file, err := os.Open(src)
	if err != nil {
		t.Fatal(err)
	}
	defer file.Close()
	st, err := file.Stat()
	if err != nil {
		t.Fatal(err)
	}
	if code := extractApps(dir, name, imageIdentity(st)); code != 0 {
		t.Fatal("extract", code)
	}
	if reply, code := attachDisk(home, 54321, file, name); code != 0 {
		t.Fatal("attach", code, reply)
	}
	for _, folder := range []string{filepath.Join(downloads, "HGCT"), filepath.Join(home, "root/Volumes/.idroid-attach-54321")} {
		contents := filepath.Join(folder, "HGCT.app/Contents")
		program := filepath.Join(contents, "MacOS/HGCT")
		if !bytes.Equal(read(program), exe) || !bytes.Equal(read(filepath.Join(contents, "Info.plist")), info) {
			t.Fatal("application changed", folder)
		}
		if meta, err := os.Stat(program); err != nil || meta.Mode().Perm()&0100 == 0 {
			t.Fatal("executable permission", folder, err)
		}
	}
	if input != "" {
		if err := os.WriteFile(filepath.Join(input, name), dmg, 0600); err != nil {
			t.Fatal(err)
		}
	}
}
