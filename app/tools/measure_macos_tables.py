#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Sample ikernel VmPTE and join stable host/guest exec instances, in KiB."""
import argparse
import json
import re
import subprocess
import tempfile
from pathlib import Path


def snapshot(log):
    live = {}
    for line in log.splitlines():
        event = re.match(r'host-(exec|exit) ms=(\d+) host=(\d+) guest=(\d+)', line)
        if event:
            kind, ms, host, guest = event.groups()
            host = int(host)
            live.pop(host, None)
            info = re.search(r' ptKiB=(\d+) program=(.+)$', line)
            if kind == 'exec' and info:
                live[host] = (ms, int(guest), int(info[1]), info[2])
        elif line.startswith('host-session-end'):
            live.clear()
        elif 'ended without notice' in line or 'jetsam:' in line:
            host = re.search(r', host (\d+)\)', line)
            if host:
                live.pop(int(host[1]), None)
    return live


def report(before, after, samples):
    rows = []
    for pid, pte in samples.items():
        event = before.get(pid)
        if event is None or event != after.get(pid):
            continue
        ms, guest, initial, program = event
        rows.append(dict(host=pid, guest=guest, execMs=int(ms), program=program,
                         execKiB=initial, liveKiB=pte, deltaKiB=pte-initial))
    return dict(sampled=len(samples), matched=len(rows),
                execKiB=sum(r['execKiB'] for r in rows),
                liveKiB=sum(r['liveKiB'] for r in rows),
                processes=sorted(rows, key=lambda r: -r['deltaKiB']))


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--hdc', default='hdc')
    ap.add_argument('--target', required=True)
    ap.add_argument('--bundle', required=True)
    args = ap.parse_args()

    def hdc(*cmd):
        return subprocess.check_output([args.hdc, '-t', args.target, *cmd],
                                       timeout=35, text=True, errors='replace')

    with tempfile.TemporaryDirectory() as work:
        def read_log(name):
            path = Path(work) / name
            hdc('file', 'recv', '-b', args.bundle,
                '/data/storage/el2/base/haps/entry/files/honguo-boot.log', str(path))
            return snapshot(path.read_text(errors='replace'))

        before = read_log('before')
        # Only read status counters of processes belonging to the requested bundle.
        names = hdc('shell', 'ps -A -o PID,NAME')
        prefix = args.bundle + ':Native_libhonguo_ikernel'
        ids = [int(m[1]) for m in re.finditer(
            r'^\s*(\d+)\s+' + re.escape(prefix) + r'\d*[ \t\r]*$', names, re.M)]
        if not ids:
            ap.error('no running ikernel processes for this bundle')
        samples = {}
        for offset in range(0, len(ids), 100):
            group = ' '.join(map(str, ids[offset:offset+100]))
            output = hdc('shell', 'for p in ' + group +
                         '; do if [ -r /proc/$p/status ]; then echo pid=$p; '
                         'grep VmPTE /proc/$p/status 2>/dev/null; fi; done')
            for pid, value in re.findall(r'pid=(\d+)\s+VmPTE:\s+(\d+)', output):
                samples[int(pid)] = int(value)
        result = report(before, read_log('after'), samples)
        if not result['matched']:
            ap.error('no matching exec instances across samples (check log rotation)')
        print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()
