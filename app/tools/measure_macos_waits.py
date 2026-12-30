#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Summarize slow Mach calls on the main thread of a guest application."""
import argparse
from collections import Counter, defaultdict
from dataclasses import dataclass
from pathlib import Path
import re
import sys


EXEC = re.compile(r'^host-exec ms=(\d+) host=(\d+) guest=(\d+) .* program=(.+)$')
MSG = re.compile(
    r'^host-msg us=(\d+) host=(\d+) tid=(\d+) op=([123]) sent=(\d+) to=(-?\d+) sendUs=(\d+) '
    r'from=(-?\d+) received=(\d+) recvUs=(\d+) result=(\d+)$')


@dataclass(frozen=True)
class Image:
    start: int
    host: int
    guest: int
    name: str


@dataclass(frozen=True)
class Call:
    offset: int
    op: int
    sent: int
    destination: str
    send_us: int
    source: str
    received: int
    receive_us: int
    result: int

    @property
    def total(self):
        return self.send_us + self.receive_us


def samples(lines, window_ms=10000, host=None):
    programs, names = {}, {0: 'kernel', -1: '?'}
    for line in lines:
        line = line.rstrip('\r\n')
        if line.startswith('host-session-end '):
            programs.clear()
            names = {0: 'kernel', -1: '?'}
        elif match := EXEC.fullmatch(line):
            ms, pid, guest, name = match.groups()
            programs[int(pid)] = Image(int(ms) * 1000, int(pid), int(guest), name)
            names[int(guest)] = f'{name}({guest})'
        elif match := MSG.fullmatch(line):
            us, pid, tid, op, sent, to, send_us, src, received, recv_us, result = map(int, match.groups())
            # A re-exec can reuse both IDs. Do not assign a wait from a
            # previous image or a rotated log to the current executable.
            image = programs.get(pid)
            if pid != tid or image is None or (host is not None and pid != host):
                continue
            delta = us - image.start
            if delta < 0 or delta + send_us + recv_us > window_ms * 1000:
                continue
            yield image, Call(delta, op, sent, names.get(to, str(to)), send_us,
                              names.get(src, str(src)), received, recv_us, result)


def summary(rows, show_receives=False):
    grouped = defaultdict(list)
    for image, call in rows:
        if call.op != 2 or show_receives:
            grouped[image].append(call)
    for image, calls in grouped.items():
        # Separate receive-only calls. Even a successful receive can mean
        # the event loop was simply waiting for input.
        total = sum(c.total for c in calls if c.op != 2)
        yield (f'{image.name} host={image.host} guest={image.guest} startMs={image.start // 1000} '
               f'slowSendCalls={sum(c.op != 2 for c in calls)} withReceiveMs={total / 1000:.2f}')
        buckets = Counter()
        for call in sorted(calls, key=lambda c: c.offset):
            if call.op != 2:
                buckets[call.destination] += call.total
            kind = {1: 'send', 2: 'receive', 3: 'send+receive'}[call.op]
            yield (f'  +{call.offset/1000:.2f}ms {kind} '
                   f'sent={call.sent} to={call.destination} sendMs={call.send_us/1000:.2f} '
                   f'from={call.source} received={call.received} receiveMs={call.receive_us/1000:.2f} '
                   f'result={call.result:#x}')
        for name, value in buckets.most_common():
            yield f'  destination={name} totalMs={value / 1000:.2f}'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('log', type=Path, help='honguo-boot.log recorded with --time-guest')
    parser.add_argument('--host', type=int, help='only this host PID')
    parser.add_argument('--window-ms', type=int, default=10000, help='interval from host-exec, default 10000')
    parser.add_argument('--receives', action='store_true', help='also list receive-only calls (may include idle time)')
    args = parser.parse_args()
    if args.window_ms <= 0:
        parser.error('window must be positive')
    try:
        with args.log.open(encoding='utf-8', errors='replace') as stream:
            found = False
            for line in summary(samples(stream, args.window_ms, args.host), args.receives):
                print(line)
                found = True
            if not found:
                print('no matching slow Mach calls with an exec record', file=sys.stderr)
                return 1
    except OSError as error:
        parser.error(str(error))
    return 0


if __name__ == '__main__':
    sys.exit(main())
