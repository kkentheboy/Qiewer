"""No-window regression tests for the common GUI lifecycle."""
from pathlib import Path
import subprocess
import sys
import threading
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from gui_test_lifecycle import UnexpectedOwnedModal, monitor_forbidden_modals, wait_for_clean_exit


class FakeProcess:
    pid = 42

    def __init__(self):
        self.returncode = None
        self.waits = 0
        self.killed = False

    def poll(self):
        return self.returncode

    def kill(self):
        self.killed = True

    def wait(self, timeout):
        self.waits += 1
        if self.killed:
            self.returncode = 1
        elif self.waits == 1:
            raise subprocess.TimeoutExpired("fixture", timeout)
        else:
            self.returncode = 0


class LifecycleTests(unittest.TestCase):
    def test_unexpected_modal_fails_and_reaps_owned_child(self):
        process = FakeProcess()
        with self.assertRaisesRegex(UnexpectedOwnedModal, "Qiewer"):
            monitor_forbidden_modals(process, threading.Event(), lambda: ["title=Qiewer"])
        self.assertTrue(process.killed)
        self.assertEqual(process.returncode, 1)
        self.assertEqual(process.waits, 1)

    def test_stopped_monitor_does_not_touch_process(self):
        process = FakeProcess()
        stop = threading.Event()
        stop.set()
        monitor_forbidden_modals(process, stop, lambda: self.fail("must not inspect"))
        self.assertFalse(process.killed)

    def test_clean_exit_is_polled(self):
        process = FakeProcess()
        wait_for_clean_exit(process, 1, lambda: None)
        self.assertEqual(process.waits, 2)
        self.assertEqual(process.returncode, 0)

    def test_modal_failure_interrupts_shutdown_wait(self):
        process = FakeProcess()

        def check():
            if process.waits:
                raise AssertionError("unexpected owned modal")

        with self.assertRaisesRegex(AssertionError, "unexpected owned modal"):
            wait_for_clean_exit(process, 10, check)
        self.assertEqual(process.waits, 1)

    def test_expired_deadline_does_not_wait(self):
        process = FakeProcess()
        with self.assertRaises(subprocess.TimeoutExpired):
            wait_for_clean_exit(process, 0, lambda: None)
        self.assertEqual(process.waits, 0)


if __name__ == "__main__":
    unittest.main()
