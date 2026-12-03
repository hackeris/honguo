#ifndef DARWIN_FIXTURE_GUI_H
#define DARWIN_FIXTURE_GUI_H

#include "runtime/macho_binding.h"

enum {
    FIXTURE_GUI_WIDTH = 240,
    FIXTURE_GUI_HEIGHT = 128,
};

struct fixture_gui_rect {
    double x;
    double y;
    double width;
    double height;
};

struct fixture_gui_result {
    const char *stage;
    int error_number;
    struct fixture_gui_rect rect;
};

bool fixture_gui_install(const struct macho_exports *library, void *draw_slot);
struct fixture_gui_result fixture_gui_call(uintptr_t entry, int32_t x, int32_t y);

#endif
