from pathlib import Path
import re
from contract_effective_sources import read_effective_installer


ROOT = Path(__file__).resolve().parents[1]
ISS = read_effective_installer(ROOT)
# Setup advertises selected formats; only Windows/user may change defaults.
assert "勾选的格式将注册 Qiewer 的关联能力；安装完成后可打开 Windows 设置手动确认默认程序。" in ISS
for token in ("qiewer-associations.ps1", "SFTA.ps1", "ApplySelectedUserChoiceAssociations",
              "RestoreUserChoiceAssociations", "RunUserChoiceAssociationAction", "Set-FTA"):
    assert token not in ISS, token
post_install = ISS[ISS.index("procedure CurStepChanged"): ISS.index("function RestoreThumbnailHandlers")]
assert post_install.index("ConfigureSelectedCapabilities;") < post_install.index("InstallThumbnailProvider")
uninstall = ISS[ISS.index("procedure CurUninstallStepChanged"):]
assert "CleanupFormalRegistryValues" in uninstall
configure = ISS[ISS.index("procedure ConfigureSelectedCapabilities"):
                ISS.index("function VerifyModelThumbnailProviderClass")]
assert "RegisterCapability('.exr', ExrProgIdName)" in configure
assert "CapabilitiesCleanup" not in configure
assert "RemoveQiewerCapabilityFileAssociations" not in ISS
register = ISS[ISS.index("procedure RegisterCapability"):ISS.index("procedure RegisterProgIdThumbnailBindings")]
assert "OpenWithProgids" in register and "SupportedTypes" in register and "Capabilities" in register
assert "'Software\\Classes\\' + Ext, '', ProgId" not in register

# Successful interactive setup stays on the built-in Finish page, checks real
# effective defaults as the original user, lists only pending/failed formats,
# and offers Windows Default Apps only when something still needs confirmation.
assert "DisableFinishedPage=no" in ISS
assert "FinishedHeadingLabel=安装完成" in ISS
assert "ClickFinish=点击“完成”关闭安装向导。" in ISS
assert "ButtonFinish=完成(&F)" in ISS
run = ISS[ISS.index("[Run]"):ISS.index("[Messages]")]
assert 'Filename: "ms-settings:defaultapps?registeredAppMachine=Qiewer"' in run
assert "shellexec postinstall nowait skipifsilent runasoriginaluser" in run
assert "Check: ShouldOfferOpenDefaultApps" in run
assert "--post-install-default-apps" not in run
assert "ssDone" not in post_install
assert "--post-install-default-apps" not in post_install
assert "InspectInstalledDefaultApps;" in post_install
assert "ExecAsOriginalUser" in ISS
assert "--write-pending" in ISS
assert "procedure CurPageChanged(CurPageID: Integer);" in ISS
assert "DefaultAppsNeedManualConfirm := False;" in ISS
main_text = (ROOT / "src/main.cpp").read_text(encoding="utf-8")
settings_text = (ROOT / "src/settings.cpp").read_text(encoding="utf-8")
assert "--post-install-default-apps" not in main_text
assert "--check-default-apps" in main_text
assert "--write-pending" in main_text
assert "SetPostInstallDefaultApps" not in main_text
assert "postInstallDefaultApps_" not in main_text
entry = main_text[main_text.index("int WINAPI wWinMain"):]
assert entry.index("CheckSelectedDefaultApps") < entry.index("ViewerApp app;")
assert "fasticc::CheckSelectedDefaultApps(argv[2])" in entry
assert "fasticc::CheckSelectedDefaultApps(argv[2], argv[4])" in entry
assert "ms-settings:defaultapps?registeredAppMachine=Qiewer" in settings_text
assert "UIAutomation.h" not in settings_text

assert "SelectedDefaultAppExtensions := '';" in configure
assert "SelectedDefaultAppExtensions := SelectedDefaultAppExtensions + Ext" in register
dds = configure.index("RegisterCapability('.dds'")
tga = configure.index("RegisterCapability('.tga'")
assert configure.rfind("CollectDefaultAppSelection := False", 0, dds) > configure.rfind("CollectDefaultAppSelection := True", 0, dds)
assert configure.index("CollectDefaultAppSelection := True", tga) < configure.index("if ProfessionalTaskChecks")

# Evaluate the small checkbox/registration subset of the actual Pascal source.
# This catches alias expansion, accidental unconditional types, and selection
# leakage without executing an installer or changing the machine's registry.
def selected_extensions(checked):
    result, guard, collecting = [], None, False
    for source_line in configure.splitlines():
        line = source_line.strip()
        if line.startswith("//"):
            continue
        block = re.fullmatch(r"if (\w+(?:\[\d+\])?)\.Checked then begin", line)
        if block:
            assert guard is None
            guard = block[1]
            continue
        if line == "end;":
            guard = None
            continue
        if line.startswith("CollectDefaultAppSelection :="):
            collecting = "True" in line
        call = re.fullmatch(r"(?:if (\w+(?:\[\d+\])?)\.Checked then )?RegisterCapability\('([^']+)', \w+\);", line)
        if call and collecting and (call[1] or guard) in (None, *checked):
            result.append(call[2])
    return result

assert selected_extensions(set()) == []
assert selected_extensions({"ProfessionalTaskChecks[2]"}) == [".exr"]
assert selected_extensions({"CommonTaskChecks[0]", "ProfessionalTaskChecks[2]", "HdrTaskCheck", "DocumentTaskCheck"}) == [
    ".jpg", ".jpeg", ".jpe", ".jfif", ".exr", ".hdr", ".pic", ".pdf"]
all_checks = {*(f"CommonTaskChecks[{i}]" for i in range(10)),
              *(f"ProfessionalTaskChecks[{i}]" for i in range(4)),
              "HdrTaskCheck", "DocumentTaskCheck", "ModelTaskCheck"}
all_selected = selected_extensions(all_checks)
assert len(all_selected) == len(set(all_selected))
assert ".dds" not in all_selected and ".tga" not in all_selected
assert {".exr", ".hdr", ".pdf", ".fbx", ".glb", ".psd"} <= set(all_selected)
setup_helper = (ROOT / "src/settings.default_apps.inc").read_text(encoding="utf-8")
assert "AssocQueryStringW(ASSOCF_NONE, ASSOCSTR_EXECUTABLE" in setup_helper
for forbidden in ("RegSet", "RegDelete", "SetAppAsDefault", "SendInput", "UserChoice\\\\",
                  "IUIAutomation", "CreateWindowExW", "DefaultAppsSetupProc", "std::thread"):
    assert forbidden not in setup_helper, forbidden

# Ready-page format summary and post-install feedback contract
assert "function UpdateReadyMemo" in ISS
assert "注册文件关联能力：" in ISS
assert "SetInstallProgressStatus" in ISS
assert "正在配置文件关联能力..." in ISS
assert "正在注册缩略图服务组件..." in ISS
assert "正在配置缩略图接管策略..." in ISS
assert "正在刷新系统视图与角标缓存..." in ISS

print("PASS: simplified default-apps settings launch, read-only --check-default-apps, and no UIA/floating window")
