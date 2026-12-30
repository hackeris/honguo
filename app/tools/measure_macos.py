#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Sample Honguo and all its guest processes without retaining unrelated tasks."""
import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import sys

BUNDLE = 'app.hackeris.honguo'
ROW = re.compile(r'^\s*(\d+)\s+(\d+)\(\s*(\d+)\s+in SwapPss\)\s+kB\s+(\d+)\s+kB\b')
VALUES = re.compile(r'^(MemFree|MemAvailable|PageTables|GpuTotalUsed):\s+(\d+) kB', re.M)


def bundle_uid(raw):
    uids = {int(s) for s in re.findall(r'"uid"\s*:\s*(\d+)', raw) if int(s) > 0}
    if len(uids) != 1:
        raise ValueError("Cannot identify the installed Honguo UID")
    return uids.pop()


def members(raw, uid):
    tasks = {}
    for line in raw.splitlines():
        items = line.split(None, 3)
        if len(items) != 4 or items[0] != str(uid):
            continue
        pid, rss, name = items[1:]
        if pid.isdigit() and rss.isdigit() and int(rss):
            tasks[int(pid)] = name.strip('[]')
    return tasks


def process_tables(raw, uid):
    tables = {}
    for block in re.split(r'^Pid:\s*', raw, flags=re.M)[1:]:
        fields = dict(re.findall(r'^(Uid|VmPTE):\s*(\d+)', block, re.M))
        pid = block.splitlines()[0].strip()
        if pid.isdigit() and fields.get('Uid') == str(uid) and 'VmPTE' in fields:
            tables[int(pid)] = int(fields['VmPTE'])
    return tables


def usage(raw, tasks):
    rows = {}
    for line in raw.splitlines():
        match = ROW.match(line)
        if not match:
            continue
        pid, pss, swap, gl = map(int, match.groups())
        if pid not in tasks or pid in rows:
            continue
        if swap > pss:
            raise ValueError("Inconsistent Total Pss and SwapPss")
        rows[pid] = dict(name=tasks[pid], residentPssKiB=pss - swap, swapPssKiB=swap, glKiB=gl)
    if not rows:
        raise ValueError("No Honguo processes matched hidumper --mem --prune")
    return rows


def sample(shell):
    uid = bundle_uid(shell('bm dump -n ' + BUNDLE))
    command = ("date '+%F %T'; ps -e -o uid,pid,rss,comm | grep '^ *" + str(uid)
               + " '; grep -E '^(MemAvailable|MemFree|PageTables|GpuTotalUsed):' /proc/meminfo")
    first = shell(command)
    before = members(first, uid)
    if not before:
        raise ValueError("Honguo is not running")
    report = shell('hidumper --mem --prune')
    last = shell(command)
    after = members(last, uid)
    # A PID reused for a different image during the dump is ambiguous. A
    # stable-only subtotal makes churn visible, even if a task exits during
    # sampling. Never sum multiple reports of the same PID.
    common = before.keys() & after.keys()
    changed = {pid for pid in common if before[pid] != after[pid]}
    tasks = {pid: name for pid, name in (before | after).items() if pid not in changed}
    rows = usage(report, tasks)
    stable = common & rows.keys()
    resident = sum(row['residentPssKiB'] for row in rows.values())
    swap = sum(row['swapPssKiB'] for row in rows.values())
    stable_resident = sum(rows[pid]['residentPssKiB'] for pid in stable)
    stable_swap = sum(rows[pid]['swapPssKiB'] for pid in stable)
    ptes = {}
    ids = sorted(after)
    for i in range(0, len(ids), 80):
        paths = ' '.join(f'/proc/{pid}/status' for pid in ids[i:i + 80])
        ptes.update(process_tables(shell(f'cat {paths} 2>/dev/null | grep -E "^(Pid|Uid|VmPTE):"'), uid))
    # hidumper can omit short-lived processes. Report the independently
    # sampled page tables even where there was no matching PSS sample.
    details = []
    for pid in rows.keys() | ptes.keys():
        if pid in changed or pid not in tasks:
            continue
        item = dict(rows.get(pid, {'name': tasks[pid]}), pid=pid,
                    stable=pid in common, pageTablesKiB=ptes.get(pid))
        details.append(item)
    return {
        'begin': first.splitlines()[0], 'end': last.splitlines()[0],
        'before': len(before), 'after': len(after), 'changed': len(changed),
        'pssSamples': len(rows), 'stableSamples': len(stable),
        'residentPssKiB': resident,
        'swapPssKiB': swap,
        'totalPssKiB': resident + swap,
        'stableResidentPssKiB': stable_resident,
        'stableTotalPssKiB': stable_resident + stable_swap,
        'glKiB': sum(v['glKiB'] for v in rows.values()),
        'pteSamples': len(ptes), 'appPageTablesKiB': sum(ptes.values()) if ptes else None,
        'systemBeforeKiB': {k: int(v) for k, v in VALUES.findall(first)},
        'systemAfterKiB': {k: int(v) for k, v in VALUES.findall(last)},
        'processes': sorted(details, key=lambda row: (-row.get('residentPssKiB', -1), row['pid']))
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('target', help='hdc target')
    parser.add_argument('--details', action='store_true', help='include per-process PSS and page tables')
    options = parser.parse_args()
    sdk = Path(os.environ.get('DEVECO_SDK_HOME', '/apps/harmony/sdk'))
    hdc = os.environ.get('HDC', str(sdk / 'default/openharmony/toolchains/hdc'))

    def shell(command):
        output = subprocess.run([hdc, '-t', options.target, 'shell', command], capture_output=True,
                                encoding='utf-8', errors='replace', timeout=60)
        if output.returncode:
            raise ValueError('hdc shell failed')
        return output.stdout

    try:
        result = sample(shell)
    except subprocess.TimeoutExpired:
        print("Timed out sampling Honguo memory", file=sys.stderr)
        return 1
    except (ValueError, OSError) as exc:
        print(f"Cannot sample Honguo memory ({exc})", file=sys.stderr)
        return 1
    if not options.details:
        del result['processes']
    print(json.dumps(result, ensure_ascii=False, indent=2))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
