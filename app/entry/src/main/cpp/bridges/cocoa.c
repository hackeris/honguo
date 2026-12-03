#include "cocoa.h"

#include "runtime/macho_program.h"

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum object_kind {
    OBJECT,
    APPLICATION,
    WINDOW,
    MENU,
    MENU_ITEM,
    STRING,
    PROCESS_INFO,
};

struct cocoa_rect {
    double x;
    double y;
    double width;
    double height;
};

struct objc_method {
    const char *selector;
    uintptr_t implementation;
};

struct objc_value {
    enum object_kind kind;
    bool is_class;
    bool registered;
    struct objc_value *class;
    struct objc_value *delegate;
    struct objc_method methods[4];
    size_t method_count;
    char label[128];
};

struct cocoa_session {
    struct macho_program program;
    struct cocoa_window_result result;
    struct cocoa_rect frame;
    struct objc_value *application;
    struct objc_value *window;
    struct objc_value values[64];
    size_t used;
    uintptr_t stack_guard;
    bool launched;
    bool running;
    bool active;
    bool terminated;
};

static struct objc_value classes[] = {
    {.kind = OBJECT, .is_class = true, .label = "NSObject"},
    {.kind = APPLICATION, .is_class = true, .label = "NSApplication"},
    {.kind = WINDOW, .is_class = true, .label = "NSWindow"},
    {.kind = MENU, .is_class = true, .label = "NSMenu"},
    {.kind = MENU_ITEM, .is_class = true, .label = "NSMenuItem"},
    {.kind = STRING, .is_class = true, .label = "NSString"},
    {.kind = PROCESS_INFO, .is_class = true, .label = "NSProcessInfo"},
};

static pthread_mutex_t session_lock = PTHREAD_MUTEX_INITIALIZER;
static struct cocoa_session session;
static _Thread_local struct cocoa_session *current;

static void unsupported(const char *operation)
{
    if (current->result.stage == NULL) {
        current->result.stage = "Cocoa 接口";
        snprintf(current->result.detail, sizeof(current->result.detail), "%s", operation);
    }
}

static struct objc_value *new_value(enum object_kind kind)
{
    if (current->used == sizeof(current->values) / sizeof(current->values[0])) {
        unsupported("Objective-C object limit");
        return NULL;
    }
    struct objc_value *value = &current->values[current->used++];
    value->kind = kind;
    return value;
}

static struct objc_value *lookup_class(const char *name)
{
    for (size_t i = 0; i < sizeof(classes) / sizeof(classes[0]); ++i) {
        if (strcmp(name, classes[i].label) == 0) {
            return &classes[i];
        }
    }
    for (size_t i = 0; i < current->used; ++i) {
        struct objc_value *value = &current->values[i];
        if (value->is_class && value->registered && strcmp(name, value->label) == 0) {
            return value;
        }
    }
    return NULL;
}

static struct objc_value *objc_get_class(const char *name)
{
    struct objc_value *class = lookup_class(name);
    if (class == NULL) {
        unsupported(name);
    }
    return class;
}

static const char *objc_selector(const char *name)
{
    return name;
}

static struct objc_value *objc_allocate_class(struct objc_value *parent, const char *name, size_t extra)
{
    if (parent == NULL || parent->kind != OBJECT || extra != 0 || lookup_class(name) != NULL ||
        strlen(name) >= sizeof(current->values[0].label)) {
        unsupported("objc_allocateClassPair");
        return NULL;
    }
    struct objc_value *class = new_value(OBJECT);
    if (class != NULL) {
        class->is_class = true;
        snprintf(class->label, sizeof(class->label), "%s", name);
    }
    return class;
}

static void objc_register_class(struct objc_value *class)
{
    if (class != NULL && class->is_class) {
        class->registered = true;
    }
}

static bool objc_add_method(struct objc_value *class, const char *selector, uintptr_t method, const char *types)
{
    if (class == NULL || !class->is_class || class->registered ||
        class->method_count == sizeof(class->methods) / sizeof(class->methods[0]) ||
        !macho_program_has_code(&current->program, method) ||
        (strcmp(types, "v@:@") != 0 && strcmp(types, "I@:@") != 0)) {
        unsupported("class_addMethod");
        return false;
    }
    class->methods[class->method_count++] = (struct objc_method){selector, method};
    return true;
}

static uintptr_t find_method(const struct objc_value *object, const char *selector)
{
    if (object != NULL && object->class != NULL) {
        const struct objc_value *class = object->class;
        for (size_t i = 0; i < class->method_count; ++i) {
            if (strcmp(class->methods[i].selector, selector) == 0) {
                return class->methods[i].implementation;
            }
        }
    }
    return 0;
}

static struct objc_value *new_string(const char *text)
{
    struct objc_value *string = new_value(STRING);
    if (string != NULL) {
        snprintf(string->label, sizeof(string->label), "%s", text);
    }
    return string;
}

