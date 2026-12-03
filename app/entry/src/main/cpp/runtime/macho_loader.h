#ifndef DARWIN_MACHO_LOADER_H
#define DARWIN_MACHO_LOADER_H

#include "macho_binding.h"

enum macho_load_kind {
    MACHO_EXECUTABLE,
    MACHO_EXECUTABLE_WITH_DATA,
    MACHO_DYLIB_CLIENT,
    MACHO_DYLIB,
    MACHO_BRIDGE_DYLIB,
};

struct macho_error {
    const char *stage;
    int error_number;
};

struct macho_image {
    struct macho_exports exports;
    struct macho_bytes bindings;
    const char *dylib_name;
    uintptr_t entry_address;
    uint8_t *data;
    size_t size;
    size_t text_size;
    size_t text_file_size;
    size_t data_size;
    uint64_t data_offset;
    uint32_t data_index;
};

/* Image metadata borrows from the input bytes until the image is unmapped. */
struct macho_error macho_load_image(const uint8_t *bytes, size_t size, enum macho_load_kind kind,
    struct macho_image *image);
struct macho_error macho_bind_library(const struct macho_image *client, const struct macho_image *library);
int macho_seal_text(const struct macho_image *image);
int macho_seal_data(const struct macho_image *image);
int macho_unmap_image(const struct macho_image *image);

#endif
