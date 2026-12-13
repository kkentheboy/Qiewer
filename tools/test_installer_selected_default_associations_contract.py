from pathlib import Path
from contract_effective_sources import read_effective_installer


ROOT = Path(__file__).resolve().parents[1]
ISS = read_effective_installer(ROOT)
# Setup advertises selected formats; only Windows/user may change defaults.
assert "勾选的格式将注册 Qiewer 的关联能力；默认打开程序请在 Windows 设置中选择。" in ISS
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

# Successful interactive setup stays on the built-in Finish page.
assert "DisableFinishedPage=no" in ISS
assert "FinishedHeadingLabel=安装完成" in ISS
assert "ClickFinish=点击“完成”关闭安装向导。" in ISS
assert "ButtonFinish=完成(&F)" in ISS
assert "[Run]" not in ISS
assert "ssDone" not in post_install
assert "--post-install-default-apps" not in post_install
main_text = (ROOT / "src/main.cpp").read_text(encoding="utf-8")
settings_text = (ROOT / "src/settings.cpp").read_text(encoding="utf-8")
assert "--post-install-default-apps" in main_text
assert "SetPostInstallDefaultApps" in main_text
assert "postInstallDefaultApps_" in main_text
assert "ms-settings:defaultapps?registeredAppMachine=Qiewer" in settings_text

# Ready-page format summary and post-install feedback contract
assert "function UpdateReadyMemo" in ISS
assert "注册文件关联能力：" in ISS
assert "SetInstallProgressStatus" in ISS
assert "正在配置文件关联能力..." in ISS
assert "正在注册缩略图服务组件..." in ISS
assert "正在配置缩略图接管策略..." in ISS
assert "正在刷新系统视图与角标缓存..." in ISS

print("PASS: selected installer formats register capabilities without changing explicit Windows defaults")
