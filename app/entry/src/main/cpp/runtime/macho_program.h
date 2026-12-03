#ifndef DARWIN_MACHO_PROGRAM_H
#define DARWIN_MACHO_PROGRAM_H

#include "macho_loader.h"

struct macho_program {
    uint8_t *base;
    size_t size;
    uintptr_t entry;
    uintptr_t code_start;
    size_t code_size;
};

typedef uintptr_t (*macho_import_resolver)(const char *library, const char *symbol);

struct macho_error macho_open_program(struct macho_bytes bytes, macho_import_resolver resolve,
    struct macho_program *program);
bool macho_program_has_code(const struct macho_program *program, uintptr_t address);
void macho_close_program(struct macho_program *program);

#endif
