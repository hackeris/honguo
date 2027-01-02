// SPDX-License-Identifier: GPL-3.0-or-later
package main

import (
	"bytes"
	"crypto/sha256"
	"crypto/x509"
	"debug/macho"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"net"
	"net/url"
	"os"
	"path/filepath"
	"syscall"
	"testing"
	"testing/fstest"

	"github.com/blacktop/go-plist"
)

func TestHonguoNativeIndex(t *testing.T) {
	data, mapping := pauthImage("/usr/lib/honguo.dylib")
	copy(data, "dyld_v1  arm64e")
	le.PutUint32(data[0x10:], 0x200)
	le.PutUint32(data[0x14:], 1)
	le.PutUint64(data[0x200:], mapping.addr)
	le.PutUint64(data[0x208:], mapping.size)
	le.PutUint64(data[0x210:], mapping.foff)
	le.PutUint32(data[0x21c:], mapping.initp)
	segment := data[mapping.foff+32:]
	le.PutUint64(segment[24:], mapping.addr)
	le.PutUint64(segment[32:], mapping.size)
	le.PutUint32(segment[60:], mapping.initp)
	le.PutUint64(segment[72+40:], 4)
	le.PutUint32(data[mapping.foff+0x1000:], mrsTpidrro|7)
	dir := t.TempDir()
	path := filepath.Join(dir, "dyld_shared_cache_arm64e.01")
	if err := os.WriteFile(path, data, 0400); err != nil {
		t.Fatal(err)
	}
	if err := indexNativeMacCache(path); err != nil {
		t.Fatal(err)
	}
	original, err := os.ReadFile(path)
	if err != nil || !bytes.Equal(original, data) {
		t.Fatal("cache changed during indexing", err)
	}
	index, err := os.ReadFile(filepath.Join(dir, fmt.Sprintf("idroid-tsd-%x", mapping.addr)))
	if err != nil || len(index) != 40 || string(index[:4]) != "TSD1" ||
		le.Uint64(index[32:]) != (mapping.addr+0x1000)<<5|7 {
		t.Fatalf("unexpected index %x (%v)", index, err)
	}
}

// Optional regression for VM roots prepared before native indexing was
// introduced. This creates only sidecar indexes in the supplied test root.
func TestHonguoVMCache(t *testing.T) {
	root := os.Getenv("HONGUO_VM_ROOT")
	if root == "" {
		t.Skip("no VM fixture")
	}
	var model macBaseline
	if err := json.Unmarshal([]byte(honguoBaseline), &model); err != nil {
		t.Fatal(err)
	}
	if err := checkMac(root, model); err != nil {
		t.Fatal(err)
	}
	dir := filepath.Join(root, "root/System/Volumes/Preboot/Cryptexes/OS/System/Library/dyld")
	entries, err := os.ReadDir(dir)
	if err != nil {
		t.Fatal(err)
	}
	for _, entry := range entries {
		if cacheFileName.MatchString(entry.Name()) {
			if err := indexNativeMacCache(filepath.Join(dir, entry.Name())); err != nil {
				t.Fatal(err)
			}
		}
	}
}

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
	if err := prepareMac(f, dir, -1, 0, 0, 0, ""); !errors.Is(err, syscall.EINVAL) {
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
	if err := prepareMac(f, dir, -1, 0, 0, 0, ""); !errors.Is(err, syscall.EEXIST) {
		t.Fatalf("existing system returned %v", err)
	}
	if err := prepareMac(nil, dir, -1, 8192, 1, 120, ""); !errors.Is(err, syscall.EINVAL) {
		t.Fatalf("invalid display returned %v", err)
	}
	for _, ppi := range []uint32{0, 119, 1001} {
		if err := prepareMac(nil, dir, -1, 2560, 1682, ppi, ""); !errors.Is(err, syscall.EINVAL) {
			t.Fatalf("invalid PPI %d returned %v", ppi, err)
		}
	}
	if err := prepareMac(nil, dir, -1, 1280, 800, 120, ""); err == nil {
		t.Fatal("service refresh accepted an incomplete root")
	}
}

