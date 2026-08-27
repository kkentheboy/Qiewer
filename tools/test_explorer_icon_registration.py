from __future__ import annotations

import os
from pathlib import Path
import sys
import winreg


if sys.platform != "win32":
    raise SystemExit("Windows only")

ICON_HANDLER_CLSID = "{9D35BC11-E109-43B2-A212-DBB33846FE16}"
PROGIDS = ("Qiewer.Image", "Qiewer.PSD", "Qiewer.AI")


def read_default(path: str) -> str:
    with winreg.OpenKey(winreg.HKEY_CLASSES_ROOT, path) as key:
        value, kind = winreg.QueryValueEx(key, "")
    if kind not in (winreg.REG_SZ, winreg.REG_EXPAND_SZ):
        raise AssertionError(f"unexpected registry type at HKCR\\{path}: {kind}")
    return os.path.expandvars(value) if kind == winreg.REG_EXPAND_SZ else value


def main() -> int:
    failures: list[str] = []
    for progid in PROGIDS:
        try:
            default_icon = read_default(f"{progid}\\DefaultIcon")
            handler = read_default(f"{progid}\\ShellEx\\IconHandler")
        except OSError as error:
            failures.append(f"{progid}: missing registration: {error}")
            continue
        if default_icon != "%1":
            failures.append(f"{progid}: DefaultIcon={default_icon!r}, expected '%1'")
        if handler.casefold() != ICON_HANDLER_CLSID.casefold():
            failures.append(f"{progid}: IconHandler={handler!r}, expected {ICON_HANDLER_CLSID}")

    try:
        server = Path(read_default(f"CLSID\\{ICON_HANDLER_CLSID}\\InprocServer32"))
        server_name = server.name.casefold()
        if not (server_name == "qiewerthumbnail.dll" or
                (server_name.startswith("qiewerthumbnail_") and server_name.endswith(".dll"))):
            failures.append(f"Icon Handler server is not a Qiewer thumbnail provider DLL: {server}")
        if not server.is_file():
            failures.append(f"Icon Handler server does not exist: {server}")
    except OSError as error:
        failures.append(f"Icon Handler COM class is missing: {error}")

    # The application/Open-with icon must remain the Qiewer executable icon.
    try:
        app_icon = read_default(r"Applications\Qiewer.exe\DefaultIcon")
        if "qiewer.exe" not in app_icon.casefold():
            failures.append(f"Applications\\Qiewer.exe icon was changed unexpectedly: {app_icon!r}")
    except OSError as error:
        failures.append(f"Applications\\Qiewer.exe DefaultIcon is missing: {error}")

    if failures:
        print("EXPLORER ICON REGISTRATION FAILED")
        for failure in failures:
            print(f"- {failure}")
        return 1

    print("EXPLORER ICON REGISTRATION PASSED")
    print(f"- CLSID: {ICON_HANDLER_CLSID}")
    print("- Qiewer.Image / Qiewer.PSD / Qiewer.AI use DefaultIcon=%1 + ShellEx\\IconHandler")
    print("- Applications\\Qiewer.exe keeps the Qiewer executable icon")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
