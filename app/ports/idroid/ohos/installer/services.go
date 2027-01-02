// SPDX-License-Identifier: GPL-3.0-or-later
package main

import (
	"maps"
	"os"
	"path/filepath"
	"strings"
)

// Only the guest's launchd jobs are affected. Keep the original jobs in
// fwprep's .orig files so changing the option never requires a new IPSW.
// Keep coreaudiod, the component registry and the normal sound output
// path. The Mac's iDroidAudio driver owns the local speaker endpoint.
var leanDaemons = []string{
	"com.apple.audio.isolated.historicalaudiod",
	"com.apple.audio.isolated.micactivityd",
	"com.apple.audioanalyticsd",
	"com.apple.usbaudiod",
	"com.apple.mediaremoted",
	"com.apple.airportd",
	"com.apple.locationd",
	"com.apple.perfpowermetricd",
	"com.apple.powerdatad",
	"com.apple.usbctelemetryd",
	// Offline testing only. Restore standard jobs before installing
	// software, using Settings or testing downloads.
	"com.apple.mobile.softwareupdated",
	"com.apple.softwareupdated",
	"com.apple.bootinstalld",
	"com.apple.suhelperd",
	"com.apple.mobileassetd",
	"com.apple.contextstored",
	// The offline profile leaves App Store downloads, Apple content caching,
	// and trial asset maintenance to the standard profile.
	"com.apple.appstored",
	"com.apple.AssetCache.builtin",
	"com.apple.triald.system",
	"com.apple.dasd-OSX",
	"com.apple.nearbyd",
	"com.apple.systemstatusd",
	"com.apple.backgroundtaskmanagementd",
	"com.apple.deleted_helper",
	"com.apple.filesystems.fskitd",
	"com.apple.fskit.fskit_helper",
	"com.apple.rtcreportingd",
	"com.apple.FileCoordination",
	"com.apple.storagekitd",
	"com.apple.Safari.History",
	"com.apple.Safari.PasswordBreachAgent",
	"com.apple.Safari.SafeBrowsing.Service",
	"com.apple.SafariBookmarksSyncAgent",
	"com.apple.SafariHistoryServiceAgent",
	"com.apple.SafariLaunchAgent",
	"com.apple.SafariNotificationAgent",
	"com.apple.guidedbrowsingd",
	"com.apple.webinspectord",
	"com.apple.webkit.webpushd",
	"com.apple.passd",
}

var leanAgents = []string{
	"com.apple.bluetoothaudiod",
	"com.apple.mediaremoteagent",
	"com.apple.wifi.WiFiAgent",
	"com.apple.CoreLocationAgent",
	"com.apple.chronod",
	"com.apple.photoanalysisd",
	"com.apple.notificationcenterui.agent",
	// Keep Spotlight for Apps and sharedfilelistd for Finder favorites.
	// Neither label may be pruned from the launchd cache or job directories.
	"com.apple.spotlightknowledged",
	"com.apple.linkd",
	"com.apple.cloudphotod",
	"com.apple.contactsd",
	"com.apple.contacts.donation-agent",
	"com.apple.appstoreagent",
	"com.apple.triald",
	// The optional offline profile already omits Notification Center
	// and WidgetKit. Also omit their notification, Focus, live-activity
	// and cross-device status agents. Calendar and app predictions are
	// unavailable here. Restore standard jobs to test these features.
	"com.apple.usernoted",
	"com.apple.usernotificationsd",
	"com.apple.donotdisturbd",
	"com.apple.liveactivitiesd",
	"com.apple.replicatord",
	"com.apple.calaccessd",
	"com.apple.duetexpertd",
	"com.apple.FollowUpUI",
	"com.apple.Safari.History",
	"com.apple.Safari.PasswordBreachAgent",
	"com.apple.Safari.SafeBrowsing.Service",
	"com.apple.SafariBookmarksSyncAgent",
	"com.apple.SafariHistoryServiceAgent",
	"com.apple.SafariLaunchAgent",
	"com.apple.SafariNotificationAgent",
	"com.apple.accountsd",
	"com.apple.amsaccountsd",
	"com.apple.backgroundtaskmanagement.agent",
	"com.apple.followupd",
	"com.apple.inputanalyticsd",
	"com.apple.mobiletimerd",
	"com.apple.quicklook.ThumbnailsAgent",
	"com.apple.replayd",
	"com.apple.siriactionsd",
	"com.apple.swcd",
	"com.apple.webprivacyd",
	"com.apple.accessibility.heard",
	"com.apple.cdpd",
	"com.apple.fskit.fskit_agent",
	"com.apple.networkserviceproxy-osx",
	"com.apple.uikitsystemapp",
	"com.apple.universalaccessd",
	"com.apple.universalaccesscontrol",
	"com.apple.AccessibilityVisualsAgent",
	"com.apple.accessibility.AXVisualSupportAgent",
	"com.apple.accessibility.LiveTranscriptionAgent",
	"com.apple.accessibility.MotionTrackingAgent",
	"com.apple.accessibility.dfrhud",
	"com.apple.passd",
	"com.apple.TextInputSwitcher",
	"com.apple.audio.AudioComponentRegistrar",
	"com.apple.guidedbrowsingd",
	"com.apple.webinspectord",
	"com.apple.webkit.webpushd",
}

