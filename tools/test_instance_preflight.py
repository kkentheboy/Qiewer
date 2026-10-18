"""Exercise the production preflight without enumerating or closing real processes."""
from contextlib import redirect_stdout
import importlib.util
import io
from pathlib import Path
from unittest.mock import patch


def main():
    spec = importlib.util.spec_from_file_location(
        "instance_preflight", Path(__file__).with_name("check_qiewer_instance_preflight.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    cases = [[], [(123, r"C:\OtherInstallation\Qiewer.exe")],
             [(124, r"C:\Users\Test\AppData\Local\Programs\QiewerDev\Qiewer.exe")],
             [(125, "<unavailable>")]]
    for processes in cases:
        with patch.object(module, "find_qiewer_processes", return_value=processes), \
             patch.object(module.kernel32, "OpenProcess", side_effect=AssertionError("must not open processes")), \
             patch.object(module.kernel32, "TerminateProcess", side_effect=AssertionError("must not terminate processes")), \
             redirect_stdout(io.StringIO()) as output:
            assert module.main() == (23 if processes else 0)
            for pid, path in processes:
                assert f"PID={pid} PATH={path}" in output.getvalue()
    print("INSTANCE PREFLIGHT BEHAVIOR: PASS")


if __name__ == "__main__":
    main()
