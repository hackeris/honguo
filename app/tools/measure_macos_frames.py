#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Measure repeated window drags in an already logged-in Honguo desktop."""

import argparse
from bisect import bisect_left
from collections import Counter
import json
import math
import os
from pathlib import Path
import re
import subprocess
import sys

BUNDLE = 'app.hackeris.honguo'
GPU_LOG = '/data/storage/el2/base/haps/entry/files/honguo-gpu.log'
SURFACES = {'direct': 'macos-gpu-displaySurface', 'panel': 'macos-displaySurface'}
MS = 1_000_000
SECOND = 1000 * MS

DIRECT = re.compile(r'^ohos-present ms=(\d+) frames=(\d+) periodMs=(\d+) monoNs=(\d+)$', re.M)
PANEL = re.compile(
    r'^\s*(\d+)\.(\d{9}) .+HonguoPanel: ms=(\d+) periodUs=(\d+) decoded=(\d+)\b', re.M
)
TRACE = re.compile(
    r'^gpu-host: frame: op=(?:swap|present) surface=[1-9]\d* swap_ns=(\d+) '
    r'.*? state=(\w+) result=\S+ ns=((?:\d+,){6}\d+)$', re.M
)


def percentile_ms(values, percent):
    if not values:
        return None
    return round(sorted(values)[math.ceil(len(values) * percent / 100) - 1] / MS, 2)


def content_samples(mode, log):
    """Return wall clock, monotonic clock, sample length and new content frames."""
    if mode == 'direct':
        return [(wall * MS, mono, period * MS, count)
                for wall, count, period, mono in
                (map(int, row) for row in DIRECT.findall(log))]
    return [(seconds * SECOND + fraction, mono * MS, period * 1000, count)
            for seconds, fraction, mono, period, count in
            (map(int, row) for row in PANEL.findall(log))]


def compositor_sample(raw, surface, begin, end):
    if f'surface [{surface}]:' not in raw:
        raise ValueError(f'RenderService has no FPS records for {surface}')
    history = [(int(queued), int(presented)) for queued, presented in
               re.findall(r'^(\d+):(\d+)$', raw, re.M)]
    if not history:
        raise ValueError(f'RenderService returned an empty history for {surface}')
    available = sorted({presented for _, presented in history if presented})
    times = [stamp for stamp in available if begin <= stamp < end]
    if not times:
        raise ValueError(f'No {surface} presentations during the drag')
    # The ring can fill on a high-refresh display. Its oldest timestamp
    # must cover the start, unless the dump still contains empty rows.
    truncated = all(queued for queued, _ in history) and available[0] > begin
    gaps = [later - earlier for earlier, later in zip(times, times[1:])]
    peak = max((bisect_left(times, stamp + SECOND) - index for index, stamp in enumerate(times)
                if stamp + SECOND <= end), default=None)
    return {
        'frames': len(times),
        'fps': None if truncated else round(len(times) * SECOND / (end - begin), 1),
        'peakOneSecondFrames': None if truncated else peak,
        'historyTruncated': truncated,
        'gapP95Ms': percentile_ms(gaps, 95),
    }


def frame_trace(log):
    return [(int(guest), state, tuple(map(int, stages.split(','))))
            for guest, state, stages in TRACE.findall(log)]


def trace_sample(trace, begin, end):
    rows = [(guest, state, times) for guest, state, times in trace if begin <= times[0] < end]
    if not rows:
        return None
    enqueued = sorted({guest for guest, _, times in rows if 0 < guest <= times[0]})
    updates = [later - earlier for earlier, later in zip(enqueued, enqueued[1:])]
    transport = [times[0] - guest for guest, _, times in rows if 0 < guest <= times[0]]
    drawn = [times for _, state, times in rows if state == 'drawn' and 0 < times[3] <= times[4]]
    copies = [times[4] - times[3] for times in drawn]
    return {
        'requests': len(rows), 'states': dict(Counter(state for _, state, _ in rows)),
        'guestEnqueueGapP50Ms': percentile_ms(updates, 50),
        'guestEnqueueGapP95Ms': percentile_ms(updates, 95),
        'guestToHostP95Ms': percentile_ms(transport, 95),
        'hostPostToCopyP50Ms': percentile_ms(copies, 50),
        'hostPostToCopyP95Ms': percentile_ms(copies, 95),
    }


