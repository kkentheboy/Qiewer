from pathlib import Path
import sys

root = Path(__file__).resolve().parents[1]
main = (root / 'src' / 'main.cpp').read_text(encoding='utf-8')
checks = {
    'ipc version bumped': 'constexpr std::uint32_t kCompareIpcVersion = 3u;' in main and 'Qiewer.CompareRunning.v2' in main,
    'strict foreground comparator': 'if (left.hwnd == right.hwnd) return false;' in main,
    'taskbar host has distinct admission': 'if (!CanBecomeExternalCompareSession()) {' in main and 'IsEligibleForCompareTransfer(bool ignoreLease = false)' in main,
    'busy compare does not forward': 'if (autoCompareTransferActive_) {\n            ShowToast(L"正在合并其他 Qiewer 窗口，请稍候");\n            return;' in main,
    'transfer close does not save geometry': 'if (!compareTransferCommitClosing_) CaptureNormalWindowPlacement(true);' in main and 'if (!compareTransferCommitClosing_) {\n                    RememberCurrentPathForNextSession();' in main,
    'legacy pool removed': 'ComparePool' not in main and 'comparePool' not in main,
}
failed = [name for name, ok in checks.items() if not ok]
for name, ok in checks.items():
    print(('PASS' if ok else 'FAIL') + ': ' + name)
if failed:
    print('FAILED=' + str(len(failed)))
    sys.exit(1)
print('FULL ROUND AUDIT CONTRACT PASS')
