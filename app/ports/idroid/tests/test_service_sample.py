# SPDX-License-Identifier: GPL-3.0-or-later
import importlib.util
from pathlib import Path
import unittest

SPEC = importlib.util.spec_from_file_location(
    'measure_macos_services', Path(__file__).resolve().parents[3] / 'tools/measure_macos_services.py')
services = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(services)


def run(name, pid, guest, ms):
    return f'host-exec ms={ms} host={pid} guest={guest} loadUs=9 program={name}\n'


def death(name, pid, guest):
    return f'ikernel: pid {guest} (/usr/bin/{name}, host {pid}) ended without notice: host signal 9\n'


def memory(ms, stopped=0):
    return (f'host-memory KiB free=321 available=3999 anon=200 tables=992 kernel=123 '
            f'stopped={stopped} reason=- baseTables=100 ms={ms}\n')


class ServiceSample(unittest.TestCase):
    def test_cutoff(self):
        start = run('Finder', 1, 1, 300)
        trace = [death('skip', 2, 2), start, memory(400), run('xpcproxy', 2, 2, 520),
                 run('one', 2, 2, 538), run('one', 2, 2, 539), death('one', 2, 2),
                 run('one', 2, 9, 658), run('idroid-mac-input', 3, 3, 775),
                 'ikernel: pid 9 (/usr/bin/one, host 2) ended by pid 1 (launchd): signal 9\n',
                 memory(1295), death('two', 10, 10), memory(1390), death('skip', 11, 11)]
        sample = services.measure(trace, 'Finder', 1)
        self.assertEqual(sample['elapsedMs'], 1090)
        self.assertEqual(sample['programStarts'], 4)
        self.assertEqual(sample['unannouncedSignal9'], 2)
        self.assertEqual(sample['programs'][0], dict(name='one', starts=2, unannouncedSignal9=1))
        self.assertEqual(sample['programs'][1], dict(name='two', starts=0, unannouncedSignal9=1))
        self.assertEqual(sample['systemSamples'], 3)
        self.assertEqual(sample['milestonesMs']['idroid-mac-input'], 475)

    def test_incomplete(self):
        launch = run('Finder', 1, 1, 99)
        for sequence in ([], [launch], [memory(1100)], [launch, memory(200), run('x', 9, 9, 1400)],
                         [launch, memory(1100, 1)], [launch, 'host-session-end ms=301', launch, memory(1200)]):
            with self.assertRaises(ValueError):
                services.measure(sequence, 'Finder', 1)
        with self.assertRaises(ValueError):
            services.measure([launch, memory(100)], 'Finder', 0)
