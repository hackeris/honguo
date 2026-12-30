// SPDX-License-Identifier: GPL-3.0-or-later
// Standalone macOS guest, built without the Apple SDK. These declarations
// cover the arm64 calling convention used by this test, including NSRect.
typedef struct { double x, y, width, height; } Rect;
typedef _Bool Bool;

@interface NSObject
+ (instancetype)alloc;
- (instancetype)init;
@end
@interface NSString : NSObject
+ (instancetype)stringWithUTF8String:(const char *)bytes;
+ (instancetype)stringWithFormat:(NSString *)format, ...;
@end
// Isolate ordinary arm64 __cfstring relocation from app-defined classes.
// Construct the baseline strings with the guest runtime, as mac-input does.
#if defined(HG_LITERAL_STRINGS)
#define TEXT(s) @s
#else
#define TEXT(s) [NSString stringWithUTF8String:s]
#endif

@interface NSApplication : NSObject
+ (instancetype)sharedApplication;
- (Bool)setActivationPolicy:(long)policy;
- (void)setDelegate:(id)object;
- (void)activateIgnoringOtherApps:(Bool)flag;
- (void)run;
@end
#if defined(HG_CUSTOM_CLASS)
@interface NSView : NSObject
- (void)setFrame:(Rect)rect;
- (void)addSubview:(NSView *)child;
@end
@interface NSWindow : NSObject
- (instancetype)initWithContentRect:(Rect)rect styleMask:(unsigned long)mask
                            backing:(unsigned long)buffer defer:(Bool)flag;
- (NSView *)contentView;
- (void)setReleasedWhenClosed:(Bool)flag;
- (void)setTitle:(NSString *)title;
- (void)center;
- (void)makeKeyAndOrderFront:(id)sender;
@end
@interface NSTextField : NSView
+ (instancetype)labelWithString:(NSString *)text;
- (void)setStringValue:(NSString *)value;
- (void)setAlignment:(long)alignment;
@end
@interface NSButton : NSView
+ (instancetype)buttonWithTitle:(NSString *)title target:(id)target action:(SEL)action;
@end

@interface Counter : NSObject {
    NSWindow *window;
    NSTextField *label;
    unsigned count;
}
@end

@implementation Counter
- (void)increment:(id)sender
{
    (void)sender;
    [label setStringValue:[NSString stringWithFormat:TEXT("Clicks  %u"), ++count]];
}

- (void)applicationDidFinishLaunching:(id)notice
{
    (void)notice;
    window = [[NSWindow alloc] initWithContentRect:(Rect){0, 0, 344, 162}
                                         styleMask:7 backing:2 defer:0];
    [window setReleasedWhenClosed:0];
    [window setTitle:TEXT("Honguo · AppKit")];
    label = [NSTextField labelWithString:TEXT("Clicks  0")];
    [label setFrame:(Rect){16, 96, 312, 24}];
    [label setAlignment:2];
    [[window contentView] addSubview:label];
    NSButton *button = [NSButton buttonWithTitle:TEXT("Add 1") target:self action:@selector(increment:)];
    [button setFrame:(Rect){104, 36, 136, 36}];
    [[window contentView] addSubview:button];
    [window center];
    [window makeKeyAndOrderFront:self];
    [[NSApplication sharedApplication] activateIgnoringOtherApps:1];
}

- (Bool)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)application
{
    (void)application;
    return 1;
}
@end

int main(void)
{
    @autoreleasepool {
        NSApplication *application = [NSApplication sharedApplication];
        [application setActivationPolicy:0];
        __attribute__((objc_precise_lifetime)) Counter *delegate = [[Counter alloc] init];
        [application setDelegate:delegate];
        [application run];
    }
    return 0;
}

#else
// An otherwise independent path using system classes only. This keeps
// the window and action check useful if custom class loading fails.
@interface NSAlert : NSObject
- (void)setMessageText:(NSString *)text;
- (void)setInformativeText:(NSString *)text;
- (id)addButtonWithTitle:(NSString *)title;
- (long)runModal;
@end

int main(void)
{
    @autoreleasepool {
        NSApplication *application = [NSApplication sharedApplication];
        [application setActivationPolicy:0];
        [application activateIgnoringOtherApps:1];
        for (unsigned count = 0; ; ++count) {
            @autoreleasepool {
                NSAlert *counter = [[NSAlert alloc] init];
                [counter setMessageText:TEXT("Honguo · AppKit")];
                [counter setInformativeText:[NSString stringWithFormat:TEXT("Clicks  %u"), count]];
                [counter addButtonWithTitle:TEXT("Add 1")];
                [counter addButtonWithTitle:TEXT("Done")];
                if ([counter runModal] != 1000) return 0;
            }
        }
    }
}
#endif
