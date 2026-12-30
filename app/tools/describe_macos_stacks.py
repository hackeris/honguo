#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Annotate iDroid guest stack records with offsets inside the installed dyld cache."""
import argparse
from bisect import bisect_right
import mmap
from pathlib import Path
import re
import struct
import sys

# The locked 26B131 arm64e cache. The loader uses unslid guest addresses.
MAGIC = b'dyld_v1  arm64e\0'
TEXT_TABLE = 0x88  # dyld_cache_header.imagesTextOffset, imagesTextCount
TEXT = struct.Struct('<16xQII')  # UUID, loadAddress, textSegmentSize, pathOffset
THREAD = re.compile(r'^ikernel: thread (\d+) \(.+ pid \d+\): .* pc (0x[\da-f]+|0) lr (0x[\da-f]+|0) x16 -?\d+\b')
FRAME = re.compile(r'^  frame +\d+ (0x[\da-f]+|0)$')
EXEC = re.compile(r'^host-exec ms=\d+ host=\d+ guest=(\d+) .* program=(.+)$')
PENDING = re.compile(r'^host-receive tid=(\d+) waitUs=\d+ port=\d+ sent=\d+ to=(-?\d+)$')


class Modules:
    def __init__(self, data):
        if data[:16] != MAGIC or len(data) < TEXT_TABLE + 16:
            raise ValueError('expected the main arm64e dyld cache from this installation')
        offset, count = struct.unpack_from('<QQ', data, TEXT_TABLE)
        if offset < TEXT_TABLE + 16 or not 0 < count <= (len(data) - offset) // TEXT.size:
            raise ValueError('invalid imagesText table')
        spans = []
        for index in range(count):
            address, size, path = TEXT.unpack_from(data, offset + index * TEXT.size)
            if not size or address + size > 1 << 64 or path >= len(data):
                raise ValueError('invalid image range or path')
            end = data.find(b'\0', path, path + 4096)
            if end < 0 or data[path] != ord('/'):
                raise ValueError('missing image path')
            name = data[path:end].rsplit(b'/', 1)[-1].decode('utf-8')
            if not name or not name.isprintable():
                raise ValueError('invalid module name')
            spans.append((address, address + size, name))
        spans.sort()
        if any(left[1] > right[0] for left, right in zip(spans, spans[1:])):
            raise ValueError('overlapping image ranges')
        self.spans = spans
        self.starts = [span[0] for span in spans]

    def describe(self, value):
        address = int(value, 16)
        index = bisect_right(self.starts, address) - 1
        if index >= 0:
            start, limit, name = self.spans[index]
            if address < limit:
                return f'{value} [{name}+{address - start:#x}]'
        # The main executable, stubs, and holes between libraries have no match.
        return value


def frames(lines, modules, tid=None):
    selected = None
    names = {}
    for line in lines:
        line = line.rstrip('\r\n')
        if m := THREAD.match(line):
            selected = m[1] if tid is None or int(m[1]) == tid else None
            if selected is not None:
                yield (line[:m.start(2)] + modules.describe(m[2]) + line[m.end(2):m.start(3)]
                       + modules.describe(m[3]) + line[m.end(3):])
        elif selected is not None and (m := FRAME.match(line)):
            yield line[:m.start(1)] + modules.describe(m[1])
        else:
            # Only a contiguous footer from this same thread belongs here.
            # A destination can transfer the right or exec while we wait.
            if (m := PENDING.match(line)) and selected == m[1]:
                name = names.get(m[2])
                yield '  ' + line + (f' lastExec={name}' if name else '')
            elif m := EXEC.match(line):
                names[m[1]] = m[2]
            elif line.startswith(('host-session-end ', 'host-runtime ')):
                names.clear()
            selected = None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('cache', type=Path, help='main dyld_shared_cache_arm64e from the same system')
    parser.add_argument('log', type=Path, help='honguo-boot.log containing macos-stacks output')
    parser.add_argument('--tid', type=int, help='only print this host thread ID')
    args = parser.parse_args()
    try:
        with args.cache.open('rb') as stream, mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as data:
            modules = Modules(data)
        with args.log.open(encoding='utf-8', errors='replace') as stream:
            matched = False
            for line in frames(stream, modules, args.tid):
                print(line)
                matched = True
            if not matched:
                print('no matching guest stacks', file=sys.stderr)
                return 1
    except (OSError, ValueError) as error:
        parser.error(str(error))
    return 0


if __name__ == '__main__':
    sys.exit(main())
