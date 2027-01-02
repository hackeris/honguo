// SPDX-License-Identifier: GPL-3.0-or-later
#include "pressure.h"
#include "ohos/session_ui.h"
#include <cassert>
#include <cstdio>

using namespace honguo::pressure;

static_assert(honguo::sessionUi("/System/Library/Frameworks/Security.framework/Versions/A/MachServices/"
                                 "SecurityAgent.bundle/Contents/MacOS/SecurityAgent"));
static_assert(honguo::sessionUi("/System/Library/CoreServices/Dock.app/Contents/MacOS/Dock"));
static_assert(honguo::sessionUi("/System/Library/CoreServices/NotificationCenter.app/Contents/MacOS/"
                                "NotificationCenter"));
static_assert(!honguo::sessionUi("/Applications/NotificationCenter.app/Contents/MacOS/NotificationCenter"));
static_assert(honguo::sessionUi("/System/Library/CoreServices/DiskImageMounter.app/Contents/MacOS/DiskImageMounter"));
static_assert(honguo::sessionUi("/System/Library/PrivateFrameworks/DesktopServicesPriv.framework/Versions/A/"
                                 "Resources/DesktopServicesHelper"));
static_assert(!honguo::sessionUi("/Users/darwin/Downloads/DesktopServicesHelper"));
static_assert(!honguo::sessionUi("/System/Library/PrivateFrameworks/DesktopServicesPriv.framework/Versions/A/"
                                  "Resources/DesktopServicesHelperExtra"));
static_assert(honguo::volumeNotice(false, honguo::diskImageMounter, "/bin/sh"));
static_assert(!honguo::volumeNotice(false, "/usr/bin/hdiutil", "/bin/sh"));
static_assert(honguo::volumeNotice(true, "/bin/sh", "/bin/bash"));
static_assert(honguo::volumeNotice(true, "/bin/bash", "/usr/bin/notifyutil"));
static_assert(honguo::volumeNotice(true, "/bin/bash", "/bin/sleep"));
static_assert(honguo::volumeNotice(true, "/bin/bash", "/usr/bin/open"));
static_assert(!honguo::volumeNotice(true, "/bin/bash", "/Users/darwin/open"));
static_assert(!honguo::volumeNotice(false, "/bin/sh", "/bin/bash"));
static_assert(honguo::sessionUi("/usr/libexec/containermanagerd_system"));
static_assert(!honguo::sessionUi("/usr/libexec/containermanagerd_system_helper"));
static_assert(!honguo::sessionUi("/Users/darwin/Downloads/containermanagerd_system"));
static_assert(honguo::sessionUi("/System/Library/PrivateFrameworks/TrustEvaluationAgent.framework/Versions/A/"
                                 "Resources/trustevaluationagent"));
static_assert(!honguo::sessionUi("/Applications/trustevaluationagent"));
static_assert(!honguo::sessionUi("/bin/bash"));
static_assert(!honguo::sessionUi("/Users/darwin/DiskImageMounter.app/Contents/MacOS/DiskImageMounter"));
static_assert(honguo::sessionUi("/System/Library/CoreServices/CoreServicesUIAgent.app/Contents/MacOS/"
                                "CoreServicesUIAgent"));
static_assert(!honguo::sessionUi("/Applications/CoreServicesUIAgent.app/Contents/MacOS/CoreServicesUIAgent"));
static_assert(honguo::sessionUi("/System/Library/CoreServices/UIKitSystem.app/Contents/MacOS/UIKitSystem"));
static_assert(!honguo::sessionUi("/System/Library/CoreServices/UIKitSystem.app/Contents/MacOS/Helper"));
static_assert(honguo::sessionUi("/System/Library/ExtensionKit/Extensions/"
                                 "GeneralSettings.appex/Contents/MacOS/GeneralSettings"));
static_assert(honguo::sessionUi("/System/Library/ExtensionKit/Extensions/Appearance.appex/Contents/MacOS/Appearance"));
static_assert(honguo::sessionUi("/System/Library/ExtensionKit/Extensions/DisplaysExt.appex/Contents/MacOS/DisplaysExt"));
static_assert(!honguo::sessionUi("/Applications/GeneralSettings.appex/Contents/MacOS/GeneralSettings"));
static_assert(!honguo::sessionUi("/System/Library/ExtensionKit/Extensions/"
                                  "AppearanceIntentsExtension.appex/Contents/MacOS/AppearanceIntentsExtension"));
