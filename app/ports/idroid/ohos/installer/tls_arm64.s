// SPDX-License-Identifier: GPL-3.0-or-later
// Go 1.26 arm64 runtime overlay for the cgo installer only. Tail calls
// preserve the caller's LR and the runtime's special register contract.
#include "textflag.h"

TEXT runtime·load_g(SB),NOSPLIT|NOFRAME,$0
    B honguo_load_g(SB)

TEXT runtime·save_g(SB),NOSPLIT|NOFRAME,$0
    B honguo_save_g(SB)
