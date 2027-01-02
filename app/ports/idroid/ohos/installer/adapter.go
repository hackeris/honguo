// SPDX-License-Identifier: GPL-3.0-or-later
// The macOS installer runs once per dedicated NativeChildProcess.
package main

/*
#include <stdint.h>
#include <stdlib.h>
#ifdef HONGUO_HOST_TEST
static inline void HonguoProgress(int fd, const char *phase, uint64_t bytes, uint64_t files) {}
#else
extern void HonguoProgress(int fd, const char *phase, uint64_t bytes, uint64_t files);
#endif
*/
import "C"

import (
	"bufio"
	"crypto/sha256"
	"crypto/x509"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"io/fs"
	"net"
	"net/url"
	"os"
	"path/filepath"
	"runtime"
	"runtime/debug"
	"strings"
	"syscall"
	"unsafe"
)

type macBaseline struct {
	Machine   string
	Build     string
	Version   string
	Size      int64
	SHA256    string
	CacheUUID string
}

func sendProgress(fd C.int, phase string, bytes, files uint64) {
	name := C.CString(phase)
	C.HonguoProgress(fd, name, C.uint64_t(bytes), C.uint64_t(files))
	C.free(unsafe.Pointer(name))
}

func verifyImage(image *os.File, model macBaseline, fd C.int) error {
	info, err := image.Stat()
	if err != nil {
		return err
	}
	if !info.Mode().IsRegular() || info.Size() != model.Size {
		return syscall.EINVAL
	}
	if _, err = image.Seek(0, io.SeekStart); err != nil {
		return err
	}
	hash := sha256.New()
	buffer := make([]byte, 1024*1024)
	for done := int64(0); done < model.Size; {
		n, err := image.Read(buffer)
		if err != nil {
			return err
		}
		if n == 0 {
			return io.ErrUnexpectedEOF
		}
		hash.Write(buffer[:n])
		done += int64(n)
		if done%(64*1024*1024) < int64(n) || done == model.Size {
			sendProgress(fd, "verify", uint64(done), uint64(model.Size))
		}
	}
	if hex.EncodeToString(hash.Sum(nil)) != model.SHA256 {
		return syscall.EBADMSG
	}
	_, err = image.Seek(0, io.SeekStart)
	return err
}

func installMac(image *os.File, stage string, fd C.int) error {
	reader, writer, err := os.Pipe()
	if err != nil {
		return err
	}
	defer reader.Close()
	finished := make(chan struct{})
	go func() {
		defer close(finished)
		phase := "system"
		scanner := bufio.NewScanner(reader)
		for scanner.Scan() {
			line := scanner.Text()
			if name, ok := strings.CutPrefix(line, "step "); ok {
				phase = name
				sendProgress(fd, phase, 0, 0)
			} else {
				var bytes, files uint64
				if n, _ := fmt.Sscanf(line, "progress %d %d", &bytes, &files); n == 2 {
					sendProgress(fd, phase, bytes, files)
				}
			}
		}
	}()
	in, out := os.Stdin, os.Stdout
	os.Stdin, os.Stdout = image, writer
	// The macOS data-volume builder does not invoke the standalone ikernel.
	err = install([]string{"-device", macDevice, "-local-ipsw", "-native-mac-cache",
		"-firmware", filepath.Join(stage, "firmware"), "-root", filepath.Join(stage, "root"),
		"-ikernel", "libhonguo_ikernel.so"})
	os.Stdin, os.Stdout = in, out
	writer.Close()
	<-finished
	return err
}

func checkMac(stage string, model macBaseline) error {
	root, err := os.OpenRoot(filepath.Join(stage, "root"))
	if err != nil {
		return err
	}
	defer root.Close()
	for _, path := range []string{"usr/lib/dyld", "bin/echo", "sbin/launchd", ".system-volume", "private/var/.data-volume"} {
		if file, err := root.Stat(path); err != nil || !file.Mode().IsRegular() {
			return syscall.ENOEXEC
		}
	}
	id, err := root.ReadFile("System/Library/Caches/idroid/identity")
	if err != nil {
		return err
	}
	for _, line := range []string{"machine=" + model.Machine, "os_build=" + model.Build, "os_version=" + model.Version} {
		if !strings.Contains("\n"+string(id)+"\n", "\n"+line+"\n") {
			return syscall.ENOEXEC
		}
	}
	cache, err := root.Open("System/Volumes/Preboot/Cryptexes/OS/System/Library/dyld/dyld_shared_cache_arm64e")
	if err != nil {
		return err
	}
	defer cache.Close()
	var header [0x68]byte
	if _, err = io.ReadFull(cache, header[:]); err != nil {
		return err
	}
	if string(header[:7]) != "dyld_v1" || hex.EncodeToString(header[0x58:]) != model.CacheUUID {
		return syscall.ENOEXEC
	}
	return nil
}

