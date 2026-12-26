#pragma once

#include "settings.h"

#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace fasticc {

// A platform-independent representation of the settings.ini fields Qiewer owns.
// Section and key lookup follows Win32 profile API case-insensitive semantics.
class SettingsIniDocument {
public:
    std::wstring Get(std::wstring_view section, std::wstring_view key,
        std::wstring_view fallback = L"") const;
    int GetInt(std::wstring_view section, std::wstring_view key, int fallback) const;
    void Set(std::wstring_view section, std::wstring_view key, std::wstring value);

private:
    using Values = std::map<std::wstring, std::wstring>;
    std::map<std::wstring, Values> sections_;

    friend SettingsIniDocument ParseSettingsIni(std::wstring_view text);
    friend std::wstring SerializeSettingsIni(const SettingsIniDocument& document);
};

SettingsIniDocument ParseSettingsIni(std::wstring_view text);
std::wstring SerializeSettingsIni(const SettingsIniDocument& document);
AppSettings DecodeSettingsIni(const SettingsIniDocument& document,
    bool* shortcutGroupFallback = nullptr);
SettingsIniDocument EncodeSettingsIni(const AppSettings& settings);

// `baseline == nullptr` gives the same first-save behavior as SaveSettings:
// current replaces disk. Otherwise only fields changed from baseline replace disk.
AppSettings MergeSettings(const AppSettings& current, const AppSettings* baseline,
    const AppSettings& disk);

bool ValidateWindowPlacement(const AppSettings& settings) noexcept;
constexpr std::size_t kWindowPlacementRecordSize = 32u;
std::vector<std::uint8_t> EncodeWindowPlacement(const AppSettings& settings);
bool DecodeWindowPlacement(const std::vector<std::uint8_t>& bytes, AppSettings& settings);

// Supply explicit paths and a unique mutex in tests. Empty paths select Qiewer's
// production LocalAppData location and its legacy FastICCView migration source.
struct SettingsPersistenceOptions {
    std::wstring settingsPath;
    std::wstring legacySettingsPath;
    std::wstring windowStatePath;
    std::wstring mutexName;
    bool migrateLegacySettings = true;
};

class SettingsPersistenceStore {
public:
    explicit SettingsPersistenceStore(SettingsPersistenceOptions options = {});

    AppSettings Load();
    bool Save(AppSettings& settings, bool ocrSecretExplicitlyEdited = false);
    bool ClaimRawJpegPreviewNotice(AppSettings& settings);
    bool PersistOnboardingWelcomeVersion(AppSettings& settings, std::uint32_t version);
    bool PersistOnboardingModeTipRead(AppSettings& settings, std::uint32_t bitMask);
    bool ResetOnboardingState(AppSettings& settings);
    bool SaveWindowPlacement(const AppSettings& settings);
    const SettingsPersistenceOptions& options() const noexcept { return options_; }
    DWORD lastError() const noexcept { return lastError_; }
    // The most recent failed Save may be retried only when no physical
    // publication attempt was submitted. Publication ambiguity and durable
    // recovery diagnostics deliberately disable automatic retry.
    bool saveCanRetry() const noexcept { return saveCanRetry_; }
    const std::wstring& inspectionPath() const noexcept { return inspectionPath_; }
    bool shortcutGroupFallbackOnLastLoad() const noexcept { return shortcutGroupFallbackOnLastLoad_; }

private:
    bool SaveImpl(AppSettings& settings, bool ocrSecretExplicitlyEdited, bool* noticeClaimed,
        bool resetOnboarding = false, std::optional<std::uint32_t> welcomeVersion = std::nullopt,
        std::optional<std::uint32_t> tipMask = std::nullopt);
    SettingsPersistenceOptions options_;
    std::mutex mutex_;
    std::optional<AppSettings> baseline_;
    unsigned long tempSequence_ = 0u;
    DWORD lastError_ = ERROR_SUCCESS;
    bool saveCanRetry_ = true;
    std::wstring inspectionPath_;
    bool shortcutGroupFallbackOnLastLoad_ = false;
};

}  // namespace fasticc
