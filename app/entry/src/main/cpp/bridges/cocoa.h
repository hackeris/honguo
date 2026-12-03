#ifndef DARWIN_COCOA_BRIDGE_H
#define DARWIN_COCOA_BRIDGE_H

#include "runtime/macho_binding.h"

struct cocoa_window_result {
    const char *stage;
    int error_number;
    int exit_code;
    bool visible;
    bool closable;
    bool close_callback;
    double x;
    double y;
    double width;
    double height;
    char title[128];
    char detail[128];
};

struct cocoa_window_result cocoa_launch(struct macho_bytes app);
struct cocoa_window_result cocoa_close_window(void);
void cocoa_discard(void);

#endif
