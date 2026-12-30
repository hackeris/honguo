# SPDX-License-Identifier: GPL-3.0-or-later
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


COMMAND = Path(__file__).resolve().parents[3] / 'tools/run-debug-command.sh'


class DebugCommand(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.log = Path(tmp.name) / "calls"
        hdc = Path(tmp.name) / "hdc"
        hdc.write_text("""#!/bin/bash
set -eu
echo "$4" >> "$LOG"
case "$4" in
    "aa start "*)
        echo 'start ability successfully' ;;
    "hilog "*)
        id=$(awk '/aa start / {for (i=1;i<NF;i++) if ($i=="honguoRequestId") id=$(i+1)} END {print id}' "$LOG")
        echo "id=$id launch=cold phase=result status=0 stage=limits-applied" ;;
esac
""")
        hdc.chmod(0o700)
        self.env = dict(os.environ, HDC=str(hdc), LOG=str(self.log))

    def invoke(self, args):
        return subprocess.run(["bash", COMMAND, "test-device", *args], env=self.env,
                              timeout=5, capture_output=True, text=True)

    def test_cold(self):
        proc = self.invoke(["macos-desktop", "--cold", "--min-free-mib", "0",
                            "--min-available-mib=1275", "--max-page-tables-mib", "432",
                            "--max-page-table-growth-mib=155"])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        stop, start, _ = self.log.read_text().splitlines()
        self.assertTrue(stop.startswith("aa force-stop "))
        self.assertIn(" --ps honguoCommand macos-desktop ", start)
        self.assertTrue(start.endswith(" --ps honguoMinFreeMiB 0 --ps honguoMinAvailableMiB 1275"
                                       " --ps honguoMaxPageTablesMiB 432 --ps honguoMaxPageTableGrowthMiB 155"))

    def test_live_changes_only_requested_fields(self):
        proc = self.invoke(["macos-limits", "--max-page-tables-mib", "405"])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        start, _ = self.log.read_text().splitlines()
        self.assertIn(" --ps honguoCommand macos-limits ", start)
        self.assertTrue(start.endswith(" --ps honguoMaxPageTablesMiB 405"))
        self.assertEqual(start.count("MiB"), 1)

    def test_trace_and_stacks(self):
        proc = self.invoke(["macos-desktop", "--trace-guest", "WindowServer,loginwindow"])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        proc = self.invoke(["macos-stacks", "--guest-host-pid=12345"])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        desktop, _, stacks, _ = self.log.read_text().splitlines()
        self.assertTrue(desktop.endswith(" --ps honguoTraceGuest WindowServer,loginwindow"))
        self.assertTrue(stacks.endswith(" --ps honguoGuestHostPid 12345"))

    def test_ipc_timing(self):
        proc = self.invoke(["macos-desktop", "--time-guest", "TextEdit,Calculator", "--services", "lean"])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertTrue(self.log.read_text().splitlines()[-2].endswith(
            " --ps honguoTimeGuest TextEdit,Calculator --ps honguoServices lean"))

    def test_resolution(self):
        for mode in ('auto', 'native', '1920', '1600', '1440', '1280'):
            proc = self.invoke(["macos-desktop", "--resolution", mode, "--services", "lean"])
            self.assertEqual(proc.returncode, 0, proc.stderr)
            self.assertTrue(self.log.read_text().splitlines()[-2].endswith(
                " --ps honguoServices lean --ps honguoResolution " + mode))

    def test_services(self):
        for services in ("lean", "standard"):
            proc = self.invoke(["macos-desktop", "--services=" + services, "--trace-guest", "Finder"])
            self.assertEqual(proc.returncode, 0, proc.stderr)
            self.assertTrue(self.log.read_text().splitlines()[-2].endswith(
                " --ps honguoTraceGuest Finder --ps honguoServices " + services))

    def test_invalid_before_device_access(self):
        bad = [["macos-desktop", "--resolution"], ["macos-desktop", "--resolution=2560"],
               ["macos-limits", "--resolution=auto"], ["macos-desktop", "--resolution=auto", "--resolution=1280"],
               ["macos-desktop", "--resolution", "1920 --ps extra value"],
               ["macos-desktop", "--services"], ["macos-desktop", "--services", "unrecognized"],
               ["macos-limits", "--services", "lean"], ["macos-metal", "--services", "standard"],
               ["macos-desktop", "--services=lean", "--services=standard"],
               ["macos-desktop", "--time-guest=Dock", "--trace-guest", "Finder"],
               ["macos-desktop", "--time-guest", ""], ["macos-desktop", "--time-guest", "a,,b"],
               ["macos-shell", "--time-guest", "Finder"], ["macos-desktop", "--time-guest", "x" * 128],
               ["macos-stacks"], ["macos-stacks", "--guest-host-pid", "1"],
               ["macos-stacks", "--guest-host-pid", "2", "--cold"],
               ["macos-desktop", "--trace-guest", "bad flag"], ["macos-desktop", "--trace-guest", "a,,b"],
               ["macos-limits"], ["macos-limits", "--cold", "--min-free-mib", "1"],
               ["macos-stop", "--min-free-mib", "1"], ["macos-desktop", "--min-free-mib"],
               ["macos-desktop", "--min-free-mib=5", "--min-free-mib", "4"]]
        for arg in ["", "-1", "0.5", "01", "1 --ps other 3", "2147483648", "99999999999999999999"]:
            bad.append(["macos-limits", "--min-free-mib", arg])
        for args in bad:
            with self.subTest(args=args):
                self.assertEqual(self.invoke(args).returncode, 2)
                self.assertFalse(self.log.exists())
