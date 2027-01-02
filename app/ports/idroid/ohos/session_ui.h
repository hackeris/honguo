// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <string_view>

namespace honguo {

// macOS ships its GUI apps in two directories. Apply this only to the
// bundle's main executable, not its helpers or nested XPC services.
constexpr bool systemApplication(std::string_view path)
{
    constexpr std::string_view root = "/System/Applications/";
    constexpr std::string_view utilities = "Utilities/";
    constexpr std::string_view suffix = ".app/Contents/MacOS/";
    if (!path.starts_with(root)) return false;
    path.remove_prefix(root.size());
    if (path.starts_with(utilities)) path.remove_prefix(utilities.size());
    const auto end = path.find(suffix);
    if (end == std::string_view::npos || end == 0 || path.find('/') < end) return false;
    return path.substr(end + suffix.size()) == path.substr(0, end);
}

constexpr std::string_view diskImageMounter =
    "/System/Library/CoreServices/DiskImageMounter.app/Contents/MacOS/DiskImageMounter";

// After a successful attach, iDroid replaces the mounter itself with a
// short script. Losing bash between attaching and notifyutil leaves Finder
// unaware of a live volume. Carry priority only through that exact chain.
constexpr bool volumeNotice(bool inherited, std::string_view previous, std::string_view next)
{
    if (!inherited) return previous == diskImageMounter && next == "/bin/sh";
    return next == "/bin/bash" || next == "/usr/bin/notifyutil" ||
           next == "/bin/sleep" || next == "/usr/bin/open";
}

// The macOS login session spans several processes. Give its UI and
// synchronous system-volume queries the same host priority as loginwindow
// and WindowServer. Otherwise the host can kill the agent or its XPC
// peer during initialization and leave the login field unresponsive.
// Match complete paths so a user app with the same name is unaffected.
constexpr bool sessionUi(std::string_view executable)
{
    if (systemApplication(executable)) return true;
    constexpr std::string_view paths[] = {
        // The Aqua agent is part of the active session's input path. If it
        // is reclaimed, direct taps cannot query the menu or switch layouts.
        "/usr/libexec/idroid-mac-input",
        // Upstream protects containermanagerd. macOS also launches this
        // separate system service. Losing it on the Pad coincided with
        // RunningBoard container requests blocking WindowServer input.
        "/usr/libexec/containermanagerd_system",
        // On the Pad, certificate verification intermittently failed
        // when this on-demand helper died during a TLS handshake.
        // Keep the same priority as trustd for the helper's lifetime.
        "/System/Library/PrivateFrameworks/TrustEvaluationAgent.framework/Versions/A/"
        "Resources/trustevaluationagent",
        // On macOS the driver helper, not coreaudiod, holds /dev/idroid-audio.
        // Reclaiming it drops the speaker mid-stream or fails AudioQueueStart.
        // Keep just this system helper at coreaudiod's active priority.
        "/System/Library/Frameworks/CoreAudio.framework/Versions/A/XPCServices/"
        "com.apple.audio.Core-Audio-Driver-Service.helper.xpc/Contents/MacOS/"
        "com.apple.audio.Core-Audio-Driver-Service.helper",
        // AudioToolbox's synchronous XPC lookup is also on the play path.
        // Losing the registry caused afplay to retry at 10 s intervals.
        "/System/Library/Frameworks/AudioToolbox.framework/AudioComponentRegistrar",
        "/System/Library/Frameworks/Security.framework/Versions/A/MachServices/"
        "SecurityAgent.bundle/Contents/MacOS/SecurityAgent",
        "/System/Library/Frameworks/Security.framework/Versions/A/MachServices/"
        "authorizationhost.bundle/Contents/MacOS/authorizationhost",
        "/System/Library/Frameworks/Security.framework/Versions/A/XPCServices/authd.xpc/Contents/MacOS/authd",
        "/usr/libexec/storagekitd",
        "/usr/libexec/fskitd",
        "/usr/libexec/syspolicyd",
        // LaunchServices, Finder and the menu bar synchronously wait
        // for these services before presenting the first window.
        // On the Pad, losing the shared launch UI during an open request
        // led to retries roughly ten seconds apart even for Calculator.
        "/System/Library/CoreServices/CoreServicesUIAgent.app/Contents/MacOS/CoreServicesUIAgent",
        // The system UI host can be needed by multiple active apps.
        // Keep it with the desktop while active, not when suspended.
        "/System/Library/CoreServices/UIKitSystem.app/Contents/MacOS/UIKitSystem",
        // System Settings renders these panes in separate UI extensions.
        // Reclaiming one during startup leaves an empty pane in the main app.
        "/System/Library/ExtensionKit/Extensions/GeneralSettings.appex/Contents/MacOS/GeneralSettings",
        "/System/Library/ExtensionKit/Extensions/Appearance.appex/Contents/MacOS/Appearance",
        "/System/Library/ExtensionKit/Extensions/DisplaysExt.appex/Contents/MacOS/DisplaysExt",
        // ImageIO waits for this decoder while Settings draws its previews.
        // A dead decoder leaves the previous pane attached while XPC retries.
        "/System/Library/Frameworks/VideoToolbox.framework/Versions/A/XPCServices/"
        "VTDecoderXPCService.xpc/Contents/MacOS/VTDecoderXPCService",
        "/usr/libexec/secd",
        "/System/Library/CoreServices/talagentd",
        "/System/Library/CoreServices/sharedfilelistd",
        "/System/Library/CoreServices/appleeventsd",
        "/System/Library/Frameworks/InputMethodKit.framework/Versions/A/Resources/imklaunchagent",
        "/System/Library/PrivateFrameworks/ViewBridge.framework/Versions/A/"
        "XPCServices/ViewBridgeAuxiliary.xpc/Contents/MacOS/ViewBridgeAuxiliary",
        "/System/Library/Frameworks/AppKit.framework/Versions/C/XPCServices/"
        "com.apple.appkit.xpc.openAndSavePanelService.xpc/Contents/MacOS/com.apple.appkit.xpc.openAndSavePanelService",
        "/usr/sbin/filecoordinationd",
        // Even automatic document saves can wait for print settings.
        // Losing printtool before it answers blocks TextEdit's main queue.
        "/System/Library/Frameworks/ApplicationServices.framework/Versions/A/"
        "Frameworks/PrintCore.framework/Versions/A/printtool",
        "/usr/libexec/wallpaperexportd",
        "/System/Library/ExtensionKit/Extensions/WallpaperImageExtension.appex/Contents/MacOS/WallpaperImageExtension",
        "/System/Library/Frameworks/ApplicationServices.framework/Versions/A/"
        "Frameworks/ATS.framework/Versions/A/Support/fontd",
        "/System/Library/Frameworks/ApplicationServices.framework/Versions/A/"
        "Frameworks/ATS.framework/Versions/A/Support/fontworker",
        // Finder starts this short-lived foreground helper when opening a
        // disk image. Losing it before the open leaves no attach request.
        diskImageMounter,
        // Finder hands drag-to-install and other interactive copies to this
        // on-demand helper. On the Pad, losing it after mkdir left an empty
        // .app and Finder error -8003. Match its system path only. Other
        // copies made by this same helper also get the session's priority.
        "/System/Library/PrivateFrameworks/DesktopServicesPriv.framework/Versions/A/"
        "Resources/DesktopServicesHelper",
        "/System/Library/CoreServices/ControlCenter.app/Contents/MacOS/ControlCenter",
        // This system UI process stays in the active desktop session. The
        // generic daemon score caused repeated host SIGKILLs on the Pad.
        "/System/Library/CoreServices/NotificationCenter.app/Contents/MacOS/NotificationCenter",
        "/System/Library/CoreServices/WallpaperAgent.app/Contents/MacOS/WallpaperAgent",
        "/System/Library/CoreServices/PreloginSystemBannerRenderer.app/Contents/MacOS/PreloginSystemBannerRenderer",
        "/System/Library/CoreServices/MenuBarAgent.app/Contents/MacOS/MenuBarAgent",
        "/System/Library/CoreServices/Finder.app/Contents/MacOS/Finder",
        "/System/Library/CoreServices/Dock.app/Contents/MacOS/Dock",
        "/System/Library/CoreServices/WindowManager.app/Contents/MacOS/WindowManager",
        "/System/Library/CoreServices/SystemUIServer.app/Contents/MacOS/SystemUIServer",
    };
    for (auto path : paths)
        if (executable == path) return true;
    return false;
}

} // namespace honguo
