#include "fixture_gui.h"

#include <math.h>
#include <string.h>

static _Thread_local struct fixture_gui_result *active_context;

static void capture_fill_rect(void *context, struct fixture_gui_rect rect)
{
    if (active_context == NULL || context != active_context) {
        return;
    }
    if (!isfinite(rect.x) || !isfinite(rect.y) || !isfinite(rect.width) || !isfinite(rect.height) ||
        rect.x < 0 || rect.y < 0 || rect.width <= 0 || rect.height <= 0 ||
        rect.x + rect.width > FIXTURE_GUI_WIDTH || rect.y + rect.height > FIXTURE_GUI_HEIGHT) {
        active_context->stage = "Core Graphics 矩形范围";
        return;
    }
    active_context->rect = rect;
    active_context->stage = "ok";
}

bool fixture_gui_install(const struct fixture_exports *library, void *draw_slot)
{
    if (fixture_find_code_export(library, "_CGContextFillRect") == NULL) {
        return false;
    }
    const uintptr_t handler = (uintptr_t)&capture_fill_rect;
    memcpy(draw_slot, &handler, sizeof(handler));
    return true;
}

struct fixture_gui_result fixture_gui_call(uintptr_t address, int32_t x, int32_t y)
{
    struct fixture_gui_result result = {.stage = "Core Graphics 绘制调用"};
    struct fixture_gui_result *previous = active_context;
    active_context = &result;
    typedef void (*draw_entry)(void *, int32_t, int32_t);
    ((draw_entry)address)(&result, x, y);
    active_context = previous;
    return result;
}
