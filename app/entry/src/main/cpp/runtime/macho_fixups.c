#include "macho_fixups.h"

#include <string.h>

enum {
    REBASE_DONE = 0x00,
    REBASE_TYPE = 0x10,
    REBASE_SEGMENT = 0x20,
    REBASE_ADD_ADDRESS = 0x30,
    REBASE_ADD_SCALED = 0x40,
    REBASE_REPEAT = 0x50,
    REBASE_REPEAT_ULEB = 0x60,
    REBASE_ONCE_SKIP = 0x70,
    REBASE_REPEAT_SKIP = 0x80,

    BIND_DONE = 0x00,
    BIND_ORDINAL = 0x10,
    BIND_ORDINAL_ULEB = 0x20,
    BIND_SYMBOL = 0x40,
    BIND_TYPE = 0x50,
    BIND_SEGMENT = 0x70,
    BIND_ADD_ADDRESS = 0x80,
    BIND_ONCE = 0x90,
    BIND_ONCE_SKIP = 0xa0,
    BIND_ONCE_SCALED = 0xb0,
    BIND_REPEAT_SKIP = 0xc0,

    POINTER_TYPE = 1,
};

static bool advance(uint64_t *offset, uint64_t delta)
{
    if (delta > UINT64_MAX - *offset) {
        return false;
    }
    *offset += delta;
    return true;
}

static bool move_to(const uint8_t **cursor, const uint8_t *end, uint64_t *offset)
{
    uint64_t delta;
    return macho_read_uleb(cursor, end, &delta) && advance(offset, delta);
}

static bool zero_padding(const uint8_t *cursor, const uint8_t *end)
{
    while (cursor < end) {
        if (*cursor++ != 0) {
            return false;
        }
    }
    return true;
}

bool macho_rebase_pointers(struct macho_bytes stream, const struct macho_fixup_target *target)
{
    if (stream.size == 0) {
        return true;
    }
    unsigned type = 0;
    unsigned segment = UINT32_MAX;
    uint64_t offset = 0;
    const uint8_t *cursor = stream.data;
    const uint8_t *end = cursor + stream.size;
    while (cursor < end) {
        const uint8_t command = *cursor++;
        const unsigned immediate = command & 0xf;
        uint64_t count = 0;
        uint64_t skip = 0;
        switch (command & 0xf0) {
            case REBASE_DONE:
                return immediate == 0 && zero_padding(cursor, end);
            case REBASE_TYPE:
                type = immediate;
                break;
            case REBASE_SEGMENT:
                segment = immediate;
                if (!macho_read_uleb(&cursor, end, &offset)) {
                    return false;
                }
                break;
            case REBASE_ADD_ADDRESS:
                if (!move_to(&cursor, end, &offset)) {
                    return false;
                }
                break;
            case REBASE_ADD_SCALED:
                if (!advance(&offset, immediate * sizeof(uintptr_t))) {
                    return false;
                }
                break;
            case REBASE_REPEAT:
                count = immediate;
                break;
            case REBASE_REPEAT_ULEB:
                if (!macho_read_uleb(&cursor, end, &count)) {
                    return false;
                }
                break;
            case REBASE_ONCE_SKIP:
                count = 1;
                if (!macho_read_uleb(&cursor, end, &skip)) {
                    return false;
                }
                break;
            case REBASE_REPEAT_SKIP:
                if (!macho_read_uleb(&cursor, end, &count) || !macho_read_uleb(&cursor, end, &skip)) {
                    return false;
                }
                break;
            default:
                return false;
        }
        for (uint64_t i = 0; i < count; ++i) {
            uint8_t *slot = target->slot(target->context, segment, offset);
            if (slot == NULL || type != POINTER_TYPE) {
                return false;
            }
            uintptr_t original;
            memcpy(&original, slot, sizeof(original));
            const uintptr_t relocated = target->rebase(target->context, original);
            if (relocated == 0 || !advance(&offset, sizeof(relocated)) || !advance(&offset, skip)) {
                return false;
            }
            memcpy(slot, &relocated, sizeof(relocated));
        }
    }
    return false;
}

bool macho_bind_imports(struct macho_bytes stream, const struct macho_fixup_target *target, bool lazy)
{
    if (stream.size == 0) {
        return true;
    }
    uint64_t ordinal = 0;
    unsigned type = lazy ? POINTER_TYPE : 0;
    unsigned segment = UINT32_MAX;
    uint64_t offset = 0;
    const char *symbol = NULL;
    bool bound_record = false;
    const uint8_t *cursor = stream.data;
    const uint8_t *end = cursor + stream.size;
    while (cursor < end) {
        const uint8_t command = *cursor++;
        const unsigned immediate = command & 0xf;
        uint64_t count = 0;
        uint64_t skip = 0;
        switch (command & 0xf0) {
            case BIND_DONE:
                if (immediate != 0) {
                    return false;
                }
                if (!lazy || !bound_record) {
                    return zero_padding(cursor, end);
                }
                ordinal = 0;
                segment = UINT32_MAX;
                symbol = NULL;
                type = POINTER_TYPE;
                bound_record = false;
                break;
            case BIND_ORDINAL:
                ordinal = immediate;
                break;
            case BIND_ORDINAL_ULEB:
                if (!macho_read_uleb(&cursor, end, &ordinal)) {
                    return false;
                }
                break;
            case BIND_SYMBOL: {
                const uint8_t *terminator = memchr(cursor, 0, (size_t)(end - cursor));
                if (immediate != 0 || terminator == NULL || terminator == cursor) {
                    return false;
                }
                symbol = (const char *)cursor;
                cursor = terminator + 1;
                break;
            }
            case BIND_TYPE:
                type = immediate;
                break;
            case BIND_SEGMENT:
                segment = immediate;
                if (!macho_read_uleb(&cursor, end, &offset)) {
                    return false;
                }
                break;
            case BIND_ADD_ADDRESS:
                if (!move_to(&cursor, end, &offset)) {
                    return false;
                }
                break;
            case BIND_ONCE:
                count = 1;
                break;
            case BIND_ONCE_SKIP:
                count = 1;
                if (!macho_read_uleb(&cursor, end, &skip)) {
                    return false;
                }
                break;
            case BIND_ONCE_SCALED:
                count = 1;
                skip = immediate * sizeof(uintptr_t);
                break;
            case BIND_REPEAT_SKIP:
                if (!macho_read_uleb(&cursor, end, &count) || !macho_read_uleb(&cursor, end, &skip)) {
                    return false;
                }
                break;
            default:
                return false;
        }
        for (uint64_t i = 0; i < count; ++i) {
            uint8_t *slot = target->slot(target->context, segment, offset);
            if (slot == NULL || type != POINTER_TYPE || ordinal == 0 || ordinal > UINT32_MAX || symbol == NULL) {
                return false;
            }
            const uintptr_t address = target->resolve(target->context, (unsigned)ordinal, symbol);
            if (address == 0 || !advance(&offset, sizeof(address)) || !advance(&offset, skip)) {
                return false;
            }
            memcpy(slot, &address, sizeof(address));
            bound_record = true;
        }
    }
    return lazy && !bound_record;
}
