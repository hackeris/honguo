// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Only the Darwin LP64 declarations used by guest/panel/mac-input.c. The
// HarmonyOS SDK has a Mach-O toolchain but no macOS headers. Never use the
// host's socket constants, struct stat or libc headers for this program.
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if !defined(__APPLE__) || !defined(__aarch64__) || !defined(__LP64__)
#error "Build this guest for arm64 Darwin"
#endif

// The macOS cache uses arm64e C callbacks. Sign exactly the three local
// CoreFoundation registrations, with the ABI's IA key and zero discriminator.
// The SDK's Clang accepts arm64e but does not yet sign C pointers by default.
// With full compiler support this conversion is automatic.
#if __has_feature(ptrauth_calls)
#define MAC_CF_CALLBACK(fn) (fn)
#else
#define MAC_CF_CALLBACK(fn) ({             \
    __auto_type localCallback = (fn);       \
    __asm__("paciza %0" : "+r"(localCallback)); \
    localCallback;                         \
})
#endif

typedef unsigned socklen_t;
typedef long ssize_t;
typedef long time_t;
typedef int suseconds_t;
typedef unsigned nfds_t;
typedef unsigned clockid_t;
struct sockaddr;
struct sockaddr_un { uint8_t sun_len, sun_family; char sun_path[104]; };
struct timeval { time_t tv_sec; suseconds_t tv_usec; };
struct timespec { time_t tv_sec; long tv_nsec; };
struct pollfd { int fd; short events; short revents; };
struct stat { int st_dev; uint16_t st_mode; uint16_t st_nlink; uint64_t rest[17]; };
_Static_assert(sizeof(struct sockaddr_un) == 106 && sizeof(struct timeval) == 16 &&
               sizeof(struct timespec) == 16 && sizeof(struct pollfd) == 8 &&
               sizeof(struct stat) == 144 && offsetof(struct stat, st_mode) == 4, "Darwin ABI");
enum {
    AF_UNIX = 1, SOCK_STREAM = 1, SOL_LOCAL = 0, LOCAL_PEERPID = 2,
    SOL_SOCKET = 0xffff, SO_SNDTIMEO = 0x1005, SO_RCVTIMEO = 0x1006,
    F_GETFL = 3, F_SETFL = 4, O_NONBLOCK = 0x4, POLLOUT = 0x4, CLOCK_MONOTONIC = 6,
    SIGPIPE = 13, ESRCH = 3, EINTR = 4, EPIPE = 32, EAGAIN = 35,
    EWOULDBLOCK = EAGAIN, ETIMEDOUT = 60, noErr = 0
};
#define errno (*__error())
#define SIG_IGN ((void (*)(int))1)
#define S_ISSOCK(mode) (((mode) & 0170000) == 0140000)
int *__error(void);
void (*signal(int, void (*)(int)))(int);
unsigned getuid(void);
uint16_t umask(uint16_t);
int lstat(const char *, struct stat *);
int unlink(const char *);
int socket(int, int, int);
int bind(int, const struct sockaddr *, socklen_t);
int listen(int, int);
int accept(int, struct sockaddr *, socklen_t *);
int getsockopt(int, int, int, void *, socklen_t *);
int setsockopt(int, int, int, const void *, socklen_t);
long read(int, void *, size_t);
long recv(int, void *, size_t, int);
long write(int, const void *, size_t);
long send(int, const void *, size_t, int);
int close(int);
int fcntl(int, int, ...);
int poll(struct pollfd *, nfds_t, int);
int clock_gettime(clockid_t, struct timespec *);

