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
    const AppSettings parsed = DecodeSettingsIni(document);
    CHECK(parsed.lastSequenceFps == 48 && !parsed.sequenceAutoLoop);
    CHECK(parsed.staticImageEditorExecutable == L"C:\\Old Editor\\editor.exe");
    CHECK(parsed.toolbarAutoHideSeconds == 0.25);
    CHECK(!parsed.fileDetailsHidden);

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
    const auto serialized = SerializeSettingsIni(EncodeSettingsIni(roundTrip));
    CHECK(serialized.find(L"AutoOptimizeStrength") == std::wstring::npos);
    CHECK(serialized.find(L"AutoOptimizeLuminanceStrength") == std::wstring::npos);
    CHECK(serialized.find(L"AutoOptimizeColorStrength") == std::wstring::npos);
    const AppSettings decodedRoundTrip = DecodeSettingsIni(ParseSettingsIni(serialized));
    CHECK(decodedRoundTrip.lastSequenceFps == 144 && decodedRoundTrip.ocrSecretKey == L"plain-pure-test");
    CHECK(decodedRoundTrip.fileDetailsHidden);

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
    current.cropJpegQuality = 77;
    current.fileDetailsHidden = true;
    current.normalWindowLeft = 111;
    current.normalWindowTop = 222;
    current.normalWindowWidth = 900;
    current.normalWindowHeight = 700;
    current.normalWindowDpi = 120;
    const AppSettings merged = MergeSettings(current, &baseline, disk);
    CHECK(merged.lastSequenceFps == 60 && merged.cropJpegQuality == 77);
    CHECK(merged.fileDetailsHidden);
    CHECK(merged.normalWindowLeft == 111 && merged.normalWindowWidth == 900);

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
    SettingsPersistenceOptions options;
    options.settingsPath = (root / L"settings.ini").wstring();
    options.windowStatePath = (root / L"window_state.bin").wstring();
    options.legacySettingsPath = (root / L"legacy.ini").wstring();
    options.mutexName = L"Local\\Qiewer.SettingsPersistenceTest." + std::to_wstring(GetCurrentProcessId());
    const fs::path controlledRoot = root / L"controlled_default";
    ScopedEnvironmentVariable controlledEnvironment(L"QIEWER_CONTROLLED_GUI_TEST_ROOT", controlledRoot.wstring());
    SettingsPersistenceStore controlledDefaultStore;
    CHECK(controlledDefaultStore.options().settingsPath == (controlledRoot / L"settings.ini").wstring());
    CHECK(controlledDefaultStore.options().windowStatePath == (controlledRoot / L"window_state.bin").wstring());
    CHECK(!controlledDefaultStore.options().migrateLegacySettings);
    CHECK(controlledDefaultStore.options().mutexName.find(L"Controlled.") != std::wstring::npos);
    AppSettings controlledSettings;
    controlledSettings.lastSequenceFps = 55;
    CHECK(controlledDefaultStore.Save(controlledSettings));
    CHECK(fs::exists(controlledRoot / L"settings.ini"));
    SettingsPersistenceStore store(options);
    AppSettings persisted;
    persisted.lastSequenceFps = 72;
    persisted.cropJpegQuality = 86;
    persisted.fileDetailsHidden = true;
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
    CHECK(loaded.ocrSecretKey == L"unit-secret-not-plaintext");
    CHECK(WritePrivateProfileStringW(L"General", L"UnknownFutureKey", L"preserve-me",
        options.settingsPath.c_str()) != FALSE);
    AppSettings preserveUnknown = loaded;
    preserveUnknown.quickPngQuality = 66;
    CHECK(reader.Save(preserveUnknown));
    wchar_t preserved[64]{};
    CHECK(GetPrivateProfileStringW(L"General", L"UnknownFutureKey", L"", preserved,
        static_cast<DWORD>(std::size(preserved)), options.settingsPath.c_str()) > 0u);
    CHECK(std::wstring(preserved) == L"preserve-me");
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
    secondSettings.quickJpegQuality = 77;
    bool firstSaved = false;
    std::thread firstWrite([&] { firstSaved = first.Save(firstSettings); });
    firstWrite.join();
    CHECK(firstSaved);
    CHECK(second.Save(secondSettings));
    const AppSettings concurrentSaved = SettingsPersistenceStore(options).Load();
    CHECK(concurrentSaved.lastSequenceFps == 111 && concurrentSaved.quickJpegQuality == 77);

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
    CHECK(WritePrivateProfileStringW(L"OCR", L"SecretKey", L"legacy-plaintext",
        legacyOptions.legacySettingsPath.c_str()) != FALSE);
    CHECK(SettingsPersistenceStore(legacyOptions).Load().ocrSecretKey == L"legacy-plaintext");
    std::ifstream migratedFile(root / L"migrated.ini", std::ios::binary);
    const std::string migratedText((std::istreambuf_iterator<char>(migratedFile)), std::istreambuf_iterator<char>());
    CHECK(migratedText.find("legacy-plaintext") == std::string::npos);

    fs::remove_all(root, error);
    return 0;
}