func TestMacInputCallbacks(t *testing.T) {
	if _, err := guestFiles.ReadFile("honguo-guest/.empty"); err == nil {
		t.Skip("no guest archive configured")
	}
	data, err := guestFiles.ReadFile("honguo-guest/usr/libexec/idroid-mac-input")
	if err != nil {
		t.Fatal(err)
	}
	image, err := macho.NewFile(bytes.NewReader(data))
	if err != nil {
		t.Fatal(err)
	}
	defer image.Close()
	if image.Type != macho.TypeExec || image.Cpu != macho.CpuArm64 || image.Section("__text") == nil {
		t.Fatal("expected a Darwin arm64 executable")
	}
	if image.Section("__cfstring") != nil {
		t.Fatal("input agent must construct strings through CoreFoundation on arm64")
	}
	code, err := image.Section("__text").Data()
	if err != nil {
		t.Fatal(err)
	}
	// Test the embedded binary, including the linker and asset replacement.
	// This checks the current SDK's arm64 bridge. Revisit when using a native
	// arm64e compiler, which can also sign address constants at load time.
	sites := 0
	for len(code) >= 4 {
		if image.ByteOrder.Uint32(code)&0xffffffe0 == 0xdac123e0 { // PACIZA Xd
			sites++
		}
		code = code[4:]
	}
	if sites < 3 {
		t.Fatalf("missing CoreFoundation callback registrations, found %d signed sites", sites)
	}
}

func TestHonguoGuestAssets(t *testing.T) {
	root := t.TempDir()
	const binary = "usr/libexec/idroid-mac-input"
	const resources = "System/Library/Extensions/fixture/Contents/_CodeSignature/CodeResources"
	files := fstest.MapFS{
		binary:    {Data: []byte("helper")},
		resources: {Data: []byte("resources")},
	}
	if err := syncGuestFiles(root, files); err != nil {
		t.Fatal(err)
	}
	for path, mode := range map[string]os.FileMode{binary: 0555, resources: 0444} {
		meta, err := os.Stat(filepath.Join(root, path))
		if err != nil || meta.Mode().Perm() != mode {
			t.Fatalf("%s: %v %v", path, meta, err)
		}
		if err := syncGuestFiles(root, files); err != nil {
			t.Fatal(err)
		}
		again, err := os.Stat(filepath.Join(root, path))
		if err != nil || !os.SameFile(meta, again) {
			t.Fatal("unchanged file replaced")
		}
	}
	files[binary].Data = []byte("update")
	if err := syncGuestFiles(root, files); err != nil {
		t.Fatal(err)
	}
	if got, err := os.ReadFile(filepath.Join(root, binary)); err != nil || !bytes.Equal(got, files[binary].Data) {
		t.Fatal("binary not refreshed")
	}
	other := t.TempDir()
	if err := putLink("/outside", filepath.Join(other, "usr")); err != nil {
		t.Fatal(err)
	}
	if err := syncGuestFiles(other, files); !errors.Is(err, syscall.ENOTDIR) {
		t.Fatalf("accepted a link in the destination path: %v", err)
	}
}

func TestHonguoDiagnostic(t *testing.T) {
	for _, test := range []struct {
		err  error
		want string
	}{
		{&url.Error{Op: "GET", URL: "private", Err: &net.DNSError{Name: "private"}}, "installer=dns errno=0"},
		{&url.Error{Op: "GET", URL: "private", Err: x509.UnknownAuthorityError{}}, "installer=tls-trust errno=0"},
		{&os.PathError{Op: "open", Path: "private", Err: syscall.EPERM}, "installer=filesystem-open errno=1"},
		{fmt.Errorf("system volume: %w", syscall.ENOSPC), "installer=system errno=28"},
		{&os.LinkError{Op: "symlink", Old: "/private", New: "private", Err: syscall.EACCES}, "installer=absolute-symlink errno=13"},
		{fmt.Errorf("set set-id owner xattr private: %w", syscall.EACCES), "installer=owner-xattr errno=13"},
		{errors.New("untrusted text"), "installer=firmware errno=0"},
	} {
		if got := installDiagnostic(test.err); got != test.want {
			t.Fatalf("got %q, want %q", got, test.want)
		}
	}
}

