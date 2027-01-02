# SPDX-License-Identifier: GPL-3.0-or-later
import importlib.util
from pathlib import Path
import unittest

spec = importlib.util.spec_from_file_location(
    'measure_macos_tables', Path(__file__).resolve().parents[3] / 'tools/measure_macos_tables.py')
tables = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tables)


class TableSamples(unittest.TestCase):
    def setUp(self):
        self.start = 'host-exec ms=1 host=42 guest=4 loadUs=1 ptKiB=600 program=DeepSeek Harness\n'

    def test_latest_exec(self):
        live = tables.snapshot(self.start + self.start.replace('ms=1', 'ms=2'))
        report = tables.report(live, live, {42: 750, 43: 900})
        self.assertEqual((report['matched'], report['sampled']), (1, 2))
        self.assertEqual(report['processes'][0]['deltaKiB'], 150)
        self.assertEqual(report['processes'][0]['execMs'], 2)
        self.assertEqual(report['processes'][0]['program'], 'DeepSeek Harness')

    def test_discard_changed_instances(self):
        before = tables.snapshot(self.start)
        for event in ['host-exit ms=3 host=42 guest=4 status=0', 'host-session-end ms=4',
                      'ikernel: jetsam: pid 4 (/usr/libexec/a, host 42) shed',
                      'ikernel: pid 4 (/a, host 42) ended without notice: host signal 9',
                      self.start.replace('ms=1', 'ms=3'), self.start.replace('guest=4', 'guest=5')]:
            after = tables.snapshot(self.start + event)
            self.assertEqual(tables.report(before, after, {42: 750})['matched'], 0, event)