static_assert(honguo::sessionUi("/System/Library/Frameworks/VideoToolbox.framework/Versions/A/XPCServices/"
                                 "VTDecoderXPCService.xpc/Contents/MacOS/VTDecoderXPCService"));
static_assert(!honguo::sessionUi("/Applications/VTDecoderXPCService.xpc/Contents/MacOS/VTDecoderXPCService"));
static_assert(honguo::sessionUi("/usr/libexec/storagekitd"));
static_assert(honguo::sessionUi("/System/Library/Frameworks/CoreAudio.framework/Versions/A/XPCServices/"
                                "com.apple.audio.Core-Audio-Driver-Service.helper.xpc/Contents/MacOS/"
                                "com.apple.audio.Core-Audio-Driver-Service.helper"));
static_assert(!honguo::sessionUi("/Users/darwin/com.apple.audio.Core-Audio-Driver-Service.helper"));
static_assert(honguo::sessionUi("/System/Library/Frameworks/AudioToolbox.framework/AudioComponentRegistrar"));
static_assert(!honguo::sessionUi("/Users/darwin/AudioComponentRegistrar"));
static_assert(honguo::sessionUi("/System/Library/Frameworks/ApplicationServices.framework/Versions/A/"
                                "Frameworks/PrintCore.framework/Versions/A/printtool"));
static_assert(!honguo::sessionUi("/Users/darwin/printtool"));
static_assert(honguo::sessionUi("/System/Library/Frameworks/Security.framework/Versions/A/MachServices/"
                                 "authorizationhost.bundle/Contents/MacOS/authorizationhost"));
static_assert(honguo::sessionUi("/System/Library/CoreServices/talagentd"));
static_assert(honguo::sessionUi("/System/Library/CoreServices/WallpaperAgent.app/Contents/MacOS/WallpaperAgent"));
static_assert(!honguo::sessionUi("/usr/local/bin/authorizationhost"));
static_assert(!honguo::sessionUi("/usr/local/bin/fontworker"));
static_assert(honguo::sessionUi("/usr/libexec/wallpaperexportd"));
static_assert(honguo::sessionUi("/System/Library/ExtensionKit/Extensions/"
                                 "WallpaperImageExtension.appex/Contents/MacOS/WallpaperImageExtension"));
static_assert(!honguo::sessionUi("/Applications/WallpaperImageExtension.appex/Contents/MacOS/WallpaperImageExtension"));
static_assert(honguo::sessionUi("/usr/sbin/filecoordinationd"));
static_assert(!honguo::sessionUi("/usr/sbin/filecoordinationd.backup"));
static_assert(!honguo::sessionUi("/Applications/Other.app/Contents/MacOS/SecurityAgent"));
static_assert(!honguo::sessionUi("/usr/libexec/storagekitd-helper"));
static_assert(!honguo::sessionUi("/usr/libexec/other"));
static_assert(honguo::sessionUi("/System/Applications/TextEdit.app/Contents/MacOS/TextEdit"));
static_assert(honguo::sessionUi("/System/Applications/Calculator.app/Contents/MacOS/Calculator"));
static_assert(honguo::sessionUi("/usr/libexec/idroid-mac-input"));
static_assert(!honguo::sessionUi("/Users/darwin/idroid-mac-input"));
static_assert(honguo::sessionUi("/System/Applications/Utilities/Terminal.app/Contents/MacOS/Terminal"));
static_assert(!honguo::sessionUi("/System/Applications/Other.app/Contents/MacOS/Helper"));
static_assert(!honguo::sessionUi("/System/Applications/Other.app/Contents/XPCServices/Other.xpc/Contents/MacOS/Other"));
static_assert(!honguo::sessionUi("/System/Applications/Other.app/Contents/Helpers/Tool.app/Contents/MacOS/Tool"));
static_assert(!honguo::sessionUi("/System/Applications/../TextEdit.app/Contents/MacOS/TextEdit"));
static_assert(!honguo::sessionUi("/System/Applications/.app/Contents/MacOS/"));