func TestGuestLaunchProgram(t *testing.T) {
	dir := t.TempDir()
	root := filepath.Join(dir, "root")
	base := filepath.Join(root, "Framework")
	program := filepath.Join(base, "Versions/A/Resources/Server")
	if err := os.MkdirAll(filepath.Dir(program), 0755); err != nil {
		t.Fatal(err)
	}
	for _, path := range []string{program, filepath.Join(dir, "outside")} {
		if err := os.WriteFile(path, []byte("fixture"), 0555); err != nil {
			t.Fatal(err)
		}
	}
	for name, target := range map[string]string{
		"Resources": "Versions/Current/Resources", "Versions/Current": "A",
		"start": "/Framework/Resources/Server", "cycle": "cycle", "escape": "../../outside",
	} {
		if err := putLink(target, filepath.Join(base, name)); err != nil {
			t.Fatal(err)
		}
	}
	for _, name := range []string{"Resources/Server", "start", "Resources/../Resources/Server"} {
		if !programExists(root, "/Framework/"+name) {
			t.Fatalf("missing program through %s", name)
		}
	}
	for _, name := range []string{"Resources", "Resources/Missing", "start/nested", "escape", "cycle"} {
		if programExists(root, "/Framework/"+name) {
			t.Fatalf("invalid program through %s", name)
		}
	}
}

func TestGuestLinks(t *testing.T) {
	dir := t.TempDir()
	p := filepath.Join(dir, "guest")
	for _, target := range []string{"../Volumes/Preboot/Cryptexes/OS", "/usr/share/zoneinfo/UTC", ".."} {
		if err := putLink(target, p); err != nil {
			t.Fatal(err)
		}
		if err := putLink("other", p); !os.IsExist(err) {
			t.Fatal("link replaced", err)
		}
		if info, err := os.Lstat(p); err != nil || info.Size() != 0 || !info.Mode().IsRegular() {
			t.Fatal("host link", err)
		}
		if info, err := linkStat(p); err != nil || info.Size() != int64(len(target)) || info.Mode()&os.ModeSymlink == 0 {
			t.Fatal("missing guest link", err)
		}
		if got, err := getLink(p); err != nil || got != target {
			t.Fatal("target", got, err)
		}
		if err := os.Remove(p); err != nil {
			t.Fatal(err)
		}
	}
	if err := os.WriteFile(p, nil, 0600); err != nil {
		t.Fatal(err)
	}
	if info, err := linkStat(p); err != nil || !info.Mode().IsRegular() {
		t.Fatal("empty file mistaken for link", err)
	}
	if _, err := getLink(p); !errors.Is(err, syscall.EINVAL) {
		t.Fatal("readlink empty regular", err)
	}
	if err := putLink("a\x00b", p); !errors.Is(err, syscall.EINVAL) {
		t.Fatal("embedded NUL", err)
	}
}

func TestSyncMacTimeZone(t *testing.T) {
	root := t.TempDir()
	for _, dir := range []string{"private/etc", "private/var/db/timezone", "usr/share/zoneinfo.default/Asia"} {
		if err := os.MkdirAll(filepath.Join(root, dir), 0755); err != nil {
			t.Fatal(err)
		}
	}
	zoneDB := filepath.Join(root, "private/var/db/timezone/zoneinfo")
	if err := putLink("/usr/share/zoneinfo.default", zoneDB); err != nil {
		t.Fatal(err)
	}
	if err := putLink("private/var", filepath.Join(root, "var")); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(root, "usr/share/zoneinfo.default/Asia/Shanghai"), []byte("zone"), 0644); err != nil {
		t.Fatal(err)
	}
	const target = "/var/db/timezone/zoneinfo/Asia/Shanghai"
	paths := []string{"private/etc/localtime", "private/var/db/timezone/localtime"}
	for _, name := range paths {
		if err := putLink("/usr/share/zoneinfo/UTC", filepath.Join(root, name)); err != nil {
			t.Fatal(err)
		}
	}
	for attempt := 0; attempt < 2; attempt++ {
		if err := syncMacTimeZone(root, "Asia/Shanghai"); err != nil {
			t.Fatal(err)
		}
	}
	if err := syncMacTimeZone(root, "Asia/Absent"); !os.IsNotExist(err) {
		t.Fatal("missing zone", err)
	}
	if err := syncMacTimeZone(root, "../outside"); !errors.Is(err, syscall.EINVAL) {
		t.Fatal("invalid zone", err)
	}
	for _, name := range paths {
		if link, err := getLink(filepath.Join(root, name)); err != nil || link != target {
			t.Fatalf("%s = %q (%v), want %s", name, link, err, target)
		}
	}
	if !programExists(root, "/private/etc/localtime") {
		t.Fatal("configured localtime does not resolve to timezone data")
	}
}

