#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare guest service starts and unannounced host SIGKILLs at a fixed boot milestone.

The window begins at a program's first host-exec record and ends at the
first host-memory record at or after the requested duration. Death records
have no timestamp. Count them by log position and never infer OOM or an
exact lifetime. A truncated window is an error, not a quiet session.
"""
import argparse
from collections import Counter
import json
from pathlib import Path
import re
import sys


EXEC = re.compile(r'^host-exec ms=(\d+) host=(\d+) guest=(\d+) .* program=(.+)$')
KILL = re.compile(r'^ikernel: pid (\d+) \((.+), host (\d+)\) ended without notice: host signal 9$')
MEMORY = re.compile(r'^host-memory KiB free=(\d+) available=(\d+) .*?tables=(\d+) .*?stopped=(\d+) .*?ms=(\d+)$')


def measure(lines, milestone='idroid-mac-input', seconds=60):
    if seconds < 1:
        raise ValueError("seconds must be positive")
    since = end = None
    started, lost = Counter(), Counter()
    launched = {}
    seen = set()
    samples = []
    for raw in lines:
        line = raw.rstrip('\r\n')
        if line.startswith("host-session-end "):
            break
        if m := EXEC.match(line):
            ms, host, guest, name = m.groups()
            if name not in launched:
                launched[name] = int(ms)
            if since is None and name == milestone:
                since = int(ms)
            # xpcproxy usually becomes the service in the same process.
            # Count distinct instances of each executable, not spawn totals.
            key = (host, guest, name)
            if since is not None and key not in seen and name != 'xpcproxy':
                started[name] += 1
            seen.add(key)
        elif since is not None and (m := KILL.match(line)):
            # The exec may precede the window. A process can also die during
            # spawn before host-exec. Use the path from the actual death.
            name = m[2].rsplit('/', 1)[-1]
            lost[name] += 1
        elif since is not None and (m := MEMORY.match(line)):
            free, available, tables, stopped, ms = map(int, m.groups())
            if stopped:
                raise ValueError("session stopped under memory pressure before sampling finished")
            if ms >= since:
                samples.append((free, available, tables))
            if ms >= since + seconds * 1000:
                end = ms
                break
    if since is None:
        raise ValueError(f"no host-exec for {milestone}")
    if end is None:
        raise ValueError(f"incomplete {seconds}s window after {milestone}")
    order = sorted(started.keys() | lost.keys(), key=lambda n: (-lost[n], -started[n], n))
    return {
        'milestone': milestone, 'elapsedMs': end - since,
        'milestonesMs': {n: launched[n] - since for n in ('Finder', 'Dock', 'idroid-mac-input') if n in launched},
        'programStarts': sum(started.values()), 'unannouncedSignal9': sum(lost.values()),
        'systemSamples': len(samples), 'minFreeKiB': min(s[0] for s in samples),
        'minAvailableKiB': min(s[1] for s in samples), 'peakPageTablesKiB': max(s[2] for s in samples),
        'programs': [{'name': n, 'starts': started[n], 'unannouncedSignal9': lost[n]} for n in order],
    }


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('log', type=Path)
    p.add_argument('--after', default='idroid-mac-input', help='first executable to include')
    p.add_argument('--seconds', type=int, default=60)
    args = p.parse_args()
    try:
        with args.log.open(encoding='utf-8', errors='replace') as log:
            report = measure(log, args.after, args.seconds)
    except (OSError, ValueError) as error:
        print(f"Cannot measure services: {error}", file=sys.stderr)
        return 1
    print(json.dumps(report, indent=2, ensure_ascii=False))
    return 0


if __name__ == '__main__':
    sys.exit(main())
