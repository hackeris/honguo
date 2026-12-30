# SPDX-License-Identifier: GPL-3.0-or-later
import importlib.util
from pathlib import Path
import unittest

SPEC = importlib.util.spec_from_file_location(
    'measure_macos', Path(__file__).resolve().parents[3] / 'tools/measure_macos.py')
measure = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(measure)


class MemorySample(unittest.TestCase):
    def test_uid(self):
        self.assertEqual(measure.bundle_uid('{"uid": 55,"child":{"uid":-1}}'), 55)
        for text in ('', '{"uid":0}', '{"uid":55,"child":{"uid":77}}'):
            with self.assertRaises(ValueError):
                measure.bundle_uid(text)

    def test_churn(self):
        raw = iter([
            '{"uid": 55}',
            '10:00:01\n55 22 99 [app]\n55 23 55 [old]\n55 24 33 [go]\n'
            '66 42 123 [unrelated]\n55 12 0 [gone]\nPageTables:    17 kB\n',
            'Total Memory Usage by PID:\n'
            '22 38(3 in SwapPss) kB   9 kB 0 app\n'
            '23 50(5 in SwapPss) kB  11 kB 0 old\n'
            '24 99(0 in SwapPss) kB  44 kB 0 go\n'
            '42 22(0 in SwapPss) kB   0 kB 0 unrelated\n'
            '22 38(3 in SwapPss) kB   9 kB 0 app\n',
            '10:00:02\n55 22 99 [app]\n55 24 88 [other]\n55 25 70 [new app]\n'
            'PageTables: 19 kB\n',
            'Pid:\t22\nUid:\t55 55 55 55\nVmPTE:\t4 kB\n'
            'Pid:\t24\nUid:\t99 99 99 99\nVmPTE:\t8 kB\n',
        ])
        report = measure.sample(lambda cmd: next(raw))
        self.assertEqual(report['before'], 3)
        self.assertEqual(report['after'], 3)
        self.assertEqual(report['changed'], 1)
        self.assertEqual(report['residentPssKiB'], 80)
        self.assertEqual(report['stableResidentPssKiB'], 35)
        self.assertEqual(report['swapPssKiB'], 8)
        self.assertEqual(report['totalPssKiB'], 88)
        self.assertEqual(report['stableTotalPssKiB'], 38)
        self.assertEqual(report['glKiB'], 20)
        self.assertEqual(report['appPageTablesKiB'], 4)
        self.assertEqual(report['pteSamples'], 1)
        self.assertEqual(report['systemAfterKiB']['PageTables'], 19)
        old, app = report['processes']
        self.assertFalse(old['stable'])
        self.assertIsNone(old['pageTablesKiB'])
        self.assertTrue(app['stable'])
        self.assertEqual((app['pid'], app['pageTablesKiB']), (22, 4))
        self.assertNotIn("unrelated", str(report))

    def test_page_tables_without_pss(self):
        raw = iter([
            '{"uid": 55}', '10:01:01\n55 11 500 [front]',
            '11 500(10 in SwapPss) kB 50 kB 0 front',
            '10:01:03\n55 11 400 [front]\n55 12 100 [helper]',
            'Pid: 12\nUid: 55 55 55 55\nVmPTE: 24 kB\n',
        ])
        report = measure.sample(lambda cmd: next(raw))
        self.assertEqual((report['pssSamples'], report['pteSamples']), (1, 1))
        self.assertEqual(report['residentPssKiB'], 490)
        self.assertEqual(report['processes'][1], {
            'name': 'helper', 'pid': 12, 'stable': False, 'pageTablesKiB': 24,
        })

    def test_bad_output(self):
        with self.assertRaises(ValueError):
            measure.usage("permission denied", {22: "app"})
        with self.assertRaises(ValueError):
            measure.usage("22 30(35 in SwapPss) kB 3 kB 0 app", {22: "app"})


if __name__ == "__main__":
    unittest.main()
