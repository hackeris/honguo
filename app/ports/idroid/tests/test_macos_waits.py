# SPDX-License-Identifier: GPL-3.0-or-later
import importlib.util
from pathlib import Path
import unittest

SPEC = importlib.util.spec_from_file_location(
    'measure_macos_waits', Path(__file__).resolve().parents[3] / 'tools/measure_macos_waits.py')
waits = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(waits)


START = "host-exec ms=300 host=88 guest=15 loadUs=0 program=Editor"
CALL = ("host-msg us=350000 host=88 tid=88 op=3 sent=15 to=77 sendUs=2 "
        "from=89 received=116 recvUs=49998 result=0")


class MachWaits(unittest.TestCase):
    def test_reexec_and_main_thread(self):
        log = [CALL, START, CALL.replace("tid=88", "tid=110"), CALL,
               START.replace("ms=300", "ms=420").replace("Editor", "Other"), CALL,
               CALL.replace("350000", "430000"), "host-session-end ms=600", CALL]
        rows = list(waits.samples(log))
        self.assertEqual([x.name for x, _ in rows], ["Editor", "Other"])
        self.assertEqual([c.offset for _, c in rows], [50000, 10000])
        self.assertEqual(rows[0][1].destination, "77")
        self.assertFalse(list(waits.samples(log, host=22)))
        self.assertFalse(list(waits.samples([START, CALL], window_ms=99)))
        self.assertEqual(len(list(waits.samples([START, CALL], window_ms=100))), 1)

    def test_different_reply_and_idle(self):
        log = [START,
               "host-exec ms=310 host=92 guest=77 loadUs=80 program=Receiver",
               "host-exec ms=330 host=94 guest=89 loadUs=33 program=Other Service",
               CALL, CALL.replace("op=3", "op=2").replace("to=77", "to=-1").replace("sendUs=2", "sendUs=0")]
        rows = list(waits.samples(log))
        self.assertEqual(rows[0][1].destination, "Receiver(77)")
        self.assertEqual(rows[0][1].source, "Other Service(89)")
        filtered = list(waits.summary(rows))
        included = list(waits.summary(rows, show_receives=True))
        self.assertEqual(len(included), len(filtered) + 1)
        self.assertEqual(filtered[0], included[0])
        self.assertIn("withReceiveMs=50.00", filtered[0])
        self.assertEqual(included[-1], "  destination=Receiver(77) totalMs=50.00")

    def test_ignore_truncated_and_nonmatching(self):
        self.assertEqual(list(waits.samples([START, CALL[:-3], CALL + " other", "invalid"])), [])


if __name__ == "__main__":
    unittest.main()
