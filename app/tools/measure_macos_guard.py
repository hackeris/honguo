#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Measure table-guard churn between two copies of one growing boot log."""
import argparse
from collections import Counter, defaultdict, deque
import json
from pathlib import Path
import re
from statistics import median

EXEC = re.compile(r'^host-exec ms=(\d+) host=(\d+) guest=(\d+) .* program=(.+)$')
GUARD = re.compile(r'^ikernel: jetsam: pid (\d+) \((.+), host (\d+)\) shed .*?, table guard\b')
MEM = re.compile(r'^host-memory .*? tables=(\d+) .*? ms=(\d+)$')
EXIT = re.compile(r'^host-exit .*?host=(\d+) guest=(\d+)\b')
LOST = re.compile(r'^ikernel: pid (\d+) \(.+, host (\d+)\) ended without notice: host signal (\d+)')
SHED = re.compile(r'^ikernel: jetsam: pid (\d+) \(.+, host (\d+)\) shed\b')


def measure(before, after):
    # A partial last line may be extended by the next capture.
    if not before or not after.startswith(before):
        raise ValueError('logs rotated, changed session or do not share a prefix')
    lines = after.splitlines(keepends=True)
    samples = [(i, int(m[1]), int(m[2])) for i, line in enumerate(lines)
               if line.endswith('\n') and (m := MEM.match(line))]
    boundary = before.count('\n')
    old = [s for s in samples if s[0] < boundary]
    if not old or not samples or samples[-1][2] <= old[-1][2]:
        raise ValueError('need two distinct memory samples')
    start, _, t0 = old[-1]
    end, _, t1 = samples[-1]
    active, pending = {}, defaultdict(deque)
    deaths, later = Counter(), Counter()
    intervals = []
    proxies = lost = matched = 0
    for i, line in enumerate(lines[:end + 1]):
        if line.startswith('host-session-end'):
            raise ValueError('session ended')
        if m := EXEC.match(line):
            ms, host, guest, name = m.groups()
            active[host, guest] = (name, int(ms))
            if i <= start:
                continue
            proxies += name == 'xpcproxy'
            # One subsequent exec consumes at most one earlier matched death.
            # This measures start-to-start spacing, never time since death.
            if pending[name] and int(ms) > pending[name][0]:
                intervals.append(int(ms) - pending[name].popleft())
                later[name] += 1
        elif m := EXIT.match(line):
            active.pop((m[1], m[2]), None)
        elif m := LOST.match(line):
            active.pop((m[2], m[1]), None)
            lost += i > start and m[3] == '9'
        elif m := SHED.match(line):
            prior = active.pop((m[2], m[1]), None)
            if i > start and (g := GUARD.match(line)):
                name = g[2].rsplit('/', 1)[-1]
                deaths[name] += 1
                if prior and prior[0] == name:
                    matched += 1
                    pending[name].append(prior[1])
    tables = [v for i, v, _ in samples if i >= start]
    return dict(elapsedMs=t1-t0, samples=len(tables), minTablesKiB=min(tables),
                peakTablesKiB=max(tables), endMinusStartKiB=tables[-1]-tables[0],
                guardDeaths=sum(deaths.values()), matchedDeaths=matched, xpcproxy=proxies,
                signal9=lost, laterSameNameExec=len(intervals),
                medianStartSpacingMs=median(intervals) if intervals else None,
                byName={n: dict(deaths=count, later=later[n]) for n, count in deaths.most_common()})


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('before', type=Path)
    parser.add_argument('after', type=Path)
    args = parser.parse_args()
    try:
        print(json.dumps(measure(args.before.read_text(errors='replace'),
                                 args.after.read_text(errors='replace')), indent=2))
    except (ValueError, OSError) as error:
        parser.error(str(error))
