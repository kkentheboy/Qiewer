#include "atomic_file_writer.h"
#include "settings_persistence.h"

#include <filesystem>
#include <fstream>
#include <cstdio>
#include <thread>

#define CHECK(condition) do { if (!(condition)) { \
    std::fwprintf(stderr, L"CHECK failed at line %d; GetLastError=%lu\\n", __LINE__, GetLastError()); \
    return __LINE__; \
} } while (false)

namespace {
BOOL WriteUnicodeProfileFixture(const wchar_t* section, const wchar_t* key, const wchar_t* value, const wchar_t* path) {
    if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) {
        std::ofstream file(path, std::ios::binary);
        const unsigned char bom[] = {0xffu, 0xfeu};
        file.write(reinterpret_cast<const char*>(bom), sizeof(bom));
        if (!file) return FALSE;
    }
    return WritePrivateProfileStringW(section, key, value, path);
}

class ScopedEnvironmentVariable {
public:
    ScopedEnvironmentVariable(const wchar_t* name, const std::wstring& value) : name_(name) {
        const DWORD required = GetEnvironmentVariableW(name_.c_str(), nullptr, 0u);
        if (required > 0u) {
            std::vector<wchar_t> buffer(required, L'\0');
            const DWORD copied = GetEnvironmentVariableW(name_.c_str(), buffer.data(), required);
            if (copied > 0u && copied < required) { previous_.assign(buffer.data(), copied); hadPrevious_ = true; }
        }
        SetEnvironmentVariableW(name_.c_str(), value.c_str());
    }

    ~ScopedEnvironmentVariable() {
        SetEnvironmentVariableW(name_.c_str(), hadPrevious_ ? previous_.c_str() : nullptr);
    }

private:
    std::wstring name_;
    std::wstring previous_;
    bool hadPrevious_ = false;
};

}  // namespace

