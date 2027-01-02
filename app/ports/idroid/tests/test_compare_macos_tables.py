# SPDX-License-Identifier: GPL-3.0-or-later
import importlib.util
from pathlib import Path
import unittest

spec = importlib.util.spec_from_file_location(
    'compare_macos_tables', Path(__file__).resolve().parents[3] / 'tools/compare_macos_tables.py')
tables = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tables)

START = 'host-exec ms=2 host=42 guest=4 loadUs=6 beforePtKiB=800 ptKiB=600 program=A B'
REFRESH = 'host-refresh host=42 startup=1 published=50 before=900 after=780 us=9 textOnly=800'


class TableComparison(unittest.TestCase):
    def test_reexec_and_duplicates(self):
        rows = tables.launches([START.replace('A B', 'xpcproxy'), START, REFRESH,
                                REFRESH.replace('after=780', 'after=1')])
        self.assertNotIn('afterKiB', rows[0])
        self.assertEqual(rows[1]['textDropKiB'], 100)
        self.assertEqual(rows[1]['linkDropKiB'], 20)
        p = dict(host=42, guest=4, execMs=2, program='A B', execKiB=600, liveKiB=760)
        report = tables.live(rows, dict(processes=[p, dict(p, execMs=1), dict(p, guest=5)]))
        self.assertEqual(report['matched'], 1)
        self.assertEqual(report['processes'][0]['growthKiB'], -20)

    def test_exec_refresh_precedes_next_image(self):
        event = REFRESH.replace('startup=1', 'startup=0')
        proxy = START.replace('A B', 'xpcproxy')
        rows = tables.launches([proxy, event, START.replace('host=42', 'host=13'), START, REFRESH])
        self.assertEqual([r.get('execRefreshDropKiB') for r in rows], [None, None, 120])
        self.assertEqual(rows[-1]['textDropKiB'], 100)
        for boundary in ['host-exit ms=3 host=42 guest=4 status=0', START.replace('loadUs=6', '')]:
            rows = tables.launches([event, boundary, START])
            self.assertNotIn('execRefreshDropKiB', rows[-1])

    def test_missing_or_stale_refresh(self):
        for event in ['host-exit ms=3 host=42 guest=4 status=0', 'host-session-end ms=4',
                      'ikernel: jetsam: pid 4 (/a, host 42) shed',
                      'ikernel: pid 4 (/a, host 42) ended without notice: host signal 9',
                      START.replace('loadUs=6', ''), REFRESH.replace('after=780', 'after=-1')]:
            rows = tables.launches([START, event, REFRESH])
            self.assertNotIn('afterKiB', rows[0], event)

    def test_common_first_launch_only(self):
        a = tables.launches([START, REFRESH, START, REFRESH, START.replace('A B', 'C'), REFRESH])
        b = tables.launches([START, REFRESH.replace('after=780', 'after=790')])
        self.assertEqual(tables.compare(a, b)['b']['afterDeltaVsAKiB'], {'A B': 10})
        self.assertEqual(tables.compare(a, b, tables.launches([START, START, REFRESH]))['matchedNames'], 0)