static uintptr_t send_to_class(struct objc_value *class, const char *selector, uintptr_t argument)
{
    if (strcmp(selector, "alloc") == 0) {
        struct objc_value *instance = new_value(class->kind);
        if (instance != NULL) {
            instance->class = class;
        }
        return (uintptr_t)instance;
    }
    if (class->kind == APPLICATION && strcmp(selector, "sharedApplication") == 0) {
        if (current->application == NULL) {
            current->application = new_value(APPLICATION);
        }
        return (uintptr_t)current->application;
    }
    if (class->kind == PROCESS_INFO && strcmp(selector, "processInfo") == 0) {
        return (uintptr_t)new_value(PROCESS_INFO);
    }
    if (class->kind == STRING && strcmp(selector, "stringWithUTF8String:") == 0) {
        return (uintptr_t)new_string((const char *)argument);
    }
    unsupported(selector);
    return 0;
}

static uintptr_t send_to_application(struct objc_value *app, const char *selector)
{
    if (strcmp(selector, "finishLaunching") == 0) {
        if (!current->launched) {
            const char *notification = "applicationDidFinishLaunching:";
            const uintptr_t method = find_method(app->delegate, notification);
            current->launched = true;
            if (method != 0) {
                typedef void (*launch_callback)(struct objc_value *, const char *, struct objc_value *);
                ((launch_callback)method)(app->delegate, notification, app);
            }
        }
    } else if (strcmp(selector, "run") == 0) {
        // ArkUI owns the dispatch loop. Keep the image mapped for Cocoa callbacks.
        current->running = true;
    } else if (strcmp(selector, "terminate:") == 0) {
        current->terminated = true;
        current->result.visible = false;
    } else if (strcmp(selector, "setMainMenu:") == 0) {
        // This bridge handles window presentation. Menu attachment has no visible effect here.
    } else if (strcmp(selector, "setActivationPolicy:") == 0) {
        return true;
    } else if (strcmp(selector, "activateIgnoringOtherApps:") == 0) {
        current->active = true;
    } else {
        unsupported(selector);
    }
    return 0;
}

static uintptr_t send_to_window(struct objc_value *window, const char *selector, uintptr_t argument,
    struct cocoa_rect frame)
{
    if (strcmp(selector, "initWithContentRect:styleMask:backing:defer:") == 0) {
        if (current->window != NULL || !isfinite(frame.x) || !isfinite(frame.y) ||
            !(frame.width > 0 && frame.width <= 4096 && frame.height > 0 && frame.height <= 4096)) {
            unsupported(selector);
            return 0;
        }
        current->window = window;
        current->frame = frame;
        current->result.closable = (argument & 2) != 0;
        return (uintptr_t)window;
    }
    if (strcmp(selector, "makeKeyAndOrderFront:") == 0) {
        current->result.visible = current->window == window;
    } else if (strcmp(selector, "setReleasedWhenClosed:") == 0) {
        // The window and its delegate are retained until the close callback finishes.
    } else {
        unsupported(selector);
    }
    return 0;
}

static uintptr_t objc_message(struct objc_value *receiver, const char *selector, uintptr_t argument,
    struct cocoa_rect frame)
{
    if (receiver == NULL) {
        return 0;
    }
    if (receiver->is_class) {
        return send_to_class(receiver, selector, argument);
    }
    if (strcmp(selector, "init") == 0) {
        return (uintptr_t)receiver;
    }
    if (strcmp(selector, "setDelegate:") == 0 && (receiver->kind == APPLICATION || receiver->kind == WINDOW)) {
        receiver->delegate = (struct objc_value *)argument;
        return 0;
    }
    if (strcmp(selector, "setTitle:") == 0 && receiver->kind == WINDOW) {
        const struct objc_value *title = (const struct objc_value *)argument;
        snprintf(receiver->label, sizeof(receiver->label), "%s", title == NULL ? "" : title->label);
        return 0;
    }
    switch (receiver->kind) {
        case APPLICATION:
            return send_to_application(receiver, selector);
        case WINDOW:
            return send_to_window(receiver, selector, argument, frame);
        case PROCESS_INFO:
            if (strcmp(selector, "processName") == 0) {
                return (uintptr_t)new_string("Minimal App");
            }
            break;
        case STRING:
            if (strcmp(selector, "UTF8String") == 0) {
                return (uintptr_t)receiver->label;
            }
            break;
        case MENU:
            if (strcmp(selector, "addItem:") == 0) {
                return 0;
            }
            break;
        case MENU_ITEM:
            if (strcmp(selector, "initWithTitle:action:keyEquivalent:") == 0) {
                const struct objc_value *title = (const struct objc_value *)argument;
                snprintf(receiver->label, sizeof(receiver->label), "%s", title == NULL ? "" : title->label);
                return (uintptr_t)receiver;
            }
            if (strcmp(selector, "setSubmenu:") == 0) {
                return 0;
            }
            break;
        default:
            break;
    }
    unsupported(selector);
    return 0;
}