func TestHonguoAppsBrowser(t *testing.T) {
	dir := t.TempDir()
	version := macLaunchdPruneVersion
	if err := os.WriteFile(filepath.Join(dir, "test_apps_browser"), nil, 0600); err != nil {
		t.Fatal(err)
	}
	err := withAppsBrowser(dir, func() error {
		if macDisabledAgents["com.apple.corespotlightd"] || macDisabledAgents["com.apple.corespotlightservice"] ||
			!macDisabledDaemons["com.apple.metadata.mds"] || macLaunchdPruneVersion == version {
			t.Fatal("unexpected Apps service rules")
		}
		return syscall.EIO
	})
	if err != syscall.EIO || !macDisabledAgents["com.apple.corespotlightd"] || macLaunchdPruneVersion != version {
		t.Fatal("Apps service rules leaked")
	}
}

func TestHonguoServiceProfileRoundTrip(t *testing.T) {
	root := t.TempDir()
	for _, dir := range []string{
		"System/Library/xpc", "System/Library/LaunchDaemons", "System/Library/LaunchAgents",
		"System/Volumes/Preboot/Cryptexes/App/System/Library/LaunchAgents", "usr/libexec",
	} {
		if err := os.MkdirAll(filepath.Join(root, dir), 0755); err != nil {
			t.Fatal(err)
		}
	}
	if err := os.WriteFile(filepath.Join(root, "usr/libexec/job"), nil, 0755); err != nil {
		t.Fatal(err)
	}
	jobs := map[string]any{}
	selected := map[string]bool{}
	registry := map[string]bool{
		"com.apple.coreservices.sharedfilelistd": true, "com.apple.Spotlight": true,
		"com.apple.WindowServer": false, "com.apple.securityd": false, "com.apple.Finder": true,
		"com.apple.tccd": true, "com.apple.imklaunchagent": true,
		"com.apple.TextInputMenuAgent": true, "com.apple.replayd": true, "com.apple.dasd": false,
		"com.apple.universalaccessd": true, "com.apple.accountsd": true, "com.apple.FileProvider": true,
		"com.apple.applespell": true, "com.apple.TextInputSwitcher": true, "com.apple.keyboardservicesd": true,
		"com.apple.audio.coreaudiod": false, "com.apple.audio.AudioComponentRegistrar": true,
		"com.apple.audiomxd": false, "com.apple.audio.systemsoundserverd": false,
		"com.apple.nearbyd": false, "com.apple.BTServer.cloudpairing": true,
		"com.apple.milod": true, "com.apple.inputanalyticsd": true,
	}
	omitted := map[string]bool{
		"com.apple.usbaudiod": false, "com.apple.chronod": true, "com.apple.usernoted": true,
		"com.apple.usernotificationsd": true, "com.apple.liveactivitiesd": true, "com.apple.calaccessd": true,
		"com.apple.donotdisturbd": true, "com.apple.replicatord": true, "com.apple.duetexpertd": true,
		"com.apple.appstored": false, "com.apple.appstoreagent": true, "com.apple.AssetCache.builtin": false,
		"com.apple.triald.system": false, "com.apple.triald": true,
	}
	for _, label := range []string{
		"com.apple.Safari.History", "com.apple.SafariLaunchAgent",
		"com.apple.SafariBookmarksSyncAgent",
	} {
		path := "/System/Volumes/Preboot/Cryptexes/App/System/Library/LaunchAgents/" + label + ".plist"
		job := map[string]any{"Label": label, "Program": "/usr/libexec/job", "RunAtLoad": true}
		b, err := plist.Marshal(job, plist.XMLFormat)
		if err != nil {
			t.Fatal(err)
		}
		if err = os.WriteFile(filepath.Join(root, path), b, 0444); err != nil {
			t.Fatal(err)
		}
	}
	for _, label := range []string{
		"com.apple.replayd", "com.apple.universalaccessd", "com.apple.accountsd",
		"com.apple.TextInputSwitcher", "com.apple.audio.AudioComponentRegistrar",
		"com.apple.nearbyd", "com.apple.inputanalyticsd",
	} {
		omitted[label] = registry[label]
	}
	for label, agent := range omitted {
		registry[label] = agent
	}
	for label, agent := range registry {
		dir := "LaunchDaemons"
		if agent {
			dir = "LaunchAgents"
		}
		base := label
		if label == "com.apple.BTServer.cloudpairing" {
			base = "com.apple.cloudpaird"
		}
		path := "/System/Library/" + dir + "/" + base + ".plist"
		job := map[string]any{"Label": label, "Program": "/usr/libexec/job", "RunAtLoad": true}
		jobs[path] = job
		_, selected[path] = omitted[label]
		b, err := plist.Marshal(job, plist.XMLFormat)
		if err != nil {
			t.Fatal(err)
		}
		if err = os.WriteFile(filepath.Join(root, path), b, 0444); err != nil {
			t.Fatal(err)
		}
	}
	raw, err := plist.Marshal(map[string]any{"LaunchDaemons": jobs}, plist.BinaryFormat)
	if err != nil {
		t.Fatal(err)
	}
	cache := filepath.Join(root, "System/Library/xpc/launchd.plist")
	if err = os.WriteFile(cache, raw, 0444); err != nil {
		t.Fatal(err)
	}
	version := macLaunchdPruneVersion
	if err := withServiceProfile(true, func() error { return syscall.EIO }); err != syscall.EIO ||
		macLaunchdPruneVersion != version || macDisabledDaemons["com.apple.usbaudiod"] {
		t.Fatal("service rules leaked after error")
	}
	for _, lean := range []bool{false, true, true, false} {
		if err := withServiceProfile(lean, func() error { return refreshMacLaunchd(root) }); err != nil {
			t.Fatal(err)
		}
		if b, err := os.ReadFile(cache + ".orig"); err != nil || !bytes.Equal(raw, b) {
			t.Fatal("changed original job cache")
		}
		got, err := os.ReadFile(cache)
		if err != nil {
			t.Fatal(err)
		}
		var doc map[string]any
		if _, err = plist.Unmarshal(got, &doc); err != nil {
			t.Fatal(err)
		}
		active := doc["LaunchDaemons"].(map[string]any)
		for path, cut := range selected {
			_, err := os.Stat(filepath.Join(root, path))
			missing := lean && cut
			if (err != nil && !os.IsNotExist(err)) || os.IsNotExist(err) != missing || (active[path] == nil) != missing {
				t.Fatalf("profile lean=%t job=%s cache=%t file err=%v", lean, path, active[path] != nil, err)
			}
		}
		syncCryptexSafariAgents(root, lean)
		cryptexDir := filepath.Join(root, "System/Volumes/Preboot/Cryptexes/App/System/Library/LaunchAgents")
		for _, label := range []string{"com.apple.Safari.History", "com.apple.SafariLaunchAgent", "com.apple.SafariBookmarksSyncAgent"} {
			_, err := os.Stat(filepath.Join(cryptexDir, label+".plist"))
			wantMissing := lean
			if (err != nil && !os.IsNotExist(err)) || os.IsNotExist(err) != wantMissing {
				t.Fatalf("cryptex lean=%t job=%s err=%v", lean, label, err)
			}
		}
	}
}