int main()
{
    Memory m;
    assert(!parse("", m));
    assert(!parse("MemTotal: 1000000 kB\nMemFree: 340000 kB\n", m));
    assert(!parse("MemTotal: 12087224 kB\nMemFree: -1 kB\nMemAvailable: 4096000 kB\n", m));
    assert(!parse("MemTotal: 12087224 kB\nMemFree: 18446744073709551616 kB\nMemAvailable: 4096000 kB\n", m));
    assert(!parse("MemTotal: 12087224 kB\nMemFree: 520000 MB\nMemAvailable: 4096000 kB\n", m));
    assert(parse("MemTotal: 12087224 kB\nMemFree: 520000 kB\nMemAvailable: 4096000 kB\n", m));
    Monitor first;
    assert(!first.reason(m));
    m.available = 1400000;
    assert(!strcmp(first.reason(m), "memory-available"));
    assert(parse("MemTotal: 12087224 kB\nMemFree: 1106540 kB\nMemAvailable: 5518336 kB\n"
        "SwapFree: 11274432 kB\nShmem: 76680 kB\nPageTables: 137768 kB\nCmaFree: 948200 kB\n"
        "GpuTotalUsed: 56252 kB\n", m));
    assert(m.shmem == 76680 && m.tables == 137768 && m.gpu == 56252 && m.cma == 948200);
    // Replay contrasting real Pad samples. The same 847 MiB of MemFree can
    // accompany normal file cache activity or a fork with high kernel demand.
    Monitor monitor{{640, 1536, 336, 144}};
    Memory pad = m;
    pad.free = 1624328;
    pad.available = 4730880;
    pad.tables = 202652;
    pad.kernel = 221558;
    assert(!monitor.reason(pad));
    pad.free = 867728;
    pad.tables = 249072;
    pad.available = 4671488;
    assert(!monitor.reason(pad));
    pad.tables = 301 * 1024;
    pad.free = 720 * 1024;
    for (unsigned i = 0; i != 1200; ++i) assert(!monitor.reason(pad));
    pad.free = 500 * 1024;
    assert(!monitor.reason(pad));
    pad.tables = 364 * 1024;
    pad.free = 778 * 1024;
    assert(!strcmp(monitor.reason(pad), "memory-tables-growth"));
    monitor.limits.maxPageTablesMiB = 400;
    assert(!monitor.reason(pad));
    pad.free = 639 * 1024;
    assert(!strcmp(monitor.reason(pad), "memory-free-growth"));
    monitor.limits.maxPageTableGrowthMiB = 0;
    assert(!monitor.reason(pad));
    monitor.limits.maxPageTablesMiB = 364;
    assert(!strcmp(monitor.reason(pad), "memory-free-tables"));
    monitor.limits = {0, 0, 0, 0};
    pad.available = 910000;
    assert(monitor.limits.valid() && !monitor.reason(pad));
    monitor.limits = {};
    assert(!strcmp(monitor.reason(pad), "memory-available"));
    // With the Pad defaults, a stable pre-login session at 82 processes
    // must not hit the early diagnostic thresholds above.
    Monitor defaults;
    pad.free = 720 * 1024;
    pad.available = 4200 * 1024;
    pad.tables = 190 * 1024;
    assert(!defaults.reason(pad));
    pad.tables = 355 * 1024;
    pad.free = 536 * 1024;
    assert(!defaults.reason(pad));
    pad.free = 400 * 1024;
    pad.tables = 390 * 1024;
    assert(!defaults.reason(pad));
    pad.tables = 408 * 1024;
    assert(!strcmp(defaults.reason(pad), "memory-tables-growth"));

    // Actual Pad samples at the ends of a clipboard transfer attempt and
    // a native-resolution desktop. Both still had >3 GiB available.
    auto replay = [&](uint64_t initial, uint64_t free, uint64_t available, uint64_t tables) {
        Monitor session;
        assert(!session.limits.minFreeMiB);
        Memory now = m;
        now.tables = initial;
        assert(!session.reason(now));
        now.tables = tables;
        now.free = free;
        now.available = available;
        assert(!session.reason(now));
        session.limits.minFreeMiB = 420;
        assert(!strcmp(session.reason(now), "memory-free-growth"));
        session.limits.minFreeMiB = 0;
        assert(!session.reason(now));
        now.available = 1450 * 1024 - 1;
        assert(!strcmp(session.reason(now), "memory-available"));
    };
    replay(165664, 413640, 3606528, 357052);
    replay(167412, 428068, 3447808, 358936);
    monitor.limits.minFreeMiB = UINT32_MAX;
    assert(!monitor.limits.valid());
    assert(!sample(m) && m.total);
    puts("desktop pressure: sampling, malformed inputs and live thresholds OK");
}