int main() {
    using namespace fasticc;
    const auto document = ParseSettingsIni(
        L"[PLAYBACK]\r\nDefaultFps=48\r\nAutoLoop=0\r\n"
        L"[Editing]\r\nEditorExecutable=\"C:\\Old Editor\\editor.exe\"\r\n"
        L"AutoOptimizeStrength=bad\r\n[Viewing]\r\nToolbarAutoHideSeconds=bad\r\n");
    CHECK(document.Get(L"playback", L"defaultfps") == L"48");
    SettingsIniDocument integerSyntax;
    integerSyntax.Set(L"Numbers", L"Whitespace", L" \t42 \r\n");
    integerSyntax.Set(L"Numbers", L"TrailingText", L"42x");
    integerSyntax.Set(L"Numbers", L"Overflow", L"2147483648");
    CHECK(integerSyntax.GetInt(L"Numbers", L"Whitespace", -1) == 42);
    CHECK(integerSyntax.GetInt(L"Numbers", L"TrailingText", -7) == -7);
    CHECK(integerSyntax.GetInt(L"Numbers", L"Overflow", -9) == -9);
    const AppSettings parsed = DecodeSettingsIni(document);
    CHECK(parsed.lastSequenceFps == 48 && !parsed.sequenceAutoLoop);
    CHECK(parsed.staticImageEditorExecutable == L"C:\\Old Editor\\editor.exe");
    CHECK(parsed.toolbarShowOnStartup && parsed.toolbarAutoHideEnabled && parsed.toolbarAutoHideSeconds == 1.5);
    CHECK(parsed.confirmDelete);
    const AppSettings fresh = DecodeSettingsIni(ParseSettingsIni(L""));
    CHECK(fresh.toolbarShowOnStartup && fresh.toolbarAutoHideEnabled && fresh.toolbarAutoHideSeconds == 1.5);
    CHECK(fresh.confirmDelete);
    const AppSettings legacyInteraction = DecodeSettingsIni(ParseSettingsIni(
        L"[General]\nDefaultsRevision=500\n"
        L"[Viewing]\nToolbarShowOnStartup=0\nToolbarAutoHideEnabled=0\nToolbarAutoHideSeconds=1.0\n"
        L"[Interaction]\nConfirmDelete=0\n"));
    CHECK(!legacyInteraction.toolbarShowOnStartup && !legacyInteraction.toolbarAutoHideEnabled);
    CHECK(legacyInteraction.toolbarAutoHideSeconds == 1.0 && !legacyInteraction.confirmDelete);
    const AppSettings previousDefaults = DecodeSettingsIni(ParseSettingsIni(
        L"[General]\nDefaultsRevision=540\n"
        L"[Viewing]\nToolbarShowOnStartup=0\nToolbarAutoHideSeconds=0.25\n"));
    CHECK(!previousDefaults.toolbarShowOnStartup && previousDefaults.toolbarAutoHideSeconds == 0.25);
    CHECK(!parsed.fileDetailsHidden && parsed.showModeHelpButton);
    const AppSettings invalidHelpValue = DecodeSettingsIni(ParseSettingsIni(
        L"[Viewing]\r\nShowModeHelpButton=not-a-number\r\n"));
    CHECK(invalidHelpValue.showModeHelpButton);
    const AppSettings disabledHelpValue = DecodeSettingsIni(ParseSettingsIni(
        L"[Viewing]\r\nShowModeHelpButton=0\r\n"));
    CHECK(!disabledHelpValue.showModeHelpButton);
    const AppSettings legacyBrowseSortValue = DecodeSettingsIni(ParseSettingsIni(
        L"[Viewing]\r\nBrowseSortMode=6\r\n"));
    CHECK(legacyBrowseSortValue.thumbnailSortMode == 0 && legacyBrowseSortValue.wheelBehavior == 0);
    CHECK(EncodeSettingsIni(legacyBrowseSortValue).Get(L"Viewing", L"BrowseSortMode").empty());

    const AppSettings defaultShortcuts;
    CHECK(defaultShortcuts.rawJpegGroupBrowse);
    CHECK(defaultShortcuts.openPreferredRawJpegMember);
    CHECK(!defaultShortcuts.rawJpegPreviewNoticeShown);
    CHECK(defaultShortcuts.preferRasterCompanion);
    CHECK(defaultShortcuts.saveOpaqueAsJpeg);
    CHECK(defaultShortcuts.editDefaultSaveFormat == 0);
    CHECK(EncodeSettingsIni(defaultShortcuts).Get(L"Editing", L"SaveOpaqueAsJpeg") == L"1");
    CHECK(EncodeSettingsIni(defaultShortcuts).Get(L"Editing", L"EditDefaultSaveFormat") == L"0");
    {
        const AppSettings customSave = DecodeSettingsIni(ParseSettingsIni(
            L"[Editing]\nSaveOpaqueAsJpeg=0\nEditDefaultSaveFormat=4\n"));
        CHECK(!customSave.saveOpaqueAsJpeg);
        CHECK(customSave.editDefaultSaveFormat == 4);
        const AppSettings clampedSave = DecodeSettingsIni(ParseSettingsIni(
            L"[Editing]\nSaveOpaqueAsJpeg=1\nEditDefaultSaveFormat=99\n"));
        CHECK(clampedSave.saveOpaqueAsJpeg);
        CHECK(clampedSave.editDefaultSaveFormat == 5);
        AppSettings baselineSave = defaultShortcuts;
        AppSettings diskSave = defaultShortcuts;
        diskSave.saveOpaqueAsJpeg = false;
        AppSettings currentSave = defaultShortcuts;
        currentSave.editDefaultSaveFormat = 3;
        const AppSettings mergedSave = MergeSettings(currentSave, &baselineSave, diskSave);
        CHECK(!mergedSave.saveOpaqueAsJpeg);
        CHECK(mergedSave.editDefaultSaveFormat == 3);
    }
    CHECK(EncodeSettingsIni(defaultShortcuts).Get(L"General", L"RawJpegGroupBrowse") == L"1");
    CHECK(DecodeSettingsIni(ParseSettingsIni(L"[General]\nRawJpegGroupBrowse=0\nDefaultsRevision=530\n")).rawJpegGroupBrowse);
    CHECK(!DecodeSettingsIni(ParseSettingsIni(L"[General]\nRawJpegGroupBrowse=0\nDefaultsRevision=540\n")).rawJpegGroupBrowse);
    CHECK(ValidateShortcutSet(defaultShortcuts).valid);
    CHECK(ValidateShortcutBinding(MakeShortcutBinding(VK_ESCAPE)) == ShortcutBindingStatus::Reserved);
    CHECK(ValidateShortcutBinding(MakeShortcutBinding(VK_RETURN)) == ShortcutBindingStatus::Reserved);
    CHECK(ValidateShortcutBinding(MakeShortcutBinding(VK_F4, kShortcutModifierAlt)) == ShortcutBindingStatus::Reserved);
    CHECK(IsTextInputShortcutBinding(MakeShortcutBinding('C', kShortcutModifierCtrl)));
    CHECK(IsTextInputShortcutBinding(MakeShortcutBinding('V', kShortcutModifierCtrl)));
    CHECK(ValidateShortcutBinding(MakeShortcutBinding('C', kShortcutModifierCtrl)) == ShortcutBindingStatus::Valid);
    CHECK(ValidateShortcutBinding(MakeShortcutBinding('Z', kShortcutModifierCtrl | kShortcutModifierShift)) == ShortcutBindingStatus::Valid);
    CHECK(ShortcutActionAllowed(ShortcutAction::Open, ShortcutContext::Normal));
    CHECK(!ShortcutActionAllowed(ShortcutAction::Open, ShortcutContext::Thumbnail));
    CHECK(ShortcutActionAllowed(ShortcutAction::Fullscreen, ShortcutContext::Thumbnail));
    CHECK(ResolveConfiguredShortcut(defaultShortcuts, MakeShortcutBinding('H')) == ShortcutAction::ToggleFileDetails);
    CHECK(ShortcutActionAllowed(ShortcutAction::ToggleFileDetails, ShortcutContext::Model3D));
    CHECK(ResolveConfiguredShortcut(defaultShortcuts, MakeShortcutBinding('H', kShortcutModifierCtrl)) == ShortcutAction::None);
    CHECK(ResolveConfiguredShortcut(defaultShortcuts, MakeShortcutBinding('F')) == ShortcutAction::ToggleThumbnailBrowser);
    CHECK(ShortcutActionAllowed(ShortcutAction::ToggleThumbnailBrowser, ShortcutContext::Thumbnail));
    CHECK(FixedShortcutFallback(MakeShortcutBinding('C'), ShortcutContext::Compare) == ShortcutAction::None);
    CHECK(FixedShortcutFallback(MakeShortcutBinding('O'), ShortcutContext::Normal) == ShortcutAction::None);
    CHECK(FixedShortcutFallback(MakeShortcutBinding('O'), ShortcutContext::Edit) == ShortcutAction::None);
    CHECK(FixedShortcutFallback(MakeShortcutBinding(VK_F11), ShortcutContext::Normal) == ShortcutAction::None);
    CHECK(FixedShortcutFallback(MakeShortcutBinding(VK_F11), ShortcutContext::Thumbnail) == ShortcutAction::None);
    CHECK(ResolveConfiguredShortcut(defaultShortcuts, defaultShortcuts.shortcutFullscreen) == ShortcutAction::Fullscreen);

    AppSettings customShortcuts = defaultShortcuts;
    customShortcuts.shortcutOpen = MakeShortcutBinding('H');
    customShortcuts.shortcutFileDetails = 0u;
    CHECK(ValidateShortcutSet(customShortcuts).valid);
    CHECK(ResolveConfiguredShortcut(customShortcuts, MakeShortcutBinding('H')) == ShortcutAction::Open);

    AppSettings reboundFullscreen = defaultShortcuts;
    reboundFullscreen.shortcutFullscreen = MakeShortcutBinding('H');
    reboundFullscreen.shortcutFileDetails = 0u;
    CHECK(ResolveConfiguredShortcut(reboundFullscreen, MakeShortcutBinding('H')) == ShortcutAction::Fullscreen);
    CHECK(ResolveConfiguredShortcut(reboundFullscreen, MakeShortcutBinding(VK_F11)) == ShortcutAction::None);

    bool migratedFallback = false;
    const auto migrated = DecodeSettingsIni(ParseSettingsIni(L"[Shortcuts]\nOpen=72\nNext=74\n"), &migratedFallback);
    CHECK(!migratedFallback && migrated.shortcutOpen == MakeShortcutBinding('H') &&
        migrated.shortcutNext == MakeShortcutBinding('J'));
    CHECK(migrated.shortcutFileDetails == 0u && migrated.shortcutSwitchRawJpeg == 0u &&
        migrated.shortcutRotateLeft == MakeShortcutBinding(VK_UP) &&
        migrated.shortcutRotateRight == MakeShortcutBinding(VK_DOWN));
    const auto migratedRotateDefaults = DecodeSettingsIni(ParseSettingsIni(
        L"[General]\nDefaultsRevision=540\n[Shortcuts]\nRotateLeft=0\nRotateRight=0\n"));
    CHECK(migratedRotateDefaults.shortcutRotateLeft == MakeShortcutBinding(VK_UP) &&
        migratedRotateDefaults.shortcutRotateRight == MakeShortcutBinding(VK_DOWN));
    const auto migratedRotateConflict = DecodeSettingsIni(ParseSettingsIni(
        L"[General]\nDefaultsRevision=540\n[Shortcuts]\nFit=38\nRotateLeft=0\nRotateRight=0\n"));
    CHECK(migratedRotateConflict.shortcutFit == MakeShortcutBinding(VK_UP) &&
        migratedRotateConflict.shortcutRotateLeft == 0u &&
        migratedRotateConflict.shortcutRotateRight == MakeShortcutBinding(VK_DOWN));
    const auto clearedRotateDefaults = DecodeSettingsIni(ParseSettingsIni(
        L"[General]\nDefaultsRevision=550\n[Shortcuts]\nRotateLeft=0\nRotateRight=0\n"));
    CHECK(clearedRotateDefaults.shortcutRotateLeft == 0u && clearedRotateDefaults.shortcutRotateRight == 0u);
    AppSettings configured = defaultShortcuts;
    CHECK(defaultShortcuts.shortcutRotateLeft == MakeShortcutBinding(VK_UP) &&
        defaultShortcuts.shortcutRotateRight == MakeShortcutBinding(VK_DOWN));
    configured.shortcutRotateRight = MakeShortcutBinding('U');
    CHECK(ValidateShortcutSet(configured).valid);
    configured.shortcutRotateRight = MakeShortcutBinding(VK_TAB);
    CHECK(ValidateShortcutSet(configured).issue == ShortcutValidationIssue::Reserved);
    configured.shortcutRotateRight = MakeShortcutBinding(VK_DELETE, kShortcutModifierCtrl);
    CHECK(ValidateShortcutSet(configured).valid);
    configured.shortcutRotateLeft = 0u;
    configured.shortcutRotateRight = MakeShortcutBinding('U', kShortcutModifierCtrl);
    configured.shortcutZoomIn = MakeShortcutBinding('Q');
    CHECK(ValidateShortcutSet(configured).valid);
    CHECK(ViewportZoomShortcutDelta(defaultShortcuts, MakeShortcutBinding(VK_OEM_PLUS, kShortcutModifierShift)) == WHEEL_DELTA);
    CHECK(ViewportZoomShortcutDelta(configured, MakeShortcutBinding(VK_ADD)) == 0 &&
        ViewportZoomShortcutDelta(configured, MakeShortcutBinding(VK_OEM_PLUS)) == 0 &&
        ViewportZoomShortcutDelta(configured, configured.shortcutZoomIn) == WHEEL_DELTA);
    const AppSettings rotationRoundTrip = DecodeSettingsIni(EncodeSettingsIni(configured));
    CHECK(rotationRoundTrip.shortcutRotateRight == configured.shortcutRotateRight &&
        rotationRoundTrip.shortcutRotateLeft == 0u);
    CHECK(ResolveConfiguredShortcut(defaultShortcuts, MakeShortcutBinding('J')) == ShortcutAction::SwitchRawJpeg);
    CHECK(!ShortcutActionAllowed(ShortcutAction::SwitchRawJpeg, ShortcutContext::Compare));
    CHECK(defaultShortcuts.shortcutQuickResize == MakeShortcutBinding('S'));
    CHECK(ResolveConfiguredShortcut(defaultShortcuts, MakeShortcutBinding('S')) == ShortcutAction::QuickResize);
    CHECK(ResolveConfiguredShortcut(defaultShortcuts, MakeShortcutBinding('S', kShortcutModifierCtrl)) == ShortcutAction::Save);
    CHECK(!ShortcutActionAllowed(ShortcutAction::QuickResize, ShortcutContext::Compare));
    AppSettings resizeShortcut = defaultShortcuts;
    resizeShortcut.shortcutQuickResize = MakeShortcutBinding('U', kShortcutModifierCtrl | kShortcutModifierShift);
    CHECK(ValidateShortcutSet(resizeShortcut).valid);
    CHECK(DecodeSettingsIni(EncodeSettingsIni(resizeShortcut)).shortcutQuickResize == resizeShortcut.shortcutQuickResize);
    resizeShortcut.shortcutQuickResize = defaultShortcuts.shortcutQuickCrop;
    CHECK(!ValidateShortcutSet(resizeShortcut).valid);
    CHECK(defaultShortcuts.shortcutLockZoom == MakeShortcutBinding('L'));
    CHECK(ResolveConfiguredShortcut(defaultShortcuts, MakeShortcutBinding('L'), ShortcutContext::Normal) ==
        ShortcutAction::LockZoom);
    CHECK(ShortcutActionAllowed(ShortcutAction::LockZoom, ShortcutContext::Normal));
    CHECK(!ShortcutActionAllowed(ShortcutAction::LockZoom, ShortcutContext::Compare));
    CHECK(!ShortcutActionAllowed(ShortcutAction::LockZoom, ShortcutContext::Edit));
    CHECK(!ShortcutActionAllowed(ShortcutAction::LockZoom, ShortcutContext::Pdf));
    CHECK(!ShortcutActionAllowed(ShortcutAction::LockZoom, ShortcutContext::Thumbnail));
    CHECK(!ShortcutActionAllowed(ShortcutAction::LockZoom, ShortcutContext::Model3D));

    bool lockUpgradeFallback = false;
    const auto lockUpgradeConflict = DecodeSettingsIni(ParseSettingsIni(
        L"[Shortcuts]\nOpen=76\n"), &lockUpgradeFallback);
    CHECK(!lockUpgradeFallback && lockUpgradeConflict.shortcutOpen == MakeShortcutBinding('L') &&
        lockUpgradeConflict.shortcutLockZoom == 0u);

    // Disjoint-scope shortcuts (Normal Reload='R' vs Model3D ModelRollHold='R') coexist cleanly.
    CHECK(defaultShortcuts.shortcutReload == MakeShortcutBinding('R') &&
        defaultShortcuts.shortcutModelRollHold == MakeShortcutBinding('R') &&
        ValidateShortcutSet(defaultShortcuts).valid);
    CHECK(FindConflictingShortcutIndex(defaultShortcuts, 0u, defaultShortcuts.shortcutOpen) >=
        kShortcutDefinitions.size());

    // Overlapping-scope conflicts (e.g. BlackWhitePreview vs Invert in Normal) are rejected.
    AppSettings overlappingShortcuts = defaultShortcuts;
    overlappingShortcuts.shortcutBlackWhitePreview = overlappingShortcuts.shortcutInvert;
    const auto bwIndex = static_cast<std::size_t>(std::find_if(
        std::begin(kShortcutDefinitions), std::end(kShortcutDefinitions),
        [](const ShortcutDefinition& def) { return def.action == ShortcutAction::BlackWhitePreview; }) -
        std::begin(kShortcutDefinitions));
    CHECK(FindConflictingShortcutIndex(defaultShortcuts, bwIndex, defaultShortcuts.shortcutInvert) <
        kShortcutDefinitions.size());
    CHECK(!ValidateShortcutSet(overlappingShortcuts).valid &&
        ValidateShortcutSet(overlappingShortcuts).issue == ShortcutValidationIssue::Duplicate);

    // Newly customizable shortcuts round-trip through INI persistence.
    AppSettings customNewShortcuts = defaultShortcuts;
    customNewShortcuts.shortcutBlackWhitePreview = MakeShortcutBinding('B', kShortcutModifierCtrl | kShortcutModifierAlt);
    customNewShortcuts.shortcutDelete = MakeShortcutBinding(VK_BACK, kShortcutModifierCtrl);
    customNewShortcuts.shortcutModeHelp = MakeShortcutBinding(VK_F2);
    customNewShortcuts.shortcutDifferencePreview = MakeShortcutBinding('X');
    customNewShortcuts.shortcutModelRollHold = MakeShortcutBinding('T');
    customNewShortcuts.shortcutModelResetRoll = MakeShortcutBinding('T', kShortcutModifierAlt);
    customNewShortcuts.shortcutLockZoom = MakeShortcutBinding('L', kShortcutModifierCtrl);
    CHECK(ValidateShortcutSet(customNewShortcuts).valid);
    const AppSettings decodedNewShortcuts = DecodeSettingsIni(EncodeSettingsIni(customNewShortcuts));
    CHECK(decodedNewShortcuts.shortcutBlackWhitePreview == customNewShortcuts.shortcutBlackWhitePreview &&
        decodedNewShortcuts.shortcutDelete == customNewShortcuts.shortcutDelete &&
        decodedNewShortcuts.shortcutModeHelp == customNewShortcuts.shortcutModeHelp &&
        decodedNewShortcuts.shortcutDifferencePreview == customNewShortcuts.shortcutDifferencePreview &&
        decodedNewShortcuts.shortcutModelRollHold == customNewShortcuts.shortcutModelRollHold &&
        decodedNewShortcuts.shortcutModelResetRoll == customNewShortcuts.shortcutModelResetRoll &&
        decodedNewShortcuts.shortcutLockZoom == customNewShortcuts.shortcutLockZoom);

    AppSettings duplicateShortcuts = defaultShortcuts;
    duplicateShortcuts.shortcutSave = duplicateShortcuts.shortcutOpen;
    const ShortcutSetValidation duplicateValidation = ValidateShortcutSet(duplicateShortcuts);
    CHECK(!duplicateValidation.valid && duplicateValidation.issue == ShortcutValidationIssue::Duplicate);
    CHECK(duplicateValidation.firstIndex == 0u && duplicateValidation.conflictingIndex == 1u);

    AppSettings roundTrip;
    roundTrip.lastSequenceFps = 144;
    roundTrip.fileDetailsHidden = true;
    roundTrip.ocrSecretId = L"id";
    roundTrip.ocrSecretKey = L"plain-pure-test";
    roundTrip.normalWindowPlacementValid = true;
    roundTrip.normalWindowLeft = -20;
    roundTrip.normalWindowTop = 30;
    roundTrip.normalWindowWidth = 1440;
    roundTrip.normalWindowHeight = 900;
    roundTrip.normalWindowDpi = 144;
    roundTrip.showModeHelpButton = false;
    roundTrip.rawJpegGroupBrowse = true;
    const auto serialized = SerializeSettingsIni(EncodeSettingsIni(roundTrip));
    CHECK(serialized.find(L"AutoOptimizeStrength") == std::wstring::npos);
    CHECK(serialized.find(L"AutoOptimizeLuminanceStrength") == std::wstring::npos);
    CHECK(serialized.find(L"AutoOptimizeColorStrength") == std::wstring::npos);
    const AppSettings decodedRoundTrip = DecodeSettingsIni(ParseSettingsIni(serialized));
    CHECK(decodedRoundTrip.lastSequenceFps == 144 && decodedRoundTrip.ocrSecretKey == L"plain-pure-test");
    CHECK(decodedRoundTrip.fileDetailsHidden && !decodedRoundTrip.showModeHelpButton);
    CHECK(decodedRoundTrip.thumbnailSidebarExpanded);
    const auto legacyHidden = DecodeSettingsIni(ParseSettingsIni(L"[Viewing]\nFileDetailsHidden=1\n"));
    CHECK(legacyHidden.fileDetailsHidden && !legacyHidden.thumbnailSidebarExpanded);
    const auto explicitSidebar = DecodeSettingsIni(ParseSettingsIni(
        L"[Viewing]\nFileDetailsHidden=1\nThumbnailSidebarExpanded=1\n"));
    CHECK(explicitSidebar.fileDetailsHidden && explicitSidebar.thumbnailSidebarExpanded);
    CHECK(decodedRoundTrip.rawJpegGroupBrowse);

    const auto bytes = EncodeWindowPlacement(roundTrip);
    CHECK(bytes.size() == kWindowPlacementRecordSize);
    AppSettings restored;
    CHECK(DecodeWindowPlacement(bytes, restored));
    CHECK(restored.normalWindowLeft == -20 && restored.normalWindowDpi == 144);
    auto corrupted = bytes;
    corrupted[12] ^= 1u;
    CHECK(!DecodeWindowPlacement(corrupted, restored));
    roundTrip.normalWindowWidth = 10;
    CHECK(!ValidateWindowPlacement(roundTrip) && EncodeWindowPlacement(roundTrip).empty());

    AppSettings baseline;
    AppSettings disk = baseline;
    AppSettings current = baseline;
    disk.lastSequenceFps = 60;
    disk.normalWindowWidth = 1700;
    disk.rawJpegGroupBrowse = true;
    current.cropJpegQuality = 77;
    current.fileDetailsHidden = true;
    current.normalWindowLeft = 111;
    current.normalWindowTop = 222;
    current.normalWindowWidth = 900;
    current.normalWindowHeight = 700;
    current.normalWindowDpi = 120;
    current.showModeHelpButton = false;
    const AppSettings merged = MergeSettings(current, &baseline, disk);
    CHECK(merged.lastSequenceFps == 60 && merged.cropJpegQuality == 77);
    CHECK(merged.fileDetailsHidden && !merged.showModeHelpButton);
    CHECK(merged.rawJpegGroupBrowse);
    CHECK(merged.normalWindowLeft == 111 && merged.normalWindowWidth == 900);
    AppSettings localRawGroup = baseline;
    localRawGroup.rawJpegGroupBrowse = true;
    const AppSettings localRawGroupWins = MergeSettings(localRawGroup, &baseline, baseline);
    CHECK(localRawGroupWins.rawJpegGroupBrowse);
    AppSettings diskHelpChanged = baseline;
    diskHelpChanged.showModeHelpButton = false;
    const AppSettings preservedDiskHelp = MergeSettings(baseline, &baseline, diskHelpChanged);
    CHECK(!preservedDiskHelp.showModeHelpButton);

    AppSettings diskShortcutGroup = baseline;
    AppSettings currentShortcutGroup = baseline;
    diskShortcutGroup.shortcutCopy = MakeShortcutBinding('H');
    currentShortcutGroup.shortcutFullscreen = MakeShortcutBinding('H');
    diskShortcutGroup.shortcutFileDetails = 0u;
    currentShortcutGroup.shortcutFileDetails = 0u;
    CHECK(ValidateShortcutSet(diskShortcutGroup).valid && ValidateShortcutSet(currentShortcutGroup).valid);
    const auto mergedShortcutGroup = MergeSettings(currentShortcutGroup, &baseline, diskShortcutGroup);
    CHECK(ValidateShortcutSet(mergedShortcutGroup).valid);
    CHECK(mergedShortcutGroup.shortcutFullscreen == MakeShortcutBinding('H'));
    CHECK(mergedShortcutGroup.shortcutCopy == baseline.shortcutCopy);
    AppSettings unrelatedSettingsEdit = baseline;
    unrelatedSettingsEdit.cropJpegQuality = 75;
    const auto preservedShortcutGroup = MergeSettings(unrelatedSettingsEdit, &baseline, diskShortcutGroup);
    CHECK(preservedShortcutGroup.shortcutCopy == MakeShortcutBinding('H'));
    CHECK(preservedShortcutGroup.cropJpegQuality == 75);

    AppSettings concurrentResult;
    std::thread worker([&] { concurrentResult = MergeSettings(current, &baseline, disk); });
    worker.join();
    CHECK(concurrentResult.normalWindowTop == 222);

    namespace fs = std::filesystem;
    const fs::path root = fs::current_path() / L"settings_persistence_store_test";
    std::error_code error;
    fs::remove_all(root, error);
    fs::create_directories(root, error);
    CHECK(!error);

    // CREATE_NEW ownership must never remove or overwrite an object that
    // happens to occupy the candidate stage pathname.
    const fs::path occupiedStage = root / L"owned-stage-occupied.tmp";
    {
        std::ofstream occupied(occupiedStage, std::ios::binary);
        occupied << "foreign-stage";
    }
    OwnedTemporaryFile rejectedStage;
    CHECK(!OwnedTemporaryFile::CreateAt(
        occupiedStage.wstring(), FILE_SHARE_READ, FILE_ATTRIBUTE_NORMAL, rejectedStage));
    std::string occupiedBytes;
    {
        std::ifstream occupied(occupiedStage, std::ios::binary);
        occupiedBytes.assign(std::istreambuf_iterator<char>(occupied), std::istreambuf_iterator<char>());
    }
    CHECK(occupiedBytes == "foreign-stage");
    const FileIdentityRecord occupiedIdentity = QueryFileIdentity(occupiedStage.wstring(), false);
    {
        OwnedTemporaryFile conflictStage;
        const fs::path conflictPath = root / L"owned-conflict-stage.tmp";
        CHECK(OwnedTemporaryFile::CreateAt(conflictPath.wstring(),
            FILE_SHARE_READ, FILE_ATTRIBUTE_NORMAL, conflictStage));
        CHECK(!conflictStage.RenameTo(occupiedStage.wstring(), false));
        CHECK(SameFileIdentity(occupiedIdentity, QueryFileIdentity(occupiedStage.wstring(), false)));
        CHECK(conflictStage.Abandon());
        CHECK(!fs::exists(conflictPath));
    }
    AtomicWriteOptions noReplace;
    noReplace.moveFlags = 0u;
    CHECK(!WriteFileAtomically(occupiedStage.wstring(), std::string_view("not-authorized"), noReplace));
    CHECK(SameFileIdentity(occupiedIdentity, QueryFileIdentity(occupiedStage.wstring(), false)));

    const fs::path ownedStagePath = root / L"owned-stage.tmp";
    const fs::path ownedPublishedPath = root / L"owned-published.tmp";
    OwnedTemporaryFile ownedStage;
    CHECK(OwnedTemporaryFile::CreateAt(
        ownedStagePath.wstring(), FILE_SHARE_READ, FILE_ATTRIBUTE_NORMAL, ownedStage));
    constexpr char ownedPayload[] = "handle-owned-stage";
    DWORD ownedWritten = 0u;
    CHECK(WriteFile(ownedStage.handle(), ownedPayload,
        static_cast<DWORD>(sizeof(ownedPayload) - 1u), &ownedWritten, nullptr) != FALSE);
    CHECK(ownedWritten == sizeof(ownedPayload) - 1u);
    CHECK(FlushFileBuffers(ownedStage.handle()) != FALSE);
    FileIdentityRecord ownedIdentity;
    CHECK(ownedStage.CaptureIdentity(&ownedIdentity));
    FileIdentityRecord publishedIdentity;
    CHECK(ownedStage.RenameTo(ownedPublishedPath.wstring(), true, &publishedIdentity));
    CHECK(SameFileIdentityIgnoringChangeTime(ownedIdentity, publishedIdentity));
    CHECK(ownedStage.CloseForExternalCommit());
    std::string publishedBytes;
    {
        std::ifstream published(ownedPublishedPath, std::ios::binary);
        publishedBytes.assign(std::istreambuf_iterator<char>(published), std::istreambuf_iterator<char>());
    }
    CHECK(publishedBytes == ownedPayload);

    const fs::path relativePublishedPath =
        fs::path(L"settings_persistence_store_test") / L"owned-relative-published.tmp";
    OwnedTemporaryFile relativeStage;
    CHECK(OwnedTemporaryFile::CreateAt(
        (root / L"owned-relative-stage.tmp").wstring(),
        FILE_SHARE_READ, FILE_ATTRIBUTE_NORMAL, relativeStage));
    CHECK(relativeStage.RenameTo(relativePublishedPath.wstring(), true));
    CHECK(relativeStage.CloseForExternalCommit());
    CHECK(fs::exists(root / L"owned-relative-published.tmp"));

    const fs::path atomicReplacementPath = root / L"atomic-replacement.bin";
    constexpr char oldAtomicPayload[] = "old-atomic-value";
    constexpr char newAtomicPayload[] = "new-atomic-value";
    CHECK(WriteFileBytes(atomicReplacementPath.wstring(), oldAtomicPayload,
        sizeof(oldAtomicPayload) - 1u));
    AtomicWriteOptions atomicOptions;
    atomicOptions.moveFlags = MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH;
    atomicOptions.flushFileBuffers = true;
    CHECK(WriteFileAtomically(atomicReplacementPath.wstring(), newAtomicPayload,
        sizeof(newAtomicPayload) - 1u, atomicOptions));
    std::string atomicReplacementBytes;
    {
        std::ifstream replacement(atomicReplacementPath, std::ios::binary);
        atomicReplacementBytes.assign(
            std::istreambuf_iterator<char>(replacement), std::istreambuf_iterator<char>());
    }
    CHECK(atomicReplacementBytes == newAtomicPayload);

    SettingsPersistenceOptions options;
    options.settingsPath = (root / L"settings.ini").wstring();
    options.windowStatePath = (root / L"window_state.bin").wstring();
    options.legacySettingsPath = (root / L"legacy.ini").wstring();
    options.mutexName = L"Local\\Qiewer.SettingsPersistenceTest." + std::to_wstring(GetCurrentProcessId());
    const fs::path controlledRoot = root / L"controlled_default";
    ScopedEnvironmentVariable controlledEnvironment(L"QIEWER_CONTROLLED_GUI_TEST_ROOT", controlledRoot.wstring());
    SettingsPersistenceStore controlledDefaultStore;
#if defined(QIEWER_ENABLE_TEST_HOOKS)
    CHECK(controlledDefaultStore.options().settingsPath == (controlledRoot / L"settings.ini").wstring());
    CHECK(controlledDefaultStore.options().windowStatePath == (controlledRoot / L"window_state.bin").wstring());
    CHECK(!controlledDefaultStore.options().migrateLegacySettings);
#else
    // Production ignores the controlled root. Never Load or Save through this
    // default store, whose paths point at the real user settings.
    CHECK(controlledDefaultStore.options().settingsPath != (controlledRoot / L"settings.ini").wstring());
    CHECK(controlledDefaultStore.options().windowStatePath != (controlledRoot / L"window_state.bin").wstring());
    CHECK(controlledDefaultStore.options().migrateLegacySettings);
#endif
    auto noticeOptions = options;
    noticeOptions.settingsPath = (root / L"raw_jpeg_notice.ini").wstring();
    SettingsPersistenceStore firstNoticeStore(noticeOptions);
    SettingsPersistenceStore secondNoticeStore(noticeOptions);
    auto firstNoticeSettings = firstNoticeStore.Load();
    auto staleNoticeSettings = secondNoticeStore.Load();
    CHECK(firstNoticeStore.ClaimRawJpegPreviewNotice(firstNoticeSettings));
    CHECK(!secondNoticeStore.ClaimRawJpegPreviewNotice(staleNoticeSettings));
    CHECK(staleNoticeSettings.rawJpegPreviewNoticeShown);
    firstNoticeSettings.openPreferredRawJpegMember = false;
    CHECK(firstNoticeStore.Save(firstNoticeSettings));
    CHECK(!secondNoticeStore.Load().openPreferredRawJpegMember);
    CHECK(secondNoticeStore.Load().rawJpegPreviewNoticeShown);
#if defined(QIEWER_ENABLE_TEST_HOOKS)
    CHECK(controlledDefaultStore.options().mutexName.find(L"Controlled.") != std::wstring::npos);
    AppSettings controlledSettings;
    controlledSettings.lastSequenceFps = 55;
    CHECK(controlledDefaultStore.Save(controlledSettings));
    CHECK(fs::exists(controlledRoot / L"settings.ini"));
    wchar_t controlledOpen[64]{};
    CHECK(GetPrivateProfileStringW(L"Shortcuts", L"Open", L"", controlledOpen,
        static_cast<DWORD>(std::size(controlledOpen)),
        (controlledRoot / L"settings.ini").wstring().c_str()) > 0u);
    CHECK(std::wstring(controlledOpen) == std::to_wstring(defaultShortcuts.shortcutOpen));
#else
    CHECK(controlledDefaultStore.options().mutexName.find(L"Controlled.") == std::wstring::npos);
    CHECK(!fs::exists(controlledRoot));
#endif
    SettingsPersistenceStore store(options);
    AppSettings persisted;
    persisted.lastSequenceFps = 72;
    persisted.cropJpegQuality = 86;
    persisted.fileDetailsHidden = true;
    persisted.thumbnailSidebarExpanded = false;
    persisted.thumbnailSidebarWidth = 333;
    persisted.thumbnailSortMode = 18;
    persisted.thumbnailSizeMode = 2;
    persisted.thumbnailCustomCellDip = 312;
    persisted.thumbnailRecentFolders = L"C:\\recent";
    persisted.thumbnailFrequentFolders = L"C:\\frequent";
    persisted.thumbnailFavoriteFolders = L"C:\\favorite";
    persisted.chromaLastCombineMode = 1;
    persisted.wheelBehavior = 2;
    persisted.ocrEngine = 1;
    persisted.showModeHelpButton = false;
    persisted.preferRasterCompanion = true;
    persisted.rawJpegGroupBrowse = true;
    persisted.ocrSecretKey = L"unit-secret-not-plaintext";
    if (!store.Save(persisted)) {
        std::fwprintf(stderr, L"Save initial failed; GetLastError=%lu storeError=%lu cwd=%ls\\n",
            GetLastError(), store.lastError(), fs::current_path().c_str());
        return __LINE__;
    }
    std::string onDisk;
    {
        std::ifstream file(root / L"settings.ini", std::ios::binary);
        onDisk.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    }
    CHECK(onDisk.find("unit-secret-not-plaintext") == std::string::npos);
    SettingsPersistenceStore reader(options);
    const AppSettings loaded = reader.Load();
    CHECK(loaded.lastSequenceFps == 72 && loaded.cropJpegQuality == 86);
    CHECK(loaded.fileDetailsHidden);
    CHECK(!loaded.thumbnailSidebarExpanded && loaded.thumbnailSidebarWidth == 333);
    CHECK(loaded.thumbnailSortMode == 18);
    CHECK(loaded.thumbnailSizeMode == 2 && loaded.thumbnailCustomCellDip == 312);
    CHECK(loaded.thumbnailRecentFolders == L"C:\\recent");
    CHECK(loaded.thumbnailFrequentFolders == L"C:\\frequent");
    CHECK(loaded.thumbnailFavoriteFolders == L"C:\\favorite");
    CHECK(loaded.chromaLastCombineMode == 1 && loaded.wheelBehavior == 2 && loaded.ocrEngine == 1);
    CHECK(!loaded.showModeHelpButton);
    CHECK(loaded.preferRasterCompanion && loaded.rawJpegGroupBrowse);
    CHECK(loaded.ocrSecretKey == L"unit-secret-not-plaintext");

    const auto readDiskValue = [&](const wchar_t* section, const wchar_t* key) {
        wchar_t value[512]{};
        if (GetPrivateProfileStringW(section, key, L"", value,
                static_cast<DWORD>(std::size(value)), options.settingsPath.c_str()) == 0u) return std::wstring{};
        return std::wstring(value);
    };
    CHECK(readDiskValue(L"Viewing", L"ThumbnailSidebarExpanded") == L"0");
    CHECK(readDiskValue(L"Viewing", L"ThumbnailSidebarWidth") == L"333");
    CHECK(readDiskValue(L"Viewing", L"ThumbnailSortMode") == L"18");
    CHECK(readDiskValue(L"Viewing", L"ThumbnailSizeMode") == L"2");
    CHECK(readDiskValue(L"Viewing", L"ThumbnailCustomCellDip") == L"312");
    CHECK(readDiskValue(L"Viewing", L"ThumbnailRecentFolders") == L"C:\\recent");
    CHECK(readDiskValue(L"Viewing", L"ThumbnailFrequentFolders") == L"C:\\frequent");
    CHECK(readDiskValue(L"Viewing", L"ThumbnailFavoriteFolders") == L"C:\\favorite");
    CHECK(readDiskValue(L"Editing", L"ChromaLastCombineMode") == L"1");
    CHECK(readDiskValue(L"Viewing", L"ShowModeHelpButton") == L"0");
    CHECK(readDiskValue(L"General", L"PreferRasterCompanion") == L"1");
    CHECK(readDiskValue(L"General", L"RawJpegGroupBrowse") == L"1");
    CHECK(readDiskValue(L"Interaction", L"WheelBehavior") == L"2");
    CHECK(readDiskValue(L"OCR", L"Engine") == L"1");

    // A new store must retain the ten fields after an unrelated second save;
    // this exercises the disk merge and the published INI rather than only the
    // EncodeSettingsIni/DecodeSettingsIni memory round-trip.
    AppSettings unrelatedPersistenceEdit = loaded;
    unrelatedPersistenceEdit.quickPngQuality = 66;
    CHECK(reader.Save(unrelatedPersistenceEdit));
    SettingsPersistenceStore secondReader(options);
    const AppSettings afterUnrelatedSave = secondReader.Load();
    CHECK(afterUnrelatedSave.quickPngQuality == 66);
    CHECK(!afterUnrelatedSave.thumbnailSidebarExpanded && afterUnrelatedSave.thumbnailSidebarWidth == 333);
    CHECK(afterUnrelatedSave.thumbnailSortMode == 18);
    CHECK(afterUnrelatedSave.thumbnailSizeMode == 2 && afterUnrelatedSave.thumbnailCustomCellDip == 312);
    CHECK(afterUnrelatedSave.thumbnailRecentFolders == L"C:\\recent");
    CHECK(afterUnrelatedSave.thumbnailFrequentFolders == L"C:\\frequent");
    CHECK(afterUnrelatedSave.thumbnailFavoriteFolders == L"C:\\favorite");
    CHECK(afterUnrelatedSave.chromaLastCombineMode == 1 && afterUnrelatedSave.wheelBehavior == 2 &&
        afterUnrelatedSave.ocrEngine == 1);
    CHECK(!afterUnrelatedSave.showModeHelpButton);
    CHECK(afterUnrelatedSave.preferRasterCompanion && afterUnrelatedSave.rawJpegGroupBrowse);

    // An undecodable DPAPI value is retained across an unrelated save. An
    // explicit clear or replacement is still written through DPAPI rather
    // than silently preserving the stale ciphertext or falling back to plain
    // text.
    const fs::path undecodableSecretPath = root / L"undecodable_secret.ini";
    const fs::path undecodableSecretWindowPath = root / L"undecodable_secret_window.bin";
    SettingsPersistenceOptions undecodableSecretOptions = options;
    undecodableSecretOptions.settingsPath = undecodableSecretPath.wstring();
    undecodableSecretOptions.windowStatePath = undecodableSecretWindowPath.wstring();
    undecodableSecretOptions.mutexName += L".undecodable-secret";
    undecodableSecretOptions.migrateLegacySettings = false;
    CHECK(WriteUnicodeProfileFixture(L"OCR", L"SecretKey", L"DPAPI:00",
        undecodableSecretOptions.settingsPath.c_str()) != FALSE);
    SettingsPersistenceStore undecodableSecretStore(undecodableSecretOptions);
    AppSettings undecodableLoaded = undecodableSecretStore.Load();
    CHECK(undecodableLoaded.ocrSecretKey.empty());
    undecodableLoaded.lastSequenceFps = 123;
    CHECK(undecodableSecretStore.Save(undecodableLoaded));
    wchar_t retainedUndecodableSecret[64]{};
    CHECK(GetPrivateProfileStringW(L"OCR", L"SecretKey", L"",
        retainedUndecodableSecret, static_cast<DWORD>(std::size(retainedUndecodableSecret)),
        undecodableSecretOptions.settingsPath.c_str()) > 0u);
    CHECK(std::wstring(retainedUndecodableSecret) == L"DPAPI:00");
    CHECK(undecodableSecretStore.Load().lastSequenceFps == 123);

    AppSettings explicitlyCleared = undecodableSecretStore.Load();
    CHECK(undecodableSecretStore.Save(explicitlyCleared, true));
    wchar_t clearedSecret[64]{};
    const DWORD clearedSecretLength = GetPrivateProfileStringW(L"OCR", L"SecretKey", L"",
        clearedSecret, static_cast<DWORD>(std::size(clearedSecret)),
        undecodableSecretOptions.settingsPath.c_str());
    CHECK(clearedSecretLength == 0u || std::wstring(clearedSecret).empty());

    AppSettings explicitlyReplaced = undecodableSecretStore.Load();
    explicitlyReplaced.ocrSecretKey = L"synthetic replacement";
    CHECK(undecodableSecretStore.Save(explicitlyReplaced, true));
    wchar_t replacedSecret[512]{};
    CHECK(GetPrivateProfileStringW(L"OCR", L"SecretKey", L"", replacedSecret,
        static_cast<DWORD>(std::size(replacedSecret)),
        undecodableSecretOptions.settingsPath.c_str()) > 0u);
    CHECK(std::wstring(replacedSecret) != L"synthetic replacement");
    CHECK(std::wstring(replacedSecret).rfind(L"DPAPI:", 0u) == 0u);
    CHECK(undecodableSecretStore.Load().ocrSecretKey == L"synthetic replacement");

    AppSettings validShortcutEdit = afterUnrelatedSave;
    validShortcutEdit.shortcutOpen = MakeShortcutBinding('H');
    validShortcutEdit.shortcutSave = MakeShortcutBinding('F');
    validShortcutEdit.shortcutCopy = MakeShortcutBinding('C');
    validShortcutEdit.shortcutFileDetails = validShortcutEdit.shortcutThumbnail = validShortcutEdit.shortcutQuickCrop = 0u;
    CHECK(ValidateShortcutSet(validShortcutEdit).valid);
    CHECK(reader.Save(validShortcutEdit));
    SettingsPersistenceStore shortcutReader(options);
    const AppSettings validShortcutLoaded = shortcutReader.Load();
    CHECK(!shortcutReader.shortcutGroupFallbackOnLastLoad());
    CHECK(validShortcutLoaded.shortcutOpen == MakeShortcutBinding('H'));
    CHECK(validShortcutLoaded.shortcutSave == MakeShortcutBinding('F'));
    CHECK(validShortcutLoaded.shortcutCopy == MakeShortcutBinding('C'));

    const fs::path malformedShortcutsPath = root / L"malformed_shortcuts.ini";
    const fs::path malformedWindowPath = root / L"malformed_shortcuts_window.bin";
    SettingsPersistenceOptions malformedOptions = options;
    malformedOptions.settingsPath = malformedShortcutsPath.wstring();
    malformedOptions.windowStatePath = malformedWindowPath.wstring();
    malformedOptions.mutexName += L".malformed";
    malformedOptions.migrateLegacySettings = false;
    CHECK(WriteUnicodeProfileFixture(L"Shortcuts", L"Open", L"27",
        malformedOptions.settingsPath.c_str()) != FALSE);
    CHECK(WriteUnicodeProfileFixture(L"Shortcuts", L"Save", L"79",
        malformedOptions.settingsPath.c_str()) != FALSE);
    CHECK(WriteUnicodeProfileFixture(L"Shortcuts", L"Copy", L"79",
        malformedOptions.settingsPath.c_str()) != FALSE);
    SettingsPersistenceStore malformedStore(malformedOptions);
    const AppSettings malformedLoaded = malformedStore.Load();
    CHECK(malformedStore.shortcutGroupFallbackOnLastLoad());
    CHECK(ValidateShortcutSet(malformedLoaded).valid);
    CHECK(malformedLoaded.shortcutOpen == defaultShortcuts.shortcutOpen);
    CHECK(malformedLoaded.shortcutSave == defaultShortcuts.shortcutSave);
    CHECK(malformedLoaded.shortcutCopy == defaultShortcuts.shortcutCopy);
    wchar_t malformedRaw[64]{};
    CHECK(GetPrivateProfileStringW(L"Shortcuts", L"Open", L"", malformedRaw,
        static_cast<DWORD>(std::size(malformedRaw)), malformedOptions.settingsPath.c_str()) > 0u);
    CHECK(std::wstring(malformedRaw) == L"27");
    AppSettings ordinaryMalformedSave = malformedLoaded;
    ordinaryMalformedSave.lastSequenceFps = 91;
    CHECK(malformedStore.Save(ordinaryMalformedSave));
    wchar_t preservedMalformedRaw[64]{};
    CHECK(GetPrivateProfileStringW(L"Shortcuts", L"Open", L"", preservedMalformedRaw,
        static_cast<DWORD>(std::size(preservedMalformedRaw)), malformedOptions.settingsPath.c_str()) > 0u);
    CHECK(std::wstring(preservedMalformedRaw) == L"27");
    wchar_t preservedMalformedSave[64]{};
    wchar_t preservedMalformedCopy[64]{};
    CHECK(GetPrivateProfileStringW(L"Shortcuts", L"Save", L"", preservedMalformedSave,
        static_cast<DWORD>(std::size(preservedMalformedSave)), malformedOptions.settingsPath.c_str()) > 0u);
    CHECK(GetPrivateProfileStringW(L"Shortcuts", L"Copy", L"", preservedMalformedCopy,
        static_cast<DWORD>(std::size(preservedMalformedCopy)), malformedOptions.settingsPath.c_str()) > 0u);
    CHECK(std::wstring(preservedMalformedSave) == L"79");
    CHECK(std::wstring(preservedMalformedCopy) == L"79");
    SettingsPersistenceStore ordinaryMalformedReader(malformedOptions);
    const AppSettings ordinaryMalformedLoaded = ordinaryMalformedReader.Load();
    CHECK(ordinaryMalformedReader.shortcutGroupFallbackOnLastLoad());
    CHECK(ordinaryMalformedLoaded.lastSequenceFps == 91);
    CHECK(ordinaryMalformedLoaded.shortcutOpen == defaultShortcuts.shortcutOpen);
    ordinaryMalformedSave.shortcutOpen = MakeShortcutBinding('H');
    ordinaryMalformedSave.shortcutSave = MakeShortcutBinding('F');
    ordinaryMalformedSave.shortcutCopy = MakeShortcutBinding('C');
    ordinaryMalformedSave.shortcutFileDetails = ordinaryMalformedSave.shortcutThumbnail = ordinaryMalformedSave.shortcutQuickCrop = 0u;
    CHECK(ValidateShortcutSet(ordinaryMalformedSave).valid);
    CHECK(malformedStore.Save(ordinaryMalformedSave));
    SettingsPersistenceStore repairedShortcutReader(malformedOptions);
    const AppSettings repairedShortcutLoaded = repairedShortcutReader.Load();
    CHECK(!repairedShortcutReader.shortcutGroupFallbackOnLastLoad());
    CHECK(repairedShortcutLoaded.shortcutOpen == MakeShortcutBinding('H'));
    CHECK(repairedShortcutLoaded.shortcutSave == MakeShortcutBinding('F'));
    CHECK(repairedShortcutLoaded.shortcutCopy == MakeShortcutBinding('C'));
    wchar_t repairedRaw[64]{};
    CHECK(GetPrivateProfileStringW(L"Shortcuts", L"Open", L"", repairedRaw,
        static_cast<DWORD>(std::size(repairedRaw)), malformedOptions.settingsPath.c_str()) > 0u);
    CHECK(std::wstring(repairedRaw) == std::to_wstring(MakeShortcutBinding('H')));
    CHECK(WriteUnicodeProfileFixture(L"General", L"UnknownFutureKey", L"preserve-me",
        options.settingsPath.c_str()) != FALSE);
    AppSettings preserveUnknown = loaded;
    preserveUnknown.quickPngQuality = 66;
    CHECK(reader.Save(preserveUnknown));
    wchar_t preserved[64]{};
    CHECK(GetPrivateProfileStringW(L"General", L"UnknownFutureKey", L"", preserved,
        static_cast<DWORD>(std::size(preserved)), options.settingsPath.c_str()) > 0u);
    CHECK(std::wstring(preserved) == L"preserve-me");
    CHECK(WriteUnicodeProfileFixture(L"FutureSection", L"UnknownFutureKey", L"keep-section",
        options.settingsPath.c_str()) != FALSE);
    CHECK(reader.Save(preserveUnknown));
    CHECK(GetPrivateProfileStringW(L"FutureSection", L"UnknownFutureKey", L"", preserved,
        static_cast<DWORD>(std::size(preserved)), options.settingsPath.c_str()) > 0u);
    CHECK(std::wstring(preserved) == L"keep-section");

    // Corruption recovery preserves byte-for-byte evidence and rebuilds from
    // the current in-memory settings, rather than merging an invalid disk file.
    const auto utf16Bytes = [](const std::wstring& value) {
        return std::string(reinterpret_cast<const char*>(value.data()), value.size() * sizeof(wchar_t));
    };
    const std::vector<std::string> damagedInputs = {
        "[Playback]\r\nDefaultFps=31\r\n",
        std::string("\xFE\xFF", 2) + "wrong byte order",
        std::string("\xFF\xFE\x5B", 3),
        utf16Bytes(L"\uFEFF[Playback\r\nDefaultFps=31\r\n"),
        utf16Bytes(L"\uFEFF[Playback]\r\nbroken key\r\n")
    };
    for (std::size_t i = 0; i < damagedInputs.size(); ++i) {
        SettingsPersistenceOptions recoverOptions = options;
        recoverOptions.settingsPath = (root / (L"corrupt-" + std::to_wstring(i) + L".ini")).wstring();
        recoverOptions.windowStatePath = (root / (L"corrupt-" + std::to_wstring(i) + L".bin")).wstring();
        recoverOptions.mutexName += L".corrupt-" + std::to_wstring(i);
        recoverOptions.migrateLegacySettings = false;
        {
            std::ofstream broken(recoverOptions.settingsPath.c_str(), std::ios::binary);
            broken.write(damagedInputs[i].data(), static_cast<std::streamsize>(damagedInputs[i].size()));
        }
        SettingsPersistenceStore recoveryStore(recoverOptions);
        AppSettings recoverySettings;
        recoverySettings.lastSequenceFps = 83;
        CHECK(recoveryStore.Save(recoverySettings));
        CHECK(SettingsPersistenceStore(recoverOptions).Load().lastSequenceFps == 83);
        std::ifstream backup(recoveryStore.inspectionPath().c_str(), std::ios::binary);
        CHECK(backup.good());
        const std::string preservedBytes((std::istreambuf_iterator<char>(backup)), std::istreambuf_iterator<char>());
        CHECK(preservedBytes == damagedInputs[i]);
        std::ifstream rebuilt(recoverOptions.settingsPath.c_str(), std::ios::binary);
        char bom[2]{};
        rebuilt.read(bom, 2);
        CHECK(static_cast<unsigned char>(bom[0]) == 0xffu && static_cast<unsigned char>(bom[1]) == 0xfeu);
    }
    persisted.normalWindowPlacementValid = true;
    persisted.normalWindowWidth = 1300;
    persisted.normalWindowHeight = 800;
    CHECK(store.SaveWindowPlacement(persisted));
    CHECK(reader.Load().normalWindowWidth == 1300);

    SettingsPersistenceStore first(options);
    SettingsPersistenceStore second(options);
    AppSettings firstSettings = first.Load();
    AppSettings secondSettings = second.Load();
    firstSettings.lastSequenceFps = 111;
    firstSettings.chromaLastCombineMode = 2;
    firstSettings.showModeHelpButton = true;
    secondSettings.quickJpegQuality = 77;
    secondSettings.wheelBehavior = 1;
    bool firstSaved = false;
    std::thread firstWrite([&] { firstSaved = first.Save(firstSettings); });
    firstWrite.join();
    CHECK(firstSaved);
    CHECK(second.Save(secondSettings));
    const AppSettings concurrentSaved = SettingsPersistenceStore(options).Load();
    CHECK(concurrentSaved.lastSequenceFps == 111 && concurrentSaved.quickJpegQuality == 77);
    CHECK(concurrentSaved.chromaLastCombineMode == 2 && concurrentSaved.wheelBehavior == 1);
    CHECK(concurrentSaved.showModeHelpButton);
    CHECK(!concurrentSaved.thumbnailSidebarExpanded && concurrentSaved.thumbnailSidebarWidth == 333);
    CHECK(concurrentSaved.thumbnailSortMode == 18 && concurrentSaved.thumbnailSizeMode == 2 && concurrentSaved.thumbnailCustomCellDip == 312);
    CHECK(concurrentSaved.thumbnailRecentFolders == L"C:\\recent");
    CHECK(concurrentSaved.thumbnailFrequentFolders == L"C:\\frequent");
    CHECK(concurrentSaved.thumbnailFavoriteFolders == L"C:\\favorite");
    CHECK(concurrentSaved.ocrEngine == 1);

    // Both stores read the same baseline, so the later save wins a same-field
    // conflict while the unrelated fields from the first save remain merged.
    SettingsPersistenceStore conflictFirst(options);
    SettingsPersistenceStore conflictSecond(options);
    AppSettings conflictFirstSettings = conflictFirst.Load();
    AppSettings conflictSecondSettings = conflictSecond.Load();
    conflictFirstSettings.thumbnailSidebarWidth = 331;
    conflictSecondSettings.thumbnailSidebarWidth = 334;
    CHECK(conflictFirst.Save(conflictFirstSettings));
    CHECK(conflictSecond.Save(conflictSecondSettings));
    const AppSettings conflictLoaded = SettingsPersistenceStore(options).Load();
    CHECK(conflictLoaded.thumbnailSidebarWidth == 334);
    CHECK(conflictLoaded.chromaLastCombineMode == 2 && conflictLoaded.wheelBehavior == 1);

    SettingsPersistenceOptions missingHelpOptions = options;
    missingHelpOptions.settingsPath = (root / L"missing_show_help.ini").wstring();
    missingHelpOptions.windowStatePath = (root / L"missing_show_help_window.bin").wstring();
    missingHelpOptions.mutexName += L".missing-help";
    missingHelpOptions.migrateLegacySettings = false;
    CHECK(WriteUnicodeProfileFixture(L"Viewing", L"AutoFit", L"1",
        missingHelpOptions.settingsPath.c_str()) != FALSE);
    const AppSettings missingHelpLoaded = SettingsPersistenceStore(missingHelpOptions).Load();
    CHECK(missingHelpLoaded.showModeHelpButton);
    CHECK(missingHelpLoaded.rawJpegGroupBrowse && missingHelpLoaded.preferRasterCompanion);

    SettingsPersistenceOptions invalidHelpOptions = options;
    invalidHelpOptions.settingsPath = (root / L"invalid_show_help.ini").wstring();
    invalidHelpOptions.windowStatePath = (root / L"invalid_show_help_window.bin").wstring();
    invalidHelpOptions.mutexName += L".invalid-help";
    invalidHelpOptions.migrateLegacySettings = false;
    CHECK(WriteUnicodeProfileFixture(L"Viewing", L"ShowModeHelpButton", L"not-a-number",
        invalidHelpOptions.settingsPath.c_str()) != FALSE);
    const AppSettings invalidHelpLoaded = SettingsPersistenceStore(invalidHelpOptions).Load();
    CHECK(invalidHelpLoaded.showModeHelpButton);

    const fs::path blocked = root / L"blocked";
    { std::ofstream marker(blocked, std::ios::binary); marker << "x"; }
    SettingsPersistenceOptions badOptions = options;
    badOptions.settingsPath = (blocked / L"settings.ini").wstring();
    badOptions.windowStatePath = (blocked / L"window_state.bin").wstring();
    badOptions.mutexName += L".bad";
    AppSettings badSettings;
    CHECK(!SettingsPersistenceStore(badOptions).Save(badSettings));

    SettingsPersistenceOptions legacyOptions = options;
    legacyOptions.settingsPath = (root / L"migrated.ini").wstring();
    legacyOptions.legacySettingsPath = (root / L"legacy.ini").wstring();
    legacyOptions.windowStatePath = (root / L"migrated_window.bin").wstring();
    legacyOptions.mutexName += L".legacy";
    const unsigned char legacyBom[] = {0xffu, 0xfeu};
    {
        std::ofstream legacyFile(legacyOptions.legacySettingsPath.c_str(), std::ios::binary);
        legacyFile.write(reinterpret_cast<const char*>(legacyBom), sizeof(legacyBom));
    }
    CHECK(WriteUnicodeProfileFixture(L"OCR", L"SecretKey", L"legacy-plaintext",
        legacyOptions.legacySettingsPath.c_str()) != FALSE);
    CHECK(WriteUnicodeProfileFixture(L"Shortcuts", L"Open", L"27",
        legacyOptions.legacySettingsPath.c_str()) != FALSE);
    CHECK(WriteUnicodeProfileFixture(L"Shortcuts", L"Save", L"79",
        legacyOptions.legacySettingsPath.c_str()) != FALSE);
    CHECK(WriteUnicodeProfileFixture(L"Shortcuts", L"Copy", L"79",
        legacyOptions.legacySettingsPath.c_str()) != FALSE);
    SettingsPersistenceStore legacyStore(legacyOptions);
    const AppSettings migratedSettings = legacyStore.Load();
    CHECK(migratedSettings.ocrSecretKey == L"legacy-plaintext");
    CHECK(legacyStore.shortcutGroupFallbackOnLastLoad());
    CHECK(migratedSettings.shortcutOpen == defaultShortcuts.shortcutOpen);
    wchar_t migratedMalformedRaw[64]{};
    CHECK(GetPrivateProfileStringW(L"Shortcuts", L"Open", L"", migratedMalformedRaw,
        static_cast<DWORD>(std::size(migratedMalformedRaw)), legacyOptions.settingsPath.c_str()) > 0u);
    CHECK(std::wstring(migratedMalformedRaw) == L"27");
    std::ifstream migratedFile(root / L"migrated.ini", std::ios::binary);
    const std::string migratedText((std::istreambuf_iterator<char>(migratedFile)), std::istreambuf_iterator<char>());
    CHECK(migratedText.find("legacy-plaintext") == std::string::npos);

    SettingsPersistenceOptions unknownOptions = options;
    unknownOptions.settingsPath = (root / L"unknown-settings.ini").wstring();
    unknownOptions.windowStatePath = (root / L"unknown-window.bin").wstring();
    unknownOptions.mutexName += L".publication-unknown";
    unknownOptions.migrateLegacySettings = false;
    SettingsPersistenceStore unknownStore(unknownOptions);
    AppSettings unknownSettings;
    unknownSettings.lastSequenceFps = 73;
    {
        ScopedEnvironmentVariable controlled(L"QIEWER_CONTROLLED_GUI_TEST", L"1");
        ScopedEnvironmentVariable failure(L"QIEWER_TEST_PUBLISH_NEW_POST_IDENTITY_FAILURE", L"1");
#if defined(QIEWER_ENABLE_TEST_HOOKS)
        CHECK(!unknownStore.Save(unknownSettings));
        CHECK(!unknownStore.saveCanRetry());
        CHECK(unknownStore.inspectionPath() == unknownOptions.settingsPath);
#else
        CHECK(unknownStore.Save(unknownSettings));
        CHECK(unknownStore.saveCanRetry());
        CHECK(unknownStore.inspectionPath().empty());
#endif
        CHECK(fs::is_regular_file(unknownOptions.settingsPath));
        CHECK(SettingsPersistenceStore(unknownOptions).Load().lastSequenceFps == 73);
    }
    // Stopping an automatic replay does not prohibit a later intentional save.
    unknownSettings.lastSequenceFps = 74;
    CHECK(unknownStore.Save(unknownSettings));
    CHECK(unknownStore.inspectionPath().empty());
    CHECK(SettingsPersistenceStore(unknownOptions).Load().lastSequenceFps == 74);

    // Onboarding state: defaults, encode/decode round-trip, monotonic/OR merge, explicit reset.
    {
        CHECK(defaultShortcuts.onboardingWelcomeVersion == 0u);
        CHECK(defaultShortcuts.onboardingModeTipsMask == 0u);
        const auto parsedInvalidOnboarding = DecodeSettingsIni(ParseSettingsIni(
            L"[General]\nOnboardingWelcomeVersion=bad\nOnboardingModeTipsMask=notanumber\n"));
        CHECK(parsedInvalidOnboarding.onboardingWelcomeVersion == 0u);
        CHECK(parsedInvalidOnboarding.onboardingModeTipsMask == 0u);

        SettingsPersistenceOptions onbOptions = options;
        onbOptions.settingsPath = (root / L"onboarding-settings.ini").wstring();
        onbOptions.windowStatePath = (root / L"onboarding-window.bin").wstring();
        onbOptions.mutexName += L".onboarding";
        onbOptions.migrateLegacySettings = false;

        SettingsPersistenceStore onbStoreA(onbOptions);
        SettingsPersistenceStore onbStoreB(onbOptions);
        AppSettings onbA = onbStoreA.Load();
        AppSettings onbB = onbStoreB.Load();

        CHECK(onbStoreA.PersistOnboardingWelcomeVersion(onbA, 1u));
        CHECK(onbStoreA.PersistOnboardingModeTipRead(onbA, 1u << 0u));
        CHECK(onbStoreB.PersistOnboardingModeTipRead(onbB, 1u << 5u));

        const AppSettings reloaded = SettingsPersistenceStore(onbOptions).Load();
        CHECK(reloaded.onboardingWelcomeVersion == 1u);
        CHECK(reloaded.onboardingModeTipsMask == ((1u << 0u) | (1u << 5u)));

        // Lower version write must never regress onboardingWelcomeVersion.
        AppSettings stale = reloaded;
        CHECK(onbStoreA.PersistOnboardingWelcomeVersion(stale, 0u));
        CHECK(SettingsPersistenceStore(onbOptions).Load().onboardingWelcomeVersion == 1u);

        // Explicit reset clears both fields on disk and in memory.
        AppSettings toReset = reloaded;
        CHECK(onbStoreA.ResetOnboardingState(toReset));
        CHECK(toReset.onboardingWelcomeVersion == 0u);
        CHECK(toReset.onboardingModeTipsMask == 0u);
        const AppSettings afterReset = SettingsPersistenceStore(onbOptions).Load();
        CHECK(afterReset.onboardingWelcomeVersion == 0u);
        CHECK(afterReset.onboardingModeTipsMask == 0u);

        // An unrelated save from a window loaded before the reset must not
        // restore its old welcome version or any old tip bits.
        AppSettings staleWindow = onbB;
        staleWindow.uiAnimations = !staleWindow.uiAnimations;
        CHECK(onbStoreB.Save(staleWindow));
        const AppSettings afterStaleSave = SettingsPersistenceStore(onbOptions).Load();
        CHECK(afterStaleSave.onboardingWelcomeVersion == 0u);
        CHECK(afterStaleSave.onboardingModeTipsMask == 0u);
        CHECK(staleWindow.onboardingWelcomeVersion == 0u && staleWindow.onboardingModeTipsMask == 0u);

        // Even when given a pre-reset snapshot, an acknowledgement adds only
        // its requested bit. A welcome acknowledgement cannot restore old tips.
        AppSettings staleAcknowledgement = onbB;
        CHECK(onbStoreB.PersistOnboardingModeTipRead(staleAcknowledgement, 1u << 2u));
        CHECK(staleAcknowledgement.onboardingWelcomeVersion == 0u);
        CHECK(staleAcknowledgement.onboardingModeTipsMask == (1u << 2u));
        AppSettings staleWelcome = onbB;
        CHECK(onbStoreB.PersistOnboardingWelcomeVersion(staleWelcome, 2u));
        CHECK(staleWelcome.onboardingWelcomeVersion == 2u);
        CHECK(staleWelcome.onboardingModeTipsMask == (1u << 2u));

        // Ordinary additions from separate loaded snapshots also merge.
        SettingsPersistenceStore onbStoreC(onbOptions);
        SettingsPersistenceStore onbStoreD(onbOptions);
        AppSettings onbC = onbStoreC.Load();
        AppSettings onbD = onbStoreD.Load();
        onbC.onboardingModeTipsMask |= 1u << 3u;
        onbD.onboardingModeTipsMask |= 1u << 4u;
        CHECK(onbStoreC.Save(onbC));
        CHECK(onbStoreD.Save(onbD));
        const AppSettings afterAdditions = SettingsPersistenceStore(onbOptions).Load();
        CHECK(afterAdditions.onboardingWelcomeVersion == 2u);
        CHECK(afterAdditions.onboardingModeTipsMask == ((1u << 2u) | (1u << 3u) | (1u << 4u)));
        CHECK(onbStoreC.PersistOnboardingWelcomeVersion(onbC, 1u));
        CHECK(onbC.onboardingWelcomeVersion == 2u);

        // A failed explicit write or reset leaves the caller's state intact.
        SettingsPersistenceStore blockedStore(badOptions);
        AppSettings blockedSettings = afterAdditions;
        CHECK(!blockedStore.PersistOnboardingModeTipRead(blockedSettings, 1u << 6u));
        CHECK(!blockedStore.PersistOnboardingWelcomeVersion(blockedSettings, 3u));
        CHECK(!blockedStore.ResetOnboardingState(blockedSettings));
        CHECK(blockedSettings.onboardingWelcomeVersion == afterAdditions.onboardingWelcomeVersion);
        CHECK(blockedSettings.onboardingModeTipsMask == afterAdditions.onboardingModeTipsMask);
    }

    fs::remove_all(root, error);
    return 0;
}
