#ifndef DARWIN_FIXTURE_GUI_H
#define DARWIN_FIXTURE_GUI_H

#include "fixture_binding.h"
#include "fixture_runner.h"

bool fixture_gui_install(const struct fixture_exports *library, void *draw_slot);
struct fixture_gui_result fixture_gui_call(uintptr_t entry, int32_t x, int32_t y);

#endif