func lockInstaller(dir string) (*os.File, error) {
	lock, err := os.OpenFile(filepath.Join(dir, "install.lock"), os.O_CREATE|os.O_RDWR|syscall.O_NOFOLLOW, 0600)
	if err != nil {
		return nil, err
	}
	if err := syscall.Flock(int(lock.Fd()), syscall.LOCK_EX|syscall.LOCK_NB); err != nil {
		lock.Close()
		return nil, err
	}
	return lock, nil
}

func prepareMac(image *os.File, dir string, fd C.int, width, height, ppi uint32, zone string) error {
	var model macBaseline
	if err := json.Unmarshal([]byte(honguoBaseline), &model); err != nil || model.Machine != macDevice {
		return syscall.EINVAL
	}
	lock, err := lockInstaller(dir)
	if err != nil {
		return err
	}
	defer lock.Close()
	dest := filepath.Join(dir, "macos")
	if image == nil {
		if err := refreshDesktop(dest, model, width, height, ppi, fd); err != nil {
			return err
		}
		applyMacTimeZone(dest, zone, fd)
		return nil
	}
	if _, err = os.Lstat(dest); !os.IsNotExist(err) {
		if err == nil {
			return syscall.EEXIST
		}
		return err
	}
	sendProgress(fd, "verify", 0, uint64(model.Size))
	if err = verifyImage(image, model, fd); err != nil {
		return err
	}
	// Only the installer's staging tree can be discarded after an interruption.
	stage := filepath.Join(dir, ".macos-installing")
	if err = os.RemoveAll(stage); err != nil {
		return err
	}
	var fs syscall.Statfs_t
	if err = syscall.Statfs(dir, &fs); err != nil {
		return err
	}
	if fs.Bavail*uint64(fs.Bsize) < 35<<30 {
		return syscall.ENOSPC
	}
	if err = os.Mkdir(stage, 0700); err != nil {
		return err
	}
	defer os.RemoveAll(stage)
	if err = installMac(image, stage, fd); err != nil {
		return err
	}
	if err = checkMac(stage, model); err != nil {
		return err
	}
	applyMacTimeZone(stage, zone, fd)
	if err = os.WriteFile(filepath.Join(stage, "honguo.json"), []byte(honguoBaseline+"\n"), 0600); err != nil {
		return err
	}
	return os.Rename(stage, dest)
}

func applyMacTimeZone(volume, zone string, fd C.int) {
	if zone == "" {
		return
	}
	// A guest image may have an older timezone database than the Pad.
	if err := syncMacTimeZone(filepath.Join(volume, "root"), zone); err != nil {
		sendProgress(fd, "timezone-unavailable", 0, 0)
	}
}

func refreshDesktop(dest string, model macBaseline, width, height, ppi uint32, fd C.int) error {
	if width < 800 || width > 4096 || height < 600 || height > 4096 || width*height > 8294400 ||
		ppi < 120 || ppi > 1000 {
		return syscall.EINVAL
	}
	if err := checkMac(dest, model); err != nil {
		return err
	}
	root := filepath.Join(dest, "root")
	sendProgress(fd, "services", 0, 0)
	// Early Honguo installs used host stat on guest framework links, so
	// their version stamp could be current even with missing launch jobs.
	window := filepath.Join(root, "System/Library/LaunchDaemons/com.apple.WindowServer.plist")
	if _, err := os.Stat(window); os.IsNotExist(err) {
		if err = applyMacLaunchdPruning(root); err != nil {
			return err
		}
	} else if err != nil {
		return err
	} else if err = refreshMacLaunchd(root); err != nil {
		return err
	}
	if info, err := os.Stat(window); err != nil || !info.Mode().IsRegular() || info.Size() == 0 {
		return syscall.ENOEXEC
	}
	assets, err := fs.Sub(guestFiles, "honguo-guest")
	if err != nil {
		return err
	}
	if err := syncGuestFiles(root, assets); err != nil {
		return err
	}
	if err := ensureMacGuestJobs(root); err != nil {
		return err
	}
	// Dock preference repair is best effort. Never fail startup for a user preference.
	_ = repairDockTiles(root)
	// Keep CoreDisplay's startup mode in sync with ikernel --panel.
	panel := []byte(fmt.Sprintf("%dx%d@%d\n", width, height, ppi))
	if err := writeFileAtomic(filepath.Join(dest, "mac-panel"), panel); err != nil {
		return err
	}
	return ensureMacDisplayOverride(root)
}

