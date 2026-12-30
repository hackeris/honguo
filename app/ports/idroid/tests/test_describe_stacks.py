# SPDX-License-Identifier: GPL-3.0-or-later
import importlib.util
from pathlib import Path
import struct
import unittest

SPEC = importlib.util.spec_from_file_location(
    'describe_macos_stacks', Path(__file__).resolve().parents[3] / 'tools/describe_macos_stacks.py')
stacks = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(stacks)


def fixture():
    data = bytearray(384)
    data[:16] = stacks.MAGIC
    struct.pack_into('<QQ', data, 0x88, 192, 2)
    stacks.TEXT.pack_into(data, 192, 0x2000, 0x10, 256)
    stacks.TEXT.pack_into(data, 224, 0x1000, 0x10, 288)
    data[256:266] = b'/lib/late\0'
    data[288:299] = b'/lib/early\0'
    return data


class StackDescriptions(unittest.TestCase):
    def test_exact_ranges(self):
        modules = stacks.Modules(fixture())
        self.assertEqual(modules.describe('0x1000'), '0x1000 [early+0x0]')
        self.assertEqual(modules.describe('0x200f'), '0x200f [late+0xf]')
        for value in ('0', '0xfff', '0x1010', '0x1fff', '0x2010', '0x100000000'):
            self.assertEqual(modules.describe(value), value)

    def test_only_the_requested_guest(self):
        header = 'ikernel: thread 42 (/App W pid 6): in a call pc 0x1000 lr 0x1020 x16 -47 x0 0x1000'
        lines = [
            '  frame  0 0x1000', header.replace('42', '43'), '  frame  0 0x2000',
            header, '  frame  0 0x2008', '  frame  1 0x3000', '  host frame 2 0x2008',
            '  frame  3 0x1000', 'host-memory KiB']
        self.assertEqual(list(stacks.frames(lines, stacks.Modules(fixture()), 42)), [
            header.replace('pc 0x1000', 'pc 0x1000 [early+0x0]'),
            '  frame  0 0x2008 [late+0x8]', '  frame  1 0x3000'])

    def test_pending_receive_needs_matching_contiguous_thread_and_session(self):
        header = 'ikernel: thread 42 (/A pid 6): in a call pc 0 lr 0 x16 -47'
        peer = 'host-exec ms=100 host=23 guest=9 loadUs=10 program=Server'
        wait = 'host-receive tid=42 waitUs=32001 port=13 sent=24 to=9'
        frame = '  frame  0 0x1000'
        lines = [peer, wait, header.replace('42', '41'), wait, header, frame, wait, wait,
                 header, wait.replace('42', '41'), header, 'host-memory KiB', wait,
                 peer.replace('Server', 'New Server'), header, wait,
                 'host-session-end status=0', header, wait, peer, 'host-runtime reserved=0',
                 header, wait.replace('to=9', 'to=-1'), header, wait]
        matches = list(stacks.frames(lines, stacks.Modules(fixture()), 42))
        self.assertEqual([s for s in matches if 'host-receive' in s], [
            '  ' + wait + ' lastExec=Server', '  ' + wait + ' lastExec=New Server',
            '  ' + wait, '  ' + wait.replace('to=9', 'to=-1'), '  ' + wait])

    def test_invalid_cache(self):
        for data in (b'', bytes(400), fixture()[:120], fixture()[:248], fixture()[:298]):
            with self.assertRaises(ValueError):
                stacks.Modules(data)
        for address, size, path in ((0x100f, 3, 256), (0x2000, 0, 256), (0x2000, 1, 512),
                                    (0x2000, 1, 257), (2**64 - 1, 5, 256)):
            data = fixture()
            stacks.TEXT.pack_into(data, 192, address, size, path)
            with self.assertRaises(ValueError):
                stacks.Modules(data)
