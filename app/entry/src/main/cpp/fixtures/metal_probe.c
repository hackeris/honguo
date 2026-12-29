// SPDX-License-Identifier: GPL-3.0-or-later
// A standalone macOS ARM64 executable. All framework entry points and objects
// come from the installed system and the guest bundle. No Apple SDK required.
typedef unsigned long Size;
typedef void *Object;
typedef struct { Size start, length; } Range;
extern long write(int fd, const void *data, Size length);
extern void *dlopen(const char *, int);
extern void *dlsym(void *, const char *);
extern const char *dlerror(void);

static void log_text(int fd, const char *message)
{
    if (!message) return;
    Size len = 0;
    while (message[len]) len++;
    write(fd, message, len);
}

static int failed(int code, const char *message)
{
    log_text(1, message);
    log_text(1, "\n");
    return code;
}

int main(void)
{
    void *objc = dlopen("/usr/lib/libobjc.A.dylib", 2);
    void *metal = dlopen("/System/Library/Frameworks/Metal.framework/Metal", 2);
    if (!objc || !metal) {
        log_text(2, dlerror());
        return failed(10, "framework load");
    }
    Object (*device_func)(void) = dlsym(metal, "MTLCreateSystemDefaultDevice");
    const void *(*sel)(const char *) = dlsym(objc, "sel_registerName");
    void *send = dlsym(objc, "objc_msgSend");
    if (!device_func || !sel || !send) return failed(11, "framework symbols");
    Object device = device_func();
    if (!device) {
        const char *error = dlerror();
        if (error) log_text(2, error);
        void *plugin = dlopen("/System/Library/Extensions/reims-graphics.bundle/Contents/MacOS/reims-graphics", 2);
        if (!plugin) log_text(2, dlerror());
        return failed(12, plugin ? "no Metal device" : "graphics plugin load");
    }
    log_text(1, "device ");
    typedef Object (*Get)(Object, const void *);
    typedef void (*Action)(Object, const void *);
    typedef Object (*Allocate)(Object, const void *, Size, Size);
    typedef void (*Fill)(Object, const void *, Object, Range, unsigned char);
    typedef Size (*Status)(Object, const void *);
    Object queue = ((Get)send)(device, sel("newCommandQueue"));
    if (!queue) return failed(13, "no queue");
    log_text(1, "queue ");
    const Size bytes = 65536;
    Object buffer = ((Allocate)send)(device, sel("newBufferWithLength:options:"), bytes, 0);
    if (!buffer) return failed(14, "no buffer");
    volatile unsigned char *data = ((Get)send)(buffer, sel("contents"));
    if (!data) return failed(15, "unmapped buffer");
    for (Size i = 0; i < bytes; ++i) data[i] = 0x35;
    Object command = ((Get)send)(queue, sel("commandBuffer"));
    Object blit = ((Get)send)(command, sel("blitCommandEncoder"));
    if (!command || !blit) return failed(16, "no encoder");
    ((Fill)send)(blit, sel("fillBuffer:range:value:"), buffer, (Range){256, bytes - 512}, 0xa7);
    ((Action)send)(blit, sel("endEncoding"));
    ((Action)send)(command, sel("commit"));
    log_text(1, "submitted ");
    ((Action)send)(command, sel("waitUntilCompleted"));
    if (((Status)send)(command, sel("status")) != 4) return failed(17, "command error");
    for (Size i = 0; i < bytes; ++i) {
        if (data[i] != (i < 256 || i >= bytes - 256 ? 0x35 : 0xa7))
            return failed(18, "readback mismatch");
    }
    log_text(1, "readback OK\n");
    return 0;
}