typedef signed long CFIndex;
typedef unsigned long CFOptionFlags;
typedef const void *CFArrayRef, *CFDataRef, *CFBooleanRef, *CFDictionaryRef, *CFNumberRef, *CFStringRef;
typedef void *CFNotificationCenterRef, *CFFileDescriptorRef, *CFRunLoopSourceRef, *CFRunLoopTimerRef;
typedef void (*CFFileDescriptorCallBack)(CFFileDescriptorRef, CFOptionFlags, void *);
typedef void (*CFRunLoopTimerCallBack)(CFRunLoopTimerRef, void *);
typedef void (*Notify)(CFNotificationCenterRef, void *, CFStringRef, const void *, CFDictionaryRef);
typedef struct { CFIndex location, length; } CFRange;
#define CFRangeMake(pos, size) ((CFRange){(pos), (size)})
enum {
    kCFFileDescriptorReadCallBack = 1, CFNotificationSuspensionBehaviorDeliverImmediately = 4,
    kCFStringEncodingUTF8 = 0x08000100, kCFNumberIntType = 9
};
extern const CFStringRef kCFRunLoopDefaultMode;
const void *CFRetain(const void *);
void CFRelease(const void *);
uint8_t CFEqual(const void *, const void *);
uint8_t CFBooleanGetValue(CFBooleanRef);
uint8_t CFNumberGetValue(CFNumberRef, CFIndex, void *);
CFIndex CFArrayGetCount(CFArrayRef);
const void *CFArrayGetValueAtIndex(CFArrayRef, CFIndex);
const void *CFDictionaryGetValue(CFDictionaryRef, const void *);
CFStringRef CFStringCreateWithBytes(void *, const uint8_t *, CFIndex, unsigned, uint8_t);
// Clang's arm64 __cfstring has no arm64e class-pointer fixup. Ask the
// guest framework to construct its own objects, keeping one reference per
// literal for the agent lifetime. All three sites run on the main run loop.
#define CFSTR(s) ({                                                               \
    static CFStringRef literal;                                                   \
    if (!literal) literal = CFStringCreateWithBytes(NULL, (const uint8_t *)(s),    \
        sizeof(s) - 1, kCFStringEncodingUTF8, false);                              \
    literal;                                                                      \
})
CFDataRef CFDataCreate(void *, const uint8_t *, CFIndex);
CFIndex CFDataGetLength(CFDataRef);
void CFDataGetBytes(CFDataRef, CFRange, uint8_t *);
CFFileDescriptorRef CFFileDescriptorCreate(void *, int, uint8_t, CFFileDescriptorCallBack, const void *);
CFRunLoopSourceRef CFFileDescriptorCreateRunLoopSource(void *, CFFileDescriptorRef, CFIndex);
void CFFileDescriptorEnableCallBacks(CFFileDescriptorRef, CFOptionFlags);
int CFFileDescriptorGetNativeDescriptor(CFFileDescriptorRef);
void CFFileDescriptorInvalidate(CFFileDescriptorRef);
void *CFRunLoopGetMain(void);
void CFRunLoopRun(void);
double CFAbsoluteTimeGetCurrent(void);
CFRunLoopTimerRef CFRunLoopTimerCreate(void *, double, double, CFOptionFlags, CFIndex, CFRunLoopTimerCallBack, void *);
void CFRunLoopTimerInvalidate(CFRunLoopTimerRef);
void CFRunLoopAddSource(void *, CFRunLoopSourceRef, CFStringRef);
void CFRunLoopAddTimer(void *, CFRunLoopTimerRef, CFStringRef);
CFNotificationCenterRef CFNotificationCenterGetDistributedCenter(void);
void CFNotificationCenterAddObserver(CFNotificationCenterRef, const void *, Notify, CFStringRef, const void *, CFIndex);

typedef void *TISInputSourceRef;
extern const CFStringRef kTISPropertyInputSourceID, kTISPropertyInputSourceIsEnabled;
extern const CFStringRef kTISNotifySelectedKeyboardInputSourceChanged;
TISInputSourceRef TISCopyCurrentKeyboardInputSource(void);
void *TISGetInputSourceProperty(TISInputSourceRef, CFStringRef);
CFArrayRef TISCreateInputSourceList(CFDictionaryRef, uint8_t);
int TISEnableInputSource(TISInputSourceRef);
int TISDisableInputSource(TISInputSourceRef);
int TISSelectInputSource(TISInputSourceRef);

typedef unsigned long ItemCount;
typedef void *PasteboardItemID, *PasteboardRef;
#define kPasteboardClipboard CFSTR("com.apple.pasteboard.clipboard")
int PasteboardCreate(CFStringRef, PasteboardRef *);
unsigned PasteboardSynchronize(PasteboardRef);
int PasteboardClear(PasteboardRef);
int PasteboardGetItemCount(PasteboardRef, ItemCount *);
int PasteboardGetItemIdentifier(PasteboardRef, CFIndex, PasteboardItemID *);
int PasteboardCopyItemFlavorData(PasteboardRef, PasteboardItemID, CFStringRef, CFDataRef *);
int PasteboardPutItemFlavor(PasteboardRef, PasteboardItemID, CFStringRef, CFDataRef, unsigned);

typedef struct { struct { double x, y; } origin; struct { double width, height; } size; } CGRect;
enum { kCGMainMenuWindowLevelKey = 8, kCGNullWindowID = 0, kCGWindowListOptionOnScreenOnly = 1 };
extern const CFStringRef kCGWindowLayer, kCGWindowBounds;
unsigned CGMainDisplayID(void);
CGRect CGDisplayBounds(unsigned);
int CGWindowLevelForKey(int);
CFArrayRef CGWindowListCopyWindowInfo(unsigned, unsigned);
bool CGRectMakeWithDictionaryRepresentation(CFDictionaryRef, CGRect *);
