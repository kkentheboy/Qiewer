"""Platform-neutral lifecycle helpers used by the Windows GUI test host."""
from __future__ import annotations

import subprocess
import time


class UnexpectedOwnedModal(AssertionError):
    pass


def monitor_forbidden_modals(process, stop, find_dialogs) -> None:
    """Abort only this owned child if a no-modal case opens a native dialog."""
    while not stop.is_set() and process.poll() is None:
        dialogs = find_dialogs()
        if dialogs:
            # Do not click Save, Discard, Cancel, or other arbitrary buttons.
            # Killing the owned scratch Viewer unblocks synchronous test sends.
            if process.poll() is None:
                process.kill()
                process.wait(timeout=3)
            raise UnexpectedOwnedModal("unexpected owned modal: " + "; ".join(dialogs))
        if stop.wait(0.05):
            return


def wait_for_clean_exit(process, timeout: float, check_failure) -> None:
    """Detect modal failures during shutdown without extending the deadline."""
    deadline = time.monotonic() + timeout
    while True:
        if process.poll() is not None:
            return
        check_failure()
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise subprocess.TimeoutExpired(cmd=str(process.pid), timeout=timeout)
        try:
            process.wait(timeout=min(0.1, remaining))
        except subprocess.TimeoutExpired:
            continue
        return