def measure(raw, surface, samples, trace):
    boundaries = dict(re.findall(r'^(begin|end) (\d{13})$', raw, re.M))
    if boundaries.keys() != {'begin', 'end'}:
        raise ValueError('The drag did not return both device timestamps')
    begin, end = (int(boundaries[key]) * MS for key in ('begin', 'end'))
    if end <= begin:
        raise ValueError('The device clock did not advance during the drag')
    nearby = [(wall, mono) for wall, mono, _, _ in samples if begin - 2 * SECOND <= wall <= end + 2 * SECOND]
    if not nearby:
        raise ValueError('No current clock sample from the selected presentation path')
    offsets = sorted(wall - mono for wall, mono in nearby)
    if offsets[-1] - offsets[0] > 10 * MS:
        raise ValueError('Device clocks diverged during the drag')
    offset = offsets[len(offsets) // 2]
    start_mono, end_mono = begin - offset, end - offset
    full = [(span, count) for _, mono, span, count in samples
            if span > 0 and start_mono <= mono - span and mono <= end_mono]
    span = sum(duration for duration, _ in full)
    count = sum(frames for _, frames in full)
    return {
        'beginEpochMs': begin // MS, 'elapsedMs': (end - begin) // MS,
        'composition': compositor_sample(raw, surface, start_mono, end_mono),
        'newContent': {'frames': count, 'coveredMs': round(span / MS, 1),
                       'fps': round(count * SECOND / span, 1) if span else None},
        'trace': trace_sample(trace, start_mono, end_mono),
    }


def run(args):
    sdk = Path(os.environ.get('DEVECO_SDK_HOME', '/apps/harmony/sdk'))
    executable = os.environ.get('HDC', str(sdk / 'default/openharmony/toolchains/hdc'))

    def hdc(*command, check=True):
        return subprocess.run([executable, '-t', args.target, *command], text=True,
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                              timeout=18, check=check).stdout

    def processes():
        tasks = {}
        for line in hdc('shell', 'ps -A -o pid,comm,args').splitlines():
            fields = line.split(maxsplit=2)
            if len(fields) != 3 or not fields[0].isdigit():
                continue
            pid, name, command = fields
            if name.strip('[]') == 'WindowServer' or command.startswith(BUNDLE + ':Native_libhonguo_graphics'):
                tasks[pid] = name
        return tasks

    before = processes()
    if len(before) != 2 or not any(name.strip('[]') == 'WindowServer' for name in before.values()):
        raise ValueError('Expected one running WindowServer and Honguo graphics process')
    args.output.mkdir(parents=True)
    surface = SURFACES[args.mode]
    start, end = args.start, args.end
    captures = []
    for trial in range(1, args.runs + 1):
        x1, y1 = start
        x2, y2 = end
        raw = hdc('shell', "printf 'begin '; date +%s%3N; "
                  f'uinput -D 0 -M -g {x1} {y1} {x2} {y2} {args.duration_ms} && '
                  f'{{ printf "end "; date +%s%3N; }} && hidumper -s RenderService -a "{surface} fps"')
        (args.output / f'drag-{trial:02d}.log').write_text(raw, encoding='utf-8')
        captures.append((start, end, raw))
        start, end = end, start
    panel = ''
    if args.mode == 'panel':
        panel = hdc('shell', 'hilog -x -t app -T HonguoPanel -v epoch -v nsec')
        (args.output / 'panel.log').write_text(panel, encoding='utf-8')
    logs = []
    for suffix in ('.previous', ''):
        path = args.output / ('gpu.log' + suffix)
        response = hdc('file', 'recv', '-b', BUNDLE, GPU_LOG + suffix, str(path), check=False)
        if path.is_file():
            logs.append(path.read_text(encoding='utf-8', errors='replace'))
        elif not suffix:
            raise ValueError(f'Cannot read the GPU diagnostic log. {response.strip()}')
    if processes() != before:
        raise ValueError('The guest desktop or graphics process changed during capture')
    gpu = '\n'.join(logs)
    wsi = re.findall(r"a window's swapchain presents with ([A-Z_]+),", gpu)
    samples = content_samples(args.mode, gpu if args.mode == 'direct' else panel)
    trace = frame_trace(gpu)
    runs = []
    for start, end, raw in captures:
        result = measure(raw, surface, samples, trace)
        if args.require_trace and result['trace'] is None:
            raise ValueError('Frame trace is missing. Enable gpu_frame_trace before starting the desktop')
        runs.append({'from': start, 'to': end, **result})
    report = {'mode': args.mode, 'surface': surface, 'presentMode': wsi[-1] if wsi else None,
              'processes': before, 'runs': runs}
    result = json.dumps(report, indent=2) + '\n'
    (args.output / 'report.json').write_text(result, encoding='utf-8')
    print(result, end='')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('target', help='HDC device target')
    parser.add_argument('output', type=Path, help='new directory for logs and report.json')
    parser.add_argument('--mode', choices=SURFACES, required=True)
    parser.add_argument('--from', dest='start', nargs=2, type=int, required=True, metavar=('X', 'Y'))
    parser.add_argument('--to', dest='end', nargs=2, type=int, required=True, metavar=('X', 'Y'))
    parser.add_argument('--runs', type=int, default=4)
    parser.add_argument('--duration-ms', type=int, default=5000)
    parser.add_argument('--require-trace', action='store_true')
    args = parser.parse_args()
    if min(*args.start, *args.end) < 0 or args.start == args.end:
        parser.error('Coordinates must be distinct nonnegative device points')
    if not 1 <= args.runs <= 12 or not 1000 <= args.duration_ms <= 5000:
        parser.error('Use 1 to 12 drags of 1000 to 5000 ms each')
    try:
        run(args)
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        print(f'Cannot measure desktop frames. {error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
