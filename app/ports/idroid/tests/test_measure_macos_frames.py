# SPDX-License-Identifier: GPL-3.0-or-later

import importlib.util
from pathlib import Path
import unittest

SCRIPT = Path(__file__).resolve().parents[3] / 'tools/measure_macos_frames.py'
spec = importlib.util.spec_from_file_location('measure_macos_frames', SCRIPT)
frames = importlib.util.module_from_spec(spec)
spec.loader.exec_module(frames)


class DesktopFramesTest(unittest.TestCase):
    def test_wall_and_compositor_time_are_distinct_clocks(self):
        wall = 1798898660000
        base = 51490 * frames.SECOND
        log = (f'ohos-present ms={wall + 1200} frames=32 periodMs=1000 monoNs={base + 1200 * frames.MS}\n'
               f'ohos-present ms={wall + 2200} frames=99 periodMs=1000 monoNs={base + 2200 * frames.MS}\n')
        raw = (f'begin {wall}\nend {wall + 2000}\n surface [macos-gpu-displaySurface]:\n'
               f'{base - 1}:{base - 1}\n'
               f'{base + 1}:{base + 1}\n{base + 3 * frames.MS}:{base + 4 * frames.MS}\n'
               f'{base + 2 * frames.SECOND}:{base + 2 * frames.SECOND}\n0:0\n')
        trace = [
            (base - frames.MS, 'drawn', (base, base, base, base, base + 2 * frames.MS, base, base)),
            (base + frames.MS, 'pending', (base + frames.MS,) * 7),
        ]
        result = frames.measure(raw, frames.SURFACES['direct'], frames.content_samples('direct', log), trace)
        self.assertEqual(result['composition']['frames'], 2)
        self.assertEqual(result['newContent'], {'frames': 32, 'coveredMs': 1000.0, 'fps': 32.0})
        self.assertEqual(result['trace']['hostPostToCopyP95Ms'], 2.0)
        self.assertEqual(result['trace']['states'], {'drawn': 1, 'pending': 1})

    def test_panel_counts_decodes_and_uses_epoch_for_clock_offset(self):
        raw = ('1798898662.609682813 54750 63289 I A00000/app.hackeris.honguo/HonguoPanel: '
               'ms=51493604 periodUs=2212909 decoded=22 presented=32 failed=0\n')
        self.assertEqual(frames.content_samples('panel', raw),
                         [(1798898662609682813, 51493604000000, 2212909000, 22)])

    def test_saturated_history_is_not_an_exact_fps_measurement(self):
        raw = ' surface [macos-displaySurface]:\n20:21\n30:31\n'
        result = frames.compositor_sample(raw, frames.SURFACES['panel'], 10, 40)
        self.assertTrue(result['historyTruncated'])
        self.assertIsNone(result['fps'])


if __name__ == '__main__':
    unittest.main()
