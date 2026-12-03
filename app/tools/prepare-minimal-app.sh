#!/usr/bin/env bash
set -euo pipefail

app_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
work="$app_dir/.local/minimal-app"
rawfile="$app_dir/entry/src/main/resources/rawfile"
llvm="${DEVECO_HOME:-/apps/harmony}/sdk/default/openharmony/native/llvm/bin"
source_url=https://gist.githubusercontent.com/hippietrail/2997e7e77e20368883a74a6a30e836d0/raw/924d871f608aac745fe9ce2b947bce4c1fa95719/macos_pure_c_calculator_gui_without_bundle
source_sha=274f7e31d73bbdd15a738e7eed7ef9ab0c5051727808275dc5530a136006b936

mkdir -p "$work/abi/objc" "$work/abi/CoreGraphics" "$rawfile"
if [[ ! -f "$work/main.c" ]] || ! printf '%s  %s\n' "$source_sha" "$work/main.c" | sha256sum --check --status; then
    curl --fail --silent --show-error --location --max-time 45 "$source_url" --output "$work/main.c.part"
    printf '%s  %s\n' "$source_sha" "$work/main.c.part" | sha256sum --check --status
    mv -- "$work/main.c.part" "$work/main.c"
fi

# Only compile-time declarations and link-time symbol names are needed on Linux.
cat > "$work/abi/objc/runtime.h" <<'HEADER'
#pragma once
#include <stdbool.h>
#include <stddef.h>
typedef struct objc_object *id;
typedef struct objc_class *Class;
typedef const struct objc_selector *SEL;
typedef void (*IMP)(void);
typedef bool BOOL;
Class objc_getClass(const char *);
SEL sel_registerName(const char *);
Class objc_allocateClassPair(Class, const char *, size_t);
void objc_registerClassPair(Class);
BOOL class_addMethod(Class, SEL, IMP, const char *);
HEADER
cat > "$work/abi/objc/message.h" <<'HEADER'
#pragma once
void objc_msgSend(void);
HEADER
cat > "$work/abi/CoreGraphics/CoreGraphics.h" <<'HEADER'
#pragma once
typedef double CGFloat;
typedef struct { CGFloat x, y; } CGPoint;
typedef struct { CGFloat width, height; } CGSize;
typedef struct { CGPoint origin; CGSize size; } CGRect;
HEADER
cat > "$work/abi/stdio.h" <<'HEADER'
#pragma once
#include <stddef.h>
int snprintf(char *, size_t, const char *, ...);
HEADER
printf '#pragma once\n' > "$work/abi/string.h"

cat > "$work/abi/libobjc.tbd" <<'TBD'
--- !tapi-tbd
tbd-version: 4
targets: [ arm64-macos ]
install-name: '/usr/lib/libobjc.A.dylib'
exports:
  - targets: [ arm64-macos ]
    symbols: [ _objc_msgSend, _objc_getClass, _sel_registerName, _objc_allocateClassPair, _objc_registerClassPair, _class_addMethod ]
...
TBD
cat > "$work/abi/libSystem.tbd" <<'TBD'
--- !tapi-tbd
tbd-version: 4
targets: [ arm64-macos ]
install-name: '/usr/lib/libSystem.B.dylib'
exports:
  - targets: [ arm64-macos ]
    symbols: [ _snprintf, dyld_stub_binder, ___stack_chk_fail, ___stack_chk_guard ]
...
TBD

"$llvm/clang" --target=arm64-apple-macos11 -ffreestanding -O2 -I"$work/abi" -c "$work/main.c" -o "$work/main.o"
"$llvm/ld64.lld" -arch arm64 -platform_version macos 11.0 11.0 -o "$work/minimal-app.macho" \
    "$work/main.o" "$work/abi/libobjc.tbd" "$work/abi/libSystem.tbd"
if ! cmp -s "$work/minimal-app.macho" "$rawfile/minimal-app.macho"; then
    cp "$work/minimal-app.macho" "$rawfile/minimal-app.macho"
fi
sha256sum "$rawfile/minimal-app.macho"