func TestRepairMacDockTiles(t *testing.T) {
	root := t.TempDir()
	prefs := filepath.Join(root, "Users/darwin/Library/Preferences")
	path := filepath.Join(prefs, "com.apple.dock.plist")
	if err := os.MkdirAll(prefs, 0700); err != nil {
		t.Fatal(err)
	}
	tile := func(guid int, label, bundle string, location string) map[string]any {
		return map[string]any{
			"GUID": guid, "tile-type": "file-tile",
			"tile-data": map[string]any{
				"file-label": label, "bundle-identifier": bundle, "file-type": 41,
				"file-data": map[string]any{"_CFURLStringType": 15, "_CFURLString": location},
				"book":      []byte("old"), "file-mod-date": 123, "parent-mod-date": 456, "unrelated": true,
			},
		}
	}
	tiles := []any{
		tile(1005, "Activity Monitor", "com.apple.ActivityMonitor", "file:///"),
		tile(9999, "TextEdit", "com.apple.TextEdit", "file:///"),
		tile(1003, "TextEdit", "com.apple.TextEdit", "file:///"),
		tile(1003, "TextEdit", "com.apple.TextEdit", "file:///Applications/Other.app"),
		tile(1003, "TextEdit", "other.bundle", "file:///"),
		tile(1003, "My Editor", "com.apple.TextEdit", "file:///"),
		tile(1004, "Calculator", "com.apple.calculator", "file:///"),
	}
	original, err := plist.Marshal(map[string]any{"persistent-apps": tiles, "mod-count": 7, "tilesize": 59}, plist.BinaryFormat)
	if err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(path, original, 0600); err != nil {
		t.Fatal(err)
	}
	read := func() []byte {
		data, err := os.ReadFile(path)
		if err != nil {
			t.Fatal(err)
		}
		return data
	}
	repair := func() {
		t.Helper()
		if err := repairDockTiles(root); err != nil {
			t.Fatal(err)
		}
	}
	repair()
	if !bytes.Equal(original, read()) {
		t.Fatal("tile without its target app was changed")
	}
	for _, target := range []string{"TextEdit", "Utilities/Activity Monitor"} {
		dir := filepath.Join(root, "System/Applications", target+".app/Contents")
		if err := os.MkdirAll(dir, 0755); err != nil {
			t.Fatal(err)
		}
		if err := os.WriteFile(filepath.Join(dir, "Info.plist"), []byte("info"), 0444); err != nil {
			t.Fatal(err)
		}
	}
	repair()
	fixed := read()
	var doc map[string]any
	if _, err := plist.Unmarshal(fixed, &doc); err != nil {
		t.Fatal(err)
	}
	out := doc["persistent-apps"].([]any)
	mod, _ := plistInt(doc["mod-count"])
	size, _ := plistInt(doc["tilesize"])
	if len(out) != len(tiles) || mod != 8 || size != 59 {
		t.Fatal("user preferences changed", mod, size, len(out))
	}
	for i, item := range out {
		td := item.(map[string]any)["tile-data"].(map[string]any)
		location := td["file-data"].(map[string]any)["_CFURLString"]
		wanted := "file:///"
		switch i {
		case 0:
			wanted = "file:///System/Applications/Utilities/Activity%20Monitor.app"
		case 2:
			wanted = "file:///System/Applications/TextEdit.app"
		case 3:
			wanted = "file:///Applications/Other.app"
		}
		if location != wanted || td["unrelated"] != true {
			t.Fatalf("tile %d: %v", i, td)
		}
		for _, key := range []string{"book", "file-mod-date", "parent-mod-date"} {
			if _, ok := td[key]; ok == (i == 0 || i == 2) {
				t.Fatalf("tile %d: %s", i, key)
			}
		}
	}
	repair()
	if !bytes.Equal(fixed, read()) {
		t.Fatal("repeat repair was not a no-op")
	}
	if err := os.WriteFile(path, []byte("invalid"), 0600); err != nil {
		t.Fatal(err)
	}
	repair()
	if string(read()) != "invalid" {
		t.Fatal("corrupt preferences overwritten")
	}
	other := t.TempDir()
	external := filepath.Join(other, filepath.Base(path))
	if err := os.WriteFile(external, original, 0600); err != nil {
		t.Fatal(err)
	}
	if err := os.Rename(prefs, prefs+".saved"); err != nil {
		t.Fatal(err)
	}
	if err := os.Symlink(other, prefs); err != nil {
		t.Fatal(err)
	}
	repair()
	if !bytes.Equal(original, read()) {
		t.Fatal("followed redirected preferences directory")
	}
}
