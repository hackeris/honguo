// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <string_view>

namespace honguo {

// The macOS login session spans several processes. Give its UI and
// synchronous system-volume queries the same host priority as loginwindow
// and WindowServer. Otherwise the host can kill the agent or its XPC
// peer during initialization and leave the login field unresponsive.
// Match complete paths so a user app with the same name is unaffected.
constexpr bool sessionUi(std::string_view executable)
{
    constexpr std::string_view paths[] = {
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
        "/usr/libexec/wallpaperexportd",
        "/System/Library/ExtensionKit/Extensions/WallpaperImageExtension.appex/Contents/MacOS/WallpaperImageExtension",
        "/System/Library/Frameworks/ApplicationServices.framework/Versions/A/"
        "Frameworks/ATS.framework/Versions/A/Support/fontd",
        "/System/Library/Frameworks/ApplicationServices.framework/Versions/A/"
        "Frameworks/ATS.framework/Versions/A/Support/fontworker",
        "/System/Library/CoreServices/ControlCenter.app/Contents/MacOS/ControlCenter",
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