// Expose only a category and a numeric OS error. In particular, a URL,
// a path chosen by a user or a response body must not enter debug logs.
func installDiagnostic(err error) string {
	var dns *net.DNSError
	var authority x509.UnknownAuthorityError
	var roots x509.SystemRootsError
	var tlsName x509.HostnameError
	var network *net.OpError
	var request *url.Error
	var path *os.PathError
	var link *os.LinkError
	var errno syscall.Errno
	var code int
	if errors.As(err, &errno) {
		code = int(errno)
	}
	kind := "firmware"
	switch {
	case errors.As(err, &dns):
		kind = "dns"
	case errors.As(err, &authority), errors.As(err, &roots):
		kind = "tls-trust"
	case errors.As(err, &tlsName):
		kind = "tls-name"
	case errors.As(err, &network):
		kind = "transport"
	case errors.As(err, &request):
		kind = "https"
	case strings.Contains(err.Error(), "fcs-key URL"):
		kind = "server"
	case strings.Contains(err.Error(), "set set-id owner xattr"):
		kind = "owner-xattr"
	case errors.As(err, &link):
		kind = "link"
		if link.Op == "symlink" {
			kind = "symlink"
			if filepath.IsAbs(link.Old) {
				kind = "absolute-symlink"
			}
		}
	case errors.As(err, &path):
		kind = "filesystem"
		switch path.Op {
		case "open", "openat", "stat", "lstat", "mkdir", "read", "write", "chmod", "unlink", "readdirent", "link-metadata", "readlink":
			kind += "-" + path.Op
		}
	case errors.Is(err, io.ErrUnexpectedEOF), errors.Is(err, io.EOF):
		kind = "short-read"
	case errors.Is(err, syscall.EBADMSG):
		kind = "checksum"
	case code != 0:
		kind = "system"
	}
	return fmt.Sprintf("installer=%s errno=%d", kind, code)
}

func prepareWorker() {
	if workers > 4 {
		workers = 4
	}
	runtime.GOMAXPROCS(4)
	installLinks()
	debug.SetMemoryLimit(768 << 20)
	syscall.Umask(0022)
}

//export HonguoExtractApps
func HonguoExtractApps(files, name, identity *C.char) C.int {
	prepareWorker()
	return C.int(extractApps(C.GoString(files), C.GoString(name), C.GoString(identity)))
}

//export HonguoInstall
func HonguoInstall(imageFD, control C.int, files, diagnostic *C.char, capacity C.int, width, height, ppi C.uint32_t, lean C.int, timeZone *C.char) C.int {
	if lean != 0 && (lean != 1 || imageFD >= 0) {
		return C.int(syscall.EINVAL)
	}
	prepareWorker()
	var image *os.File
	if imageFD >= 0 {
		image = os.NewFile(uintptr(imageFD), "IPSW")
		if image == nil {
			return C.int(syscall.EBADF)
		}
		defer image.Close()
	}
	dir := C.GoString(files)
	if !filepath.IsAbs(dir) {
		return C.int(syscall.EINVAL)
	}
	if err := withServiceProfile(lean == 1, func() error {
		refresh := func() error {
			if err := prepareMac(image, dir, control, uint32(width), uint32(height), uint32(ppi), C.GoString(timeZone)); err != nil {
				return err
			}
			syncCryptexSafariAgents(filepath.Join(dir, "macos", "root"), lean == 1)
			return nil
		}
		if lean == 0 {
			return withAppsBrowser(dir, refresh)
		}
		return refresh()
	}); err != nil {
		if diagnostic != nil && capacity > 0 {
			target := unsafe.Slice((*byte)(unsafe.Pointer(diagnostic)), int(capacity))
			n := copy(target[:len(target)-1], installDiagnostic(err))
			target[n] = 0
		}
		var code syscall.Errno
		if errors.As(err, &code) {
			return C.int(code)
		}
		return C.int(syscall.EIO)
	}
	return 0
}

//export HonguoAttachDisk
func HonguoAttachDisk(home *C.char, pid, image C.int, label, output *C.char, capacity C.int) C.int {
	prepareWorker()
	// Keep a directory descriptor alive for sparse bundle Info.plist and bands.
	src := os.NewFile(uintptr(image), fmt.Sprintf("/proc/self/fd/%d", image))
	if src == nil {
		return C.int(syscall.EBADF)
	}
	defer src.Close()
	text, code := attachDisk(C.GoString(home), int(pid), src, C.GoString(label))
	if output == nil || len(text) >= int(capacity) {
		return C.int(syscall.EOVERFLOW)
	}
	dst := unsafe.Slice((*byte)(unsafe.Pointer(output)), int(capacity))
	dst[copy(dst, text)] = 0
	return C.int(code)
}
