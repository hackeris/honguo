// SPDX-License-Identifier: GPL-3.0-or-later
package main

import (
	"maps"
	"strings"
)

// Only the guest's launchd jobs are affected. Keep the original jobs in
// fwprep's .orig files so changing the option never requires a new IPSW.
var leanDaemons = []string{
	"com.apple.audio.coreaudiod",
	"com.apple.audio.AudioComponentRegistrar",
	"com.apple.audio.systemsoundserverd",
	"com.apple.audio.isolated.historicalaudiod",
	"com.apple.audio.isolated.micactivityd",
	"com.apple.audiomxd",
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
}

var leanAgents = []string{
	"com.apple.audio.AudioComponentRegistrar",
	"com.apple.bluetoothaudiod",
	"com.apple.mediaremoteagent",
	"com.apple.wifi.WiFiAgent",
	"com.apple.CoreLocationAgent",
	"com.apple.chronod",
	"com.apple.photoanalysisd",
	"com.apple.notificationcenterui.agent",
	"com.apple.Spotlight",
	"com.apple.spotlightknowledged",
	"com.apple.linkd",
	"com.apple.cloudphotod",
	"com.apple.contactsd",
	"com.apple.contacts.donation-agent",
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
	macLaunchdPruneVersion = strings.TrimSuffix(version, "\n") + "+honguo-lean-3\n"
	return refresh()
}
