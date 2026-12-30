// SPDX-License-Identifier: GPL-3.0-or-later
package main

import (
	"math"
	"net/url"
	"os"
	"path/filepath"

	"github.com/blacktop/go-plist"
)

// The Pad can persist an unusable bookmark whose URL is the volume root
// even though the system app is still installed. Full bookmark resolution
// depends on stable file IDs. Until then, repair only this exact failure in
// fwprep's initial tiles. Never rebuild the list or add a removed app.
//
// Review against dockApps in tools/fwprep/macos.go when rebasing.
var dockDefaults = map[int]struct{ label, bundle, location string }{
	1000: {"Apps", "com.apple.apps.launcher", "file:///System/Applications/Apps.app"},
	1001: {"Safari", "com.apple.Safari", macSafariAppURL},
	1002: {"Terminal", "com.apple.Terminal", "file:///System/Applications/Utilities/Terminal.app"},
	1003: {"TextEdit", "com.apple.TextEdit", "file:///System/Applications/TextEdit.app"},
	1004: {"Calculator", "com.apple.calculator", "file:///System/Applications/Calculator.app"},
	1005: {"Activity Monitor", "com.apple.ActivityMonitor", "file:///System/Applications/Utilities/Activity%20Monitor.app"},
	1006: {"System Settings", "com.apple.systempreferences", "file:///System/Applications/System%20Settings.app"},
}

func restoreDockURL(root string, raw any) bool {
	tile, _ := raw.(map[string]any)
	guid, _ := plistInt(tile["GUID"])
	app, known := dockDefaults[guid]
	if !known || tile["tile-type"] != "file-tile" {
		return false
	}
	data, _ := tile["tile-data"].(map[string]any)
	file, _ := data["file-data"].(map[string]any)
	kind, _ := plistInt(file["_CFURLStringType"])
	if kind != 15 || file["_CFURLString"] != "file:///" ||
		data["file-label"] != app.label || data["bundle-identifier"] != app.bundle {
		return false
	}
	target, err := url.Parse(app.location)
	if err != nil || !programExists(root, target.Path+"/Contents/Info.plist") {
		return false
	}
	file["_CFURLString"] = app.location
	data["file-type"] = 41
	// Let Dock create a new bookmark as in fwprep's Safari migration.
	delete(data, "book")
	delete(data, "file-mod-date")
	delete(data, "parent-mod-date")
	return true
}

// Run before launchd under the installation lock. Ignore unknown or
// oversized preferences. A damaged preference must not prevent a login.
func repairDockTiles(root string) error {
	dir := root
	for _, part := range []string{"Users", "darwin", "Library", "Preferences"} {
		dir = filepath.Join(dir, part)
		if st, err := os.Lstat(dir); err != nil || !st.IsDir() {
			return nil
		}
	}
	name := filepath.Join(dir, "com.apple.dock.plist")
	st, err := os.Lstat(name)
	if err != nil || !st.Mode().IsRegular() || st.Size() <= 0 || st.Size() > 4<<20 {
		return nil
	}
	content, err := os.ReadFile(name)
	if err != nil {
		return err
	}
	var prefs map[string]any
	if _, err = plist.Unmarshal(content, &prefs); err != nil {
		return nil
	}
	count, ok := plistInt(prefs["mod-count"])
	if !ok || count < 0 || count == math.MaxInt {
		return nil
	}
	changed := false
	tiles, _ := prefs["persistent-apps"].([]any)
	for _, tile := range tiles {
		if restoreDockURL(root, tile) {
			changed = true
		}
	}
	if !changed {
		return nil
	}
	prefs["mod-count"] = count + 1
	out, err := plist.Marshal(prefs, plist.BinaryFormat)
	if err != nil {
		return err
	}
	return writeFileAtomicMode(name, out, 0600)
}