int cocoa_format_string(char *buffer, size_t capacity, const char *format, const char *value)
{
    const char *conversion = strchr(format, '%');
    if (conversion == NULL || conversion[1] != 's' || strchr(conversion + 2, '%') != NULL) {
        unsupported("libSystem snprintf format");
        return -1;
    }
    return snprintf(buffer, capacity, format, value);
}

extern void cocoa_darwin_snprintf(void);

static uintptr_t resolve_symbol(const char *library, const char *symbol)
{
    if (strcmp(library, "/usr/lib/libobjc.A.dylib") == 0) {
        const struct {
            const char *name;
            uintptr_t address;
        } exports[] = {
            {"_objc_msgSend", (uintptr_t)objc_message},
            {"_objc_getClass", (uintptr_t)objc_get_class},
            {"_sel_registerName", (uintptr_t)objc_selector},
            {"_objc_allocateClassPair", (uintptr_t)objc_allocate_class},
            {"_objc_registerClassPair", (uintptr_t)objc_register_class},
            {"_class_addMethod", (uintptr_t)objc_add_method},
        };
        for (size_t i = 0; i < sizeof(exports) / sizeof(exports[0]); ++i) {
            if (strcmp(exports[i].name, symbol) == 0) {
                return exports[i].address;
            }
        }
    }
    if (strcmp(library, "/usr/lib/libSystem.B.dylib") == 0) {
        if (strcmp(symbol, "_snprintf") == 0) {
            return (uintptr_t)cocoa_darwin_snprintf;
        }
        if (strcmp(symbol, "___stack_chk_guard") == 0) {
            return (uintptr_t)&current->stack_guard;
        }
        if (strcmp(symbol, "___stack_chk_fail") == 0 || strcmp(symbol, "dyld_stub_binder") == 0) {
            return (uintptr_t)abort;
        }
    }
    snprintf(current->result.detail, sizeof(current->result.detail), "%s", symbol);
    return 0;
}

static void discard_session(void)
{
    macho_close_program(&session.program);
    memset(&session, 0, sizeof(session));
}

struct cocoa_window_result cocoa_launch(struct macho_bytes app)
{
    pthread_mutex_lock(&session_lock);
    if (session.program.base != NULL) {
        pthread_mutex_unlock(&session_lock);
        return (struct cocoa_window_result){.stage = "macOS 窗口已打开"};
    }
    current = &session;
    if (getentropy(&session.stack_guard, sizeof(session.stack_guard)) != 0) {
        discard_session();
        current = NULL;
        pthread_mutex_unlock(&session_lock);
        return (struct cocoa_window_result){.stage = "libSystem stack guard"};
    }
    const struct macho_error error = macho_open_program(app, resolve_symbol, &session.program);
    session.result.stage = error.stage;
    session.result.error_number = error.error_number;
    if (error.stage == NULL) {
        typedef int (*program_entry)(int, char **);
        char name[] = "Minimal App";
        char *argv[] = {name, NULL};
        session.result.exit_code = ((program_entry)session.program.entry)(1, argv);
        if (session.result.stage == NULL) {
            session.result.stage = session.result.visible && session.running && session.active &&
                session.result.exit_code == 0 ? "ok" : "NSApplication 启动";
        }
        if (session.window != NULL) {
            session.result.x = session.frame.x;
            session.result.y = session.frame.y;
            session.result.width = session.frame.width;
            session.result.height = session.frame.height;
            snprintf(session.result.title, sizeof(session.result.title), "%s", session.window->label);
        }
    }
    const struct cocoa_window_result result = session.result;
    if (strcmp(result.stage, "ok") != 0) {
        discard_session();
    }
    current = NULL;
    pthread_mutex_unlock(&session_lock);
    return result;
}

struct cocoa_window_result cocoa_close_window(void)
{
    pthread_mutex_lock(&session_lock);
    if (session.window == NULL || !session.result.closable) {
        pthread_mutex_unlock(&session_lock);
        return (struct cocoa_window_result){.stage = "macOS 窗口不可关闭"};
    }
    current = &session;
    const char *selector = "windowShouldClose:";
    struct objc_value *delegate = session.window->delegate;
    const uintptr_t method = find_method(delegate, selector);
    if (method == 0) {
        session.result.visible = false;
    } else {
        typedef unsigned (*window_close_callback)(struct objc_value *, const char *, struct objc_value *);
        session.result.close_callback = true;
        if (((window_close_callback)method)(delegate, selector, session.window) != 0) {
            session.result.visible = false;
        }
    }
    const struct cocoa_window_result result = session.result;
    if (!result.visible || session.terminated) {
        discard_session();
    }
    current = NULL;
    pthread_mutex_unlock(&session_lock);
    return result;
}

void cocoa_discard(void)
{
    pthread_mutex_lock(&session_lock);
    discard_session();
    pthread_mutex_unlock(&session_lock);
}