// A/B the Apps browser's on-demand services independently of bulk indexing.
// A distinct stamp restores the stock rules when the private marker goes away.
func withAppsBrowser(dir string, refresh func() error) error {
	if _, err := os.Stat(filepath.Join(dir, "test_apps_browser")); err != nil {
		return refresh()
	}
	agents, version := macDisabledAgents, macLaunchdPruneVersion
	defer func() { macDisabledAgents, macLaunchdPruneVersion = agents, version }()
	macDisabledAgents = maps.Clone(agents)
	delete(macDisabledAgents, "com.apple.corespotlightd")
	delete(macDisabledAgents, "com.apple.corespotlightservice")
	macLaunchdPruneVersion = strings.TrimSuffix(version, "\n") + "+apps-test1\n"
	return refresh()
}

// Each refresh owns a dedicated child and holds the installation lock.
// Scope fwprep's mutable rules to this call, including on an error. A
// different stamp makes fwprep regenerate both the cache and the job
// directories, with its normal invalidation and crash recovery protocol.
func withServiceProfile(lean bool, refresh func() error) error {
	if !lean {
		return refresh()
	}
	daemons, agents, version := macDisabledDaemons, macDisabledAgents, macLaunchdPruneVersion
	defer func() {
		macDisabledDaemons, macDisabledAgents, macLaunchdPruneVersion = daemons, agents, version
	}()
	macDisabledDaemons, macDisabledAgents = maps.Clone(daemons), maps.Clone(agents)
	for _, label := range leanDaemons {
		macDisabledDaemons[label] = true
	}
	for _, label := range leanAgents {
		macDisabledAgents[label] = true
	}
	macLaunchdPruneVersion = strings.TrimSuffix(version, "\n") + "+honguo-lean-10\n"
	return refresh()
}

var leanCryptexAgents = []string{
	"com.apple.Safari.History.plist",
	"com.apple.Safari.PasswordBreachAgent.plist",
	"com.apple.SafariBookmarksSyncAgent.plist",
	"com.apple.SafariHistoryServiceAgent.plist",
	"com.apple.SafariLaunchAgent.plist",
	"com.apple.SafariNotificationAgent.plist",
	"com.apple.guidedbrowsingd.plist",
	"com.apple.webinspectord.plist",
	"com.apple.webkit.webpushd.plist",
}

// Launchd scans the App Cryptex LaunchAgents directory directly in addition to
// the pruned root launchd.plist cache. Toggle the non-essential Safari helper
// plists reversibly so lean mode keeps Safari's PageTables footprint small.
func syncCryptexSafariAgents(root string, lean bool) {
	dir := filepath.Join(root, "System", "Volumes", "Preboot", "Cryptexes", "App", "System", "Library", "LaunchAgents")
	for _, name := range leanCryptexAgents {
		active := filepath.Join(dir, name)
		disabled := active + ".honguo-disabled"
		if lean {
			_ = os.Rename(active, disabled)
		} else {
			_ = os.Rename(disabled, active)
		}
	}
}
