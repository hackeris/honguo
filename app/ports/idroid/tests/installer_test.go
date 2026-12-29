// SPDX-License-Identifier: GPL-3.0-or-later
package main

import (
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"os"
	"path/filepath"
	"syscall"
	"testing"
)

func TestHonguoBaseline(t *testing.T) {
	var b macBaseline
	if err := json.Unmarshal([]byte(honguoBaseline), &b); err != nil {
		t.Fatal(err)
	}
	if b.Machine != macDevice || b.Size != firmwares[macDevice].ipswSize || b.CacheUUID != macCacheUUID {
		t.Fatal("Honguo macOS baseline drifted from the pinned iDroid version")
	}
}

func TestHonguoInstallerPreflight(t *testing.T) {
	dir := t.TempDir()
	payload := []byte("local image fixture")
	path := filepath.Join(dir, "input")
	if err := os.WriteFile(path, payload, 0600); err != nil {
		t.Fatal(err)
	}
	f, err := os.Open(path)
	if err != nil {
		t.Fatal(err)
	}
	defer f.Close()
	if err := prepareMac(f, dir, -1); !errors.Is(err, syscall.EINVAL) {
		t.Fatalf("wrong size returned %v", err)
	}
	stage := filepath.Join(dir, ".macos-installing")
	if _, err := os.Stat(stage); !os.IsNotExist(err) {
		t.Fatal("invalid IPSW created a staging tree")
	}
	hash := sha256.Sum256(payload)
	b := macBaseline{Size: int64(len(payload)), SHA256: hex.EncodeToString(hash[:])}
	if err := verifyImage(f, b, -1); err != nil {
		t.Fatal(err)
	}
	if at, err := f.Seek(0, 1); err != nil || at != 0 {
		t.Fatal("IPSW must be rewound for fwprep")
	}
	b.SHA256 = ""
	if err := verifyImage(f, b, -1); !errors.Is(err, syscall.EBADMSG) {
		t.Fatalf("digest mismatch returned %v", err)
	}
	dest := filepath.Join(dir, "macos")
	if err := os.Mkdir(dest, 0700); err != nil {
		t.Fatal(err)
	}
	if err := prepareMac(f, dir, -1); !errors.Is(err, syscall.EEXIST) {
		t.Fatalf("existing system returned %v", err)
	}
}
