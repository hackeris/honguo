# SPDX-License-Identifier: GPL-3.0-or-later
import importlib.util
from pathlib import Path
import unittest

spec = importlib.util.spec_from_file_location(
    'guard', Path(__file__).resolve().parents[3] / 'tools/measure_macos_guard.py')
guard = importlib.util.module_from_spec(spec)
spec.loader.exec_module(guard)

START = 'host-exec ms=20 host=42 guest=4 loadUs=6 program=A B\n'
MEM = 'host-memory KiB free=1 tables=200 stopped=0 ms=100\n'
END = MEM.replace('ms=100', 'ms=150000')
DEATH = 'ikernel: jetsam: pid 4 (/a/A B, host 42) shed at memory level 20, table guard\n'
NEXT = START.replace('ms=20', 'ms=120020').replace('host=42', 'host=43')


class GuardTest(unittest.TestCase):
    def test_instance_and_spacing(self):
        before = START + MEM
        report = guard.measure(before, before + DEATH + NEXT + NEXT + END + DEATH)
        self.assertEqual(report['guardDeaths'], 1)
        self.assertEqual(report['laterSameNameExec'], 1)
        self.assertEqual(report['medianStartSpacingMs'], 120000)

    def test_reexec_and_unmatched(self):
        for stale in [START.replace('A B', 'xpcproxy'), START.replace('guest=4', 'guest=9'),
                      START + 'host-exit ms=40 host=42 guest=4 status=0\n']:
            before = stale + MEM
            report = guard.measure(before, before + DEATH + NEXT + END)
            self.assertEqual(report['matchedDeaths'], 0)
            self.assertEqual(report['laterSameNameExec'], 0)

    def test_boundaries(self):
        for after in [MEM, START + MEM + END, MEM + 'host-session-end ms=201\n' + END]:
            with self.assertRaises(ValueError):
                guard.measure(MEM, after)
