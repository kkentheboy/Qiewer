"""Exercise Windows' static menu builder with a project-local private hive.

Called by test_compare_shell_registration_contract.py. No predefined registry
hive is opened for writing, no menu command is invoked, and no DLL is registered.
"""
from contextlib import ExitStack
from pathlib import Path
import ctypes as c
from ctypes import wintypes as w
import uuid
import winreg


def verify_shell_menu_order(root: Path, cases: list[dict[str, str]]) -> None:
    run = root / 'out' / 'shell-menu-order-tests' / uuid.uuid4().hex
    run.mkdir(parents=True)
    adv = c.WinDLL('advapi32')
    shell = c.WinDLL('shell32')
    ole = c.OleDLL('ole32')
    user = c.WinDLL('user32')
    pointer = c.c_void_p

    class Guid(c.Structure):
        _fields_ = [('bytes', c.c_ubyte * 16)]

        @classmethod
        def make(cls, value):
            return cls((c.c_ubyte * 16).from_buffer_copy(uuid.UUID(value).bytes_le))

    class DefaultContextMenu(c.Structure):
        _fields_ = [('hwnd', pointer), ('callback', pointer),
                    ('folder_pidl', pointer), ('folder', pointer),
                    ('item_count', w.UINT), ('items', c.POINTER(pointer)),
                    ('associations', pointer), ('key_count', w.UINT),
                    ('keys', c.POINTER(pointer))]

    folder_iid = Guid.make('000214E6-0000-0000-C000-000000000046')
    menu_iid = Guid.make('000214E4-0000-0000-C000-000000000046')
    adv.RegLoadAppKeyW.argtypes = [w.LPCWSTR, c.POINTER(pointer), w.DWORD, w.DWORD, w.DWORD]
    adv.RegLoadAppKeyW.restype = w.LONG
    shell.SHParseDisplayName.argtypes = [w.LPCWSTR, pointer, c.POINTER(pointer), w.DWORD, pointer]
    shell.SHParseDisplayName.restype = w.LONG
    shell.SHBindToParent.argtypes = [pointer, c.POINTER(Guid), c.POINTER(pointer), c.POINTER(pointer)]
    shell.SHBindToParent.restype = w.LONG
    shell.SHCreateDefaultContextMenu.argtypes = [c.POINTER(DefaultContextMenu), c.POINTER(Guid), c.POINTER(pointer)]
    shell.SHCreateDefaultContextMenu.restype = w.LONG
    user.CreatePopupMenu.restype = pointer
    user.DestroyMenu.argtypes = [pointer]
    user.GetMenuItemCount.argtypes = [pointer]
    user.GetMenuStringW.argtypes = [pointer, w.UINT, w.LPWSTR, c.c_int, w.UINT]
    user.GetMenuDefaultItem.argtypes = [pointer, w.UINT, w.UINT]
    ole.CoTaskMemFree.argtypes = [pointer]

    def check_hr(value):
        if value < 0:
            raise OSError(f'Shell HRESULT=0x{value & 0xffffffff:08x}')

    def method(obj, index, result, *args):
        table = c.cast(obj, c.POINTER(c.POINTER(pointer))).contents
        return c.WINFUNCTYPE(result, pointer, *args)(table[index])

    def set_string(hive, path, name, value):
        with winreg.CreateKeyEx(hive, path, 0, winreg.KEY_ALL_ACCESS) as key:
            winreg.SetValueEx(key, name, 0, winreg.REG_SZ, value)

    with ExitStack() as resources:
        check_hr(ole.CoInitializeEx(None, 2))
        resources.callback(ole.CoUninitialize)
        hive = pointer()
        code = adv.RegLoadAppKeyW(str(run / 'private.hiv'), c.byref(hive), winreg.KEY_ALL_ACCESS, 1, 0)
        if code:
            raise OSError(code, 'RegLoadAppKeyW')
        resources.callback(winreg.CloseKey, hive.value)
        registry = resources.enter_context(winreg.OpenKey(hive.value, '', 0, winreg.KEY_ALL_ACCESS))
        sample = run / 'static-menu.qiewer-menu-probe'
        sample.write_bytes(b'Shell menu test only; never opened or decoded.')
        pidl = pointer()
        check_hr(shell.SHParseDisplayName(str(sample), None, c.byref(pidl), 0, None))
        resources.callback(ole.CoTaskMemFree, pidl)
        folder, child = pointer(), pointer()
        check_hr(shell.SHBindToParent(pidl, c.byref(folder_iid), c.byref(folder), c.byref(child)))
        resources.callback(method(folder, 2, w.ULONG), folder)
        children = (pointer * 1)(child)

        for case in cases:
            # Distinct class roots model a real default program plus the
            # secondary SystemFileAssociations entry, as in the reported menu.
            base = case['extension']
            primary = base + r'\DefaultProgram'
            secondary = base + r'\Secondary'
            for verb, label in [('open', 'Native Open'), ('edit', 'Native Edit')]:
                set_string(registry, primary + '\\shell\\' + verb, '', label)
                set_string(registry, primary + '\\shell\\' + verb + r'\command', '', 'never-invoked.exe "%1"')
            for verb, label in [('QiewerOpen', case['open_label']), ('QiewerExportImage', case['export_label'])]:
                set_string(registry, secondary + '\\shell\\' + verb, '', label)
                set_string(registry, secondary + '\\shell\\' + verb + r'\command', '', 'never-invoked.exe "%1"')

            with winreg.OpenKey(registry, primary) as first, winreg.OpenKey(registry, secondary) as second:
                keys = (pointer * 2)(int(first), int(second))
                for default in ['open', 'edit']:
                    set_string(registry, primary + r'\shell', '', default)
                    for variant in ['original', 'top', 'adjacent']:
                        with winreg.OpenKey(registry, secondary + r'\shell', 0, winreg.KEY_ALL_ACCESS) as key:
                            try:
                                winreg.DeleteValue(key, '')
                            except FileNotFoundError:
                                pass
                        if variant == 'top':
                            set_string(registry, secondary + r'\shell\QiewerOpen', 'Position', 'Top')
                        if variant == 'adjacent':
                            with winreg.OpenKey(registry, secondary + r'\shell\QiewerOpen', 0, winreg.KEY_ALL_ACCESS) as key:
                                winreg.DeleteValue(key, 'Position')
                            set_string(registry, secondary + r'\shell', '', case['order'])
                        with ExitStack() as menu_resources:
                            context = DefaultContextMenu(None, None, None, folder, 1, children, None, 2, keys)
                            menu_object = pointer()
                            check_hr(shell.SHCreateDefaultContextMenu(c.byref(context), c.byref(menu_iid), c.byref(menu_object)))
                            menu_resources.callback(method(menu_object, 2, w.ULONG), menu_object)
                            menu = user.CreatePopupMenu()
                            if not menu:
                                raise c.WinError()
                            menu_resources.callback(user.DestroyMenu, menu)
                            query = method(menu_object, 3, w.LONG, pointer, w.UINT, w.UINT, w.UINT, w.UINT)
                            check_hr(query(menu_object, menu, 0, 1, 0x7fff, 2))
                            labels = []
                            for position in range(user.GetMenuItemCount(menu)):
                                label = c.create_unicode_buffer(512)
                                user.GetMenuStringW(menu, position, label, len(label), 0x400)
                                labels.append(label.value)
                            chosen = user.GetMenuDefaultItem(menu, 1, 0)
                            assert chosen < len(labels), labels
                            assert labels[chosen] == 'Native ' + default.title(), (variant, labels, chosen)
                            opened = labels.index(case['open_label'])
                            exported = labels.index(case['export_label'])
                            if variant == 'original':
                                assert exported < opened, labels
                            elif variant == 'top':
                                assert opened == 0 and exported != opened + 1, labels
                            else:
                                assert opened > 0 and exported == opened + 1, labels
                                assert labels.index('Native Open') < opened and labels.index('Native Edit') < opened, labels
                                print(f"NATIVE SHELL {base} default={default}: {' -> '.join(labels)}")
