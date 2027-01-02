#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare whole-process VmPTE at matched launches, without touching the device."""
import argparse
import json
from pathlib import Path
import re
from statistics import median

EXEC = re.compile(r'^host-exec ms=(\d+) host=(\d+) guest=(\d+) .*?loadUs=(\d+).*?beforePtKiB=(-?\d+) ptKiB=(-?\d+) program=(.+)$')
REFRESH = re.compile(r'^host-refresh host=(\d+) startup=([01]) .*?before=(-?\d+) after=(-?\d+) us=(\d+) textOnly=(-?\d+)\b')
EXIT = re.compile(r'^host-exit .*?host=(\d+)\b|^ikernel: .*?, host (\d+)\) (?:ended without notice|shed\b)')
FIELDS = ('preExecKiB', 'execKiB', 'beforeKiB', 'textOnlyKiB', 'afterKiB',
          'textDropKiB', 'linkDropKiB', 'loadUs', 'refreshUs')


def launches(lines):
    # Exec of the real service replaces xpcproxy in the same process.
    active, pending, rows = {}, {}, []
    # startup=0 is logged INSIDE exec before host-exec, startup=1 afterwards.
    for line in lines:
        if line.startswith('host-session-end'):
            break
        if m := EXEC.match(line):
            ms, pid, guest, load, pre, initial = map(int, m.groups()[:6])
            row = dict(program=m[7], host=pid, guest=guest, execMs=ms, loadUs=load,
                       preExecKiB=pre, execKiB=initial)
            if pid in pending:
                row.update(pending.pop(pid))
            rows.append(row)
            active[pid] = row
        elif line.startswith('host-exec '):
            if m := re.search(r' host=(\d+)', line):
                active.pop(int(m[1]), None)
                pending.pop(int(m[1]), None)
        elif m := EXIT.match(line):
            pid = int(m[1] or m[2])
            active.pop(pid, None)
            pending.pop(pid, None)
        elif m := REFRESH.match(line):
            pid, startup, before, after, us, middle = map(int, m.groups())
            row = active.pop(pid, None)
            if not startup:
                pending.pop(pid, None)
                if min(before, after) >= 0:
                    pending[pid] = dict(execRefreshDropKiB=before-after, execRefreshUs=us)
                continue
            if row is None or min(before, after, middle) < 0:
                continue
            row.update(beforeKiB=before, afterKiB=after, textOnlyKiB=middle,
                       textDropKiB=before-middle, linkDropKiB=middle-after, refreshUs=us)
    return rows


def summary(rows, fields):
    return {key: dict(median=median(r[key] for r in rows), total=sum(r[key] for r in rows))
            for key in fields} if rows else {}


def compare(a, b, c=None):
    # One observation per name, no weighting by respawn rate. Do not substitute
    # a later successful launch for a missing first startup measurement.
    def index(rows):
        first = {}
        for row in rows:
            first.setdefault(row['program'], row)
        return {k: r for k, r in first.items() if 'afterKiB' in r
                and min(r['execKiB'], r['preExecKiB']) >= 0 and k != 'xpcproxy'}
    runs = {'a': a, 'b': b}
    if c is not None:
        runs['c'] = c
    groups = {key: index(rows) for key, rows in runs.items()}
    names = sorted(set.intersection(*(set(group) for group in groups.values())))
    result = {'matchedNames': len(names)}
    for key, rows in runs.items():
        selected = groups[key]
        proxy = [r for r in rows if r['program'] == 'xpcproxy' and r['execKiB'] >= 0]
        group = [selected[n] for n in names]
        refreshed = [r for r in rows if 'execRefreshDropKiB' in r]
        result[key] = dict(eligibleNames=len(selected), proxyCount=len(proxy),
                           proxyMedianKiB=median(r['execKiB'] for r in proxy) if proxy else None,
                           execRefreshCount=len(refreshed),
                           execRefresh=summary(refreshed, ('execRefreshDropKiB', 'execRefreshUs')),
                           matchedExecRefreshCount=sum('execRefreshDropKiB' in r for r in group),
                           matched=summary(group, FIELDS))
        if key != 'a':
            result[key]['afterDeltaVsAKiB'] = {
                n: selected[n]['afterKiB'] - groups['a'][n]['afterKiB'] for n in names}
    return result


def live(rows, sample):
    # Use a boot log captured BEFORE the live sample, never a later refresh.
    lookup = {(r['host'], r['guest'], r['execMs'], r['program']): r for r in rows}
    matched = []
    for p in sample['processes']:
        r = lookup.get((p['host'], p['guest'], p['execMs'], p['program']))
        if r and 'afterKiB' in r and r['execKiB'] == p['execKiB']:
            matched.append(dict(r, liveKiB=p['liveKiB'], growthKiB=p['liveKiB'] - r['afterKiB']))
    return dict(matched=len(matched), totals=summary(matched, ('execKiB', 'afterKiB', 'liveKiB', 'growthKiB')),
                processes=sorted(matched, key=lambda r: -r['growthKiB']))


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('a', type=Path, help='first boot log, or log immediately before live sample')
    ap.add_argument('b', type=Path, help='second boot log')
    ap.add_argument('--restore', type=Path, help='optional third run for A/B/A comparison')
    ap.add_argument('--live', type=Path, help='measure_macos_tables JSON corresponding to a')
    args = ap.parse_args()
    with args.a.open(errors='replace') as f, args.b.open(errors='replace') as g:
        a, b = launches(f), launches(g)
    c = None
    if args.restore:
        with args.restore.open(errors='replace') as f:
            c = launches(f)
    result = compare(a, b, c)
    if args.live:
        result['live'] = live(a, json.loads(args.live.read_text()))
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()
