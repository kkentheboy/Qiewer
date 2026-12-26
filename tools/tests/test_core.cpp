#include "../../src/editor_preview_histogram.h"
#include "../../src/jpeg_preview_metadata.h"
#include "../../src/raw_orientation.h"
#include "chroma_key.h"
#include "../../src/animation_runtime.h"
#include "../../src/apng_runtime.h"
#include "../../src/browse_runtime.h"
#include "../../src/compare_family.h"
#include "../../src/auto_optimize.h"
#include "../../src/save_policy.h"
#include "../../src/image_scale.h"
#include "../../src/image_scale_internal.h"
#include "../../src/file_identity.h"
#include "../../src/jpeg_fast_decoder.h"
#include "../../src/preview_proxy.h"
#include "../../src/edit_recipe.h"
#include "../../src/edit_session.h"
#include "../../src/restore_engine.h"
#include "../../src/thread_pool.h"
#include "../../src/sequence_runtime.h"
#include "../../src/split_detector.h"
#include "../../src/split_session.h"
#include "../../src/oklch_preview.h"
#include "../../src/png_structure.h"
#include "../../src/png_quantizer.h"
#include "../../src/png_perceptual.h"
#include "../../src/thumbnail_handler_state.h"
#include "../../src/ui/hsl_color_picker_popup.h"
#include "../../src/ui/numeric_scrub_edit.h"
#include "../../src/ui/popup_toggle_guard.h"

#include <array>
#include <atomic>
#include <chrono>
#include <stdexcept>
#include <thread>
#include <future>
#include <algorithm>
#include <cstdlib>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <functional>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <numeric>
#include <random>
#include <set>
#include <string>
#include <vector>

#if defined(FASTICC_HAVE_LIBJPEG)
extern "C" {
#include <jpeglib.h>
}
#endif

namespace {

[[noreturn]] void FailCheck(const char* expression, const char* file, int line) {
    std::cerr << "CHECK failed: " << expression << " at " << file << ':' << line << '\n';
    std::exit(EXIT_FAILURE);
}

void Check(bool condition, const char* expression, const char* file, int line) {
    if (!condition) {
        FailCheck(expression, file, line);
    }
}

#define CHECK(expression) Check(static_cast<bool>(expression), #expression, __FILE__, __LINE__)

fasticc::ThumbnailRegistryValue MakeRegistryStringValue(const std::wstring& value,
    std::uint32_t type = 1u) {
    fasticc::ThumbnailRegistryValue result;
    result.present = true;
    result.type = type;
    result.data.resize((value.size() + 1u) * sizeof(wchar_t));
    std::memcpy(result.data.data(), value.c_str(), result.data.size());
    return result;
}

bool RegistryValueToString(const fasticc::ThumbnailRegistryValue& value,
    std::wstring& text) {
    text.clear();
    if (!value.present || (value.type != 1u && value.type != 2u) ||
        value.data.size() % sizeof(wchar_t) != 0u) return false;
    text.resize(value.data.size() / sizeof(wchar_t));
    if (!text.empty()) {
        std::memcpy(text.data(), value.data.data(), value.data.size());
        if (text.back() == L'\0') text.pop_back();
    }
    return true;
}

class FakeThumbnailHandlerBackend final : public fasticc::ThumbnailHandlerRegistryBackend {
public:
    bool keyPresent = false;
    bool currentPresent = false;
    std::wstring current;
    fasticc::ThumbnailRegistryValue currentValue;
    // Model content that may be added below/alongside the default handler by
    // another owner. Restore must preserve it when Qiewer's default is gone.
    bool namedValuePresent = false;
    bool subkeyPresent = false;
    bool machinePresent = false;
    std::wstring machine;
    bool backupPresent = false;
    bool backupHadPrevious = false;
    std::wstring backupPrevious;
    fasticc::ThumbnailRegistryValue backupPreviousValue;
    bool failReadCurrent = false;
    bool failReadEffective = false;
    bool failWriteCurrent = false;
    bool failDeleteCurrent = false;
    bool failReadBackup = false;
    bool failWriteBackup = false;
    bool failDeleteBackup = false;
    bool changeBeforeDelete = false;
    std::wstring changedValue;
    int writeCurrentCount = 0;
    int writeBackupCount = 0;

    fasticc::ThumbnailRegistryReadResult ReadCurrentHandler(
        const std::wstring&, std::wstring& value) override {
        if (failReadCurrent) return fasticc::ThumbnailRegistryReadResult::Error;
        if (!currentPresent) {
            value.clear();
            return fasticc::ThumbnailRegistryReadResult::Missing;
        }
        value = current;
        return fasticc::ThumbnailRegistryReadResult::Present;
    }

    fasticc::ThumbnailRegistryReadResult ReadEffectiveHandler(
        const std::wstring&, std::wstring& value) override {
        if (failReadEffective) return fasticc::ThumbnailRegistryReadResult::Error;
        if (currentPresent) {
            value = current;
            return fasticc::ThumbnailRegistryReadResult::Present;
        }
        if (machinePresent) {
            value = machine;
            return fasticc::ThumbnailRegistryReadResult::Present;
        }
        value.clear();
        return fasticc::ThumbnailRegistryReadResult::Missing;
    }

    bool WriteCurrentHandler(const std::wstring&, const std::wstring& value) override {
        if (failWriteCurrent) return false;
        ++writeCurrentCount;
        keyPresent = true;
        currentPresent = true;
        current = value;
        currentValue = MakeRegistryStringValue(value);
        return true;
    }

    fasticc::ThumbnailRegistryReadResult ReadCurrentHandlerValue(
        const std::wstring&, fasticc::ThumbnailRegistryValue& value) override {
        if (failReadCurrent) return fasticc::ThumbnailRegistryReadResult::Error;
        if (!currentPresent) {
            value = {};
            return fasticc::ThumbnailRegistryReadResult::Missing;
        }
        value = currentValue.present ? currentValue : MakeRegistryStringValue(current);
        return fasticc::ThumbnailRegistryReadResult::Present;
    }

    bool WriteCurrentHandlerValue(const std::wstring&,
        const fasticc::ThumbnailRegistryValue& value) override {
        if (failWriteCurrent || !value.present) return false;
        ++writeCurrentCount;
        keyPresent = true;
        currentPresent = true;
        currentValue = value;
        RegistryValueToString(value, current);
        return true;
    }

    bool DeleteCurrentHandler(const std::wstring&,
        const std::wstring& expectedOwned) override {
        if (failDeleteCurrent) return false;
        if (changeBeforeDelete) {
            changeBeforeDelete = false;
            currentPresent = true;
            current = changedValue;
            currentValue = MakeRegistryStringValue(changedValue);
        }
        if (!currentPresent || !fasticc::IsSameThumbnailHandler(current, expectedOwned)) return true;
        currentPresent = false;
        current.clear();
        currentValue = {};
        if (!namedValuePresent && !subkeyPresent) keyPresent = false;
        return true;
    }

    fasticc::ThumbnailRegistryReadResult ReadBackup(
        const std::wstring&, bool& hadPrevious,
        fasticc::ThumbnailRegistryValue& previousHandler) override {
        if (failReadBackup) return fasticc::ThumbnailRegistryReadResult::Error;
        if (!backupPresent) {
            hadPrevious = false;
            previousHandler = {};
            return fasticc::ThumbnailRegistryReadResult::Missing;
        }
        hadPrevious = backupHadPrevious;
        previousHandler = backupPreviousValue.present
            ? backupPreviousValue : MakeRegistryStringValue(backupPrevious);
        return fasticc::ThumbnailRegistryReadResult::Present;
    }

    bool WriteBackup(const std::wstring&, bool hadPrevious,
        const fasticc::ThumbnailRegistryValue& previousHandler) override {
        if (failWriteBackup) return false;
        ++writeBackupCount;
        backupPresent = true;
        backupHadPrevious = hadPrevious;
        backupPreviousValue = hadPrevious ? previousHandler : fasticc::ThumbnailRegistryValue{};
        backupPrevious.clear();
        RegistryValueToString(backupPreviousValue, backupPrevious);
        return true;
    }

    bool DeleteBackup(const std::wstring&) override {
        if (failDeleteBackup) return false;
        backupPresent = false;
        backupHadPrevious = false;
        backupPrevious.clear();
        backupPreviousValue = {};
        return true;
    }
};

void TestThumbnailHandlerState() {
    constexpr wchar_t kQiewer[] = L"{ACC2EEBE-219F-4BD4-871C-B2F57AEB2B61}";
    constexpr wchar_t kAdobe[] = L"{11111111-2222-3333-4444-555555555555}";
    constexpr wchar_t kSageThumbs[] = L"{AAAAAAAA-BBBB-CCCC-DDDD-EEEEEEEEEEEE}";
    const std::wstring extension = L".psd";

    FakeThumbnailHandlerBackend missing;
    CHECK(fasticc::EnableThumbnailHandler(missing, extension, kQiewer));
    CHECK(missing.currentPresent && missing.current == kQiewer);
    CHECK(missing.backupPresent && !missing.backupHadPrevious);
    CHECK(fasticc::RestoreThumbnailHandler(missing, extension, kQiewer));
    CHECK(!missing.currentPresent && !missing.backupPresent);

    // The handler key may contain later third-party values/subkeys. Simulate
    // the production registry backend's default-only deletion and ensure the
    // generic restore verification accepts the surviving shared container.
    FakeThumbnailHandlerBackend sharedKey;
    sharedKey.keyPresent = true;
    sharedKey.currentPresent = true;
    sharedKey.current = kQiewer;
    sharedKey.namedValuePresent = true;
    sharedKey.subkeyPresent = true;
    CHECK(fasticc::RestoreThumbnailHandler(sharedKey, extension, kQiewer));
    CHECK(!sharedKey.currentPresent && sharedKey.keyPresent &&
        sharedKey.namedValuePresent && sharedKey.subkeyPresent);
    CHECK(fasticc::RestoreThumbnailHandler(sharedKey, extension, kQiewer));
    CHECK(sharedKey.keyPresent && sharedKey.namedValuePresent && sharedKey.subkeyPresent);

    // The value can change after the state-machine ownership check. The
    // backend's same-handle expected-value check must leave that takeover in
    // place, and post-delete verification must surface the failed restore.
    FakeThumbnailHandlerBackend deleteRace;
    deleteRace.currentPresent = true;
    deleteRace.current = kQiewer;
    deleteRace.changeBeforeDelete = true;
    deleteRace.changedValue = kAdobe;
    CHECK(!fasticc::RestoreThumbnailHandler(deleteRace, extension, kQiewer));
    CHECK(deleteRace.currentPresent && deleteRace.current == kAdobe);

    FakeThumbnailHandlerBackend adobe;
    adobe.currentPresent = true;
    adobe.current = kAdobe;
    CHECK(fasticc::EnableThumbnailHandler(adobe, extension, kQiewer));
    CHECK(adobe.current == kQiewer && adobe.backupHadPrevious &&
        adobe.backupPrevious == kAdobe);
    CHECK(fasticc::RestoreThumbnailHandler(adobe, extension, kQiewer));
    CHECK(adobe.currentPresent && adobe.current == kAdobe && !adobe.backupPresent);

    // A legacy backup may be REG_EXPAND_SZ. Its type and raw UTF-16 payload
    // must survive the takeover round-trip instead of being coerced to REG_SZ.
    FakeThumbnailHandlerBackend expandString;
    expandString.currentPresent = true;
    expandString.current = kAdobe;
    expandString.currentValue = MakeRegistryStringValue(kAdobe, 2u);
    CHECK(fasticc::EnableThumbnailHandler(expandString, extension, kQiewer));
    CHECK(expandString.backupPreviousValue.present &&
        expandString.backupPreviousValue.type == 2u);
    CHECK(fasticc::RestoreThumbnailHandler(expandString, extension, kQiewer));
    CHECK(expandString.currentValue.present && expandString.currentValue.type == 2u &&
        expandString.currentValue.data == MakeRegistryStringValue(kAdobe, 2u).data);

    FakeThumbnailHandlerBackend binaryBackup;
    binaryBackup.currentPresent = true;
    binaryBackup.current = kQiewer;
    binaryBackup.backupPresent = true;
    binaryBackup.backupHadPrevious = true;
    binaryBackup.backupPreviousValue = {true, 3u, {0u, 0x7fu, 0xffu}};
    CHECK(fasticc::RestoreThumbnailHandler(binaryBackup, extension, kQiewer));
    CHECK(binaryBackup.currentValue.present && binaryBackup.currentValue.type == 3u &&
        binaryBackup.currentValue.data == std::vector<std::uint8_t>({0u, 0x7fu, 0xffu}) &&
        !binaryBackup.backupPresent);

    FakeThumbnailHandlerBackend takeover;
    takeover.currentPresent = true;
    takeover.current = kAdobe;
    CHECK(fasticc::EnableThumbnailHandler(takeover, extension, kQiewer));
    takeover.current = kSageThumbs;
    CHECK(fasticc::RestoreThumbnailHandler(takeover, extension, kQiewer));
    CHECK(takeover.currentPresent && takeover.current == kSageThumbs);
    CHECK(takeover.backupPresent && takeover.backupPrevious == kAdobe);

    FakeThumbnailHandlerBackend repeated;
    repeated.currentPresent = true;
    repeated.current = kAdobe;
    CHECK(fasticc::EnableThumbnailHandler(repeated, extension, kQiewer));
    CHECK(fasticc::EnableThumbnailHandler(repeated, extension, kQiewer));
    CHECK(repeated.backupPresent && repeated.backupPrevious == kAdobe);

    FakeThumbnailHandlerBackend restoreFailure;
    restoreFailure.currentPresent = true;
    restoreFailure.current = kAdobe;
    CHECK(fasticc::EnableThumbnailHandler(restoreFailure, extension, kQiewer));
    restoreFailure.failWriteCurrent = true;
    CHECK(!fasticc::RestoreThumbnailHandler(restoreFailure, extension, kQiewer));
    CHECK(restoreFailure.backupPresent && restoreFailure.backupPrevious == kAdobe);

    FakeThumbnailHandlerBackend writeFailure;
    writeFailure.currentPresent = true;
    writeFailure.current = kAdobe;
    writeFailure.failWriteCurrent = true;
    CHECK(!fasticc::EnableThumbnailHandler(writeFailure, extension, kQiewer));
    CHECK(writeFailure.current == kAdobe && !writeFailure.backupPresent);

    // HKCR may inherit the real handler from HKLM even when HKCU has no value.
    // PSD/PSB retain their existing replacement policy, but disabling must reveal
    // the inherited handler instead of copying or deleting it.
    FakeThumbnailHandlerBackend inheritedPsd;
    inheritedPsd.machinePresent = true;
    inheritedPsd.machine = kAdobe;
    CHECK(fasticc::EnableThumbnailHandler(inheritedPsd, extension, kQiewer));
    CHECK(inheritedPsd.currentPresent && inheritedPsd.current == kQiewer);
    CHECK(inheritedPsd.backupPresent && !inheritedPsd.backupHadPrevious);
    CHECK(fasticc::RestoreThumbnailHandler(inheritedPsd, extension, kQiewer));
    std::wstring effective;
    CHECK(inheritedPsd.ReadEffectiveHandler(extension, effective) ==
        fasticc::ThumbnailRegistryReadResult::Present);
    CHECK(effective == kAdobe && !inheritedPsd.currentPresent && !inheritedPsd.backupPresent);

    // AI is non-invasive: an effective native/third-party CLSID from HKLM/HKCR
    // wins, no HKCU override or backup is created, and close/uninstall are no-ops.
    FakeThumbnailHandlerBackend nativeAi;
    nativeAi.machinePresent = true;
    nativeAi.machine = kAdobe;
    CHECK(fasticc::EnableThumbnailHandler(nativeAi, L".ai", kQiewer, true));
    CHECK(!nativeAi.currentPresent && !nativeAi.backupPresent);
    CHECK(nativeAi.writeCurrentCount == 0 && nativeAi.writeBackupCount == 0);
    CHECK(fasticc::RestoreThumbnailHandler(nativeAi, L".ai", kQiewer));
    CHECK(fasticc::RestoreThumbnailHandler(nativeAi, L".ai", kQiewer));
    CHECK(nativeAi.ReadEffectiveHandler(L".ai", effective) ==
        fasticc::ThumbnailRegistryReadResult::Present);
    CHECK(effective == kAdobe);

    FakeThumbnailHandlerBackend invalidAi;
    invalidAi.machinePresent = true;
    invalidAi.machine = L"not-a-clsid";
    CHECK(fasticc::EnableThumbnailHandler(invalidAi, L".ai", kQiewer, true));
    CHECK(invalidAi.currentPresent && invalidAi.current == kQiewer);
}

fasticc::DecodedImage MakeGradientImage(std::uint32_t width, std::uint32_t height) {
    fasticc::DecodedImage image;
    image.width = width;
    image.height = height;
    image.srgbPixels.resize(static_cast<std::size_t>(width) * height * 4u);
    for (std::size_t y = 0; y < height; ++y) {
        for (std::size_t x = 0; x < width; ++x) {
            const std::size_t offset = (y * width + x) * 4u;
            const float t = static_cast<float>(x + y) /
                static_cast<float>(std::max<std::size_t>(1u, width + height - 2u));
            image.srgbPixels[offset + 0] = static_cast<BYTE>(20 + std::lround(150.0f * t));
            image.srgbPixels[offset + 1] = static_cast<BYTE>(28 + std::lround(160.0f * t));
            image.srgbPixels[offset + 2] = static_cast<BYTE>(38 + std::lround(170.0f * t));
            image.srgbPixels[offset + 3] = 255;
        }
    }
    image.displayPixels = image.srgbPixels;
    return image;
}


fasticc::DecodedImage MakeGrayDistribution(
    const std::vector<std::pair<float, std::size_t>>& groups,
    std::uint32_t seed) {
    std::mt19937 generator(seed);
    std::vector<BYTE> values;
    for (const auto& group : groups) {
        const float center = group.first;
        const float sigma = center < 15.0f || center > 85.0f ? 4.0f : 8.0f;
        std::normal_distribution<float> distribution(center, sigma);
        for (std::size_t index = 0; index < group.second; ++index) {
            const float l = std::clamp(distribution(generator), 0.0f, 100.0f);
            values.push_back(static_cast<BYTE>(std::lround(l * 2.55f)));
        }
    }
    const std::uint32_t width = 320u;
    const std::uint32_t height = static_cast<std::uint32_t>((values.size() + width - 1u) / width);
    fasticc::DecodedImage image;
    image.width = width;
    image.height = height;
    image.srgbPixels.assign(static_cast<std::size_t>(width) * height * 4u, 0u);
    for (std::size_t index = 0; index < static_cast<std::size_t>(width) * height; ++index) {
        const BYTE value = values[std::min(index, values.size() - 1u)];
        const std::size_t offset = index * 4u;
        image.srgbPixels[offset + 0] = value;
        image.srgbPixels[offset + 1] = value;
        image.srgbPixels[offset + 2] = value;
        image.srgbPixels[offset + 3] = 255u;
    }
    image.displayPixels = image.srgbPixels;
    return image;
}


void TestBrowseRuntime() {
    using fasticc::AdvanceBrowseNavigation;
    using fasticc::BrowseNavigationState;
    using fasticc::BuildSettledWorkingSetOffsets;
    using fasticc::WrapBrowseIndex;

    BrowseNavigationState state{};
    state = AdvanceBrowseNavigation(state, 1, 1000u, 180u);
    CHECK(state.burstCount == 1 && !state.fast && !state.visualBurst && state.lastDirection == 1);
    state = AdvanceBrowseNavigation(state, 1, 1100u, 180u);
    CHECK(state.burstCount == 2 && !state.fast && !state.visualBurst);
    state = AdvanceBrowseNavigation(state, -1, 1150u, 180u);
    CHECK(state.burstCount == 3 && !state.fast && !state.visualBurst && state.lastDirection == -1);
    state = AdvanceBrowseNavigation(state, -1, 1400u, 180u);
    CHECK(state.burstCount == 1 && !state.fast && !state.visualBurst);

    BrowseNavigationState humanBurst{};
    humanBurst = AdvanceBrowseNavigation(humanBurst, 1, 2000u, 300u);
    humanBurst = AdvanceBrowseNavigation(humanBurst, 1, 2250u, 300u);
    CHECK(humanBurst.burstCount == 2 && !humanBurst.fast && !humanBurst.visualBurst);

    BrowseNavigationState heldBurst{};
    heldBurst = AdvanceBrowseNavigation(heldBurst, 1, 3000u, 300u, false);
    CHECK(heldBurst.burstCount == 1 && !heldBurst.fast && !heldBurst.visualBurst);
    heldBurst = AdvanceBrowseNavigation(heldBurst, 1, 3060u, 300u, true);
    CHECK(heldBurst.burstCount == 2 && heldBurst.fast && heldBurst.visualBurst &&
        heldBurst.lastDirection == 1);

    CHECK(BuildSettledWorkingSetOffsets(1, 4u, 1u) ==
        std::vector<int>({1, 2, -1, 3, 4}));
    CHECK(BuildSettledWorkingSetOffsets(-1, 4u, 1u) ==
        std::vector<int>({-1, -2, 1, -3, -4}));
    CHECK(BuildSettledWorkingSetOffsets(1, 2u, 1u) ==
        std::vector<int>({1, 2, -1}));
    CHECK(BuildSettledWorkingSetOffsets(1, 2u, 0u) ==
        std::vector<int>({1, 2}));

    CHECK(WrapBrowseIndex(0u, 5u, -1) == 4u);
    CHECK(WrapBrowseIndex(4u, 5u, 1) == 0u);
    CHECK(WrapBrowseIndex(2u, 5u, -1) == 1u);
    CHECK(WrapBrowseIndex(2u, 5u, 1) == 3u);
    CHECK(WrapBrowseIndex(0u, 1u, -1) == 0u);
    CHECK(WrapBrowseIndex(0u, 0u, 1) == 0u);
}

void TestSequenceRuntime() {
    using namespace fasticc;
    const std::size_t largeFrameBytes = 4096u * 2160u * 4u;
    const auto zeroBudget = BuildSequenceBufferPlan(
        2, 240, 10.0, 0u, largeFrameBytes);
    CHECK(zeroBudget.desiredFrames == 0u);
    CHECK(zeroBudget.initialFrames == 0u && zeroBudget.resumeFrames == 0u);

    const auto currentOnly = BuildSequenceBufferPlan(
        2, 240, 10.0, largeFrameBytes, largeFrameBytes);
    CHECK(currentOnly.desiredFrames == 0u);

    const auto oneAhead = BuildSequenceBufferPlan(
        2, 240, 10.0, largeFrameBytes * 2u, largeFrameBytes);
    CHECK(oneAhead.desiredFrames == 1u);
    CHECK(oneAhead.initialFrames == 1u && oneAhead.resumeFrames == 1u);

    const auto plan = BuildSequenceBufferPlan(
        300, 30, 2.0, 512u * 1024u * 1024u, 1920u * 1080u * 4u);
    CHECK(plan.desiredFrames >= 2 && plan.desiredFrames <= 240);
    CHECK(plan.initialFrames == 6u);
    CHECK(plan.initialFrames >= plan.resumeFrames);
    CHECK(plan.resumeFrames > plan.fallbackFrames);

    const auto fullyResidentPlan = BuildSequenceBufferPlan(
        20, 30, 2.0, 256u * 1024u * 1024u, 1920u * 1080u * 4u);
    CHECK(fullyResidentPlan.desiredFrames == 19u);
    CHECK(fullyResidentPlan.initialFrames == 6u);

    const auto hugeTinySequence = BuildSequenceBufferPlan(
        10000, 30, 2.0, 512u * 1024u * 1024u, 64u * 64u * 4u);
    CHECK(hugeTinySequence.desiredFrames == 9999u);
    CHECK(hugeTinySequence.initialFrames == 6u);

    SequenceBufferUiState ui{};
    ui = ResolveSequenceBufferUiState(ui, 0u, 0u, false, false);
    CHECK(!ui.latched && ui.targetFrames == 0u);
    ui = ResolveSequenceBufferUiState(ui, 100u, 60u, false, false);
    CHECK(!ui.latched && ui.targetFrames == 100u);
    ui = ResolveSequenceBufferUiState(ui, 100u, 100u, false, false);
    CHECK(ui.latched);
    ui = ResolveSequenceBufferUiState(ui, 100u, 72u, false, false);
    CHECK(ui.latched);
    // Live available-memory estimates may drift while playback is healthy; a
    // completed UI buffer must remain stable until an explicit reset/underrun.
    ui = ResolveSequenceBufferUiState(ui, 96u, 72u, false, false);
    CHECK(ui.latched && ui.targetFrames == 100u);
    ui = ResolveSequenceBufferUiState(ui, 100u, 72u, false, true);
    CHECK(!ui.latched);
    // Explicit settings/sequence changes reset the UI state before resolving a
    // new target, so a real configured target change still starts a new fill.
    ui = ResolveSequenceBufferUiState(SequenceBufferUiState{}, 80u, 79u, false, false);
    CHECK(!ui.latched && ui.targetFrames == 80u);

    // FPS retargeting changes only the required forward-frame target. Existing
    // resident frames remain valid and can immediately satisfy a lower target.
    const std::size_t tinyFrameBytes = 256u * 256u * 4u;
    const std::size_t retargetBudget = tinyFrameBytes * 128u;
    const auto plan24 = BuildSequenceBufferPlan(300u, 24, 3.0,
        retargetBudget, tinyFrameBytes);
    const auto plan30 = BuildSequenceBufferPlan(300u, 30, 3.0,
        retargetBudget, tinyFrameBytes);
    CHECK(plan24.desiredFrames == 72u);
    CHECK(plan30.desiredFrames == 90u);
    auto retarget = ResolveSequenceFpsRetarget(plan24, 300u, 72u, false);
    CHECK(retarget.ready && retarget.requiredAheadFrames == 72u);
    retarget = ResolveSequenceFpsRetarget(plan30, 300u, 72u, false);
    CHECK(!retarget.ready && retarget.requiredAheadFrames == 90u);
    retarget = ResolveSequenceFpsRetarget(plan30, 300u, 90u, false);
    CHECK(retarget.ready);
    retarget = ResolveSequenceFpsRetarget(plan30, 300u, 0u, true);
    CHECK(retarget.ready);

    const auto target = ResolveSequenceClockTarget(0, 1000000, 1000000, 30, 300, true);
    CHECK(target.frameIndex == 30);
    const auto wrapped = ResolveSequenceClockTarget(290, 1000000, 1000000, 30, 300, true);
    CHECK(wrapped.frameIndex == 20);
    const auto ended = ResolveSequenceClockTarget(299, 1000000, 1000000, 30, 300, false);
    CHECK(ended.frameIndex == 299 && ended.reachedEnd);

    auto mode = ResolveSequencePlaybackMode(
        SequencePlaybackMode::Stopped, 0, plan, true, false);
    CHECK(mode.mode == SequencePlaybackMode::DropFrameWarmup);
    mode = ResolveSequencePlaybackMode(
        mode.mode, plan.resumeFrames, plan, true, false);
    CHECK(mode.mode == SequencePlaybackMode::BufferedPlayback);
    mode = ResolveSequencePlaybackMode(
        mode.mode, plan.fallbackFrames + 1u, plan, true, false);
    CHECK(mode.mode == SequencePlaybackMode::BufferedPlayback);
    mode = ResolveSequencePlaybackMode(
        mode.mode, plan.fallbackFrames, plan, true, false);
    CHECK(mode.mode == SequencePlaybackMode::DropFrameWarmup);
    mode = ResolveSequencePlaybackMode(mode.mode, 0, plan, true, true);
    CHECK(mode.mode == SequencePlaybackMode::Seeking);
    mode = ResolveSequencePlaybackMode(mode.mode, 0, plan, false, false);
    CHECK(mode.mode == SequencePlaybackMode::Stopped);

    std::vector<bool> ready{true, false, false, true, false, true};
    CHECK(FindBestReadyFrame(ready, 5, 5, false) == 5);
    CHECK(FindBestReadyFrame(ready, 4, 4, false) == 3);
    CHECK(FindBestReadyFrame(ready, 1, 3, false) == 0);
    std::vector<bool> wrapReady{false, false, false, true, false, true};
    CHECK(FindBestReadyFrame(wrapReady, 0, 2, true) == 5);
    CHECK(FindBestReadyFrame(ready, 2, 1, false) == ready.size());
}

void TestSequenceRuntimeInvariants() {
    using namespace fasticc;
    std::mt19937_64 generator(0xFA57C0DEu);
    std::uniform_int_distribution<std::size_t> frameCountDistribution(0u, 20000u);
    std::uniform_int_distribution<int> fpsDistribution(-100, 400);
    std::uniform_real_distribution<double> secondsDistribution(-5.0, 20.0);
    std::uniform_int_distribution<std::size_t> frameBytesDistribution(0u, 64u * 1024u * 1024u);
    std::uniform_int_distribution<std::size_t> capacityDistribution(0u, 1000u);

    for (int iteration = 0; iteration < 10000; ++iteration) {
        const std::size_t frameCount = frameCountDistribution(generator);
        const std::size_t frameBytes = frameBytesDistribution(generator);
        const std::size_t effectiveFrameBytes = std::max<std::size_t>(1u, frameBytes);
        const std::size_t requestedCapacity = capacityDistribution(generator);
        const std::size_t maximumCacheBytes = requestedCapacity >
                std::numeric_limits<std::size_t>::max() / effectiveFrameBytes
            ? std::numeric_limits<std::size_t>::max()
            : requestedCapacity * effectiveFrameBytes;
        const SequenceBufferPlan plan = BuildSequenceBufferPlan(
            frameCount,
            fpsDistribution(generator),
            secondsDistribution(generator),
            maximumCacheBytes,
            frameBytes);

        const std::size_t aheadLimit = frameCount > 0u ? frameCount - 1u : 0u;
        CHECK(plan.desiredFrames <= aheadLimit);
        CHECK(plan.initialFrames <= plan.desiredFrames);
        CHECK(plan.resumeFrames <= plan.desiredFrames);
        CHECK(plan.fallbackFrames <= plan.resumeFrames);
        if (frameCount < 2u || maximumCacheBytes < effectiveFrameBytes) {
            CHECK(plan.desiredFrames == 0u);
        } else {
            const std::size_t totalCapacity = maximumCacheBytes / effectiveFrameBytes;
            CHECK(plan.desiredFrames + 1u <= totalCapacity || plan.desiredFrames == 0u);
        }
    }
}

void TestAnimationRuntime() {
    using namespace fasticc;
    const AnimationTimeline timeline = BuildAnimationTimeline({0u, 40u, 60u});
    CHECK(timeline.frameEndMs.size() == 3u);
    CHECK(timeline.frameEndMs[0] == 100u);
    CHECK(timeline.cycleMs == 200u);
    CHECK(ResolveAnimationClockTarget(0, timeline, true).frameIndex == 0u);
    CHECK(ResolveAnimationClockTarget(99, timeline, true).frameIndex == 0u);
    CHECK(ResolveAnimationClockTarget(100, timeline, true).frameIndex == 1u);
    CHECK(ResolveAnimationClockTarget(140, timeline, true).frameIndex == 2u);
    CHECK(ResolveAnimationClockTarget(200, timeline, true).frameIndex == 0u);
    const auto final = ResolveAnimationClockTarget(200, timeline, false);
    CHECK(final.reachedEnd && final.frameIndex == 2u);

    const auto native = BuildAnimationProxyPlan(800u, 600u, 10u, 64u * 1024u * 1024u);
    CHECK(native.playable && native.width == 800u && native.height == 600u);
    const auto proxy = BuildAnimationProxyPlan(3840u, 2160u, 240u, 192u * 1024u * 1024u);
    CHECK(proxy.playable && proxy.scale >= 0.10 && proxy.scale < 1.0);
    CHECK(proxy.estimatedBytes <= 192u * 1024u * 1024u);
    const auto viewportBounded = BuildAnimationProxyPlan(
        4000u, 3000u, 2u, 192u * 1024u * 1024u, 1600u);
    CHECK(viewportBounded.playable);
    CHECK(std::max(viewportBounded.width, viewportBounded.height) <= 1600u);
    CHECK(viewportBounded.estimatedBytes <= 192u * 1024u * 1024u);
    const auto rejected = BuildAnimationProxyPlan(12000u, 12000u, 1000u, 16u * 1024u * 1024u);
    CHECK(!rejected.playable);
}


void TestApngRuntime() {
    using namespace fasticc;
    std::vector<std::uint8_t> png = {137u, 80u, 78u, 71u, 13u, 10u, 26u, 10u};
    auto appendBe32 = [&](std::uint32_t value) {
        png.push_back(static_cast<std::uint8_t>((value >> 24u) & 0xffu));
        png.push_back(static_cast<std::uint8_t>((value >> 16u) & 0xffu));
        png.push_back(static_cast<std::uint8_t>((value >> 8u) & 0xffu));
        png.push_back(static_cast<std::uint8_t>(value & 0xffu));
    };
    auto appendChunk = [&](const char type[5], const std::vector<std::uint8_t>& data) {
        appendBe32(static_cast<std::uint32_t>(data.size()));
        png.insert(png.end(), type, type + 4u);
        png.insert(png.end(), data.begin(), data.end());
        png.insert(png.end(), 4u, 0u); // parser is structural; CRC is rebuilt for standalone frames.
    };
    auto be32 = [](std::vector<std::uint8_t>& out, std::uint32_t value) {
        out.push_back(static_cast<std::uint8_t>((value >> 24u) & 0xffu));
        out.push_back(static_cast<std::uint8_t>((value >> 16u) & 0xffu));
        out.push_back(static_cast<std::uint8_t>((value >> 8u) & 0xffu));
        out.push_back(static_cast<std::uint8_t>(value & 0xffu));
    };
    std::vector<std::uint8_t> ihdr;
    be32(ihdr, 2u); be32(ihdr, 2u);
    ihdr.insert(ihdr.end(), {8u, 6u, 0u, 0u, 0u});
    appendChunk("IHDR", ihdr);
    std::vector<std::uint8_t> actl;
    be32(actl, 2u); be32(actl, 0u);
    appendChunk("acTL", actl);
    auto makeFctl = [&](std::uint32_t sequence) {
        std::vector<std::uint8_t> data;
        be32(data, sequence);
        be32(data, 2u); be32(data, 2u); be32(data, 0u); be32(data, 0u);
        data.push_back(0u); data.push_back(1u); // delay numerator = 1
        data.push_back(0u); data.push_back(10u); // delay denominator = 10
        data.push_back(0u); data.push_back(0u); // dispose/blend
        return data;
    };
    appendChunk("fcTL", makeFctl(0u));
    appendChunk("IDAT", {0x01u});
    appendChunk("fcTL", makeFctl(1u));
    std::vector<std::uint8_t> fdat;
    be32(fdat, 2u);
    fdat.push_back(0x02u);
    appendChunk("fdAT", fdat);
    appendChunk("IEND", {});

    CHECK(BufferHasAnimatedPngControlChunk(png.data(), png.size()));
    ApngParseResult parsed;
    CHECK(ParseApngPayloads(png, parsed));
    CHECK(parsed.canvasWidth == 2u && parsed.canvasHeight == 2u);
    CHECK(parsed.frames.size() == 2u);
    CHECK(parsed.frames[0].idatSlices.size() == 1u);
    CHECK(parsed.frames[1].idatSlices.size() == 1u);
    CHECK(parsed.frames[0].delayNumerator == 1u && parsed.frames[0].delayDenominator == 10u);
    const auto standalone = BuildStandaloneApngFramePng(png, parsed, parsed.frames[1]);
    CHECK(standalone.size() > 40u);
    CHECK(standalone[0] == 137u && standalone[1] == 80u && standalone[2] == 78u && standalone[3] == 71u);
    CHECK(standalone.size() >= 12u);
    CHECK(standalone[standalone.size() - 4u] == 0xaeu);
    CHECK(standalone[standalone.size() - 3u] == 0x42u);
    CHECK(standalone[standalone.size() - 2u] == 0x60u);
    CHECK(standalone[standalone.size() - 1u] == 0x82u);

    std::vector<std::uint8_t> staticPng = png;
    const auto actlMarker = std::search(staticPng.begin(), staticPng.end(),
        reinterpret_cast<const std::uint8_t*>("acTL"),
        reinterpret_cast<const std::uint8_t*>("acTL") + 4u);
    CHECK(actlMarker != staticPng.end());
    if (actlMarker != staticPng.end()) *actlMarker = static_cast<std::uint8_t>('x');
    CHECK(!BufferHasAnimatedPngControlChunk(staticPng.data(), staticPng.size()));
}

void TestConsolidatedPreviewSafety() {
    using namespace fasticc;
    const std::vector<unsigned char> pixels{0,0,0,255, 0,128,255,255, 1,2,3,0};
    const auto h = SampleEditorPreviewHistogram(pixels,3,1);
    CHECK(h.count == 2 && h.highlights == 1 && h.shadows == 1);
    CHECK(h.rgb[0][255] == 1 && h.rgb[1][128] == 1 && h.rgb[2][0] == 2);
    CHECK(SampleEditorPreviewHistogram(pixels,4,1).count == 0);
    const std::vector<unsigned char> translucent{0,64,128,128, 255,255,255,0};
    const auto alpha = SampleEditorPreviewHistogram(translucent,2,1);
    CHECK(alpha.count == 1 && alpha.highlights == 1 && alpha.shadows == 0);
    CHECK(alpha.rgb[0][255] == 1 && alpha.rgb[1][128] == 1 && alpha.rgb[2][0] == 1);
    std::vector<unsigned char> overlay;
    std::size_t overlayW = 0, overlayH = 0;
    CHECK(!BuildEditorClippingOverlayBgra(pixels, 3, 1, false, false, overlay, overlayW, overlayH));
    CHECK(overlay.empty() && overlayW == 0 && overlayH == 0);
    CHECK(BuildEditorClippingOverlayBgra(pixels, 3, 1, true, true, overlay, overlayW, overlayH));
    CHECK(overlayW == 3 && overlayH == 1 && overlay.size() == 12u);
    CHECK(overlay[0] == 192u && overlay[1] == 96u && overlay[2] == 36u && overlay[3] == 192u); // shadow blue
    CHECK(overlay[4] == 36u && overlay[5] == 36u && overlay[6] == 192u && overlay[7] == 192u); // highlight red
    CHECK(overlay[8] == 0u && overlay[9] == 0u && overlay[10] == 0u && overlay[11] == 0u); // transparent ignored
    const auto packet = [](const std::string& xml) {
        const char header[] = "http://ns.adobe.com/xap/1.0/";
        std::vector<unsigned char> data(header, header + sizeof(header));
        data.insert(data.end(), xml.begin(), xml.end());
        return data;
    };
    auto xmp = packet(R"xml(<rdf:RDF xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#" xmlns:a="http://ns.adobe.com/xap/1.0/" xmlns:t="http://ns.adobe.com/tiff/1.0/" xmlns:e="http://ns.adobe.com/exif/1.0/" xmlns:n="http://ns.adobe.com/xmp/note/"><rdf:Description t:Make="Camera" t:Orientation="6" n:HasExtendedXMP="digest" e:PixelXDimension="100"><a:Thumbnails><rdf:Bag><rdf:li>OLD_THUMBNAIL</rdf:li></rdf:Bag></a:Thumbnails><t:ImageLength>200</t:ImageLength><e:LensModel>Lens A</e:LensModel></rdf:Description></rdf:RDF>)xml");
    const auto beforeSize = xmp.size();
    CHECK(!DiscardOrSanitizeJpegPreviewMarker(0xe1,xmp.data(),xmp.size(),640,480));
    const std::string xml(xmp.begin(),xmp.end());
    CHECK(xmp.size() == beforeSize && xml.find("OLD_THUMBNAIL") == std::string::npos);
    CHECK(xml.find("Thumbnails") == std::string::npos && xml.find("HasExtendedXMP") == std::string::npos);
    CHECK(xml.find("t:Make=\"Camera\"") != std::string::npos && xml.find("Lens A") != std::string::npos);
    CHECK(xml.find("t:Orientation=\"1\"") != std::string::npos && xml.find("e:PixelXDimension=\"640\"") != std::string::npos);
    CHECK(xml.find("<t:ImageLength>480</t:ImageLength>") != std::string::npos);
    auto clean = packet(R"xml(<x:r xmlns:x="urn:example" x:label="Thumbnails and PreviewImage are words"/>)xml");
    const auto originalClean = clean;
    CHECK(!DiscardOrSanitizeJpegPreviewMarker(0xe1,clean.data(),clean.size(),640,480) && clean == originalClean);
    auto malformed = packet("<a><b></a>");
    CHECK(DiscardOrSanitizeJpegPreviewMarker(0xe1,malformed.data(),malformed.size()));

    unsigned char jfxx[]{'J','F','X','X',0,0x10,1,2};
    CHECK(DiscardOrSanitizeJpegPreviewMarker(0xe0,jfxx,sizeof(jfxx)));
    unsigned char exif[]{'E','x','i','f',0,0,1,2};
    CHECK(!DiscardOrSanitizeJpegPreviewMarker(0xe1,exif,sizeof(exif)) && exif[6]==1);
    unsigned char ps[]{'P','h','o','t','o','s','h','o','p',' ','3','.','0',0,
        '8','B','I','M',4,12,0,0,0,0,0,2,8,9,
        '8','B','I','M',4,4,0,0,0,0,0,2,5,6};
    CHECK(!DiscardOrSanitizeJpegPreviewMarker(0xed,ps,sizeof(ps)));
    CHECK(ps[18]==255 && ps[19]==255 && ps[26]==0 && ps[27]==0);
    CHECK(ps[32]==4 && ps[33]==4 && ps[40]==5 && ps[41]==6);
    std::wstring name;
    const auto known = +[](std::wstring_view path) { return path.size()>=5 && path.substr(path.size()-5)==L".webp"; };
    CHECK(NormalizeSaveCopyBaseName(L"client.v2.webp",SaveFormat::Png,name,nullptr,known) && name==L"client.v2");
}

void TestExtendedXmpAndLateMarkers() {
    using namespace fasticc;
    using namespace fasticc::jpeg_preview_detail;
    CHECK(XmpDigest("")=="D41D8CD98F00B204E9800998ECF8427E");
    CHECK(XmpDigest("abc")=="900150983CD24FB0D6963F7D28E17F72");
    CHECK(XmpDigest(std::string(1000,'a'))=="CABE45DCC9AE5B66BA86600CCA6B8BA8");
    const std::string xml=R"xml(<rdf:RDF xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#" xmlns:a="http://ns.adobe.com/xap/1.0/" xmlns:e="http://ns.adobe.com/exif/1.0/"><rdf:Description e:LensModel="Real Lens" e:PixelXDimension="123"><a:Thumbnails><rdf:Bag><rdf:li>ORIGINAL_PIXELS</rdf:li></rdf:Bag></a:Thumbnails></rdf:Description></rdf:RDF>)xml";
    const auto digest=XmpDigest(xml);
    const auto standard=[&](bool element=false) {
        std::string text=R"xml(<r:RDF xmlns:r="http://www.w3.org/1999/02/22-rdf-syntax-ns#" xmlns:n="http://ns.adobe.com/xmp/note/" xmlns:t="http://ns.adobe.com/tiff/1.0/"><r:Description t:Make="Camera")xml";
        if(element) text+="><n:HasExtendedXMP>"+digest+"</n:HasExtendedXMP></r:Description></r:RDF>";
        else text+=" n:HasExtendedXMP=\""+digest+"\"/></r:RDF>";
        std::vector<unsigned char> bytes(kStandardXmp,kStandardXmp+sizeof(kStandardXmp));
        bytes.insert(bytes.end(),text.begin(),text.end());return bytes;
    };
    const auto chunk=[&](std::size_t offset,std::size_t size) {
        std::vector<unsigned char> bytes(kExtendedXmp,kExtendedXmp+sizeof(kExtendedXmp));
        bytes.insert(bytes.end(),digest.begin(),digest.end());
        for(auto n:{xml.size(),offset}) for(int shift=24;shift>=0;shift-=8) bytes.push_back(static_cast<unsigned char>((n>>shift)&255u));
        bytes.insert(bytes.end(),xml.begin()+static_cast<std::ptrdiff_t>(offset),xml.begin()+static_cast<std::ptrdiff_t>(offset+size));return bytes;
    };
    const auto view=[](auto& b){return JpegXmpMarker{b.data(),b.size()};};
    const auto midpoint=xml.size()/2u;
    auto a=chunk(0,midpoint),b=chunk(midpoint,xml.size()-midpoint),main=standard(true);
    std::vector<JpegXmpMarker> group{view(b),view(main),view(a)};
    SanitizeJpegXmpGroup(group,640,480);
    CHECK(std::none_of(group.begin(),group.end(),[](const auto& m){return m.discard;}));
    constexpr auto prefix=sizeof(kExtendedXmp)+40u;
    const std::string combined=std::string(a.begin()+prefix,a.end())+std::string(b.begin()+prefix,b.end());
    const auto newDigest=XmpDigest(combined);
    CHECK(combined.size()==xml.size() && combined.find("ORIGINAL_PIXELS")==std::string::npos);
    CHECK(combined.find("Real Lens")!=std::string::npos && combined.find("PixelXDimension=\"640\"")!=std::string::npos);
    CHECK(std::string(a.begin()+sizeof(kExtendedXmp),a.begin()+sizeof(kExtendedXmp)+32)==newDigest);
    CHECK(std::string(main.begin(),main.end()).find(newDigest)!=std::string::npos);
    const auto aBefore=a,bBefore=b,mainBefore=main;
    SanitizeJpegXmpGroup(group,640,480);
    CHECK(a==aBefore && b==bBefore && main==mainBefore);
    // Missing, overlapping, corrupt, or unreferenced extension fragments must
    // never survive; unrelated standard shooting metadata must survive.
    for(int kind=0;kind<4;++kind) {
        a=chunk(0,midpoint);b=chunk(midpoint,xml.size()-midpoint);main=standard();
        if(kind==1) b=chunk(midpoint-1u,xml.size()-midpoint+1u);
        if(kind==2) b.back()=static_cast<unsigned char>(b.back()^1u);
        if(kind==3) main.clear();
        group={view(a)};
        if(kind!=0) group.push_back(view(b));
        if(kind!=3) group.push_back(view(main));
        SanitizeJpegXmpGroup(group,640,480);
        CHECK(group.front().discard);
        if(kind!=0) CHECK(group[1].discard);
        if(kind!=3) CHECK(!group.back().discard && std::string(main.begin(),main.end()).find("Camera")!=std::string::npos && std::string(main.begin(),main.end()).find("HasExtendedXMP")==std::string::npos);
    }
    const auto photoshopResource=[](unsigned int id,std::string_view data) {
        std::vector<unsigned char> ps{'P','h','o','t','o','s','h','o','p',' ','3','.','0',0,'8','B','I','M',static_cast<unsigned char>(id>>8u),static_cast<unsigned char>(id&255u),0,0};
        for(int shift=24;shift>=0;shift-=8) ps.push_back(static_cast<unsigned char>((data.size()>>shift)&255u));
        ps.insert(ps.end(),data.begin(),data.end());if(data.size()&1u)ps.push_back(0);return ps;
    };
    auto ps=photoshopResource(0x0424u,xml);
    CHECK(!DiscardOrSanitizeJpegPreviewMarker(0xed,ps.data(),ps.size(),640,480));
    CHECK(std::string(ps.begin(),ps.end()).find("ORIGINAL_PIXELS")==std::string::npos);
    CHECK(std::string(ps.begin(),ps.end()).find("Real Lens")!=std::string::npos);
    auto nested=photoshopResource(0x0422u,"camera + old preview");
    bool called=false;
    CHECK(!DiscardOrSanitizeJpegPreviewMarker(0xed,nested.data(),nested.size(),640,480,false,[&](unsigned char* data,std::size_t size){called=true;std::fill(data+9,data+size,static_cast<unsigned char>(0));return true;}));
    CHECK(called && nested[18]==4 && nested[19]==0x22 && std::string(nested.begin(),nested.end()).find("old preview")==std::string::npos);
    // Progressive-style segment sequence: stuffed 0xff, restart, late APP1,
    // a second scan and trailing data must all have the correct boundaries.
    std::vector<unsigned char> jpeg{0xff,0xd8,0xff,0xda,0,2,1,0xff,0,2,0xff,0xd0,3,0xff,0xe1,0,4,4,5,0xff,0xda,0,2,6,0xff,0xd9,7};
    std::size_t eoi=0;int seen=0;
    CHECK(VisitJpegSegments(jpeg.data(),jpeg.size(),[&](unsigned char& marker,unsigned char* payload,std::size_t size){if(marker==0xe1){CHECK(size==2 && payload[0]==4);++seen;}return true;},&eoi));
    CHECK(seen==1 && eoi==jpeg.size()-1);
    CHECK(!VisitJpegSegments(jpeg.data(),jpeg.size()-3,[](auto&,auto*,auto){return true;}));
}

void TestRawStatusMetadataAndClippingPrecision() {
    using namespace qiewer::raw;
    auto geometry=LibRawOpenedDimensions(6000,4000,6);
    CHECK(geometry.width==4000 && geometry.height==6000);
    CHECK(LibRawOpenedDimensions(6000,4000,90).width==4000);
    CHECK(LibRawOpenedDimensions(6000,4000,3).width==6000);
    std::wstring metadata=L"Camera";
    AppendRawDimensionsTrailer(metadata,geometry);
    const auto parsed=TakeRawDimensionsTrailer(metadata);
    CHECK(metadata==L"Camera" && parsed.width==4000 && parsed.height==6000);
    CHECK(TakeRawDimensionsTrailer(metadata).width==0);
    metadata.push_back(L'\0');metadata+=L"QRAW1:42949672960x4000";
    CHECK(TakeRawDimensionsTrailer(metadata).width==0 && metadata==L"Camera");
    CHECK(fasticc::EditorClippingPercent(30,10000)==L"0.3%");
    CHECK(fasticc::EditorClippingPercent(1,10000)==L"<0.1%");
    CHECK(fasticc::EditorClippingPercent(0,10000)==L"0%");
    CHECK(fasticc::EditorClippingPercent(100,100)==L"100.0%");
}

void TestSavePolicy() {
    using namespace fasticc;
    CHECK(CanUseLosslessSourceTransform(true));
    CHECK(!CanUseLosslessSourceTransform(false));

    auto decision = ResolveSavePolicy({
        SaveSourceKind::StaticRaster, true, true, false, false, true});
    CHECK(decision.overwriteSource);
    CHECK(decision.format == SaveFormat::PreserveSource);

    decision = ResolveSavePolicy({
        SaveSourceKind::StaticRaster, false, true, false, false, true});
    CHECK(!decision.overwriteSource && decision.besideSource);
    CHECK(decision.format == SaveFormat::Jpeg && decision.suffix == L"_edited");

    decision = ResolveSavePolicy({
        SaveSourceKind::StaticRaster, true, true, false, true, true});
    CHECK(!decision.overwriteSource && decision.besideSource);
    CHECK(decision.format == SaveFormat::Png && decision.suffix.empty());
    CHECK(decision.formatConversion);

    decision = ResolveSavePolicy({
        SaveSourceKind::StaticRaster, true, true, true, true, true});
    CHECK(decision.overwriteSource);
    CHECK(decision.format == SaveFormat::PreserveSource);

    decision = ResolveSavePolicy({
        SaveSourceKind::RawPreview, true, false, false, false, true});
    CHECK(!decision.overwriteSource && decision.besideSource);
    CHECK(decision.format == SaveFormat::Jpeg && decision.suffix == L"_preview");

    decision = ResolveSavePolicy({
        SaveSourceKind::RawPreview, true, false, false, true, true});
    CHECK(!decision.overwriteSource && decision.besideSource);
    CHECK(decision.format == SaveFormat::Png && decision.suffix == L"_preview");
    CHECK(!decision.formatConversion);

    decision = ResolveSavePolicy({
        SaveSourceKind::AnimatedImage, false, false, false, true, true});
    CHECK(decision.format == SaveFormat::Png && decision.suffix == L"_frame");

    // Non-alpha default-to-JPG setting (default true) vs unchecked (preserve source format).
    CHECK(SaveFormatFromExtension(L"C:\\img\\photo.JPG") == SaveFormat::Jpeg);
    CHECK(SaveFormatFromExtension(L"C:\\img\\logo.png") == SaveFormat::Png);
    CHECK(SaveFormatFromExtension(L"C:\\img\\anim.gif") == SaveFormat::Gif);
    CHECK(SaveFormatFromExtension(L"C:\\img\\print.tif") == SaveFormat::Tiff);
    CHECK(SaveFormatFromExtension(L"C:\\img\\raw.bmp") == SaveFormat::Bmp);
    CHECK(SaveFormatFromExtension(L"C:\\img\\camera.cr3") == SaveFormat::PreserveSource);

    CHECK(SaveFormatSupportsCmyk(SaveFormat::Jpeg));
    CHECK(SaveFormatSupportsCmyk(SaveFormat::Tiff));
    CHECK(!SaveFormatSupportsCmyk(SaveFormat::Png));
    CHECK(!SaveFormatSupportsCmyk(SaveFormat::Gif));
    CHECK(!SaveFormatSupportsCmyk(SaveFormat::Bmp));
    CHECK(SaveFormatSupportsAlpha(SaveFormat::Png));
    CHECK(SaveFormatSupportsAlpha(SaveFormat::Tiff));
    CHECK(SaveFormatSupportsAlpha(SaveFormat::Gif));
    CHECK(!SaveFormatSupportsAlpha(SaveFormat::Jpeg));
    CHECK(!SaveFormatSupportsAlpha(SaveFormat::Bmp));

    // Opaque PNG copy: default (saveOpaqueAsJpeg=true) -> JPEG; unchecked -> PNG.
    CHECK(ResolveDefaultCopyFormat(SaveFormat::Png, false, true, kEditDefaultSaveFormatAuto) == SaveFormat::Jpeg);
    CHECK(ResolveDefaultCopyFormat(SaveFormat::Png, false, false, kEditDefaultSaveFormatAuto) == SaveFormat::Png);
    CHECK(ResolveDefaultCopyFormat(SaveFormat::Tiff, false, false, kEditDefaultSaveFormatAuto) == SaveFormat::Tiff);
    CHECK(ResolveDefaultCopyFormat(SaveFormat::PreserveSource, false, false, kEditDefaultSaveFormatAuto) == SaveFormat::Png);
    // Transparent image with Auto defaults to PNG (or source alpha-capable format when unchecked).
    CHECK(ResolveDefaultCopyFormat(SaveFormat::Png, true, true, kEditDefaultSaveFormatAuto) == SaveFormat::Png);
    CHECK(ResolveDefaultCopyFormat(SaveFormat::Tiff, true, false, kEditDefaultSaveFormatAuto) == SaveFormat::Tiff);
    // Explicit Edit Mode default copy format overrides Auto rule.
    CHECK(ResolveDefaultCopyFormat(SaveFormat::Jpeg, false, true, PreferenceFromSaveFormat(SaveFormat::Png)) == SaveFormat::Png);
    CHECK(ResolveDefaultCopyFormat(SaveFormat::Jpeg, false, true, PreferenceFromSaveFormat(SaveFormat::Gif)) == SaveFormat::Gif);
    CHECK(ResolveDefaultCopyFormat(SaveFormat::Jpeg, false, true, PreferenceFromSaveFormat(SaveFormat::Tiff)) == SaveFormat::Tiff);
    CHECK(ResolveDefaultCopyFormat(SaveFormat::Jpeg, false, true, PreferenceFromSaveFormat(SaveFormat::Bmp)) == SaveFormat::Bmp);
    // Non-interactive fallback protects transparency; interactive dialog allows explicit selection with hint.
    CHECK(ResolveDefaultCopyFormat(SaveFormat::Png, true, true, PreferenceFromSaveFormat(SaveFormat::Jpeg), false) == SaveFormat::Png);
    CHECK(ResolveDefaultCopyFormat(SaveFormat::Png, true, true, PreferenceFromSaveFormat(SaveFormat::Jpeg), true) == SaveFormat::Jpeg);

    // Overwrite always preserves source format regardless of saveOpaqueAsJpeg / editDefaultSaveFormat.
    decision = ResolveSavePolicy({
        SaveSourceKind::StaticRaster, true, true, true, false, true,
        false, SaveFormat::Png, PreferenceFromSaveFormat(SaveFormat::Gif)});
    CHECK(decision.overwriteSource && decision.format == SaveFormat::PreserveSource);

    // Copy with saveOpaqueAsJpeg=false keeps opaque PNG as PNG.
    decision = ResolveSavePolicy({
        SaveSourceKind::StaticRaster, false, true, true, false, true,
        false, SaveFormat::Png, kEditDefaultSaveFormatAuto});
    CHECK(!decision.overwriteSource && decision.format == SaveFormat::Png && decision.suffix == L"_edited");

    // Copy with explicit Edit Mode default TIFF uses TIFF.
    decision = ResolveSavePolicy({
        SaveSourceKind::StaticRaster, false, true, false, false, true,
        true, SaveFormat::Jpeg, PreferenceFromSaveFormat(SaveFormat::Tiff)});
    CHECK(!decision.overwriteSource && decision.format == SaveFormat::Tiff && decision.suffix == L"_edited");

    // Save Copy filename normalization & safety checks.
    std::wstring normalizedName;
    std::wstring nameError;
    CHECK(NormalizeSaveCopyBaseName(L"   ", SaveFormat::Jpeg, normalizedName, &nameError) &&
        normalizedName.empty());
    CHECK(NormalizeSaveCopyBaseName(L"  my_export_v2  ", SaveFormat::Png, normalizedName, &nameError) &&
        normalizedName == L"my_export_v2");
    CHECK(NormalizeSaveCopyBaseName(L"photo.jpg", SaveFormat::Jpeg, normalizedName, &nameError) &&
        normalizedName == L"photo");
    CHECK(NormalizeSaveCopyBaseName(L"photo.jpeg", SaveFormat::Jpeg, normalizedName, &nameError) &&
        normalizedName == L"photo");
    CHECK(NormalizeSaveCopyBaseName(L"shot.v1.png", SaveFormat::Jpeg, normalizedName, &nameError) &&
        normalizedName == L"shot.v1");
    CHECK(NormalizeSaveCopyBaseName(L"photo.jpg", SaveFormat::Png, normalizedName, &nameError) && normalizedName == L"photo");
    CHECK(NormalizeSaveCopyBaseName(L"photo.jpeg", SaveFormat::Png, normalizedName, &nameError) && normalizedName == L"photo");
    CHECK(NormalizeSaveCopyBaseName(L"client.v2", SaveFormat::Png, normalizedName, &nameError) && normalizedName == L"client.v2");
    CHECK(NormalizeSaveCopyBaseName(L"client.v2.jpg", SaveFormat::Png, normalizedName, &nameError) && normalizedName == L"client.v2");
    CHECK(NormalizeSaveCopyBaseName(L"photo.jpg.png", SaveFormat::Png, normalizedName, &nameError) && normalizedName == L"photo");
    for (const auto* input : {L"photo.jpg.", L"photo.jpg .", L"photo.jpg .png", L"photo.jpg... .png "}) {
        CHECK(NormalizeSaveCopyBaseName(input,SaveFormat::Png,normalizedName,&nameError) && normalizedName==L"photo");
    }
    CHECK(!NormalizeSaveCopyBaseName(L".jpg",SaveFormat::Png,normalizedName,&nameError));
    CHECK(!NormalizeSaveCopyBaseName(L"CON .txt",SaveFormat::Png,normalizedName,&nameError));
    CHECK(NormalizeSaveCopyBaseName(L"archive.zip",SaveFormat::Png,normalizedName,&nameError) && normalizedName==L"archive.zip");
    CHECK(NormalizeSaveCopyBaseName(L"draft...", SaveFormat::Png, normalizedName, &nameError) &&
        normalizedName == L"draft");
    CHECK(!NormalizeSaveCopyBaseName(L"...", SaveFormat::Png, normalizedName, &nameError) &&
        !nameError.empty());
    CHECK(!NormalizeSaveCopyBaseName(L"bad/name", SaveFormat::Jpeg, normalizedName, &nameError) &&
        !nameError.empty());
    CHECK(!NormalizeSaveCopyBaseName(L"bad:name", SaveFormat::Jpeg, normalizedName, &nameError) &&
        !nameError.empty());
    CHECK(!NormalizeSaveCopyBaseName(L"CON", SaveFormat::Jpeg, normalizedName, &nameError) &&
        !nameError.empty());
    CHECK(!NormalizeSaveCopyBaseName(L"lpt1.txt", SaveFormat::Jpeg, normalizedName, &nameError) &&
        !nameError.empty());
    CHECK(!NormalizeSaveCopyBaseName(std::wstring(181u, L'a'), SaveFormat::Jpeg, normalizedName, &nameError) &&
        !nameError.empty());
}

void TestChromaKey() {
    using namespace fasticc;
    DecodedImage image;
    image.width = 9;
    image.height = 9;
    image.srgbPixels.assign(9u * 9u * 4u, 255u);
    auto set = [&](unsigned x, unsigned y, BYTE r, BYTE g, BYTE b, BYTE a = 255) {
        const size_t o = (static_cast<size_t>(y) * image.width + x) * 4u;
        image.srgbPixels[o + 0] = static_cast<BYTE>((static_cast<unsigned>(b) * a + 127u) / 255u);
        image.srgbPixels[o + 1] = static_cast<BYTE>((static_cast<unsigned>(g) * a + 127u) / 255u);
        image.srgbPixels[o + 2] = static_cast<BYTE>((static_cast<unsigned>(r) * a + 127u) / 255u);
        image.srgbPixels[o + 3] = a;
    };
    for (unsigned y = 0; y < 9; ++y) {
        for (unsigned x = 0; x < 9; ++x) set(x, y, 0, 0, 0);
    }
    for (unsigned y = 2; y <= 6; ++y) {
        for (unsigned x = 2; x <= 6; ++x) set(x, y, 0, 220, 40);
    }
    const ChromaKeySample black = SampleChromaColor(image, 0, 0);
    CHECK(black.valid && black.red == 0 && black.green == 0 && black.blue == 0);
    ChromaKeyOptions options;
    options.tolerance = 20;
    options.edgeRadius = 2;
    auto keyed = ApplyChromaKey(image, black, ChromaKeySelectionMode::Global, options);
    CHECK(keyed != nullptr);
    CHECK(keyed->srgbPixels[3] <= 16u);
    const size_t center = (4u * 9u + 4u) * 4u;
    CHECK(keyed->srgbPixels[center + 3u] >= 250u);
    for (size_t o = 0; o < keyed->srgbPixels.size(); o += 4u) {
        CHECK(keyed->srgbPixels[o] <= keyed->srgbPixels[o + 3u]);
        CHECK(keyed->srgbPixels[o + 1u] <= keyed->srgbPixels[o + 3u]);
        CHECK(keyed->srgbPixels[o + 2u] <= keyed->srgbPixels[o + 3u]);
    }

    // +/- chroma regression: subtracting the exact same soft selection from an
    // accumulated key must restore the immutable baseline, including feathered
    // alpha and premultiplied RGB.
    auto restored = RestoreChromaKeySelection(
        *keyed, image, black, ChromaKeySelectionMode::Global, options);
    CHECK(restored != nullptr);
    CHECK(restored->srgbPixels == image.srgbPixels);

    // Black-key/red-foreground halo regression. JPEG/resampling noise in the
    // transition pixel must be recoloured from nearby retained red and expressed
    // mainly through alpha, rather than surviving as an opaque grey/pink fringe.
    DecodedImage halo;
    halo.width = 13;
    halo.height = 7;
    halo.srgbPixels.assign(static_cast<size_t>(halo.width) * halo.height * 4u, 0u);
    auto setHalo = [&](unsigned x, unsigned y, BYTE r, BYTE g, BYTE b) {
        const size_t o = (static_cast<size_t>(y) * halo.width + x) * 4u;
        halo.srgbPixels[o + 0u] = b;
        halo.srgbPixels[o + 1u] = g;
        halo.srgbPixels[o + 2u] = r;
        halo.srgbPixels[o + 3u] = 255u;
    };
    for (unsigned y = 0; y < halo.height; ++y)
        for (unsigned x = 0; x < halo.width; ++x) setHalo(x, y, 0, 0, 0);
    for (unsigned y = 1; y + 1 < halo.height; ++y) {
        setHalo(4, y, 92, 24, 24);       // contaminated anti-aliased transition
        setHalo(5, y, 205, 20, 20);
        for (unsigned x = 6; x <= 10; ++x) setHalo(x, y, 238, 12, 12);
    }
    ChromaKeyOptions haloOptions;
    haloOptions.tolerance = 42;
    haloOptions.edgeRadius = 2;
    auto haloKeyed = ApplyChromaKey(
        halo, SampleChromaColor(halo, 0, 0), ChromaKeySelectionMode::Global, haloOptions);
    CHECK(haloKeyed != nullptr);
    const size_t haloEdge = (3u * halo.width + 4u) * 4u;
    const unsigned haloAlpha = haloKeyed->srgbPixels[haloEdge + 3u];
    CHECK(haloAlpha > 0u && haloAlpha < 250u);
    if (haloAlpha > 0u) {
        const unsigned straightR = haloKeyed->srgbPixels[haloEdge + 2u] * 255u / haloAlpha;
        const unsigned straightG = haloKeyed->srgbPixels[haloEdge + 1u] * 255u / haloAlpha;
        const unsigned straightB = haloKeyed->srgbPixels[haloEdge + 0u] * 255u / haloAlpha;
        CHECK(straightR > 150u);
        CHECK(straightG < 45u);
        CHECK(straightB < 45u);
    }
    ChromaKeyOptions haloFastOptions = haloOptions;
    haloFastOptions.fastPreview = true;
    auto haloFast = ApplyChromaKey(
        halo, SampleChromaColor(halo, 0, 0), ChromaKeySelectionMode::Global, haloFastOptions);
    CHECK(haloFast != nullptr);
    const unsigned fastAlpha = haloFast->srgbPixels[haloEdge + 3u];
    CHECK(fastAlpha > 0u && fastAlpha < 250u);
    if (fastAlpha > 0u) {
        const unsigned straightR = haloFast->srgbPixels[haloEdge + 2u] * 255u / fastAlpha;
        const unsigned straightG = haloFast->srgbPixels[haloEdge + 1u] * 255u / fastAlpha;
        const unsigned straightB = haloFast->srgbPixels[haloEdge + 0u] * 255u / fastAlpha;
        CHECK(straightR > 145u);
        CHECK(straightG < 52u);
        CHECK(straightB < 52u);
    }

    // Adaptive edge regression: a genuinely sharp key boundary should remain
    // narrow, while a gradual/defocused source boundary is allowed to spread
    // farther than the old fixed 1px feather.
    DecodedImage adaptive;
    adaptive.width = 22;
    adaptive.height = 5;
    adaptive.srgbPixels.assign(static_cast<size_t>(adaptive.width) * adaptive.height * 4u, 0u);
    auto setAdaptive = [&](unsigned x, unsigned y, BYTE r) {
        const size_t o = (static_cast<size_t>(y) * adaptive.width + x) * 4u;
        adaptive.srgbPixels[o + 0u] = 0u;
        adaptive.srgbPixels[o + 1u] = 0u;
        adaptive.srgbPixels[o + 2u] = r;
        adaptive.srgbPixels[o + 3u] = 255u;
    };
    const std::array<BYTE, 22> ramp = {
        0, 0, 0, 0, 0, 8, 18, 35, 58, 90, 128,
        170, 205, 228, 240, 240, 240, 240, 240, 240, 240, 240};
    for (unsigned y = 0; y < adaptive.height; ++y)
        for (unsigned x = 0; x < adaptive.width; ++x) setAdaptive(x, y, ramp[x]);
    const ChromaKeySample adaptiveBlack = SampleChromaColor(adaptive, 0u, 0u);
    ChromaKeyOptions fixedAdaptive;
    fixedAdaptive.tolerance = 42;
    fixedAdaptive.edgeRadius = 1;
    fixedAdaptive.adaptiveEdge = false;
    auto fixedEdge = ApplyChromaKey(
        adaptive, adaptiveBlack, ChromaKeySelectionMode::Global, fixedAdaptive);
    ChromaKeyOptions softAdaptive = fixedAdaptive;
    softAdaptive.adaptiveEdge = true;
    softAdaptive.maximumAdaptiveEdgeRadius = 6;
    auto adaptiveEdge = ApplyChromaKey(
        adaptive, adaptiveBlack, ChromaKeySelectionMode::Global, softAdaptive);
    CHECK(fixedEdge != nullptr && adaptiveEdge != nullptr);
    int fixedPartial = 0;
    int adaptivePartial = 0;
    for (unsigned x = 0; x < adaptive.width; ++x) {
        const size_t o = (2u * adaptive.width + x) * 4u;
        const BYTE fixedAlpha = fixedEdge->srgbPixels[o + 3u];
        const BYTE adaptiveAlpha = adaptiveEdge->srgbPixels[o + 3u];
        if (fixedAlpha > 8u && fixedAlpha < 247u) ++fixedPartial;
        if (adaptiveAlpha > 8u && adaptiveAlpha < 247u) ++adaptivePartial;
    }
    const size_t softOuter = (2u * adaptive.width + 5u) * 4u;
    CHECK(adaptiveEdge->srgbPixels[softOuter + 3u] >
          fixedEdge->srgbPixels[softOuter + 3u]);
    CHECK(adaptivePartial >= fixedPartial);

    DecodedImage local;
    local.width = 11;
    local.height = 11;
    local.srgbPixels.assign(11u * 11u * 4u, 255u);
    auto setLocal = [&](unsigned x, unsigned y, BYTE v) {
        const size_t o = (static_cast<size_t>(y) * local.width + x) * 4u;
        local.srgbPixels[o + 0] = v;
        local.srgbPixels[o + 1] = v;
        local.srgbPixels[o + 2] = v;
        local.srgbPixels[o + 3] = 255u;
    };
    for (unsigned y = 0; y < 11; ++y) for (unsigned x = 0; x < 11; ++x) setLocal(x, y, 255);
    for (unsigned i = 2; i <= 8; ++i) {
        setLocal(i, 2, 0); setLocal(i, 8, 0); setLocal(2, i, 0); setLocal(8, i, 0);
    }
    ChromaKeyOptions localOptions;
    localOptions.tolerance = 8;
    localOptions.edgeRadius = 1;
    localOptions.hasSeed = true;
    localOptions.seedX = 0;
    localOptions.seedY = 0;
    auto localKeyed = ApplyChromaKey(
        local, SampleChromaColor(local, 0, 0), ChromaKeySelectionMode::Local, localOptions);
    CHECK(localKeyed != nullptr);
    CHECK(localKeyed->srgbPixels[3] <= 16u);
    const size_t inner = (5u * 11u + 5u) * 4u;
    const size_t innerNearBarrier = (5u * 11u + 3u) * 4u;
    CHECK(localKeyed->srgbPixels[inner + 3u] == 255u);
    CHECK(localKeyed->srgbPixels[innerNearBarrier + 3u] == 255u);

    // Local connectivity strictness must be able to reject a weak colour bridge
    // without changing the actual tolerance/soft-edge calculation.
    DecodedImage bridge;
    bridge.width = 9;
    bridge.height = 3;
    bridge.srgbPixels.assign(9u * 3u * 4u, 255u);
    auto setBridge = [&](unsigned x, unsigned y, BYTE v) {
        const size_t o = (static_cast<size_t>(y) * bridge.width + x) * 4u;
        bridge.srgbPixels[o + 0] = v;
        bridge.srgbPixels[o + 1] = v;
        bridge.srgbPixels[o + 2] = v;
        bridge.srgbPixels[o + 3] = 255u;
    };
    for (unsigned y = 0; y < 3; ++y) for (unsigned x = 0; x < 9; ++x) setBridge(x, y, 0);
    for (unsigned x = 0; x <= 2; ++x) setBridge(x, 1, 255);
    for (unsigned x = 3; x <= 5; ++x) setBridge(x, 1, 215);
    for (unsigned x = 6; x <= 8; ++x) setBridge(x, 1, 255);
    ChromaKeyOptions looseBridge;
    looseBridge.tolerance = 30;
    looseBridge.edgeRadius = 1;
    looseBridge.hasSeed = true;
    looseBridge.seedX = 1;
    looseBridge.seedY = 1;
    looseBridge.connectivityStrictness = 0;
    ChromaKeyOptions strictBridge = looseBridge;
    strictBridge.connectivityStrictness = 100;
    const ChromaKeySample whiteBridge = SampleChromaColor(bridge, 1, 1);
    auto looseKeyed = ApplyChromaKey(
        bridge, whiteBridge, ChromaKeySelectionMode::Local, looseBridge);
    auto strictKeyed = ApplyChromaKey(
        bridge, whiteBridge, ChromaKeySelectionMode::Local, strictBridge);
    CHECK(looseKeyed != nullptr && strictKeyed != nullptr);
    const size_t farIsland = (1u * 9u + 7u) * 4u;
    CHECK(looseKeyed->srgbPixels[farIsland + 3u] < 64u);
    CHECK(strictKeyed->srgbPixels[farIsland + 3u] > 240u);

    std::wstring cacheError;
    auto distanceCache = BuildChromaKeyDistanceCache(image, black, &cacheError);
    CHECK(distanceCache != nullptr && cacheError.empty());
    CHECK(ChromaKeyDistanceCacheMatches(*distanceCache, image, black));
    ChromaKeySample white{255, 255, 255, true};
    CHECK(!ChromaKeyDistanceCacheMatches(*distanceCache, image, white));
    ChromaKeyOptions cachedOptions = options;
    cachedOptions.tolerance = 33;
    auto cached = ApplyChromaKey(
        image, black, ChromaKeySelectionMode::Global, cachedOptions, nullptr, {}, distanceCache.get());
    auto rebuilt = ApplyChromaKey(image, black, ChromaKeySelectionMode::Global, cachedOptions);
    CHECK(cached != nullptr && rebuilt != nullptr);
    CHECK(cached->srgbPixels == rebuilt->srgbPixels);
    auto cancelledCache = BuildChromaKeyDistanceCache(
        image, black, &cacheError, []() { return true; });
    CHECK(cancelledCache == nullptr);

    DecodedImage proxySource = MakeGradientImage(100u, 50u);
    auto proxy = BuildChromaKeyPreviewProxy(proxySource, 40u);
    CHECK(proxy != nullptr);
    CHECK(proxy->width == 40u && proxy->height == 20u);
    CHECK(proxy->srgbPixels.size() == 40u * 20u * 4u);
    CHECK(proxy->displayPixels.empty());
    CHECK(BuildChromaKeyPreviewProxy(
        proxySource, 40u, []() { return true; }) == nullptr);
}

void TestAutoOptimize() {
    using namespace fasticc;
    RestoreExecutionService restoreService;
    DecodedImage image = MakeGradientImage(96, 64);
    image.fromRawPreview = true;
    image.fromPsdPreview = true;
    image.sequenceProxy = true;
    image.displayProxy = true;
    image.animationSrgbFrames = {{1u, 2u, 3u, 4u}, {5u, 6u, 7u, 8u}};
    image.animationDisplayFrames = image.animationSrgbFrames;
    image.animationDelaysMs = {40u, 40u};
    AutoOptimizePlan cancelledPlan;
    CHECK(!BuildAutoOptimizePlan(
        image, cancelledPlan, []() { return true; }));

    AutoOptimizePlan optimize;
    CHECK(BuildAutoOptimizePlan(image, optimize));
    CHECK(optimize.blackPoint >= 0.0f && optimize.blackPoint <= 1.0f);
    CHECK(optimize.whitePoint >= optimize.blackPoint && optimize.whitePoint <= 1.0f);
    CHECK(std::abs(optimize.shadowStrength) <= 35.0f);
    CHECK(std::abs(optimize.highlightStrength) <= 35.0f);

    CHECK(!ApplyAutoOptimize(
        image, optimize, 1.0f, []() { return true; }));
    const auto output = ApplyAutoOptimize(image, optimize, 1.0f, {}, true, &restoreService);
    CHECK(output && output->srgbPixels.size() == image.srgbPixels.size());
    const auto halfIntegrated = ApplyAutoOptimize(image, optimize, 0.5f, {}, false, &restoreService);
    const auto halfReference = BlendImages(image, *output, 0.5f, false);
    CHECK(halfIntegrated && halfReference);
    CHECK(halfIntegrated->srgbPixels.size() == halfReference->srgbPixels.size());
    for (std::size_t index = 0; index < halfIntegrated->srgbPixels.size(); ++index) {
        const int delta = static_cast<int>(halfIntegrated->srgbPixels[index]) -
            static_cast<int>(halfReference->srgbPixels[index]);
        CHECK(std::abs(delta) <= 2);
    }
    CHECK(output->fromRawPreview && output->fromPsdPreview);
    CHECK(output->sequenceProxy && output->displayProxy);
    CHECK(output->animationSrgbFrames.empty());
    CHECK(output->animationDisplayFrames.empty());
    CHECK(output->animationDelaysMs.empty());
    const auto zero = BlendImages(image, *output, 0.0f);
    CHECK(zero && zero->srgbPixels == image.srgbPixels);
    CHECK(zero->fromRawPreview && zero->fromPsdPreview);
    CHECK(zero->sequenceProxy && zero->displayProxy);
    CHECK(zero->animationSrgbFrames.empty());
    CHECK(zero->animationDisplayFrames.empty());
    CHECK(zero->animationDelaysMs.empty());
    const auto full = BlendImages(image, *output, 1.0f);
    CHECK(full && full->srgbPixels == output->srgbPixels);
    const auto middle = BlendImages(image, *output, 0.5f);
    CHECK(middle && middle->srgbPixels.size() == image.srgbPixels.size());
    for (std::size_t offset = 3; offset < middle->srgbPixels.size(); offset += 4u) {
        CHECK(middle->srgbPixels[offset] == 255u);
    }

    DecodedImage translucent = MakeGradientImage(48, 48);
    for (std::size_t offset = 0; offset < translucent.srgbPixels.size(); offset += 4u) {
        constexpr BYTE alpha = 128u;
        translucent.srgbPixels[offset + 0] = static_cast<BYTE>((translucent.srgbPixels[offset + 0] * alpha + 127u) / 255u);
        translucent.srgbPixels[offset + 1] = static_cast<BYTE>((translucent.srgbPixels[offset + 1] * alpha + 127u) / 255u);
        translucent.srgbPixels[offset + 2] = static_cast<BYTE>((translucent.srgbPixels[offset + 2] * alpha + 127u) / 255u);
        translucent.srgbPixels[offset + 3] = alpha;
    }
    translucent.displayPixels = translucent.srgbPixels;
    AutoOptimizePlan translucentPlan;
    CHECK(BuildAutoOptimizePlan(translucent, translucentPlan));
    const auto translucentOutput = ApplyAutoOptimize(
        translucent, translucentPlan, 1.0f, {}, true, &restoreService);
    CHECK(translucentOutput);
    for (std::size_t offset = 0; offset < translucentOutput->srgbPixels.size(); offset += 4u) {
        const BYTE alpha = translucentOutput->srgbPixels[offset + 3];
        CHECK(alpha == 128u);
        CHECK(translucentOutput->srgbPixels[offset + 0] <= alpha);
        CHECK(translucentOutput->srgbPixels[offset + 1] <= alpha);
        CHECK(translucentOutput->srgbPixels[offset + 2] <= alpha);
    }

    DecodedImage red;
    red.width = red.height = 1u;
    red.srgbPixels = {0u, 0u, 128u, 128u};
    red.displayPixels = red.srgbPixels;
    DecodedImage blue = red;
    blue.srgbPixels = {128u, 0u, 0u, 128u};
    blue.displayPixels = blue.srgbPixels;
    const auto halfAlphaBlend = BlendImages(red, blue, 0.5f);
    CHECK(halfAlphaBlend && halfAlphaBlend->srgbPixels[3] == 128u);
    for (int channel = 0; channel < 3; ++channel) {
        CHECK(halfAlphaBlend->srgbPixels[static_cast<std::size_t>(channel)] <= 128u);
    }

    DecodedImage crowdedEnds = MakeGrayDistribution({{7.0f, 40000u}, {93.0f, 40000u}, {50.0f, 20000u}}, 11u);
    AutoOptimizePlan crowdedPlan;
    CHECK(BuildAutoOptimizePlan(crowdedEnds, crowdedPlan));
    CHECK(crowdedPlan.shadowStrength < 0.0f && crowdedPlan.highlightStrength < 0.0f);

    DecodedImage crowdedMiddle = MakeGrayDistribution({{50.0f, 100000u}}, 12u);
    AutoOptimizePlan middlePlan;
    CHECK(BuildAutoOptimizePlan(crowdedMiddle, middlePlan));
    CHECK(middlePlan.shadowStrength > 0.0f && middlePlan.highlightStrength > 0.0f);

    DecodedImage visibleGray;
    visibleGray.width = 32u;
    visibleGray.height = 32u;
    visibleGray.srgbPixels.assign(32u * 32u * 4u, 0u);
    for (std::size_t index = 0; index < 32u * 32u; ++index) {
        const std::size_t offset = index * 4u;
        const bool visible = index < 512u;
        const BYTE gray = static_cast<BYTE>(40u + (index % 160u));
        visibleGray.srgbPixels[offset + 0] = visible ? gray : 0u;
        visibleGray.srgbPixels[offset + 1] = visible ? gray : 255u;
        visibleGray.srgbPixels[offset + 2] = visible ? gray : 0u;
        visibleGray.srgbPixels[offset + 3] = visible ? 255u : 0u;
    }
    visibleGray.displayPixels = visibleGray.srgbPixels;
    DecodedImage hiddenColorChanged = visibleGray;
    for (std::size_t index = 512u; index < 32u * 32u; ++index) {
        const std::size_t offset = index * 4u;
        hiddenColorChanged.srgbPixels[offset + 0] = 255u;
        hiddenColorChanged.srgbPixels[offset + 1] = 0u;
        hiddenColorChanged.srgbPixels[offset + 2] = 255u;
    }
    hiddenColorChanged.displayPixels = hiddenColorChanged.srgbPixels;
    AutoOptimizePlan visiblePlan;
    AutoOptimizePlan hiddenPlan;
    CHECK(BuildAutoOptimizePlan(visibleGray, visiblePlan));
    CHECK(BuildAutoOptimizePlan(hiddenColorChanged, hiddenPlan));
    CHECK(std::abs(visiblePlan.blackPoint - hiddenPlan.blackPoint) < 1e-6f);
    CHECK(std::abs(visiblePlan.whitePoint - hiddenPlan.whitePoint) < 1e-6f);
    CHECK(visiblePlan.shadowStrength == hiddenPlan.shadowStrength);
    CHECK(visiblePlan.highlightStrength == hiddenPlan.highlightStrength);

    DecodedImage transparent = image;
    for (std::size_t offset = 3; offset < transparent.srgbPixels.size(); offset += 4u) {
        transparent.srgbPixels[offset] = 0u;
    }
    AutoOptimizePlan emptyPlan;
    CHECK(!BuildAutoOptimizePlan(transparent, emptyPlan));

    // Restore v0.1.11 Engine Contract Verifications
    CHECK(optimize.restoreEngineActive);
    CHECK(optimize.abLutsDa.size() == 96u);
    CHECK(optimize.abLutsDb.size() == 96u);
    for (std::size_t i = 1; i < optimize.toneLut.size(); ++i) {
        CHECK(optimize.toneLut[i] >= optimize.toneLut[i - 1u]);
    }

    // Color Cast Restoration Verification
    DecodedImage castImage = MakeGradientImage(64u, 64u);
    for (std::size_t offset = 0; offset < castImage.srgbPixels.size(); offset += 4u) {
        // Inject an amber/warm cast
        castImage.srgbPixels[offset + 0] = static_cast<BYTE>(std::min(255, castImage.srgbPixels[offset + 0] * 7 / 10)); // Blue down
        castImage.srgbPixels[offset + 2] = static_cast<BYTE>(std::min(255, castImage.srgbPixels[offset + 2] * 12 / 10 + 20)); // Red up
    }
    castImage.displayPixels = castImage.srgbPixels;
    AutoOptimizePlan castPlan;
    CHECK(BuildAutoOptimizePlan(castImage, castPlan));
    CHECK(castPlan.restoreEngineActive);
    const auto castRestored = ApplyAutoOptimize(
        castImage, castPlan, 1.0f, {}, true, &restoreService);
    CHECK(castRestored != nullptr);
}


void TestImageScale() {
    using namespace fasticc;
    DecodedImage source = MakeGradientImage(13u, 9u);
    CHECK(CanScaleImage(source, 2.0));
    CHECK(CanScaleImage(source.width, source.height, 1.5));
    CHECK(CanScaleImage(source.width, source.height, 10.0));
    // The UI warns rather than blocks when a crop-scale result just exceeds
    // 10k on a side; backend safety therefore must allow that range.
    CHECK(CanScaleImage(5001u, 5001u, 2.0));
    CHECK(!CanScaleImage(source.width, source.height, 0.0));
    std::wstring error = L"stale error";
    const auto enlarged = ScaleImage(source, 2.0, {}, &error);
    CHECK(enlarged);
    CHECK(error.empty());
    CHECK(enlarged->width == 26u && enlarged->height == 18u);
    CHECK(enlarged->srgbPixels.size() == 26u * 18u * 4u);
    CHECK(enlarged->displayPixels.size() == enlarged->srgbPixels.size());
    for (std::size_t offset = 3; offset < enlarged->srgbPixels.size(); offset += 4u) {
        CHECK(enlarged->srgbPixels[offset] == 255u);
    }

    const auto scaled15 = ScaleImage(source, 1.5);
    CHECK(scaled15);
    CHECK(scaled15->width == 20u && scaled15->height == 14u);

    DecodedImage alpha = MakeGradientImage(8u, 8u);
    for (std::size_t offset = 0; offset < alpha.srgbPixels.size(); offset += 4u) {
        const BYTE a = static_cast<BYTE>(32u + ((offset / 4u) % 224u));
        alpha.srgbPixels[offset + 0u] = static_cast<BYTE>(
            (static_cast<unsigned int>(alpha.srgbPixels[offset + 0u]) * a + 127u) / 255u);
        alpha.srgbPixels[offset + 1u] = static_cast<BYTE>(
            (static_cast<unsigned int>(alpha.srgbPixels[offset + 1u]) * a + 127u) / 255u);
        alpha.srgbPixels[offset + 2u] = static_cast<BYTE>(
            (static_cast<unsigned int>(alpha.srgbPixels[offset + 2u]) * a + 127u) / 255u);
        alpha.srgbPixels[offset + 3u] = a;
    }
    alpha.displayPixels = alpha.srgbPixels;
    const auto alphaOutput = ScaleImage(alpha, 2.0);
    CHECK(alphaOutput);
    for (std::size_t offset = 0; offset < alphaOutput->srgbPixels.size(); offset += 4u) {
        const BYTE a = alphaOutput->srgbPixels[offset + 3u];
        CHECK(alphaOutput->srgbPixels[offset + 0u] <= a);
        CHECK(alphaOutput->srgbPixels[offset + 1u] <= a);
        CHECK(alphaOutput->srgbPixels[offset + 2u] <= a);
    }

    std::wstring cancelError;
    const auto cancelled = ScaleImage(source, 2.0, {}, &cancelError, []() { return true; });
    CHECK(!cancelled);
    CHECK(!cancelError.empty());

    ImageScaleOptions tight;
    tight.maximumDimension = 20u;
    CHECK(!CanScaleImage(source, 2.0, tight));

    DecodedImage overflowDimensions;
    overflowDimensions.width = std::numeric_limits<std::uint32_t>::max();
    overflowDimensions.height = std::numeric_limits<std::uint32_t>::max();
    CHECK(!CanScaleImage(overflowDimensions, 2.0));

    // Downscale anti-aliasing (0.25x): widened Lanczos3 filter suppresses Nyquist
    // alternating checkerboard moire while keeping premultiplied alpha valid.
    DecodedImage checker;
    checker.width = 64u;
    checker.height = 64u;
    checker.sourceWidth = 64u;
    checker.sourceHeight = 64u;
    checker.srgbPixels.resize(64u * 64u * 4u);
    for (UINT y = 0u; y < 64u; ++y) {
        for (UINT x = 0u; x < 64u; ++x) {
            const BYTE v = ((x ^ y) & 1u) ? 255u : 0u;
            const std::size_t off = (static_cast<std::size_t>(y) * 64u + x) * 4u;
            checker.srgbPixels[off + 0u] = v;
            checker.srgbPixels[off + 1u] = v;
            checker.srgbPixels[off + 2u] = v;
            checker.srgbPixels[off + 3u] = 255u;
        }
    }
    const auto downscaled = ScaleImage(checker, 0.25);
    CHECK(downscaled);
    CHECK(downscaled->width == 16u && downscaled->height == 16u);
    for (UINT y = 2u; y + 2u < downscaled->height; ++y) {
        for (UINT x = 2u; x + 2u < downscaled->width; ++x) {
            const std::size_t off = (static_cast<std::size_t>(y) * downscaled->width + x) * 4u;
            const int luma = static_cast<int>(downscaled->srgbPixels[off + 1u]);
            // Antialiased checkerboard should settle cleanly near mid-gray (~127.5),
            // never full-swing 0/255 moire aliasing.
            CHECK(luma >= 96 && luma <= 160);
        }
    }

    // Kernel-level parity between SSE2 and AVX2 horizontal & vertical resampling.
    std::vector<BYTE> rowSrc(64u * 4u);
    for (unsigned int x = 0u; x < 64u; ++x) {
        rowSrc[x * 4u + 0u] = static_cast<BYTE>((x * 7u) & 255u);
        rowSrc[x * 4u + 1u] = static_cast<BYTE>((x * 13u + 5u) & 255u);
        rowSrc[x * 4u + 2u] = static_cast<BYTE>((x * 29u + 11u) & 255u);
        rowSrc[x * 4u + 3u] = static_cast<BYTE>(128u + (x & 127u));
    }
    std::vector<std::uint32_t> rowStart{0u, 3u, 6u, 9u};
    std::vector<int> tapIdx{0, 1, 2, 10, 11, 12, 20, 21, 22};
    std::vector<float> tapW{0.25f, 0.5f, 0.25f, 0.2f, 0.6f, 0.2f, -0.05f, 1.1f, -0.05f};
    std::vector<float> sseH(3u * 4u), avxH(3u * 4u);
    detail::ResampleHorizontalRowSse2(rowSrc.data(), tapIdx.data(), tapW.data(), rowStart.data(), 3u, sseH.data());
    detail::ResampleHorizontalRowAvx2(rowSrc.data(), tapIdx.data(), tapW.data(), rowStart.data(), 3u, avxH.data());
    for (std::size_t i = 0u; i < sseH.size(); ++i) {
        CHECK(std::abs(sseH[i] - avxH[i]) < 1.0e-3f);
    }
    std::vector<float> accumSse(3u * 4u), accumAvx(3u * 4u);
    std::vector<std::uint32_t> vRowStart{0u, 2u};
    std::vector<int> vTapIdx{0, 0};
    std::vector<float> vTapW{0.4f, 0.6f};
    std::vector<BYTE> sseOut(3u * 4u), avxOut(3u * 4u);
    detail::ResampleVerticalRowSse2(sseH.data(), 3u, vTapIdx.data(), vTapW.data(), 0u, 2u, accumSse.data(), sseOut.data());
    detail::ResampleVerticalRowAvx2(avxH.data(), 3u, vTapIdx.data(), vTapW.data(), 0u, 2u, accumAvx.data(), avxOut.data());
    for (std::size_t i = 0u; i < sseOut.size(); ++i) {
        CHECK(std::abs(static_cast<int>(sseOut[i]) - static_cast<int>(avxOut[i])) <= 1);
    }
}

void TestThreadPoolPriority() {
    using namespace fasticc;
    ThreadPool pool(1u);
    std::promise<void> blockerStarted;
    std::promise<void> releaseBlocker;
    std::shared_future<void> release = releaseBlocker.get_future().share();
    auto blocker = pool.Submit([&]() {
        blockerStarted.set_value();
        release.wait();
    }, TaskPriority::Normal);
    blockerStarted.get_future().wait();

    std::atomic<int> sequence{0};
    std::atomic<int> interactiveOrder{0};
    std::atomic<int> backgroundOrder{0};
    auto background = pool.Submit([&]() {
        backgroundOrder.store(++sequence, std::memory_order_release);
    }, TaskPriority::Background);
    auto interactive = pool.Submit([&]() {
        interactiveOrder.store(++sequence, std::memory_order_release);
    }, TaskPriority::Interactive);
    releaseBlocker.set_value();
    blocker.get();
    interactive.get();
    background.get();
    CHECK(interactiveOrder.load(std::memory_order_acquire) == 1);
    CHECK(backgroundOrder.load(std::memory_order_acquire) == 2);

    CHECK(CurrentTaskPriority() == TaskPriority::Normal);
    {
        ScopedTaskPriority priority(TaskPriority::Interactive);
        CHECK(CurrentTaskPriority() == TaskPriority::Interactive);
    }
    CHECK(CurrentTaskPriority() == TaskPriority::Normal);
}

void TestThreadPoolExceptionPropagation() {
    using namespace fasticc;
    ThreadPool pool(1u);
    auto throwing = pool.Submit([]() -> int {
        throw std::runtime_error("thread-pool callable failure");
    });

    bool observed = false;
    try {
        (void)throwing.get();
    } catch (const std::runtime_error& error) {
        observed = std::string(error.what()) == "thread-pool callable failure";
    } catch (...) {
        observed = false;
    }
    CHECK(observed);

    // packaged_task captures the callable exception in the first future; the
    // worker itself must remain usable for a later task.
    std::atomic<bool> nextRan{false};
    auto next = pool.Submit([&]() {
        nextRan.store(true, std::memory_order_release);
        return 17;
    });
    CHECK(next.get() == 17);
    CHECK(nextRan.load(std::memory_order_acquire));
}

void TestSubmitBatchAndJoinFailureInjection() {
    using namespace fasticc;
    const auto waitFor = [](auto&& predicate) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (!predicate()) {
            if (std::chrono::steady_clock::now() >= deadline) return false;
            std::this_thread::yield();
        }
        return true;
    };

    // A later Submit failure must not release the indexed work callable while
    // its first accepted task is still running.
    {
        ThreadPool pool(2u);
        std::atomic<bool> taskStarted{false};
        std::atomic<bool> releaseTask{false};
        std::atomic<bool> taskFinished{false};
        std::atomic<bool> ownerActive{true};
        std::atomic<bool> taskObservedOwnerExit{false};
        std::promise<bool> ownerPromise;
        std::future<bool> ownerFuture = ownerPromise.get_future();
        std::function<void(std::size_t)> work = [&](std::size_t) {
            taskStarted.store(true, std::memory_order_release);
            while (!releaseTask.load(std::memory_order_acquire)) std::this_thread::yield();
            taskObservedOwnerExit.store(!ownerActive.load(std::memory_order_acquire),
                std::memory_order_release);
            taskFinished.store(true, std::memory_order_release);
        };
        std::thread owner([&]() {
            std::size_t submitCount = 0u;
            try {
                SubmitBatchAndJoin(2u, [&](auto&& task) -> std::future<void> {
                    if (submitCount++ != 0u) throw std::runtime_error("injected later submit failure");
                    return pool.Submit(std::forward<decltype(task)>(task));
                }, work);
                ownerActive.store(false, std::memory_order_release);
                ownerPromise.set_value(false);
            } catch (const std::runtime_error& error) {
                const bool expected = std::string(error.what()) == "injected later submit failure";
                const bool joined = taskFinished.load(std::memory_order_acquire);
                ownerActive.store(false, std::memory_order_release);
                ownerPromise.set_value(expected && joined);
            } catch (...) {
                ownerActive.store(false, std::memory_order_release);
                ownerPromise.set_value(false);
            }
        });

        bool orchestrationFailed = !waitFor([&]() { return taskStarted.load(std::memory_order_acquire); });
        const bool ownerWaitedForTask = !orchestrationFailed &&
            ownerFuture.wait_for(std::chrono::milliseconds(40)) == std::future_status::timeout;
        releaseTask.store(true, std::memory_order_release);
        if (owner.joinable()) owner.join();
        bool ownerReportedExpectedFailure = false;
        try {
            ownerReportedExpectedFailure = ownerFuture.get();
        } catch (...) {
            orchestrationFailed = true;
        }
        CHECK(!orchestrationFailed);
        CHECK(ownerWaitedForTask);
        CHECK(ownerReportedExpectedFailure);
        CHECK(taskFinished.load(std::memory_order_acquire));
        CHECK(!taskObservedOwnerExit.load(std::memory_order_acquire));
    }

    // A task exception is rethrown only after every accepted sibling has
    // finished, so ICC-owned transform pointers remain valid during the drain.
    {
        ThreadPool pool(2u);
        std::atomic<bool> siblingStarted{false};
        std::atomic<bool> releaseSibling{false};
        std::atomic<bool> siblingFinished{false};
        std::atomic<bool> ownerActive{true};
        std::atomic<bool> siblingObservedOwnerExit{false};
        std::promise<bool> ownerPromise;
        std::future<bool> ownerFuture = ownerPromise.get_future();
        std::function<void(std::size_t)> work = [&](std::size_t index) {
            if (index == 0u) throw std::runtime_error("injected task failure");
            siblingStarted.store(true, std::memory_order_release);
            while (!releaseSibling.load(std::memory_order_acquire)) std::this_thread::yield();
            siblingObservedOwnerExit.store(!ownerActive.load(std::memory_order_acquire),
                std::memory_order_release);
            siblingFinished.store(true, std::memory_order_release);
        };
        std::thread owner([&]() {
            try {
                SubmitBatchAndJoin(2u, [&](auto&& task) {
                    return pool.Submit(std::forward<decltype(task)>(task));
                }, work);
                ownerActive.store(false, std::memory_order_release);
                ownerPromise.set_value(false);
            } catch (const std::runtime_error& error) {
                const bool expected = std::string(error.what()) == "injected task failure";
                const bool joined = siblingFinished.load(std::memory_order_acquire);
                ownerActive.store(false, std::memory_order_release);
                ownerPromise.set_value(expected && joined);
            } catch (...) {
                ownerActive.store(false, std::memory_order_release);
                ownerPromise.set_value(false);
            }
        });

        bool orchestrationFailed = !waitFor([&]() { return siblingStarted.load(std::memory_order_acquire); });
        const bool ownerWaitedForSibling = !orchestrationFailed &&
            ownerFuture.wait_for(std::chrono::milliseconds(40)) == std::future_status::timeout;
        releaseSibling.store(true, std::memory_order_release);
        if (owner.joinable()) owner.join();
        bool ownerReportedExpectedFailure = false;
        try {
            ownerReportedExpectedFailure = ownerFuture.get();
        } catch (...) {
            orchestrationFailed = true;
        }
        CHECK(!orchestrationFailed);
        CHECK(ownerWaitedForSibling);
        CHECK(ownerReportedExpectedFailure);
        CHECK(siblingFinished.load(std::memory_order_acquire));
        CHECK(!siblingObservedOwnerExit.load(std::memory_order_acquire));
    }
}


void TestParallelForNestedStarvation() {
    using namespace fasticc;

    {
        ThreadPool pool(1u);
        auto future = pool.Submit([&pool]() {
            CHECK(pool.IsCurrentWorker());
            std::atomic<int> sum{0};
            const bool ok = ParallelFor(0u, 100u, 10u, [&](std::size_t first, std::size_t last) {
                for (std::size_t i = first; i < last; ++i) sum.fetch_add(static_cast<int>(i));
            }, {}, TaskPriority::Normal, &pool);
            CHECK(ok);
            return sum.load();
        });
        CHECK(future.wait_for(std::chrono::seconds(3)) == std::future_status::ready);
        CHECK(future.get() == 4950);
    }

    {
        constexpr std::size_t kWorkers = 4u;
        ThreadPool pool(kWorkers);
        std::atomic<std::size_t> ready{0u};
        std::atomic<bool> release{false};
        std::vector<std::future<int>> parents;
        for (std::size_t i = 0; i < kWorkers; ++i) {
            parents.emplace_back(pool.Submit([&]() {
                ready.fetch_add(1u, std::memory_order_release);
                while (!release.load(std::memory_order_acquire)) std::this_thread::yield();
                std::atomic<int> sum{0};
                CHECK(ParallelFor(0u, 50u, 5u, [&](std::size_t first, std::size_t last) {
                    for (std::size_t j = first; j < last; ++j) sum.fetch_add(static_cast<int>(j));
                }, {}, TaskPriority::Normal, &pool));
                return sum.load();
            }));
        }
        while (ready.load(std::memory_order_acquire) < kWorkers) std::this_thread::yield();
        release.store(true, std::memory_order_release);
        for (auto& parent : parents) {
            CHECK(parent.wait_for(std::chrono::seconds(3)) == std::future_status::ready);
            CHECK(parent.get() == 1225);
        }
    }

    {
        ThreadPool pool(1u);
        auto future = pool.Submit([&pool]() {
            std::atomic<int> executed{0};
            const bool ok = ParallelFor(0u, 100u, 5u, [&](std::size_t first, std::size_t last) {
                executed.fetch_add(static_cast<int>(last - first));
            }, []() { return true; }, TaskPriority::Normal, &pool);
            CHECK(!ok);
            return executed.load();
        });
        CHECK(future.wait_for(std::chrono::seconds(3)) == std::future_status::ready);
        CHECK(future.get() == 0);
    }

    {
        ThreadPool pool(2u);
        bool caught = false;
        try {
            ParallelFor(0u, 100u, 10u, [](std::size_t first, std::size_t) {
                if (first >= 50u) throw std::runtime_error("stage4 parallel exception");
            }, {}, TaskPriority::Normal, &pool);
        } catch (const std::runtime_error& error) {
            caught = std::string(error.what()) == "stage4 parallel exception";
        }
        CHECK(caught);
    }

    {
        ThreadPool pool(2u);
        std::atomic<int> sum{0};
        CHECK(ParallelFor(0u, 10u, 0u, [&](std::size_t first, std::size_t last) {
            for (std::size_t i = first; i < last; ++i) sum.fetch_add(static_cast<int>(i));
        }, {}, TaskPriority::Normal, &pool));
        CHECK(sum.load() == 45);
    }
}

void TestParallelForFailureInjection() {
    using namespace fasticc;
    const auto waitFor = [](auto&& predicate) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (!predicate()) {
            if (std::chrono::steady_clock::now() >= deadline) return false;
            std::this_thread::yield();
        }
        return true;
    };

    // A submitted child captures the caller's fn reference and remains in
    // flight while another thread shuts the pool down. The owner is paused
    // before its next Submit, so the main test thread can prove that Submit
    // rejects while the child is still held. The owner then observes the
    // rejection and must remain blocked until that child is released.
    {
        ThreadPool pool(3u);
        std::atomic<int> ownerChecks{0};
        std::atomic<bool> allowSubmitContinuation{false};
        std::atomic<bool> ownerSubmitAttempted{false};
        std::atomic<bool> childReady{false};
        std::atomic<bool> releaseChild{false};
        std::atomic<bool> childFinished{false};
        std::atomic<bool> ownerChildFinishedBeforeReturn{false};
        std::atomic<bool> shutdownStarted{false};
        std::atomic<bool> shutdownFinished{false};
        std::atomic<bool> childHeldWhenSubmitRejected{false};
        std::atomic<bool> ownerCaughtSubmitFailure{false};
        std::promise<bool> ownerPromise;
        std::future<bool> ownerFuture = ownerPromise.get_future();
        std::thread owner([&]() {
            try {
                const bool completed = ParallelFor(
                    0u, 300u, 10u,
                    [&](std::size_t first, std::size_t) {
                        if (first != 0u) return;
                        childReady.store(true, std::memory_order_release);
                        while (!releaseChild.load(std::memory_order_acquire)) {
                            std::this_thread::yield();
                        }
                        childFinished.store(true, std::memory_order_release);
                    },
                    [&]() {
                        if (pool.IsCurrentWorker()) return false;
                        const int check = ownerChecks.fetch_add(1, std::memory_order_acq_rel) + 1;
                        if (check == 3) {
                            while (!allowSubmitContinuation.load(std::memory_order_acquire)) {
                                std::this_thread::yield();
                            }
                            ownerSubmitAttempted.store(true, std::memory_order_release);
                        }
                        return false;
                    },
                    TaskPriority::Normal, &pool);
                ownerChildFinishedBeforeReturn.store(
                    childFinished.load(std::memory_order_acquire), std::memory_order_release);
                ownerPromise.set_value(!completed);
            } catch (const std::runtime_error& error) {
                const bool expected = std::string(error.what()) == "thread pool is stopping";
                ownerCaughtSubmitFailure.store(expected, std::memory_order_release);
                ownerChildFinishedBeforeReturn.store(
                    childFinished.load(std::memory_order_acquire), std::memory_order_release);
                ownerPromise.set_value(expected);
            } catch (...) {
                ownerChildFinishedBeforeReturn.store(
                    childFinished.load(std::memory_order_acquire), std::memory_order_release);
                ownerPromise.set_value(false);
            }
        });
        std::thread shutdownThread;

        bool orchestrationFailed = false;
        if (!waitFor([&]() { return childReady.load(std::memory_order_acquire); })) {
            orchestrationFailed = true;
        } else {
            try {
                shutdownThread = std::thread([&]() {
                    shutdownStarted.store(true, std::memory_order_release);
                    pool.Shutdown(true);
                    shutdownFinished.store(true, std::memory_order_release);
                });
            } catch (...) {
                orchestrationFailed = true;
            }
            if (!orchestrationFailed &&
                !waitFor([&]() { return shutdownStarted.load(std::memory_order_acquire); })) {
                orchestrationFailed = true;
            }
            bool submitRejected = false;
            if (!orchestrationFailed) {
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
                while (!submitRejected && std::chrono::steady_clock::now() < deadline) {
                    try {
                        (void)pool.Submit([]() {});
                    } catch (const std::runtime_error& error) {
                        submitRejected = std::string(error.what()) == "thread pool is stopping";
                    } catch (...) {
                        orchestrationFailed = true;
                        break;
                    }
                    if (!submitRejected) std::this_thread::yield();
                }
                childHeldWhenSubmitRejected.store(
                    submitRejected && !childFinished.load(std::memory_order_acquire),
                    std::memory_order_release);
                if (!submitRejected) orchestrationFailed = true;
                allowSubmitContinuation.store(true, std::memory_order_release);
                if (!orchestrationFailed &&
                    !waitFor([&]() { return ownerSubmitAttempted.load(std::memory_order_acquire); })) {
                    orchestrationFailed = true;
                }
                if (!orchestrationFailed &&
                    ownerFuture.wait_for(std::chrono::milliseconds(40)) !=
                        std::future_status::timeout) {
                    orchestrationFailed = true;
                }
            } else {
                allowSubmitContinuation.store(true, std::memory_order_release);
            }
        }

        allowSubmitContinuation.store(true, std::memory_order_release);
        releaseChild.store(true, std::memory_order_release);
        if (owner.joinable()) owner.join();
        if (shutdownThread.joinable()) shutdownThread.join();

        bool ownerReportedExpected = false;
        try {
            ownerReportedExpected = ownerFuture.get();
        } catch (...) {
            orchestrationFailed = true;
        }
        CHECK(!orchestrationFailed);
        CHECK(ownerReportedExpected);
        CHECK(ownerCaughtSubmitFailure.load(std::memory_order_acquire));
        CHECK(ownerChecks.load(std::memory_order_acquire) == 3);
        CHECK(childHeldWhenSubmitRejected.load(std::memory_order_acquire));
        CHECK(ownerChildFinishedBeforeReturn.load(std::memory_order_acquire));
        CHECK(shutdownFinished.load(std::memory_order_acquire));
    }

    // One child reports an exception while a sibling remains held. The owner
    // thread must remain blocked until the sibling is released and joined;
    // the return-side flag is recorded by that owner before its promise is
    // fulfilled so a later coordinator cannot mask an early return.
    {
        ThreadPool pool(2u);
        std::atomic<bool> throwStarted{false};
        std::atomic<bool> heldStarted{false};
        std::atomic<bool> releaseHeld{false};
        std::atomic<bool> heldFinished{false};
        std::atomic<bool> sawThrowWithSiblingHeld{false};
        std::atomic<bool> ownerChildFinishedBeforeReturn{false};
        std::promise<bool> ownerPromise;
        std::future<bool> ownerFuture = ownerPromise.get_future();
        std::thread owner([&]() {
            try {
                (void)ParallelFor(
                    0u, 100u, 10u,
                    [&](std::size_t first, std::size_t) {
                        if (first == 0u) {
                            throwStarted.store(true, std::memory_order_release);
                            throw std::runtime_error("parallel task failure injection");
                        }
                        heldStarted.store(true, std::memory_order_release);
                        while (!releaseHeld.load(std::memory_order_acquire)) {
                            std::this_thread::yield();
                        }
                        heldFinished.store(true, std::memory_order_release);
                    },
                    {}, TaskPriority::Normal, &pool);
                ownerChildFinishedBeforeReturn.store(
                    heldFinished.load(std::memory_order_acquire), std::memory_order_release);
                ownerPromise.set_value(false);
            } catch (const std::runtime_error& error) {
                const bool expected = std::string(error.what()) ==
                    "parallel task failure injection";
                ownerChildFinishedBeforeReturn.store(
                    heldFinished.load(std::memory_order_acquire), std::memory_order_release);
                ownerPromise.set_value(expected);
            } catch (...) {
                ownerChildFinishedBeforeReturn.store(
                    heldFinished.load(std::memory_order_acquire), std::memory_order_release);
                ownerPromise.set_value(false);
            }
        });

        bool orchestrationFailed = false;
        if (!waitFor([&]() {
                return throwStarted.load(std::memory_order_acquire) &&
                    heldStarted.load(std::memory_order_acquire);
            })) {
            orchestrationFailed = true;
        } else {
            sawThrowWithSiblingHeld.store(
                !heldFinished.load(std::memory_order_acquire), std::memory_order_release);
            if (ownerFuture.wait_for(std::chrono::milliseconds(40)) !=
                std::future_status::timeout) {
                orchestrationFailed = true;
            }
        }

        releaseHeld.store(true, std::memory_order_release);
        if (owner.joinable()) owner.join();
        bool ownerReportedExpected = false;
        try {
            ownerReportedExpected = ownerFuture.get();
        } catch (...) {
            orchestrationFailed = true;
        }
        CHECK(!orchestrationFailed);
        CHECK(ownerReportedExpected);
        CHECK(sawThrowWithSiblingHeld.load(std::memory_order_acquire));
        CHECK(ownerChildFinishedBeforeReturn.load(std::memory_order_acquire));
        CHECK(heldFinished.load(std::memory_order_acquire));
    }

    // Cancellation is requested on the owner's third check, after one child
    // has been submitted and held. The owner must not return while that
    // in-flight child is still held, and its return-side flag records the
    // join ordering directly.
    {
        ThreadPool pool(2u);
        std::atomic<int> ownerChecks{0};
        std::atomic<bool> childStarted{false};
        std::atomic<bool> releaseChild{false};
        std::atomic<bool> cancelRequested{false};
        std::atomic<bool> childFinished{false};
        std::atomic<bool> sawInFlightAtCancel{false};
        std::atomic<bool> ownerChildFinishedBeforeReturn{false};
        std::promise<bool> ownerPromise;
        std::future<bool> ownerFuture = ownerPromise.get_future();
        std::thread owner([&]() {
            const auto shouldCancel = [&]() {
                if (pool.IsCurrentWorker()) return false;
                const int check = ownerChecks.fetch_add(1, std::memory_order_acq_rel) + 1;
                if (check >= 3) {
                    cancelRequested.store(true, std::memory_order_release);
                    return true;
                }
                return false;
            };
            try {
                const bool completed = ParallelFor(
                    0u, 100u, 10u,
                    [&](std::size_t first, std::size_t) {
                        if (first != 0u) return;
                        childStarted.store(true, std::memory_order_release);
                        while (!releaseChild.load(std::memory_order_acquire)) {
                            std::this_thread::yield();
                        }
                        childFinished.store(true, std::memory_order_release);
                    },
                    shouldCancel, TaskPriority::Normal, &pool);
                ownerChildFinishedBeforeReturn.store(
                    childFinished.load(std::memory_order_acquire), std::memory_order_release);
                ownerPromise.set_value(!completed);
            } catch (...) {
                ownerChildFinishedBeforeReturn.store(
                    childFinished.load(std::memory_order_acquire), std::memory_order_release);
                ownerPromise.set_value(false);
            }
        });

        bool orchestrationFailed = false;
        if (!waitFor([&]() {
                return cancelRequested.load(std::memory_order_acquire) &&
                    childStarted.load(std::memory_order_acquire);
            })) {
            orchestrationFailed = true;
        } else {
            sawInFlightAtCancel.store(
                !childFinished.load(std::memory_order_acquire), std::memory_order_release);
            if (ownerFuture.wait_for(std::chrono::milliseconds(40)) !=
                std::future_status::timeout) {
                orchestrationFailed = true;
            }
        }

        releaseChild.store(true, std::memory_order_release);
        if (owner.joinable()) owner.join();
        bool ownerReportedCancelled = false;
        try {
            ownerReportedCancelled = ownerFuture.get();
        } catch (...) {
            orchestrationFailed = true;
        }
        CHECK(!orchestrationFailed);
        CHECK(ownerReportedCancelled);
        CHECK(ownerChecks.load(std::memory_order_acquire) >= 3);
        CHECK(sawInFlightAtCancel.load(std::memory_order_acquire));
        CHECK(ownerChildFinishedBeforeReturn.load(std::memory_order_acquire));
        CHECK(childFinished.load(std::memory_order_acquire));
    }
}

// Stage 4 D3 measures only production paths that actually use fasticc::ParallelFor.
 // With FASTICC_HAVE_OPENCV, Auto Optimize's public product path is owned by
 // auto_optimize_restore_adapter.cpp and uses OpenCV's cv::parallel_for_;
 // the ParallelFor functions in auto_optimize.cpp are renamed Legacy compatibility
 // entry points and are intentionally not presented as evidence for this scheduler fix.
void TestStage4ParallelAlgorithmEvidence() {
    using namespace fasticc;
    const auto timed = [](auto&& fn) {
        const auto start = std::chrono::steady_clock::now();
        fn();
        return std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - start).count();
    };

    // 720x512 is intentionally just above auto-optimize's 350000-pixel
    // ParallelFor threshold, so this evidence exercises the real parallel decision.
    DecodedImage source = MakeGradientImage(720u, 512u);
    ImageScaleOptions scaleOptions;
    scaleOptions.produceDisplayPixels = false;
    std::shared_ptr<DecodedImage> scaledParallel;
    const auto scaleParallelUs = timed([&] {
        scaledParallel = ScaleImage(source, 1.25, scaleOptions);
    });
    CHECK(scaledParallel);

    std::shared_ptr<DecodedImage> scaledNested;
    const auto scaleNestedUs = timed([&] {
        auto future = GlobalThreadPool().Submit([&] {
            scaledNested = ScaleImage(source, 1.25, scaleOptions);
        });
        future.get();
    });
    CHECK(scaledNested && scaledNested->srgbPixels == scaledParallel->srgbPixels);

    const ChromaKeySample sample = SampleChromaColor(source, 0u, 0u);
    ChromaKeyOptions chromaOptions;
    chromaOptions.fastPreview = true;
    std::shared_ptr<DecodedImage> chromaParallel;
    const auto chromaParallelUs = timed([&] {
        chromaParallel = ApplyChromaKey(
            source, sample, ChromaKeySelectionMode::Global, chromaOptions);
    });
    CHECK(chromaParallel);

    std::shared_ptr<DecodedImage> chromaNested;
    const auto chromaNestedUs = timed([&] {
        auto future = GlobalThreadPool().Submit([&] {
            chromaNested = ApplyChromaKey(
                source, sample, ChromaKeySelectionMode::Global, chromaOptions);
        });
        future.get();
    });
    CHECK(chromaNested && chromaNested->srgbPixels == chromaParallel->srgbPixels);

    std::cout << "D3_ALGORITHM_BENCH"
              << " scale_parallel_us=" << scaleParallelUs
              << " scale_nested_local_us=" << scaleNestedUs
              << " chroma_parallel_us=" << chromaParallelUs
              << " chroma_nested_local_us=" << chromaNestedUs << '\n';
}


void TestStage4ParallelSizingEvidence() {
    using namespace fasticc;
    const auto timed = [](auto&& fn) {
        const auto start = std::chrono::steady_clock::now();
        fn();
        return std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - start).count();
    };

    for (const auto dimensions : std::array<std::pair<unsigned int, unsigned int>, 3>{
            std::pair<unsigned int, unsigned int>{160u, 90u},
            {512u, 384u},
            {720u, 512u}}) {
        DecodedImage source = MakeGradientImage(dimensions.first, dimensions.second);
        ImageScaleOptions scaleOptions;
        scaleOptions.produceDisplayPixels = false;
        std::shared_ptr<DecodedImage> scaled;
        const auto scaleUs = timed([&] {
            scaled = ScaleImage(source, 1.10, scaleOptions);
        });
        CHECK(scaled);

        const ChromaKeySample sample = SampleChromaColor(source, 0u, 0u);
        ChromaKeyOptions chromaOptions;
        chromaOptions.fastPreview = true;
        std::shared_ptr<DecodedImage> keyed;
        const auto chromaUs = timed([&] {
            keyed = ApplyChromaKey(
                source, sample, ChromaKeySelectionMode::Global, chromaOptions);
        });
        CHECK(keyed);

        std::cout << "D3_IMAGE_SIZE_BENCH width=" << dimensions.first
                  << " height=" << dimensions.second
                  << " scale_us=" << scaleUs
                  << " chroma_us=" << chromaUs << '\n';
    }

    // Scheduler-only evidence for chunk sensitivity. This deliberately does not
    // mutate production constants; machine-dependent timings are recorded only.
    constexpr std::size_t kItems = 1024u * 1024u;
    for (const std::size_t chunk : {4096u, 65536u, 350000u}) {
        std::atomic<std::uint64_t> checksum{0u};
        const auto elapsedUs = timed([&] {
            CHECK(ParallelFor(0u, kItems, chunk, [&](std::size_t first, std::size_t last) {
                std::uint64_t local = 0u;
                for (std::size_t index = first; index < last; ++index) {
                    local += static_cast<std::uint64_t>((index * 17u) ^ (index >> 3u));
                }
                checksum.fetch_add(local, std::memory_order_relaxed);
            }));
        });
        CHECK(checksum.load(std::memory_order_relaxed) != 0u);
        std::cout << "D3_CHUNK_BENCH items=" << kItems
                  << " chunk=" << chunk
                  << " elapsed_us=" << elapsedUs << '\n';
    }
}


void TestFastJpegDecoder() {
#if defined(FASTICC_HAVE_LIBJPEG)
    CHECK(fasticc::FastJpegDecoderAvailable());
    const std::filesystem::path path =
        std::filesystem::temp_directory_path() / "fasticc_fast_jpeg_test.jpg";
#ifdef _WIN32
    FILE* file = nullptr;
    CHECK(_wfopen_s(&file, path.c_str(), L"wb") == 0);
#else
    FILE* file = std::fopen(path.string().c_str(), "wb");
#endif
    CHECK(file != nullptr);
    jpeg_compress_struct compressor{};
    jpeg_error_mgr error{};
    compressor.err = jpeg_std_error(&error);
    jpeg_create_compress(&compressor);
    jpeg_stdio_dest(&compressor, file);
    compressor.image_width = 64u;
    compressor.image_height = 32u;
    compressor.input_components = 3;
    compressor.in_color_space = JCS_RGB;
    jpeg_set_defaults(&compressor);
    jpeg_set_quality(&compressor, 90, TRUE);
    jpeg_start_compress(&compressor, TRUE);
    std::vector<JSAMPLE> row(64u * 3u);
    while (compressor.next_scanline < compressor.image_height) {
        for (std::size_t x = 0; x < 64u; ++x) {
            row[x * 3u + 0u] = static_cast<JSAMPLE>(x * 3u);
            row[x * 3u + 1u] = static_cast<JSAMPLE>(compressor.next_scanline * 7u);
            row[x * 3u + 2u] = static_cast<JSAMPLE>(128u);
        }
        JSAMPROW rowPointer = row.data();
        CHECK(jpeg_write_scanlines(&compressor, &rowPointer, 1u) == 1u);
    }
    jpeg_finish_compress(&compressor);
    jpeg_destroy_compress(&compressor);
    std::fclose(file);

    fasticc::FastJpegDecodeResult decoded;
    std::wstring message;
    CHECK(fasticc::DecodeJpegFast(path.wstring(), 16u, {}, decoded, &message));
    CHECK(message.empty());
    CHECK(decoded.usedLibjpeg);
    CHECK(decoded.sourceWidth == 64u && decoded.sourceHeight == 32u);
    CHECK(decoded.width == 16u && decoded.height == 8u);
    CHECK(decoded.bgraPixels.size() == static_cast<std::size_t>(decoded.width) * decoded.height * 4u);

    // Reduced-IDCT browsing deliberately uses only the fast 1/8, 1/4 and 1/2
    // tiers. A 1/4 decode would cover only 80% of this 20px request, below the
    // 90% acceptance threshold, so the decoder must choose 1/2 (32px) rather
    // than reintroducing the old arbitrary 3/8 tier.
    fasticc::FastJpegDecodeResult fractional;
    CHECK(fasticc::DecodeJpegFast(path.wstring(), 20u, {}, fractional, &message));
    CHECK(fractional.width == 32u && fractional.height == 16u);

    std::ifstream encodedStream(path, std::ios::binary);
    std::vector<BYTE> encoded((std::istreambuf_iterator<char>(encodedStream)),
        std::istreambuf_iterator<char>());
    CHECK(!encoded.empty());
    fasticc::FastJpegDecodeResult memoryDecoded;
    CHECK(fasticc::DecodeJpegFastMemory(encoded, 16u, {}, memoryDecoded, &message));
    CHECK(memoryDecoded.width == 16u && memoryDecoded.height == 8u);
    CHECK(memoryDecoded.bgraPixels.size() == decoded.bgraPixels.size());

    fasticc::FastJpegDecodeResult cancelled;
    CHECK(!fasticc::DecodeJpegFast(path.wstring(), 16u, []() { return true; }, cancelled, &message));
    CHECK(cancelled.cancelled);

    const std::filesystem::path encodePath =
        path.parent_path() / "fasticc_fast_jpeg_encode_test.jpg";
    const std::filesystem::path cancelledEncodePath =
        path.parent_path() / "fasticc_fast_jpeg_encode_cancelled.jpg";
    std::error_code ec;
    std::filesystem::remove(encodePath, ec);
    std::filesystem::remove(cancelledEncodePath, ec);

    fasticc::DecodedImage encodeImage;
    encodeImage.width = 8u;
    encodeImage.height = 4u;
    encodeImage.srgbPixels.resize(
        static_cast<std::size_t>(encodeImage.width) * encodeImage.height * 4u);
    for (UINT y = 0u; y < encodeImage.height; ++y) {
        for (UINT x = 0u; x < encodeImage.width; ++x) {
            const std::size_t offset =
                (static_cast<std::size_t>(y) * encodeImage.width + x) * 4u;
            encodeImage.srgbPixels[offset + 0u] = static_cast<BYTE>(x * 9u);
            encodeImage.srgbPixels[offset + 1u] = static_cast<BYTE>(y * 23u);
            encodeImage.srgbPixels[offset + 2u] = static_cast<BYTE>(128u);
            encodeImage.srgbPixels[offset + 3u] = 255u;
        }
    }
    fasticc::FastJpegEncodeOptions encodeOptions;
    fasticc::FileIdentityRecord stagedIdentity;
    std::wstring encodeError;
    CHECK(fasticc::EncodeJpegFast(
        encodePath.wstring(), encodeImage, encodeOptions, {}, &encodeError, &stagedIdentity));
    CHECK(encodeError.empty());
    CHECK(stagedIdentity.valid && stagedIdentity.hasStableFileId);
    CHECK(std::filesystem::exists(encodePath));

    fasticc::FastJpegDecodeResult progressiveWithDraft;
    fasticc::FastJpegDecodeResult progressiveFinalOnly;
    int draftCount = 0;
    const auto onDraft = [&](fasticc::FastJpegDecodeResult&& draft) {
        CHECK(draft.progressiveDraft && !draft.bgraPixels.empty());
        ++draftCount;
    };
    CHECK(fasticc::DecodeJpegFast(
        encodePath.wstring(), 0u, {}, progressiveWithDraft, nullptr, onDraft, 0u, 0u));
    CHECK(draftCount == 1);
    bool checkedThumbnail = false;
    const auto canSkipDraft = [&]() {
        checkedThumbnail = true;
        return true;
    };
    CHECK(fasticc::DecodeJpegFast(encodePath.wstring(), 0u, {},
        progressiveFinalOnly, nullptr, onDraft, 0u, 0u, false, canSkipDraft));
    CHECK(checkedThumbnail && draftCount == 1);
    CHECK(progressiveWithDraft.bgraPixels == progressiveFinalOnly.bgraPixels);

    fasticc::FastJpegDecodeResult cancelledProgressive;
    checkedThumbnail = false;
    CHECK(!fasticc::DecodeJpegFast(encodePath.wstring(), 0u,
        [&]() { return checkedThumbnail; }, cancelledProgressive, nullptr,
        onDraft, 0u, 0u, false, canSkipDraft));
    CHECK(cancelledProgressive.cancelled && draftCount == 1);

    // The path query is test-only evidence after the creator has closed. The
    // production publication path receives stagedIdentity directly from the
    // creator handle rather than re-accepting the path.
    const fasticc::FileIdentityRecord reopenedIdentity =
        fasticc::QueryFileIdentity(encodePath.wstring(), false);
    CHECK(reopenedIdentity.valid && reopenedIdentity.hasStableFileId);
    CHECK(fasticc::SameFileIdentity(stagedIdentity, reopenedIdentity));
    std::ifstream encodedOutputStream(encodePath, std::ios::binary);
    const std::vector<char> outputBeforeCollision(
        (std::istreambuf_iterator<char>(encodedOutputStream)), std::istreambuf_iterator<char>());
    CHECK(!outputBeforeCollision.empty());

    // CREATE_NEW must reject a collision without modifying the existing file
    // or manufacturing an identity for the rejected attempt.
    fasticc::FileIdentityRecord collisionIdentity;
    std::wstring collisionError;
    CHECK(!fasticc::EncodeJpegFast(
        encodePath.wstring(), encodeImage, encodeOptions, {}, &collisionError,
        &collisionIdentity));
    CHECK(!collisionIdentity.valid);
    CHECK(collisionError.find(L"已存在") != std::wstring::npos);
    std::ifstream collisionOutputStream(encodePath, std::ios::binary);
    const std::vector<char> outputAfterCollision(
        (std::istreambuf_iterator<char>(collisionOutputStream)), std::istreambuf_iterator<char>());
    CHECK(outputAfterCollision == outputBeforeCollision);

    const std::filesystem::path missingDirEncodePath =
        path.parent_path() / L"does_not_exist_dir" / L"out.jpg";
    fasticc::FileIdentityRecord missingDirIdentity;
    std::wstring missingDirError;
    CHECK(!fasticc::EncodeJpegFast(
        missingDirEncodePath.wstring(), encodeImage, encodeOptions, {}, &missingDirError,
        &missingDirIdentity));
    CHECK(!missingDirIdentity.valid);
    CHECK(missingDirError.find(L"目录不存在") != std::wstring::npos);

    fasticc::FileIdentityRecord cancelledEncodeIdentity;
    std::wstring cancelledEncodeError;
    CHECK(!fasticc::EncodeJpegFast(
        cancelledEncodePath.wstring(), encodeImage, encodeOptions,
        []() { return true; }, &cancelledEncodeError, &cancelledEncodeIdentity));
    CHECK(!cancelledEncodeIdentity.valid);
    CHECK(!std::filesystem::exists(cancelledEncodePath));

    std::filesystem::remove(encodePath, ec);
    std::filesystem::remove(cancelledEncodePath, ec);
    std::filesystem::remove(path, ec);
#else
    CHECK(!fasticc::FastJpegDecoderAvailable());
#endif
}

void TestRequestedSplitImage() {
#if defined(_WIN32) && defined(FASTICC_HAVE_LIBJPEG)
    wchar_t* requestedPathBuffer = nullptr;
    std::size_t requestedPathLength = 0u;
    if (_wdupenv_s(&requestedPathBuffer, &requestedPathLength, L"QIEWER_SPLIT_TEST_IMAGE") != 0 ||
        requestedPathBuffer == nullptr || requestedPathLength <= 1u) {
        std::free(requestedPathBuffer);
        return;
    }
    const std::wstring requestedPath(requestedPathBuffer);
    std::free(requestedPathBuffer);
    fasticc::FastJpegDecodeResult decoded;
    std::wstring error;
    CHECK(fasticc::DecodeJpegFast(requestedPath, 16384u, {}, decoded, &error));
    CHECK(error.empty());
    fasticc::SplitImageView view{decoded.width, decoded.height, decoded.width * 4u,
        decoded.bgraPixels.data()};
    const fasticc::SplitDetectionResult result = fasticc::DetectSplitLayout(view);
    std::cout << "requested split image: " << decoded.width << 'x' << decoded.height
              << ", kind=" << static_cast<int>(result.kind)
              << ", boundaries=" << result.boundaries.size() << '\n';
    for (const auto& boundary : result.boundaries) {
        std::cout << "  horizontal="
                  << (boundary.orientation == fasticc::SplitOrientation::Horizontal)
                  << " start=" << boundary.start << " end=" << boundary.end << '\n';
    }
    CHECK(result.kind == fasticc::SplitLayoutKind::LongImage);
    CHECK(result.boundaries.size() == 4u);
    constexpr std::array<int, 4> expectedCuts{810, 1620, 2430, 3870};
    for (std::size_t i = 0; i < expectedCuts.size(); ++i) {
        const int center = (result.boundaries[i].start + result.boundaries[i].end) / 2;
        CHECK(std::abs(center - expectedCuts[i]) <= 3);
    }
#endif
}


void TestGestureProxyReuseAndVisibleRegion() {
    using namespace fasticc;
    auto source = std::make_shared<DecodedImage>();
    source->width = source->sourceWidth = 1024u;
    source->height = source->sourceHeight = 768u;
    source->srgbPixels.resize(1024u * 768u * 4u);
    for (std::size_t i = 0u; i < source->srgbPixels.size(); ++i)
        source->srgbPixels[i] = static_cast<BYTE>((i * 37u + i / 1024u) % 256u);
    const PreviewRegion roi{213u, 147u, 319u, 203u};
    InteractionPreviewInput input(source, roi, 319u);
    CHECK(!input.Resolve([] { return true; }));
    const auto first = input.Resolve({});
    CHECK(first && first->width == roi.width && first->height == roi.height);
    CHECK(first->displayPixels.empty() && first->sourceWidth == source->sourceWidth);
    for (std::uint32_t y = 0; y < roi.height; ++y) {
        const auto begin = source->srgbPixels.begin() + ((roi.y + y) * source->width + roi.x) * 4u;
        CHECK(std::equal(begin, begin + roi.width * 4u, first->srgbPixels.begin() + y * roi.width * 4u));
    }
    for (unsigned request = 0u; request < 200u; ++request) CHECK(input.Resolve({}) == first);
    CHECK(!input.Resolve([] { return true; }));
    CHECK(input.Resolve({}) == first);
    CHECK(!BuildPreviewRegionProxy(*source, {1000u, 0u, 100u, 100u}, 100u));
    const auto small = BuildPreviewRegionProxy(*source, roi, 160u);
    CHECK(small && small->width == 160u && small->height < roi.height);
    CHECK(source->width == 1024u && source->height == 768u && source->displayPixels.empty());
}

void TestPreviewProxyAndRecipe() {
    using namespace fasticc;
    CHECK(ResolvePreviewProxyEdge(8000u, 6000u, 1800u, 1200u) == 1800u);
    CHECK(ResolvePreviewProxyEdge(8000u, 6000u, 5000u, 3000u) == 2560u);
    CHECK(ResolvePreviewProxyEdge(1200u, 800u, 3000u, 2000u) == 1200u);

    const auto fitPlan = ResolvePreviewUpgradePlan(2000u, 1500u, 8000u, 6000u, 0.75f);
    CHECK(!fitPlan.request);
    const auto detailPlan = ResolvePreviewUpgradePlan(2000u, 1500u, 8000u, 6000u, 2.0f);
    CHECK(detailPlan.request && !detailPlan.fullResolution);
    CHECK(detailPlan.maximumEdge == 4608u);
    const auto nearActualPlan = ResolvePreviewUpgradePlan(2000u, 1500u, 8000u, 6000u, 3.7f);
    CHECK(nearActualPlan.request && nearActualPlan.fullResolution);
    CHECK(nearActualPlan.maximumEdge == 0u);
    const auto fullAlreadyPlan = ResolvePreviewUpgradePlan(8000u, 6000u, 8000u, 6000u, 4.0f);
    CHECK(!fullAlreadyPlan.request);

    DecodedImage source = MakeGradientImage(400u, 200u);
    source.sourceWidth = source.width;
    source.sourceHeight = source.height;
    source.displayProxy = false;
    auto proxy = BuildPreviewProxy(source, 100u);
    CHECK(proxy != nullptr);
    CHECK(proxy->width == 100u && proxy->height == 50u);
    CHECK(proxy->displayProxy);
    CHECK(proxy->displayPixels.empty());
    CHECK(proxy->sourceWidth == 400u && proxy->sourceHeight == 200u);
    CHECK(proxy->maximumDecodedEdge == 100u);
    auto proxyWithDisplay = BuildPreviewProxy(source, 100u, {}, true);
    CHECK(proxyWithDisplay != nullptr);
    CHECK(proxyWithDisplay->displayPixels == proxyWithDisplay->srgbPixels);
    CHECK(BuildPreviewProxy(source, 100u, []() { return true; }) == nullptr);

    // A monitor/display-only payload is a presentation fallback, never an
    // editing Working source. Explicit display production may retain it, but
    // it must not be promoted into srgbPixels or relabelled as Working.
    DecodedImage displayOnly;
    displayOnly.width = 2u;
    displayOnly.height = 1u;
    displayOnly.sourceWidth = 8u;
    displayOnly.sourceHeight = 4u;
    displayOnly.displayPixels = {11u, 22u, 33u, 44u, 55u, 66u, 77u, 88u};
    displayOnly.displayColor = {ColorState::DisplayPrepared, ColorEncoding::DisplayEncoded,
        {ColorProfileKind::Monitor, "test-monitor"}};
    CHECK(BuildPreviewProxy(displayOnly, 2u) == nullptr);
    auto displayOnlyProxy = BuildPreviewProxy(displayOnly, 2u, {}, true);
    CHECK(displayOnlyProxy != nullptr && displayOnlyProxy->srgbPixels.empty());
    CHECK(displayOnlyProxy->displayPixels == displayOnly.displayPixels);
    CHECK(displayOnlyProxy->displayColor.state == ColorState::DisplayPrepared);
    CHECK(displayOnlyProxy->displayColor.encoding == ColorEncoding::DisplayEncoded);
    CHECK(displayOnlyProxy->displayColor.profile.kind == ColorProfileKind::Monitor);
    CHECK(displayOnlyProxy->displayColor.profile.identity == "test-monitor");
    CHECK(displayOnlyProxy->sourceWidth == 8u && displayOnlyProxy->sourceHeight == 4u);

    // Working and display streams are independently resized; a prepared
    // display fallback must not overwrite the sRGB/Working edit stream.
    DecodedImage dual = source;
    dual.displayPixels.assign(dual.srgbPixels.size(), 7u);
    dual.displayColor = {ColorState::DisplayPrepared, ColorEncoding::DisplayEncoded,
        {ColorProfileKind::Monitor, "dual-monitor"}};
    auto dualProxy = BuildPreviewProxy(dual, 100u, {}, true);
    CHECK(dualProxy != nullptr && !dualProxy->srgbPixels.empty() &&
        dualProxy->displayPixels != dualProxy->srgbPixels);
    CHECK(dualProxy->displayColor.state == ColorState::DisplayPrepared);
    CHECK(dualProxy->displayColor.profile.identity == "dual-monitor");

    // Preserve source/proxy provenance and premultiplied BGRA invariants while
    // downscaling an alpha-bearing Working payload.
    DecodedImage provenance = source;
    provenance.sourceCmyk = true;
    provenance.fromRawPreview = true;
    provenance.fromPsdPreview = true;
    provenance.sequenceProxy = true;
    provenance.progressiveDraft = true;
    provenance.firstFrameOnly = true;
    provenance.animationSource = true;
    provenance.usedEmbeddedIcc = true;
    provenance.ignoredBrokenIcc = true;
    provenance.outputWidth = 123u;
    provenance.outputHeight = 77u;
    provenance.editPreview = true;
    provenance.recipeRevision = 19u;
    provenance.srgbPixels.resize(static_cast<std::size_t>(provenance.width) * provenance.height * 4u);
    for (std::size_t offset = 0u; offset < provenance.srgbPixels.size(); offset += 4u) {
        const BYTE alpha = static_cast<BYTE>(64u + ((offset / 4u) % 4u) * 48u);
        provenance.srgbPixels[offset + 0u] = static_cast<BYTE>(alpha / 2u);
        provenance.srgbPixels[offset + 1u] = static_cast<BYTE>(alpha / 3u);
        provenance.srgbPixels[offset + 2u] = static_cast<BYTE>(alpha / 4u);
        provenance.srgbPixels[offset + 3u] = alpha;
    }
    auto provenanceProxy = BuildPreviewProxy(provenance, 100u);
    CHECK(provenanceProxy != nullptr && provenanceProxy->sourceCmyk &&
        provenanceProxy->fromRawPreview && provenanceProxy->fromPsdPreview &&
        provenanceProxy->sequenceProxy && provenanceProxy->progressiveDraft &&
        provenanceProxy->firstFrameOnly && provenanceProxy->animationSource &&
        provenanceProxy->usedEmbeddedIcc && provenanceProxy->ignoredBrokenIcc &&
        provenanceProxy->outputWidth == 123u && provenanceProxy->outputHeight == 77u &&
        provenanceProxy->editPreview && provenanceProxy->recipeRevision == 19u);
    for (std::size_t offset = 0u; offset + 3u < provenanceProxy->srgbPixels.size(); offset += 4u) {
        const BYTE alpha = provenanceProxy->srgbPixels[offset + 3u];
        CHECK(provenanceProxy->srgbPixels[offset + 0u] <= alpha &&
            provenanceProxy->srgbPixels[offset + 1u] <= alpha &&
            provenanceProxy->srgbPixels[offset + 2u] <= alpha);
    }

    DecodedImage small = MakeGradientImage(32u, 24u);
    small.animationSrgbFrames = {small.srgbPixels, small.srgbPixels};
    small.animationDisplayFrames = small.animationSrgbFrames;
    small.animationDelaysMs = {50u, 50u};
    auto smallProxy = BuildPreviewProxy(small, 100u);
    CHECK(smallProxy != nullptr);
    CHECK(smallProxy->width == 32u && smallProxy->height == 24u);
    CHECK(smallProxy->animationSrgbFrames.empty());
    CHECK(smallProxy->animationDisplayFrames.empty());
    CHECK(smallProxy->animationDelaysMs.empty());

    EditRecipe geometry;
    EditOperation crop;
    crop.kind = EditOperationKind::Crop;
    crop.left = 0.25f; crop.top = 0.25f; crop.right = 0.75f; crop.bottom = 0.75f;
    geometry.Append(crop);
    EditOperation rotate;
    rotate.kind = EditOperationKind::Rotate90;
    rotate.quarterTurns = 1;
    geometry.Append(rotate);
    EditOperation scale;
    scale.kind = EditOperationKind::Scale;
    scale.scaleFactor = 2.0;
    geometry.Append(scale);
    const RecipeDimensions dimensions = ResolveEditRecipeDimensions(400u, 200u, geometry);
    CHECK(dimensions.width == 200u && dimensions.height == 400u);

    // A crop overlay may be displayed on a half-resolution proxy, but the
    // committed recipe dimensions must resolve against the 6000x4000 source.
    EditRecipe quickCropSourceGeometry;
    EditOperation quickCropSourceSelection;
    quickCropSourceSelection.kind = EditOperationKind::Crop;
    quickCropSourceSelection.left = 0.10f;
    quickCropSourceSelection.top = 0.20f;
    quickCropSourceSelection.right = 0.70f;
    quickCropSourceSelection.bottom = 0.80f;
    quickCropSourceGeometry.Append(quickCropSourceSelection);
    const RecipeDimensions quickCropSourceDimensions =
        ResolveEditRecipeDimensions(6000u, 4000u, quickCropSourceGeometry);
    CHECK(quickCropSourceDimensions.width == 3600u);
    CHECK(quickCropSourceDimensions.height == 2400u);

    EditRecipe portraitCrop;
    auto portraitSelection = crop;
    portraitSelection.left = std::nextafter(1400.0f / 6000.0f, 0.0f);
    portraitSelection.top = 0.0f;
    portraitSelection.right = std::nextafter(4600.0f / 6000.0f, 1.0f);
    portraitSelection.bottom = 1.0f;
    portraitCrop.Append(portraitSelection);
    const auto portraitDimensions = ResolveEditRecipeDimensions(6000u, 4000u, portraitCrop);
    CHECK(portraitDimensions.width == 3200u && portraitDimensions.height == 4000u);
    std::wstring error;
    auto rendered = ApplyEditRecipe(source, geometry, {}, &error);
    CHECK(rendered != nullptr && error.empty());
    CHECK(rendered->width == dimensions.width && rendered->height == dimensions.height);
    CHECK(!rendered->displayProxy && rendered->editPreview);
    CHECK(rendered->sourceWidth == 400u && rendered->sourceHeight == 200u);
    CHECK(rendered->outputWidth == dimensions.width && rendered->outputHeight == dimensions.height);
    CHECK(rendered->recipeRevision == geometry.revision && rendered->maximumDecodedEdge == 0u);

    EditRecipe proxyCrop;
    EditOperation proxyCropOperation;
    proxyCropOperation.kind = EditOperationKind::Crop;
    proxyCropOperation.left = 0.0f; proxyCropOperation.top = 0.0f;
    proxyCropOperation.right = 0.5f; proxyCropOperation.bottom = 0.5f;
    proxyCrop.Append(proxyCropOperation);
    auto proxyEdited = ApplyEditRecipe(*proxy, proxyCrop, {}, &error);
    CHECK(proxyEdited != nullptr && error.empty());
    CHECK(proxyEdited->displayProxy && proxyEdited->editPreview);
    CHECK(proxyEdited->sourceWidth == 400u && proxyEdited->sourceHeight == 200u);
    CHECK(proxyEdited->outputWidth == 200u && proxyEdited->outputHeight == 100u);
    CHECK(proxyEdited->maximumDecodedEdge == 100u);

    for (const auto& [width, height] : {std::pair<std::uint32_t, std::uint32_t>{1u, 100u},
        {100u, 1u}, {1u, 1u}}) {
        EditRecipe tooSmallCrop;
        EditOperation fullCrop;
        fullCrop.kind = EditOperationKind::Crop;
        fullCrop.left = 0.0f; fullCrop.top = 0.0f;
        fullCrop.right = 1.0f; fullCrop.bottom = 1.0f;
        tooSmallCrop.Append(fullCrop);
        CHECK(ResolveEditRecipeDimensions(width, height, tooSmallCrop).width == 0u);
        CHECK(ResolveEditRecipeDimensions(width, height, tooSmallCrop).height == 0u);
        DecodedImage tiny = MakeGradientImage(width, height);
        CHECK(ApplyEditRecipe(tiny, tooSmallCrop, {}, &error) == nullptr);
    }
    CHECK(ResolveEditRecipeDimensions(2u, 2u, EditRecipe{}).width == 2u);
    DecodedImage damaged;
    damaged.width = 2u;
    damaged.height = 2u;
    damaged.srgbPixels.resize(15u);
    EditRecipe rotateDamaged;
    EditOperation rotateDamagedOperation;
    rotateDamagedOperation.kind = EditOperationKind::Rotate90;
    rotateDamaged.Append(rotateDamagedOperation);
    CHECK(ApplyEditRecipe(damaged, rotateDamaged, {}, &error) == nullptr);
    damaged.width = std::numeric_limits<std::uint32_t>::max();
    damaged.height = 2u;
    damaged.srgbPixels.clear();
    CHECK(ApplyEditRecipe(damaged, rotateDamaged, {}, &error) == nullptr);

    EditOperation flipHorizontal;
    flipHorizontal.kind = EditOperationKind::FlipHorizontal;
    EditRecipe horizontalRecipe;
    horizontalRecipe.Append(flipHorizontal);
    auto horizontal = ApplyEditRecipe(source, horizontalRecipe, {}, &error);
    CHECK(horizontal != nullptr && error.empty());
    CHECK(horizontal->width == source.width && horizontal->height == source.height);
    for (std::uint32_t y = 0u; y < source.height; ++y) {
        for (std::uint32_t x = 0u; x < source.width; ++x) {
            const std::size_t actual = (static_cast<std::size_t>(y) * source.width + x) * 4u;
            const std::size_t expected = (static_cast<std::size_t>(y) * source.width +
                source.width - 1u - x) * 4u;
            CHECK(horizontal->srgbPixels[actual] == source.srgbPixels[expected]);
        }
    }

    EditOperation flipVertical;
    flipVertical.kind = EditOperationKind::FlipVertical;
    EditRecipe verticalRecipe;
    verticalRecipe.Append(flipVertical);
    auto vertical = ApplyEditRecipe(source, verticalRecipe, {}, &error);
    CHECK(vertical != nullptr && error.empty());
    for (std::uint32_t y = 0u; y < source.height; ++y) {
        for (std::uint32_t x = 0u; x < source.width; ++x) {
            const std::size_t actual = (static_cast<std::size_t>(y) * source.width + x) * 4u;
            const std::size_t expected = (static_cast<std::size_t>(source.height - 1u - y) *
                source.width + x) * 4u;
            CHECK(vertical->srgbPixels[actual] == source.srgbPixels[expected]);
        }
    }

    EditRecipe keyedRecipe;
    EditOperation key;
    key.kind = EditOperationKind::ChromaKey;
    key.chromaSample = SampleChromaColor(source, 0u, 0u);
    key.chromaMode = ChromaKeySelectionMode::Global;
    key.tolerance = 100;
    key.edgeRadius = 1;
    keyedRecipe.Append(key);
    auto keyed = ApplyEditRecipe(source, keyedRecipe, {}, &error);
    CHECK(keyed != nullptr);
    bool hasTransparency = false;
    for (std::size_t offset = 3u; offset < keyed->srgbPixels.size(); offset += 4u) {
        if (keyed->srgbPixels[offset] < 255u) { hasTransparency = true; break; }
    }
    CHECK(hasTransparency);

    EditOperation subtractKey = key;
    subtractKey.chromaCombineMode = ChromaKeyCombineMode::Subtract;
    keyedRecipe.Append(subtractKey);
    auto restoredRecipe = ApplyEditRecipe(source, keyedRecipe, {}, &error);
    CHECK(restoredRecipe != nullptr && error.empty());
    CHECK(restoredRecipe->srgbPixels == source.srgbPixels);

    // A quick Chroma commit is captured as semantic Session operations rather
    // than as the bounded preview alpha.  Replaying the same crop-space
    // operation sequence must preserve the full RGB edge decontamination and
    // retain a separate auxiliary alpha mask for later hand-painted masking.
    DecodedImage chromaSessionSource;
    chromaSessionSource.width = 20u;
    chromaSessionSource.height = 7u;
    chromaSessionSource.sourceWidth = chromaSessionSource.width;
    chromaSessionSource.sourceHeight = chromaSessionSource.height;
    chromaSessionSource.srgbPixels.assign(
        static_cast<std::size_t>(chromaSessionSource.width) * chromaSessionSource.height * 4u, 0u);
    const auto setChromaSessionPixel = [&](unsigned x, unsigned y, BYTE r, BYTE g, BYTE b) {
        const std::size_t offset = (static_cast<std::size_t>(y) * chromaSessionSource.width + x) * 4u;
        chromaSessionSource.srgbPixels[offset + 0u] = b;
        chromaSessionSource.srgbPixels[offset + 1u] = g;
        chromaSessionSource.srgbPixels[offset + 2u] = r;
        chromaSessionSource.srgbPixels[offset + 3u] = 255u;
    };
    for (unsigned y = 0u; y < chromaSessionSource.height; ++y) {
        for (unsigned x = 0u; x < chromaSessionSource.width; ++x) {
            setChromaSessionPixel(x, y, 0u, 0u, 0u);
        }
    }
    for (unsigned y = 1u; y + 1u < chromaSessionSource.height; ++y) {
        setChromaSessionPixel(4u, y, 92u, 24u, 24u);
        setChromaSessionPixel(5u, y, 205u, 20u, 20u);
        for (unsigned x = 6u; x <= 14u; ++x) {
            setChromaSessionPixel(x, y, 238u, 12u, 12u);
        }
    }
    EditOperation sessionCrop;
    sessionCrop.kind = EditOperationKind::Crop;
    sessionCrop.left = 0.15f;
    sessionCrop.top = 0.0f;
    sessionCrop.right = 0.80f;
    sessionCrop.bottom = 1.0f;
    EditRecipe cropOnly;
    cropOnly.Append(sessionCrop);
    auto cropSpaceSource = ApplyEditRecipe(chromaSessionSource, cropOnly, {}, &error);
    CHECK(cropSpaceSource != nullptr && cropSpaceSource->width == 13u && cropSpaceSource->height == 7u);

    EditOperation sessionKey;
    sessionKey.kind = EditOperationKind::ChromaKey;
    sessionKey.chromaSample = SampleChromaColor(*cropSpaceSource, 0u, 0u);
    sessionKey.chromaMode = ChromaKeySelectionMode::Global;
    sessionKey.chromaCombineMode = ChromaKeyCombineMode::Add;
    sessionKey.tolerance = 42;
    sessionKey.edgeRadius = 2;
    sessionKey.connectivityStrictness = 50;
    sessionKey.seedU = 0.0f;
    sessionKey.seedV = 0.0f;
    ChromaKeyOptions sessionKeyOptions;
    sessionKeyOptions.tolerance = sessionKey.tolerance;
    sessionKeyOptions.edgeRadius = sessionKey.edgeRadius;
    sessionKeyOptions.adaptiveEdge = true;
    sessionKeyOptions.maximumAdaptiveEdgeRadius = 6;
    sessionKeyOptions.connectivityStrictness = sessionKey.connectivityStrictness;
    sessionKeyOptions.hasSeed = true;
    sessionKeyOptions.seedX = 0u;
    sessionKeyOptions.seedY = 0u;
    auto directSessionKey = ApplyChromaKey(
        *cropSpaceSource, sessionKey.chromaSample, sessionKey.chromaMode, sessionKeyOptions, &error);
    CHECK(directSessionKey != nullptr);

    EditSession semanticSession;
    semanticSession.Begin(chromaSessionSource.width, chromaSessionSource.height);
    EditSessionState chromaInputState;
    chromaInputState.crop.enabled = true;
    chromaInputState.crop.left = sessionCrop.left;
    chromaInputState.crop.right = sessionCrop.right;
    semanticSession.State().renderBaseState =
        std::make_shared<const EditSessionState>(chromaInputState);
    semanticSession.State().mask.AppendChromaOperation(sessionKey);
    CHECK(semanticSession.Checkpoint(L"语义抠像重放"));
    const EditSessionRenderOptions semanticOptions{false, false, false};
    auto semanticReplay = RenderEditSession(
        chromaSessionSource, semanticSession.State(), semanticOptions, {}, &error);
    CHECK(semanticReplay != nullptr && directSessionKey != nullptr &&
        semanticReplay->width == directSessionKey->width &&
        semanticReplay->height == directSessionKey->height &&
        semanticReplay->srgbPixels == directSessionKey->srgbPixels);
    const std::size_t decontaminatedEdge = (3u * directSessionKey->width + 1u) * 4u;
    const BYTE edgeAlpha = directSessionKey->srgbPixels[decontaminatedEdge + 3u];
    CHECK(edgeAlpha > 0u && edgeAlpha < 250u);
    if (edgeAlpha > 0u && edgeAlpha < 255u) {
        const BYTE alphaScaledSourceR = static_cast<BYTE>(
            (static_cast<unsigned>(cropSpaceSource->srgbPixels[decontaminatedEdge + 2u]) * edgeAlpha + 127u) / 255u);
        CHECK(directSessionKey->srgbPixels[decontaminatedEdge + 2u] != alphaScaledSourceR);
    }

    // Alpha retained in Session is an additional manual mask.  It is applied
    // after semantic replay exactly once, rather than multiplying the Chroma
    // result alpha a second time.
    EditSession manualMaskSession = semanticSession;
    auto& manualAlpha = manualMaskSession.State().mask.MutableAlpha(
        chromaSessionSource.width, chromaSessionSource.height);
    std::fill(manualAlpha.begin(), manualAlpha.end(), static_cast<std::uint8_t>(128u));
    auto manualMaskReplay = RenderEditSession(
        chromaSessionSource, manualMaskSession.State(), semanticOptions, {}, &error);
    CHECK(manualMaskReplay != nullptr);
    std::size_t opaqueOutput = 0u;
    for (std::size_t offset = 3u; offset < directSessionKey->srgbPixels.size(); offset += 4u) {
        if (directSessionKey->srgbPixels[offset] >= 250u) {
            opaqueOutput = offset - 3u;
            break;
        }
    }
    CHECK(opaqueOutput != 0u);
    if (opaqueOutput != 0u) {
        for (std::size_t channel = 0u; channel < 4u; ++channel) {
            CHECK(manualMaskReplay->srgbPixels[opaqueOutput + channel] ==
                static_cast<BYTE>((static_cast<unsigned>(directSessionKey->srgbPixels[opaqueOutput + channel]) * 128u + 127u) / 255u));
        }
    }

    // Test EditRecipe simplification / cancellation of rotations and flips.
    EditRecipe cancelRotateRecipe;
    EditOperation rotCW;
    rotCW.kind = EditOperationKind::Rotate90;
    rotCW.quarterTurns = 1;
    cancelRotateRecipe.Append(rotCW);
    CHECK(!cancelRotateRecipe.Empty() && cancelRotateRecipe.operations.size() == 1u);
    cancelRotateRecipe.Append(rotCW);
    CHECK(cancelRotateRecipe.operations.size() == 1u && cancelRotateRecipe.operations.back().quarterTurns == 2);
    cancelRotateRecipe.Append(rotCW);
    CHECK(cancelRotateRecipe.operations.size() == 1u && cancelRotateRecipe.operations.back().quarterTurns == -1);
    cancelRotateRecipe.Append(rotCW);
    CHECK(cancelRotateRecipe.Empty());

    EditRecipe cwCcwRecipe;
    EditOperation rotCCW;
    rotCCW.kind = EditOperationKind::Rotate90;
    rotCCW.quarterTurns = -1;
    cwCcwRecipe.Append(rotCW);
    CHECK(!cwCcwRecipe.Empty());
    cwCcwRecipe.Append(rotCCW);
    CHECK(cwCcwRecipe.Empty());

    EditRecipe flipTwiceRecipe;
    flipTwiceRecipe.Append(flipHorizontal);
    CHECK(!flipTwiceRecipe.Empty());
    flipTwiceRecipe.Append(flipHorizontal);
    CHECK(flipTwiceRecipe.Empty());

    flipTwiceRecipe.Append(flipVertical);
    CHECK(!flipTwiceRecipe.Empty());
    flipTwiceRecipe.Append(flipVertical);
    CHECK(flipTwiceRecipe.Empty());

    CHECK(GlobalThreadPool().WorkerCount() >= 1u);
}


std::uint32_t TestPngCrc(const unsigned char* data, std::size_t size) {
    std::uint32_t crc = 0xFFFFFFFFu;
    for (std::size_t index = 0; index < size; ++index) {
        crc ^= data[index];
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc & 1u) != 0u ? 0xEDB88320u ^ (crc >> 1u) : crc >> 1u;
        }
    }
    return crc ^ 0xFFFFFFFFu;
}

void AppendBigEndian32(std::vector<unsigned char>& bytes, std::uint32_t value) {
    bytes.push_back(static_cast<unsigned char>((value >> 24u) & 0xFFu));
    bytes.push_back(static_cast<unsigned char>((value >> 16u) & 0xFFu));
    bytes.push_back(static_cast<unsigned char>((value >> 8u) & 0xFFu));
    bytes.push_back(static_cast<unsigned char>(value & 0xFFu));
}

struct TestPngChunk {
    std::array<char, 4> type{};
    std::vector<unsigned char> data;
};

void AppendTestPngChunk(std::vector<unsigned char>& bytes, const TestPngChunk& chunk, bool corruptCrc = false) {
    AppendBigEndian32(bytes, static_cast<std::uint32_t>(chunk.data.size()));
    const std::size_t crcStart = bytes.size();
    for (char c : chunk.type) bytes.push_back(static_cast<unsigned char>(c));
    bytes.insert(bytes.end(), chunk.data.begin(), chunk.data.end());
    std::uint32_t crc = TestPngCrc(bytes.data() + crcStart, 4u + chunk.data.size());
    if (corruptCrc) crc ^= 1u;
    AppendBigEndian32(bytes, crc);
}

std::filesystem::path WriteStructureTestPng(
    const std::string& stem,
    std::vector<TestPngChunk> chunks,
    int corruptChunk = -1,
    bool trailingByte = false) {
    std::vector<unsigned char> bytes{137u, 80u, 78u, 71u, 13u, 10u, 26u, 10u};
    for (std::size_t index = 0; index < chunks.size(); ++index) {
        AppendTestPngChunk(bytes, chunks[index], static_cast<int>(index) == corruptChunk);
    }
    if (trailingByte) bytes.push_back(0x42u);
    const auto path = std::filesystem::temp_directory_path() / ("qiewer_" + stem + ".png");
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    stream.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    stream.close();
    return path;
}

std::vector<TestPngChunk> BasicStructureChunks(bool interlaced = false) {
    std::vector<unsigned char> ihdr;
    AppendBigEndian32(ihdr, 2u);
    AppendBigEndian32(ihdr, 2u);
    ihdr.push_back(8u); // bit depth
    ihdr.push_back(6u); // RGBA
    ihdr.push_back(0u); // compression
    ihdr.push_back(0u); // filter
    ihdr.push_back(interlaced ? 1u : 0u);
    return {
        TestPngChunk{{'I','H','D','R'}, ihdr},
        TestPngChunk{{'I','D','A','T'}, {0x78u, 0x9Cu, 0x00u}},
        TestPngChunk{{'I','E','N','D'}, {}},
    };
}


void TestPngStructureValidation() {
    using namespace fasticc;
    PngStructureInfo info;

    auto validPath = WriteStructureTestPng("png_structure_valid", BasicStructureChunks());
    CHECK(ReadValidatedPngStructure(validPath, info) == PngStructureStatus::Ok);
    CHECK(!info.interlaced());
    CHECK(info.chunks.size() == 3u);
    std::filesystem::remove(validPath);

    auto adam7Path = WriteStructureTestPng("png_structure_adam7", BasicStructureChunks(true));
    CHECK(ReadValidatedPngStructure(adam7Path, info) == PngStructureStatus::Ok);
    CHECK(info.interlaced());
    std::filesystem::remove(adam7Path);

    auto badCrcPath = WriteStructureTestPng("png_structure_crc", BasicStructureChunks(), 1);
    CHECK(ReadValidatedPngStructure(badCrcPath, info) == PngStructureStatus::CrcMismatch);
    std::filesystem::remove(badCrcPath);

    auto unknownCritical = BasicStructureChunks();
    unknownCritical.insert(unknownCritical.begin() + 1,
        TestPngChunk{{'A','B','C','D'}, {1u}});
    auto unknownCriticalPath = WriteStructureTestPng("png_structure_unknown_critical", unknownCritical);
    CHECK(ReadValidatedPngStructure(unknownCriticalPath, info) == PngStructureStatus::UnknownCriticalChunk);
    std::filesystem::remove(unknownCriticalPath);

    auto unsafeUnknown = BasicStructureChunks();
    unsafeUnknown.insert(unsafeUnknown.begin() + 1,
        TestPngChunk{{'v','p','A','T'}, {1u}});
    auto unsafeUnknownPath = WriteStructureTestPng("png_structure_unknown_unsafe", unsafeUnknown);
    CHECK(ReadValidatedPngStructure(unsafeUnknownPath, info) == PngStructureStatus::UnsafeUnknownAncillaryChunk);
    std::filesystem::remove(unsafeUnknownPath);

    auto safeUnknown = BasicStructureChunks();
    safeUnknown.insert(safeUnknown.begin() + 1,
        TestPngChunk{{'v','p','A','g'}, {1u}});
    auto safeUnknownPath = WriteStructureTestPng("png_structure_unknown_safe", safeUnknown);
    CHECK(ReadValidatedPngStructure(safeUnknownPath, info) == PngStructureStatus::Ok);
    std::filesystem::remove(safeUnknownPath);

    auto signedPng = BasicStructureChunks();
    signedPng.insert(signedPng.begin() + 1,
        TestPngChunk{{'d','S','I','G'}, {1u}});
    auto signedPath = WriteStructureTestPng("png_structure_dsig", signedPng);
    CHECK(ReadValidatedPngStructure(signedPath, info) == PngStructureStatus::UnsafeUnknownAncillaryChunk);
    std::filesystem::remove(signedPath);

    auto splitIdat = BasicStructureChunks();
    splitIdat.insert(splitIdat.begin() + 2, TestPngChunk{{'t','E','X','t'}, {'x'}});
    splitIdat.insert(splitIdat.begin() + 3, TestPngChunk{{'I','D','A','T'}, {0u}});
    auto splitIdatPath = WriteStructureTestPng("png_structure_split_idat", splitIdat);
    CHECK(ReadValidatedPngStructure(splitIdatPath, info) == PngStructureStatus::InvalidOrdering);
    std::filesystem::remove(splitIdatPath);

    auto trailingPath = WriteStructureTestPng("png_structure_trailing", BasicStructureChunks(), -1, true);
    CHECK(ReadValidatedPngStructure(trailingPath, info) == PngStructureStatus::InvalidOrdering);
    std::filesystem::remove(trailingPath);
}


void TestPngRgbaQuantizer() {
    constexpr unsigned int width = 64u;
    constexpr unsigned int height = 16u;
    std::vector<std::uint8_t> pbgra(static_cast<std::size_t>(width) * height * 4u);
    for (unsigned int y = 0u; y < height; ++y) {
        for (unsigned int x = 0u; x < width; ++x) {
            const std::uint8_t alpha = static_cast<std::uint8_t>((x * 255u) / (width - 1u));
            const auto premultiply = [alpha](unsigned int value) -> std::uint8_t {
                return static_cast<std::uint8_t>((value * alpha + 127u) / 255u);
            };
            const std::size_t offset = (static_cast<std::size_t>(y) * width + x) * 4u;
            pbgra[offset + 0u] = premultiply(40u);
            pbgra[offset + 1u] = premultiply(80u);
            pbgra[offset + 2u] = premultiply(200u);
            pbgra[offset + 3u] = alpha;
        }
    }

    fasticc::PngIndexedImage indexed;
    CHECK(fasticc::QuantizePbgraToIndexed(
        pbgra.data(), width, height, 16u, indexed));
    CHECK(indexed.indices.size() == static_cast<std::size_t>(width) * height);
    CHECK(indexed.paletteArgb.size() >= 2u && indexed.paletteArgb.size() <= 16u);
    std::set<unsigned int> alphaLevels;
    for (std::uint32_t color : indexed.paletteArgb) {
        alphaLevels.insert(static_cast<unsigned int>((color >> 24u) & 0xFFu));
    }
    CHECK(alphaLevels.size() >= 4u);
    for (std::uint8_t index : indexed.indices) {
        CHECK(static_cast<std::size_t>(index) < indexed.paletteArgb.size());
    }

    fasticc::PngQuantizationPlan plan;
    CHECK(fasticc::BuildPbgraQuantizationPlan(
        pbgra.data(), width, height, {16u, 8u, 4u, 2u}, plan));
    CHECK(plan.baseIndices.size() == static_cast<std::size_t>(width) * height);
    CHECK(plan.levels.size() == 4u);
    for (unsigned int colors : {16u, 8u, 4u, 2u}) {
        fasticc::PngIndexedImage level;
        CHECK(fasticc::MaterializePbgraQuantizationLevel(plan, colors, level));
        CHECK(level.indices.size() == plan.baseIndices.size());
        CHECK(level.paletteArgb.size() >= 2u && level.paletteArgb.size() <= colors);
        for (std::uint8_t index : level.indices) {
            CHECK(static_cast<std::size_t>(index) < level.paletteArgb.size());
        }
    }
}

void TestPngPerceptualQuality() {
    using namespace fasticc;
    DecodedImage source;
    source.width = 128u;
    source.height = 48u;
    source.sourceWidth = source.width;
    source.sourceHeight = source.height;
    source.srgbPixels.resize(static_cast<std::size_t>(source.width) * source.height * 4u);
    for (UINT y = 0u; y < source.height; ++y) {
        for (UINT x = 0u; x < source.width; ++x) {
            const std::size_t offset = (static_cast<std::size_t>(y) * source.width + x) * 4u;
            const BYTE alpha = x < 16u ? 0u :
                (x < 48u ? static_cast<BYTE>((x - 16u) * 255u / 31u) : 255u);
            const int r = static_cast<int>((x * 255u) / (source.width - 1u));
            const int g = static_cast<int>((y * 255u) / (source.height - 1u));
            const int b = static_cast<int>(((x + y * 3u) * 255u) /
                (source.width - 1u + (source.height - 1u) * 3u));
            const auto premultiply = [alpha](int value) -> BYTE {
                return static_cast<BYTE>((value * static_cast<int>(alpha) + 127) / 255);
            };
            source.srgbPixels[offset + 0u] = premultiply(b);
            source.srgbPixels[offset + 1u] = premultiply(g);
            source.srgbPixels[offset + 2u] = premultiply(r);
            source.srgbPixels[offset + 3u] = alpha;
        }
    }

    DecodedImage q100;
    PngPerceptualStats stats100;
    CHECK(ApplyPngPerceptualQuantization(source, 100, q100, &stats100));
    CHECK(q100.width == source.width && q100.height == source.height);
    CHECK(q100.srgbPixels == source.srgbPixels);
    CHECK(!stats100.changed);

    DecodedImage q90;
    PngPerceptualStats stats90;
    CHECK(ApplyPngPerceptualQuantization(source, 90, q90, &stats90));
    CHECK(q90.width == source.width && q90.height == source.height);
    CHECK(q90.srgbPixels.size() == source.srgbPixels.size());
    CHECK(stats90.quality == 90);
    CHECK(stats90.baseLumaStep >= 2 && stats90.baseLumaStep <= 6);
    CHECK(stats90.baseChromaStep == stats90.baseLumaStep);
    CHECK(stats90.alphaKind == PngAlphaKind::ExtensiveSemiTransparent);
    bool rgbChanged = false;
    for (std::size_t offset = 0u; offset + 3u < q90.srgbPixels.size(); offset += 4u) {
        CHECK(q90.srgbPixels[offset + 3u] == source.srgbPixels[offset + 3u]);
        const BYTE alpha = q90.srgbPixels[offset + 3u];
        CHECK(q90.srgbPixels[offset + 0u] <= alpha);
        CHECK(q90.srgbPixels[offset + 1u] <= alpha);
        CHECK(q90.srgbPixels[offset + 2u] <= alpha);
        if (q90.srgbPixels[offset + 0u] != source.srgbPixels[offset + 0u] ||
            q90.srgbPixels[offset + 1u] != source.srgbPixels[offset + 1u] ||
            q90.srgbPixels[offset + 2u] != source.srgbPixels[offset + 2u]) {
            rgbChanged = true;
        }
        if (alpha == 0u) {
            CHECK(q90.srgbPixels[offset + 0u] == 0u);
            CHECK(q90.srgbPixels[offset + 1u] == 0u);
            CHECK(q90.srgbPixels[offset + 2u] == 0u);
        }
    }
    CHECK(rgbChanged);

    // Lower qualities may increase RGB error, but alpha and premultiplied-edge
    // invariants remain exact at every quality. This covers the custom size
    // search, which can legitimately descend below Q90 before resizing.
    for (const int quality : {70, 50, 1}) {
        DecodedImage candidate;
        PngPerceptualStats stats;
        CHECK(ApplyPngPerceptualQuantization(source, quality, candidate, &stats));
        CHECK(candidate.width == source.width && candidate.height == source.height);
        CHECK(candidate.srgbPixels.size() == source.srgbPixels.size());
        for (std::size_t offset = 0u; offset + 3u < candidate.srgbPixels.size(); offset += 4u) {
            const BYTE alpha = source.srgbPixels[offset + 3u];
            CHECK(candidate.srgbPixels[offset + 3u] == alpha);
            CHECK(candidate.srgbPixels[offset + 0u] <= alpha);
            CHECK(candidate.srgbPixels[offset + 1u] <= alpha);
            CHECK(candidate.srgbPixels[offset + 2u] <= alpha);
        }
    }
}

void TestSplitRuntime() {
    using namespace fasticc;

    SplitDetectionResult initial;
    initial.kind = SplitLayoutKind::LongImage;
    initial.sourceWidth = 100u;
    initial.sourceHeight = 100u;
    initial.boundaries.push_back({SplitOrientation::Horizontal, SplitBoundaryType::SeparatorBand, 40, 50});
    SplitSession session;
    session.Reset(initial);
    const auto preview = session.PreviewRects();
    CHECK(preview.size() == 2u);
    CHECK(preview[0].top == 0 && preview[0].bottom == 40);
    CHECK(preview[1].top == 50 && preview[1].bottom == 100);
    const auto exported = session.ExportRects(1);
    CHECK(exported.size() == 2u);
    CHECK(exported[0].left == 1 && exported[0].top == 1 && exported[0].right == 99 && exported[0].bottom == 39);
    CHECK(exported[1].left == 1 && exported[1].top == 51 && exported[1].right == 99 && exported[1].bottom == 99);

    const SplitBoundary beforeDrag = session.Detection().boundaries[0];
    const SplitBoundary afterDrag{SplitOrientation::Horizontal, SplitBoundaryType::DirectCut, 70, 70};
    CHECK(session.CommitDraggedBoundary(0u, beforeDrag, afterDrag));
    const auto draggedPreview = session.PreviewRects();
    CHECK(draggedPreview.size() == 2u);
    CHECK(draggedPreview[0].bottom == 70 && draggedPreview[1].top == 70);
    CHECK(session.Undo());
    CHECK(session.Detection().boundaries[0].start == 40 && session.Detection().boundaries[0].end == 50);

    CHECK(session.AddBoundary({SplitOrientation::Vertical, SplitBoundaryType::DirectCut, 50, 50}));
    CHECK(session.Detection().kind == SplitLayoutKind::Grid);
    CHECK(session.Detection().rows == 2 && session.Detection().cols == 2);
    CHECK(session.CanUndo());
    CHECK(session.Undo());
    CHECK(session.Detection().kind == SplitLayoutKind::LongImage);

    constexpr std::uint32_t width = 300u;
    constexpr std::uint32_t height = 200u;
    std::vector<BYTE> pixels(static_cast<std::size_t>(width) * height * 4u, 255u);
    for (std::uint32_t y = 0u; y < height; ++y) {
        for (std::uint32_t x = 0u; x < width; ++x) {
            const std::size_t offset = (static_cast<std::size_t>(y) * width + x) * 4u;
            const bool separator = (x >= 98u && x <= 102u) || (x >= 198u && x <= 202u) ||
                (y >= 98u && y <= 102u);
            const BYTE value = separator ? 245u : static_cast<BYTE>(40u + ((x / 100u) + (y / 100u) * 3u) * 28u);
            pixels[offset + 0u] = value;
            pixels[offset + 1u] = value;
            pixels[offset + 2u] = value;
            pixels[offset + 3u] = 255u;
        }
    }
    SplitImageView view{width, height, width * 4u, pixels.data()};
    const SplitDetectionResult forced = DetectForcedGridSplit(view, 2, 3);
    CHECK(forced.kind == SplitLayoutKind::Grid);
    CHECK(forced.rows == 2 && forced.cols == 3);
    CHECK(std::count_if(forced.boundaries.begin(), forced.boundaries.end(), [](const SplitBoundary& boundary) {
        return boundary.orientation == SplitOrientation::Horizontal;
    }) == 1);
    CHECK(std::count_if(forced.boundaries.begin(), forced.boundaries.end(), [](const SplitBoundary& boundary) {
        return boundary.orientation == SplitOrientation::Vertical;
    }) == 2);
    CHECK(std::any_of(forced.boundaries.begin(), forced.boundaries.end(), [](const SplitBoundary& boundary) {
        return boundary.orientation == SplitOrientation::Horizontal && boundary.Center() == 100;
    }));
    CHECK(std::any_of(forced.boundaries.begin(), forced.boundaries.end(), [](const SplitBoundary& boundary) {
        return boundary.orientation == SplitOrientation::Vertical && boundary.Center() == 100;
    }));
    CHECK(std::any_of(forced.boundaries.begin(), forced.boundaries.end(), [](const SplitBoundary& boundary) {
        return boundary.orientation == SplitOrientation::Vertical && boundary.Center() == 200;
    }));

    // SuperSpliter auto detection only accepts square 4x4/3x3/2x2 layouts.
    // A rectangular 2x3 frame remains available through forced manual grid mode,
    // but must not win automatic detection merely because its border is uniform.
    constexpr std::uint32_t framedWidth = 300u;
    constexpr std::uint32_t framedHeight = 200u;
    std::vector<BYTE> framedPixels(static_cast<std::size_t>(framedWidth) * framedHeight * 4u, 255u);
    for (std::uint32_t y = 0u; y < framedHeight; ++y) {
        for (std::uint32_t x = 0u; x < framedWidth; ++x) {
            const std::size_t offset = (static_cast<std::size_t>(y) * framedWidth + x) * 4u;
            const bool separator = x < 8u || x >= 292u || y < 8u || y >= 192u ||
                (x >= 98u && x < 106u) || (x >= 198u && x < 206u) ||
                (y >= 96u && y < 104u);
            const BYTE value = separator ? 245u :
                static_cast<BYTE>(40u + ((x / 100u) + (y / 100u) * 3u) * 28u);
            framedPixels[offset + 0u] = value;
            framedPixels[offset + 1u] = value;
            framedPixels[offset + 2u] = value;
            framedPixels[offset + 3u] = 255u;
        }
    }
    SplitImageView framedView{framedWidth, framedHeight, framedWidth * 4u, framedPixels.data()};
    const SplitDetectionResult framed = DetectSplitLayout(framedView);
    CHECK(framed.kind == SplitLayoutKind::LongImage);

    constexpr std::uint32_t squareSize = 240u;
    std::vector<BYTE> squarePixels(static_cast<std::size_t>(squareSize) * squareSize * 4u, 255u);
    for (std::uint32_t y = 0u; y < squareSize; ++y) {
        for (std::uint32_t x = 0u; x < squareSize; ++x) {
            const std::size_t offset = (static_cast<std::size_t>(y) * squareSize + x) * 4u;
            const bool right = x >= squareSize / 2u;
            const bool bottom = y >= squareSize / 2u;
            const BYTE red = right ? 220u : 35u;
            const BYTE green = bottom ? 210u : 45u;
            const BYTE blue = static_cast<BYTE>((right == bottom) ? 55u : 185u);
            squarePixels[offset + 0u] = blue;
            squarePixels[offset + 1u] = green;
            squarePixels[offset + 2u] = red;
            squarePixels[offset + 3u] = 255u;
        }
    }
    SplitImageView squareView{squareSize, squareSize, squareSize * 4u, squarePixels.data()};
    const SplitDetectionResult square = DetectSplitLayout(squareView);
    CHECK(square.kind == SplitLayoutKind::Grid);
    CHECK(square.rows == 2 && square.cols == 2);
    CHECK(square.boundaries.size() == 2u);

    constexpr std::uint32_t longWidth = 220u;
    constexpr std::uint32_t longHeight = 600u;
    std::vector<BYTE> longPixels(static_cast<std::size_t>(longWidth) * longHeight * 4u, 255u);
    for (std::uint32_t y = 0u; y < longHeight; ++y) {
        for (std::uint32_t x = 0u; x < longWidth; ++x) {
            const std::size_t offset = (static_cast<std::size_t>(y) * longWidth + x) * 4u;
            const bool separator = x < 7u || x >= 213u || y < 7u || y >= 593u ||
                (y >= 195u && y < 207u) || (y >= 390u && y < 408u);
            const BYTE value = separator ? 242u : static_cast<BYTE>(60u + (y / 200u) * 45u + (x % 17u));
            longPixels[offset + 0u] = value;
            longPixels[offset + 1u] = value;
            longPixels[offset + 2u] = value;
            longPixels[offset + 3u] = 255u;
        }
    }
    SplitImageView longView{longWidth, longHeight, longWidth * 4u, longPixels.data()};
    const SplitDetectionResult longResult = DetectSplitLayout(longView);
    CHECK(longResult.kind == SplitLayoutKind::LongImage);
    CHECK(longResult.rows == 3 && longResult.cols == 1);
    CHECK(longResult.boundaries.size() == 2u);
    CHECK(std::all_of(longResult.boundaries.begin(), longResult.boundaries.end(), [](const SplitBoundary& boundary) {
        return boundary.orientation == SplitOrientation::Horizontal &&
            boundary.type == SplitBoundaryType::SeparatorBand;
    }));
    CHECK(longResult.boundaries[0].start <= 195 && longResult.boundaries[0].end >= 207);
    CHECK(longResult.boundaries[1].start <= 390 && longResult.boundaries[1].end >= 408);
    const auto exportBoundaries = ResolveLongExportBoundaries(longView, longResult.boundaries);
    CHECK(exportBoundaries[0].start <= 195 && exportBoundaries[0].end >= 207);
    CHECK(exportBoundaries[1].start <= 390 && exportBoundaries[1].end >= 408);
    const auto locallyRefined = RefineSplitBoundary(
        longView, SplitOrientation::Horizontal, 300);
    CHECK(std::abs(locallyRefined.Center() - 300) <= 12);

    // A user may drop a guide beside a separator instead of exactly on it.  At
    // export the local refine must prefer the quiet bright separator over a
    // nearby, high-contrast textured subject edge; the on-canvas guide itself
    // remains at the user position until this export-only step.
    std::vector<BYTE> anchoredPixels = longPixels;
    for (std::uint32_t y = 211u; y < 215u; ++y) {
        for (std::uint32_t x = 0u; x < longWidth; ++x) {
            const std::size_t offset = (static_cast<std::size_t>(y) * longWidth + x) * 4u;
            const BYTE value = (x & 1u) != 0u ? 255u : 0u;
            anchoredPixels[offset + 0u] = value;
            anchoredPixels[offset + 1u] = value;
            anchoredPixels[offset + 2u] = value;
        }
    }
    const SplitImageView anchoredView{longWidth, longHeight, longWidth * 4u, anchoredPixels.data()};
    const std::vector<SplitBoundary> manualAnchor{
        SplitBoundary{SplitOrientation::Horizontal, SplitBoundaryType::DirectCut, 214, 214},
    };
    const auto anchoredExport = ResolveLongExportBoundaries(anchoredView, manualAnchor);
    auto itAnchor = std::find_if(anchoredExport.begin(), anchoredExport.end(), [](const SplitBoundary& b) {
        return b.orientation == SplitOrientation::Horizontal && b.start > 0 && b.end < static_cast<int>(longHeight);
    });
    CHECK(itAnchor != anchoredExport.end());
    CHECK(itAnchor->type == SplitBoundaryType::SeparatorBand);
    CHECK(itAnchor->start <= 195 && itAnchor->end >= 207);
    const auto anchoredRects = BuildSplitRects(longWidth, longHeight, anchoredExport, 1);
    CHECK(anchoredRects.size() == 2u);
    CHECK(anchoredRects.front().top >= 1u && anchoredRects.back().bottom <= longHeight - 1u);

    constexpr std::uint32_t wideWidth = 600u;
    constexpr std::uint32_t wideHeight = 220u;
    std::vector<BYTE> widePixels(static_cast<std::size_t>(wideWidth) * wideHeight * 4u, 255u);
    for (std::uint32_t y = 0u; y < wideHeight; ++y) {
        for (std::uint32_t x = 0u; x < wideWidth; ++x) {
            const std::size_t offset = (static_cast<std::size_t>(y) * wideWidth + x) * 4u;
            const bool separator = (x >= 195u && x < 207u) || (x >= 390u && x < 408u);
            const BYTE value = separator ? 242u : static_cast<BYTE>(60u + (x / 200u) * 45u + (y % 17u));
            widePixels[offset + 0u] = value;
            widePixels[offset + 1u] = value;
            widePixels[offset + 2u] = value;
            widePixels[offset + 3u] = 255u;
        }
    }
    SplitImageView wideView{wideWidth, wideHeight, wideWidth * 4u, widePixels.data()};
    const SplitDetectionResult wideResult = DetectSplitLayout(wideView);
    CHECK(wideResult.kind == SplitLayoutKind::WideImage);
    CHECK(wideResult.rows == 1 && wideResult.cols == 3);
    CHECK(wideResult.boundaries.size() == 2u);
    CHECK(std::all_of(wideResult.boundaries.begin(), wideResult.boundaries.end(), [](const SplitBoundary& boundary) {
        return boundary.orientation == SplitOrientation::Vertical;
    }));
    const auto wideExportBoundaries = ResolveLongExportBoundaries(wideView, wideResult.boundaries);
    CHECK(wideExportBoundaries[0].start <= 195 && wideExportBoundaries[0].end >= 207);
    CHECK(wideExportBoundaries[1].start <= 390 && wideExportBoundaries[1].end >= 408);

    // Regression: adding panels must not make the minimum peak distance grow with
    // the entire strip height. All six seams in this 5:1 image must survive NMS,
    // including the first and last seams rather than only the central pair.
    constexpr std::uint32_t manyWidth = 220u;
    constexpr std::uint32_t manyHeight = 1100u;
    constexpr std::array<std::uint32_t, 6> seamStarts{145u, 300u, 455u, 610u, 765u, 920u};
    std::vector<BYTE> manyPixels(static_cast<std::size_t>(manyWidth) * manyHeight * 4u, 255u);
    for (std::uint32_t y = 0u; y < manyHeight; ++y) {
        bool separator = false;
        for (const std::uint32_t seam : seamStarts) {
            if (y >= seam && y < seam + 10u) {
                separator = true;
                break;
            }
        }
        for (std::uint32_t x = 0u; x < manyWidth; ++x) {
            const std::size_t offset = (static_cast<std::size_t>(y) * manyWidth + x) * 4u;
            const BYTE value = separator ? 244u :
                static_cast<BYTE>(45u + ((y / 155u) % 7u) * 19u + (x % 13u));
            manyPixels[offset + 0u] = value;
            manyPixels[offset + 1u] = value;
            manyPixels[offset + 2u] = value;
            manyPixels[offset + 3u] = 255u;
        }
    }
    SplitImageView manyView{manyWidth, manyHeight, manyWidth * 4u, manyPixels.data()};
    const SplitDetectionResult manyResult = DetectSplitLayout(manyView);
    CHECK(manyResult.kind == SplitLayoutKind::LongImage);
    CHECK(manyResult.rows == 7 && manyResult.cols == 1);
    CHECK(manyResult.boundaries.size() == seamStarts.size());
    for (std::size_t i = 0; i < seamStarts.size(); ++i) {
        CHECK(manyResult.boundaries[i].start >= static_cast<int>(seamStarts[i]) - 8);
        CHECK(manyResult.boundaries[i].end <= static_cast<int>(seamStarts[i] + 10u) + 8);
    }

    // Regression: a dark object with white side margins and a high-contrast bevel
    // edge has no full-width flat separator band. Automatic long-image detection
    // must emit a single DirectCut rather than discarding bevel rows as a fake
    // SeparatorBand.
    constexpr std::uint32_t bevelWidth = 240u;
    constexpr std::uint32_t bevelHeight = 600u;
    std::vector<BYTE> bevelPixels(static_cast<std::size_t>(bevelWidth) * bevelHeight * 4u, 255u);
    for (std::uint32_t y = 0u; y < bevelHeight; ++y) {
        for (std::uint32_t x = 0u; x < bevelWidth; ++x) {
            const std::size_t offset = (static_cast<std::size_t>(y) * bevelWidth + x) * 4u;
            const bool insideBody = x >= 40u && x < 200u;
            BYTE value = 255u;
            if (insideBody) {
                if (y < 296u) value = 48u;
                else if (y == 296u) value = 95u;
                else if (y == 297u) value = 160u;
                else if (y == 298u) value = 195u;
                else if (y == 299u) value = 85u;
                else if (y == 300u) value = 30u;
                else value = 175u;
            }
            bevelPixels[offset + 0u] = value;
            bevelPixels[offset + 1u] = value;
            bevelPixels[offset + 2u] = value;
            bevelPixels[offset + 3u] = 255u;
        }
    }
    const SplitImageView bevelView{bevelWidth, bevelHeight, bevelWidth * 4u, bevelPixels.data()};
    const SplitDetectionResult bevelResult = DetectSplitLayout(bevelView);
    CHECK(bevelResult.kind == SplitLayoutKind::LongImage);
    CHECK(!bevelResult.boundaries.empty());
    CHECK(std::all_of(bevelResult.boundaries.begin(), bevelResult.boundaries.end(), [](const SplitBoundary& b) {
        return b.orientation == SplitOrientation::Horizontal &&
            b.type == SplitBoundaryType::DirectCut &&
            b.start == b.end;
    }));
    const auto bevelPreview = BuildSplitRects(bevelWidth, bevelHeight, bevelResult.boundaries, 0);
    CHECK(bevelPreview.size() == bevelResult.boundaries.size() + 1u);
    for (std::size_t i = 0; i + 1u < bevelPreview.size(); ++i) {
        CHECK(bevelPreview[i].bottom == bevelPreview[i + 1u].top);
    }

    // Regression: even when a real flat white separator exists next to a high-diff
    // object bevel, the SeparatorBand must stay tight to the bright flat rows and
    // must not expand into the neighboring object transition rows.
    std::vector<BYTE> tightBandPixels = bevelPixels;
    for (std::uint32_t y = 301u; y < 309u; ++y) {
        for (std::uint32_t x = 0u; x < bevelWidth; ++x) {
            const std::size_t offset = (static_cast<std::size_t>(y) * bevelWidth + x) * 4u;
            tightBandPixels[offset + 0u] = 244u;
            tightBandPixels[offset + 1u] = 244u;
            tightBandPixels[offset + 2u] = 244u;
            tightBandPixels[offset + 3u] = 255u;
        }
    }
    const SplitImageView tightBandView{bevelWidth, bevelHeight, bevelWidth * 4u, tightBandPixels.data()};
    const auto tightBandExport = ResolveLongExportBoundaries(
        tightBandView, {SplitBoundary{SplitOrientation::Horizontal, SplitBoundaryType::DirectCut, 300, 300}});
    const auto itTight = std::find_if(tightBandExport.begin(), tightBandExport.end(), [](const SplitBoundary& b) {
        return b.orientation == SplitOrientation::Horizontal && b.start > 0 && b.end < static_cast<int>(bevelHeight);
    });
    CHECK(itTight != tightBandExport.end());
    CHECK(itTight->type == SplitBoundaryType::SeparatorBand);
    CHECK(itTight->start == 301 && itTight->end == 309);
}



void TestEditSessionStateEngine() {
    using namespace fasticc;
    DecodedImage source = MakeGradientImage(80u, 60u);

    EditSession session;
    session.Begin(source.width, source.height);
    CHECK(session.Active());
    CHECK(!session.HasUnsavedChanges());
    CHECK(!session.CanUndo());

    session.State().color.exposureEv = 0.75f;
    session.State().color.contrast = 18.0f;
    session.State().color.hslHueDegrees = 14.0f;
    CHECK(session.Checkpoint(L"颜色调整"));
    CHECK(session.HasUnsavedChanges());
    CHECK(session.CanUndo());
    {
        const auto history = session.History();
        CHECK(history.size() == 2u);
        CHECK(history[0].label == L"原始状态");
        CHECK(history[1].label == L"颜色调整");
        CHECK(session.CurrentHistoryIndex() == 1u);
    }

    auto adjusted = RenderEditSession(source, session.State(), {}, {}, nullptr);
    CHECK(adjusted != nullptr);
    CHECK(adjusted->width == source.width && adjusted->height == source.height);
    CHECK(adjusted->srgbPixels != source.srgbPixels);

    session.State().crop.enabled = true;
    session.State().crop.left = 0.10f;
    session.State().crop.top = 0.20f;
    session.State().crop.right = 0.90f;
    session.State().crop.bottom = 0.80f;
    session.State().crop.rotationDegrees = 8.0f;
    session.State().crop.scale = 1.0;
    CHECK(session.Checkpoint(L"裁剪缩放"));
    auto cropped = RenderEditSession(source, session.State(), {}, {}, nullptr);
    CHECK(cropped != nullptr);
    CHECK(cropped->width < source.width && cropped->height < source.height);

    const auto originalPoint = MapRenderedPointToOriginal(0.5f, 0.5f, session.State().crop);
    CHECK(std::fabs(originalPoint.u - 0.5f) < 0.001f);
    CHECK(std::fabs(originalPoint.v - 0.5f) < 0.001f);
    const auto roundTrip = MapOriginalPointToRendered(originalPoint.u, originalPoint.v, session.State().crop);
    CHECK(std::fabs(roundTrip.u - 0.5f) < 0.001f);
    CHECK(std::fabs(roundTrip.v - 0.5f) < 0.001f);

    auto& mask = session.State().mask.MutableAlpha(source.width, source.height);
    mask[0] = 0u;
    CHECK(session.Checkpoint(L"抠像 Mask"));
    auto maskedNoCrop = RenderEditSession(source, session.State(), EditSessionRenderOptions{false, false, false}, {}, nullptr);
    CHECK(maskedNoCrop != nullptr);
    CHECK(maskedNoCrop->srgbPixels[3] == 0u);

    {
        // Matte background: transparent stays transparent; colour flattens fully
        // transparent and semi-transparent pixels over the chosen RGB and is
        // tracked by history/dirty equivalence.
        const auto beforeMatte = session.State();
        CHECK(beforeMatte.matte.rgb == 0xffffffu);
        auto& maskRef = session.State().mask.MutableAlpha(source.width, source.height);
        maskRef[1] = 128u;
        CHECK(session.Checkpoint(L"抠像半透明 Mask"));
        auto semiTransparent = RenderEditSession(source, session.State(), EditSessionRenderOptions{false, false, false}, {}, nullptr);
        CHECK(semiTransparent != nullptr && semiTransparent->srgbPixels[7] == 128u);

        session.State().matte.enabled = true;
        session.State().matte.rgb = 0x336699u;
        CHECK(session.Checkpoint(L"抠像背景"));
        CHECK(session.HasUnsavedChanges());
        auto matted = RenderEditSession(source, session.State(), EditSessionRenderOptions{false, false, false}, {}, nullptr);
        CHECK(matted != nullptr);
        CHECK(matted->srgbPixels[0] == 0x99u && matted->srgbPixels[1] == 0x66u &&
              matted->srgbPixels[2] == 0x33u && matted->srgbPixels[3] == 255u);
        const unsigned inv = 255u - semiTransparent->srgbPixels[7];
        CHECK(matted->srgbPixels[4] == static_cast<std::uint8_t>(std::min(255u, semiTransparent->srgbPixels[4] + (0x99u * inv + 127u) / 255u)));
        CHECK(matted->srgbPixels[5] == static_cast<std::uint8_t>(std::min(255u, semiTransparent->srgbPixels[5] + (0x66u * inv + 127u) / 255u)));
        CHECK(matted->srgbPixels[6] == static_cast<std::uint8_t>(std::min(255u, semiTransparent->srgbPixels[6] + (0x33u * inv + 127u) / 255u)));
        CHECK(matted->srgbPixels[7] == 255u);
        CHECK(!PersistentEquivalent(beforeMatte, session.State()));
        // Disabling matte while keeping rgb is equivalent to default transparent.
        MatteBackgroundState disabledRemembered{false, 0x336699u};
        CHECK(MatteBackgroundEqual(disabledRemembered, MatteBackgroundState{}));
        EditSessionState cleared = session.State();
        ClearSessionMasks(cleared);
        CHECK(!cleared.matte.enabled);
        CHECK(session.Undo());
        CHECK(!session.State().matte.enabled);
        auto transparent = RenderEditSession(source, session.State(), EditSessionRenderOptions{false, false, false}, {}, nullptr);
        CHECK(transparent != nullptr && transparent->srgbPixels[3] == 0u);
        CHECK(session.Redo());
        session.State().matte.enabled = false;
        CHECK(session.Checkpoint(L"抠像背景透明"));

        // HSL picker conversion and hex parsing round-trips.
        for (const std::uint32_t sample : {0x000000u, 0xffffffu, 0xff0000u, 0x00ff00u, 0x0000ffu, 0x438edbu, 0xb57335u, 0x336699u}) {
            const auto hsl = RgbToHsl(sample);
            const std::uint32_t roundTripped = HslToRgb(hsl.h, hsl.s, hsl.l);
            CHECK(roundTripped == sample);
            std::uint32_t parsed = 0u;
            CHECK(ParseHexRgb(FormatHexRgb(sample), &parsed) && parsed == sample);
        }
        std::uint32_t shortHex = 0u;
        CHECK(ParseHexRgb(L" #369 ", &shortHex) && shortHex == 0x336699u);
        CHECK(!ParseHexRgb(L"#ZZZZZZ", &shortHex));
        CHECK(!ParseHexRgb(L"#1234", &shortHex));
    }
    AnnotationObject annotation;
    annotation.tool = RedactToolKind::Rectangle;
    annotation.effect = RedactEffectKind::SolidBlack;
    annotation.points = {{0.2f, 0.2f}, {0.35f, 0.35f}};
    const auto annotationId = session.State().annotation.Add(annotation);
    CHECK(annotationId != 0u);
    CHECK(session.Checkpoint(L"批注打码"));

    CHECK(session.Undo());
    CHECK(session.State().annotation.Empty());
    CHECK(session.Redo());
    CHECK(!session.State().annotation.Empty());

    session.MarkSaved();
    CHECK(!session.HasUnsavedChanges());
    session.State().color.invert = true;
    CHECK(session.Checkpoint(L"反相"));
    CHECK(session.HasUnsavedChanges());
    CHECK(session.Undo());
    CHECK(!session.HasUnsavedChanges());

    // The history panel is only a projection of the Undo/Redo stacks: jumping
    // through it must preserve the same current state and discard redo on branch.
    CHECK(session.JumpToHistory(0u));
    CHECK(session.CurrentHistoryIndex() == 0u);
    CHECK(!session.State().color.invert);
    CHECK(session.JumpToHistory(session.History().size() - 1u));
    CHECK(session.State().color.invert);
    CHECK(session.JumpToHistory(1u));
    session.State().color.saturation = 0.25f;
    CHECK(session.Checkpoint(L"新的颜色调整"));
    CHECK(session.CurrentHistoryIndex() == session.History().size() - 1u);
    CHECK(!session.CanRedo());
}

void TestCompareFollowerPlanning() {
    using namespace fasticc;
    const auto same = [](const auto& a,const auto& b) { return a==b; };
    const std::array<std::wstring,3> current{L"oldB",L"newB",L"fixed"};
    const std::array<bool,3> eligible{true,true,false};
    const auto finder = [&](std::size_t role,const std::vector<std::wstring>& reserved)->std::optional<std::wstring> {
        if (role != 0u) return std::nullopt;
        for (const auto* path : {L"fixed",L"newB",L"newB-alt"})
            if (std::find(reserved.begin(),reserved.end(),path)==reserved.end()) return std::wstring(path);
        return std::nullopt;
    };
    const auto plan = PlanCompareFollowerPaths(L"newA",current,eligible,finder,same);
    CHECK(plan[0] && *plan[0]==L"newB-alt" && !plan[1] && !plan[2]);
    const auto finder2 = [](std::size_t role,const std::vector<std::wstring>& reserved)->std::optional<std::wstring> {
        if (role==1u) return std::wstring(L"newC");
        if (std::find(reserved.begin(),reserved.end(),L"newB")==reserved.end()) return std::wstring(L"newB");
        return std::nullopt;
    };
    const auto plan2 = PlanCompareFollowerPaths(L"newA",current,eligible,finder2,same);
    CHECK(plan2[0] && *plan2[0]==L"newB" && plan2[1] && *plan2[1]==L"newC" && !plan2[2]);
}

void TestCompareFamilyParsing() {
    using namespace fasticc;

    const auto a0 = DescribeCompareFamilyPath(
        L"C:/images/6b708b81jw1efd7blfrf8j20hs0npjv0-gigapixel-standard-scale-2_00x__00_original.jpg");
    const auto a1 = DescribeCompareFamilyPath(
        L"C:/images/6b708b81jw1efd7blfrf8j20hs0npjv0-gigapixel-standard-scale-2_00x__01_v72.jpg");
    CHECK(a0.valid() && a1.valid());
    CHECK(SameCompareFamily(a0, a1));
    CHECK(a0.familyKey == L"6b708b81jw1efd7blfrf8j20hs0npjv0-gigapixel-standard-scale-2_00x");
    CHECK(a0.variantKey == L"original" && a0.variantLabel == L"original" && a0.ordinal == 0);
    CHECK(a1.variantKey == L"v72" && a1.variantLabel == L"v72" && a1.ordinal == 1);

    const auto dsc0 = DescribeCompareFamilyPath(L"C:/images/_DSC5674__00_original.jpg");
    const auto dsc5 = DescribeCompareFamilyPath(L"C:/images/_DSC5674__05_crossrepair.jpg");
    CHECK(SameCompareFamily(dsc0, dsc5));
    CHECK(dsc0.familyKey == L"_dsc5674");
    CHECK(dsc5.variantKey == L"crossrepair" && dsc5.ordinal == 5);

    const auto long0 = DescribeCompareFamilyPath(
        L"C:/images/chatgpt-image-2x-20260809-230834_No.33-lanczos__00_original.jpg");
    const auto long4 = DescribeCompareFamilyPath(
        L"C:/images/chatgpt-image-2x-20260809-230834_No.33-lanczos__04_polyrect.jpg");
    CHECK(SameCompareFamily(long0, long4));
    CHECK(long0.familyKey == L"chatgpt-image-2x-20260809-230834_no.33-lanczos");

    const auto genericBase = DescribeCompareFamilyPath(L"C:/images/a.jpg");
    const auto generic1 = DescribeCompareFamilyPath(L"C:/images/a_1.jpg");
    const auto genericFinal = DescribeCompareFamilyPath(L"C:/images/a_final.jpg");
    const auto genericB = DescribeCompareFamilyPath(L"C:/images/b.jpg");
    CHECK(SameCompareFamily(genericBase, generic1));
    CHECK(SameCompareFamily(genericBase, genericFinal));
    CHECK(!SameCompareFamily(genericBase, genericB));
    CHECK(generic1.variantKey == L"1" && generic1.variantLabel == L"1" && generic1.ordinal == 1);
    CHECK(genericFinal.variantKey == L"final" && genericFinal.variantLabel == L"final");

    const auto numericTail = DescribeCompareFamilyPath(L"C:/images/render_v72_01.jpg");
    CHECK(numericTail.explicitVariant);
    CHECK(numericTail.variantKey == L"01" && numericTail.variantLabel == L"v72");

    // Ordinary separators inside a real base filename are not version boundaries.
    const auto ordinary = DescribeCompareFamilyPath(L"C:/images/holiday-trip_20260818.jpg");
    CHECK(ordinary.familyKey == L"holiday-trip_20260818");
    CHECK(ordinary.variantKey == L"original");
    CHECK(!ordinary.explicitVariant && ordinary.variantLabel.empty());

    CHECK(CompareFamilyVariantMatchScore(a1, a1) > CompareFamilyVariantMatchScore(a1, a0));
    CHECK(CompareFamilyVariantMatchScore(a0, dsc0) > CompareFamilyVariantMatchScore(a0, dsc5));
}

void TestOklchBlackWhitePreview() {
    using namespace fasticc;
    // BGRA pixels: red, green, blue, neutral gray, transparent colored pixel.
    std::vector<BYTE> source = {
        0u,   0u, 255u, 255u,
        0u, 255u,   0u, 255u,
      255u,   0u,   0u, 255u,
      128u, 128u, 128u, 255u,
       20u,  40u,  80u,   0u,
    };
    std::vector<BYTE> gray;
    CHECK(ConvertPremultipliedBgraToOklchGray(source, 5u, 1u, gray));
    CHECK(gray.size() == source.size());
    for (std::size_t offset = 0; offset < gray.size(); offset += 4u) {
        CHECK(gray[offset + 0u] == gray[offset + 1u]);
        CHECK(gray[offset + 1u] == gray[offset + 2u]);
        CHECK(gray[offset + 3u] == source[offset + 3u]);
    }
    // OKLCH L with C=0 produces these perceptual neutral values (±1 for
    // platform pow/cbrt rounding differences).
    CHECK(std::abs(static_cast<int>(gray[2]) - 136) <= 1);   // red
    CHECK(std::abs(static_cast<int>(gray[6]) - 211) <= 1);   // green
    CHECK(std::abs(static_cast<int>(gray[10]) - 86) <= 1);   // blue
    CHECK(std::abs(static_cast<int>(gray[14]) - 128) <= 1);  // neutral remains neutral
    CHECK(gray[16] == 0u && gray[17] == 0u && gray[18] == 0u && gray[19] == 0u);

    // Premultiplied alpha must remain premultiplied and preserve alpha exactly.
    std::vector<BYTE> translucent = {25u, 50u, 100u, 128u};
    CHECK(ConvertPremultipliedBgraToOklchGray(translucent, 1u, 1u, gray));
    CHECK(gray[0] == gray[1] && gray[1] == gray[2]);
    CHECK(gray[3] == 128u);
    CHECK(gray[0] <= gray[3]);
}

void TestSplitAutoOptimizeAndInvert() {
    using namespace fasticc;
    RestoreExecutionService restoreService;
    DecodedImage source = MakeGradientImage(64u, 48u);
    AutoOptimizePlan plan;
    plan.whiteBalanceApplied = true;
    plan.levelsApplied = true;
    plan.shadowAb = {3.0f, -2.0f};
    plan.midtoneAb = {5.0f, -3.0f};
    plan.highlightAb = {2.0f, -1.0f};
    plan.blackPoint = 0.04f;
    plan.whitePoint = 0.94f;
    plan.shadowStrength = 10.0f;
    plan.highlightStrength = 8.0f;
    CHECK(source.width == 64u && source.height == 48u);
    CHECK(source.srgbPixels.size() == 64u * 48u * 4u);
    CHECK(BuildAutoOptimizePlan(source, plan));

    auto lum = ApplyAutoOptimizeSplit(source, plan, 1.0f, 0.0f, {}, false, &restoreService);
    auto color = ApplyAutoOptimizeSplit(source, plan, 0.0f, 1.0f, {}, false, &restoreService);
    CHECK(lum != nullptr);
    CHECK(color != nullptr);
    CHECK(lum->srgbPixels != source.srgbPixels);
    CHECK(color->srgbPixels != source.srgbPixels);
    CHECK(lum->srgbPixels != color->srgbPixels);

    const AutoOptimizeComponentsResult combined =
        BuildAutoOptimizeComponentsResult(source, plan, {}, false, &restoreService);
    CHECK(combined.Succeeded());
    CHECK(combined.ArtifactEligible());
    CHECK(combined.luminance != nullptr && combined.color != nullptr);
    CHECK(combined.luminance->displayPixels.empty());
    CHECK(combined.color->displayPixels.empty());
    auto onlyLum = ComposeAutoOptimizeComponents(
        source, *combined.luminance, *combined.color, 1.0f, 0.0f, false);
    auto onlyColor = ComposeAutoOptimizeComponents(
        source, *combined.luminance, *combined.color, 0.0f, 1.0f, false);
    CHECK(onlyLum != nullptr && onlyColor != nullptr);
    CHECK(onlyLum->srgbPixels == lum->srgbPixels);
    CHECK(onlyColor->srgbPixels == color->srgbPixels);
    CHECK(onlyLum->srgbPixels != onlyColor->srgbPixels);

    EditRecipe invertOnce;
    EditOperation invert;
    invert.kind = EditOperationKind::Invert;
    invertOnce.Append(invert);
    std::wstring error;
    auto inverted = ApplyEditRecipe(source, invertOnce, {}, &error);
    CHECK(inverted != nullptr && error.empty());
    CHECK(inverted->srgbPixels[0] == static_cast<BYTE>(255u - source.srgbPixels[0]));
    CHECK(inverted->srgbPixels[1] == static_cast<BYTE>(255u - source.srgbPixels[1]));
    CHECK(inverted->srgbPixels[2] == static_cast<BYTE>(255u - source.srgbPixels[2]));
    CHECK(inverted->srgbPixels[3] == source.srgbPixels[3]);
    CHECK(inverted->displayPixels.empty());

    EditRecipe invertTwice = invertOnce;
    invertTwice.Append(invert);
    auto restored = ApplyEditRecipe(source, invertTwice, {}, &error);
    CHECK(restored != nullptr && error.empty());
    CHECK(restored->srgbPixels == source.srgbPixels);

    DecodedImage alpha = source;
    alpha.srgbPixels[0] = 10u;
    alpha.srgbPixels[1] = 20u;
    alpha.srgbPixels[2] = 30u;
    alpha.srgbPixels[3] = 64u;
    alpha.displayPixels = alpha.srgbPixels;
    auto alphaInverted = ApplyEditRecipe(alpha, invertOnce, {}, &error);
    CHECK(alphaInverted != nullptr);
    CHECK(alphaInverted->srgbPixels[3] == 64u);
}

void TestCanvasTransformAndAlphaLoss() {
    using namespace fasticc;

    // 1. SaveCopySelectionLosesAlpha checks
    CHECK(SaveCopySelectionLosesAlpha(true, SaveFormat::Jpeg, SaveCopyColorSpace::Rgb));
    CHECK(SaveCopySelectionLosesAlpha(true, SaveFormat::Bmp, SaveCopyColorSpace::Rgb));
    CHECK(SaveCopySelectionLosesAlpha(true, SaveFormat::Tiff, SaveCopyColorSpace::Cmyk));
    CHECK(!SaveCopySelectionLosesAlpha(true, SaveFormat::Png, SaveCopyColorSpace::Rgb));
    CHECK(!SaveCopySelectionLosesAlpha(true, SaveFormat::Gif, SaveCopyColorSpace::Rgb));
    CHECK(!SaveCopySelectionLosesAlpha(true, SaveFormat::Tiff, SaveCopyColorSpace::Rgb));
    CHECK(!SaveCopySelectionLosesAlpha(false, SaveFormat::Jpeg, SaveCopyColorSpace::Rgb));
    CHECK(!SaveCopySelectionLosesAlpha(false, SaveFormat::Bmp, SaveCopyColorSpace::Rgb));

    // 2. ScaleImageToDimensions downscale and upscale
    DecodedImage scaleSrc;
    scaleSrc.width = 40u;
    scaleSrc.height = 20u;
    scaleSrc.srgbPixels.resize(static_cast<std::size_t>(40u) * 20u * 4u, 200u);
    std::wstring scaleErr;
    auto downscaled = ScaleImageToDimensions(scaleSrc, 20u, 10u, {}, &scaleErr);
    CHECK(downscaled != nullptr && downscaled->width == 20u && downscaled->height == 10u);
    auto upscaled = ScaleImageToDimensions(scaleSrc, 80u, 40u, {}, &scaleErr);
    CHECK(upscaled != nullptr && upscaled->width == 80u && upscaled->height == 40u);

    // 3. Resize unlocked aspect-fill centered cover crop (100x50 -> 40x40 trims x < 25 and x >= 75)
    DecodedImage wideImg;
    wideImg.width = 100u;
    wideImg.height = 50u;
    wideImg.srgbPixels.resize(static_cast<std::size_t>(100u) * 50u * 4u, 0u);
    for (std::uint32_t y = 0u; y < 50u; ++y) {
        for (std::uint32_t x = 0u; x < 100u; ++x) {
            const std::size_t off = (static_cast<std::size_t>(y) * 100u + x) * 4u;
            const bool centerSquare = (x >= 30u && x < 70u);
            wideImg.srgbPixels[off + 0u] = centerSquare ? 0u : 250u;   // B
            wideImg.srgbPixels[off + 1u] = centerSquare ? 220u : 10u;  // G
            wideImg.srgbPixels[off + 2u] = 20u;                         // R
            wideImg.srgbPixels[off + 3u] = 255u;                        // A
        }
    }

    DocumentSession session;
    session.Begin(100u, 50u);
    session.State().crop.resizeEnabled = true;
    session.State().crop.resizeWidthPx = 40u;
    session.State().crop.resizeHeightPx = 40u;
    session.State().crop.resizeFitMode = CanvasResizeFitMode::Cover;
    session.Checkpoint(L"缩放裁剪");
    CHECK(session.HasUnsavedChanges());
    const RecipeDimensions coverDims = ResolveCropOutputDimensions(100u, 50u, session.State().crop);
    CHECK(coverDims.width == 40u && coverDims.height == 40u);

    std::wstring renderErr;
    auto coverRendered = RenderEditSession(wideImg, session.State(), {}, {}, &renderErr);
    CHECK(coverRendered != nullptr && coverRendered->width == 40u && coverRendered->height == 40u);
    // Center pixel in output should retain green center stripe (edge blue stripe trimmed away).
    const std::size_t centerOff = (static_cast<std::size_t>(20u) * 40u + 20u) * 4u;
    CHECK(coverRendered->srgbPixels[centerOff + 1u] > 180u);
    CHECK(coverRendered->srgbPixels[centerOff + 0u] < 40u);

    // 3b. FixedSize Contain mode (e.g. narrow portrait contract -> A4 proportions) + white pad
    DocumentSession containSession;
    containSession.Begin(68u, 102u);
    DecodedImage contractImg;
    contractImg.width = 68u;
    contractImg.height = 102u;
    contractImg.srgbPixels.resize(static_cast<std::size_t>(68u) * 102u * 4u, 255u);
    for (std::size_t off = 0u; off + 3u < contractImg.srgbPixels.size(); off += 4u) {
        contractImg.srgbPixels[off + 0u] = 20u;   // B
        contractImg.srgbPixels[off + 1u] = 30u;   // G
        contractImg.srgbPixels[off + 2u] = 40u;   // R
        contractImg.srgbPixels[off + 3u] = 255u;  // A
    }
    containSession.State().crop.resizeEnabled = true;
    containSession.State().crop.resizeWidthPx = 248u;
    containSession.State().crop.resizeHeightPx = 350u;
    containSession.State().crop.resizeFitMode = CanvasResizeFitMode::Contain;
    containSession.State().crop.resizeBackgroundEnabled = true;
    containSession.State().crop.resizeBackgroundRgb = 0xFFFFFFu;
    containSession.State().crop.outputDpi = 300u;
    containSession.Checkpoint(L"固定尺寸完整保留");
    auto containRendered = RenderEditSession(contractImg, containSession.State(), {}, {}, &renderErr);
    CHECK(containRendered != nullptr && containRendered->width == 248u && containRendered->height == 350u);
    // Left edge (x=0) is white padded; top center (x=124, y=0) preserves the dark contract content uncropped!
    CHECK(containRendered->srgbPixels[0u] == 255u && containRendered->srgbPixels[1u] == 255u &&
        containRendered->srgbPixels[2u] == 255u && containRendered->srgbPixels[3u] == 255u);
    const std::size_t topCenterOff = static_cast<std::size_t>(124u) * 4u;
    CHECK(containRendered->srgbPixels[topCenterOff + 0u] < 50u && containRendered->srgbPixels[topCenterOff + 2u] < 60u);

    // Additive composition: FixedSize -> ExpandMargins stacks on top of resize output.
    containSession.State().crop.expandEnabled = true;
    containSession.State().crop.expandLeftPx = 10u;
    containSession.State().crop.expandRightPx = 20u;
    containSession.State().crop.expandTopPx = 5u;
    containSession.State().crop.expandBottomPx = 15u;
    containSession.State().crop.expandBackgroundEnabled = false;
    containSession.Checkpoint(L"叠加扩展边距");
    const RecipeDimensions stackedResizeDims = ResolveCropResizeDimensions(68u, 102u, containSession.State().crop);
    const RecipeDimensions stackedOutDims = ResolveCropOutputDimensions(68u, 102u, containSession.State().crop);
    CHECK(stackedResizeDims.width == 248u && stackedResizeDims.height == 350u);
    CHECK(stackedOutDims.width == 278u && stackedOutDims.height == 370u);
    auto stackedRendered = RenderEditSession(contractImg, containSession.State(), {}, {}, &renderErr);
    CHECK(stackedRendered != nullptr && stackedRendered->width == 278u && stackedRendered->height == 370u);
    CHECK(stackedRendered->srgbPixels[3u] == 0u);  // new outer border is transparent while inner A4 card remains white+content

    // 4. Expand canvas (transparent vs colored solid bg) & DPI Undo/Redo
    DocumentSession expandSession;
    expandSession.Begin(20u, 10u);
    DecodedImage tinyImg;
    tinyImg.width = 20u;
    tinyImg.height = 10u;
    tinyImg.srgbPixels.resize(static_cast<std::size_t>(20u) * 10u * 4u, 255u);
    expandSession.State().crop.expandEnabled = true;
    expandSession.State().crop.expandLeftPx = 5u;
    expandSession.State().crop.expandTopPx = 3u;
    expandSession.State().crop.expandRightPx = 7u;
    expandSession.State().crop.expandBottomPx = 4u;
    expandSession.State().crop.expandBackgroundEnabled = false;
    expandSession.State().crop.outputDpi = 300u;
    expandSession.Checkpoint(L"扩充画布");
    const RecipeDimensions expDims = ResolveCropOutputDimensions(20u, 10u, expandSession.State().crop);
    CHECK(expDims.width == 32u && expDims.height == 17u);
    auto expTrans = RenderEditSession(tinyImg, expandSession.State(), {}, {}, &renderErr);
    CHECK(expTrans != nullptr && expTrans->width == 32u && expTrans->height == 17u);
    CHECK(expTrans->srgbPixels[3u] == 0u);  // top-left expanded pixel is transparent

    expandSession.State().crop.expandBackgroundEnabled = true;
    expandSession.State().crop.expandBackgroundRgb = 0x112233u;
    expandSession.Checkpoint(L"填充画布颜色");
    auto expSolid = RenderEditSession(tinyImg, expandSession.State(), {}, {}, &renderErr);
    CHECK(expSolid != nullptr && expSolid->width == 32u && expSolid->height == 17u);
    CHECK(expSolid->srgbPixels[0u] == 0x33u && expSolid->srgbPixels[1u] == 0x22u &&
        expSolid->srgbPixels[2u] == 0x11u && expSolid->srgbPixels[3u] == 255u);

    CHECK(expandSession.Undo());
    CHECK(!expandSession.State().crop.expandBackgroundEnabled && expandSession.State().crop.outputDpi == 300u);
    CHECK(expandSession.Undo());
    CHECK(expandSession.State().crop.outputDpi == 0u && !expandSession.HasUnsavedChanges());
    CHECK(expandSession.Redo());
    CHECK(expandSession.State().crop.outputDpi == 300u && expandSession.HasUnsavedChanges());

    // A rounded 3x2 proxy for a logical 100x50 image must not introduce padding
    // during a proportional resize; full-resolution and proxy use the same fit decision.
    DecodedImage roundedProxy;
    roundedProxy.width = 3u;
    roundedProxy.height = 2u;
    roundedProxy.sourceWidth = 100u;
    roundedProxy.sourceHeight = 50u;
    roundedProxy.displayProxy = true;
    roundedProxy.srgbPixels.assign(3u * 2u * 4u, 255u);
    CropTransformState roundedResize;
    roundedResize.resizeEnabled = true;
    roundedResize.resizeWidthPx = 40u;
    roundedResize.resizeHeightPx = 20u;
    auto roundedResult = RenderCropTransformPreview(roundedProxy, roundedResize, {}, &renderErr);
    CHECK(roundedResult != nullptr && roundedResult->width == 40u && roundedResult->height == 20u);
    CHECK(roundedResult && roundedResult->outputWidth == 40u && roundedResult->outputHeight == 20u);
    CHECK(roundedResult && roundedResult->srgbPixels[3u] == 255u);

    // A full-resolution result of an earlier transform retains source provenance.
    // Replaying another transform must not reduce it to a bounded preview.
    DecodedImage priorFull;
    priorFull.width = 5000u;
    priorFull.height = 1u;
    priorFull.sourceWidth = 1000u;
    priorFull.sourceHeight = 1u;
    priorFull.outputWidth = 5000u;
    priorFull.outputHeight = 1u;
    priorFull.srgbPixels.assign(5000u * 4u, 255u);
    CropTransformState secondResize;
    secondResize.resizeEnabled = true;
    secondResize.resizeWidthPx = 6000u;
    secondResize.resizeHeightPx = 1u;
    auto replayResize = RenderCropTransformPreview(priorFull, secondResize, {}, &renderErr);
    CHECK(replayResize && replayResize->width == 6000u && replayResize->height == 1u);
    CHECK(replayResize && replayResize->outputWidth == 6000u && !replayResize->displayProxy);
    CropTransformState secondExpand;
    secondExpand.expandEnabled = true;
    secondExpand.expandLeftPx = 10u;
    secondExpand.expandRightPx = 20u;
    auto replayExpand = RenderCropTransformPreview(priorFull, secondExpand, {}, &renderErr);
    CHECK(replayExpand && replayExpand->width == 5030u && replayExpand->height == 1u);
    CHECK(replayExpand && replayExpand->outputWidth == 5030u && !replayExpand->displayProxy);

    // Proxy reduction may not hide dimension, area or unsigned-addition limits.
    roundedResize.resizeWidthPx = 65501u;
    roundedResize.resizeHeightPx = 1u;
    CHECK(!RenderCropTransformPreview(roundedProxy, roundedResize, {}, &renderErr) && !renderErr.empty());
    roundedResize.resizeWidthPx = 20000u;
    roundedResize.resizeHeightPx = 20000u;
    CHECK(!RenderCropTransformPreview(roundedProxy, roundedResize, {}, &renderErr) && !renderErr.empty());
    CropTransformState hugeExpand;
    hugeExpand.expandEnabled = true;
    hugeExpand.expandLeftPx = 65500u;
    CHECK(!RenderCropTransformPreview(roundedProxy, hugeExpand, {}, &renderErr) && !renderErr.empty());
    hugeExpand.expandLeftPx = 0xffffffffu;
    hugeExpand.expandRightPx = 1u;
    CHECK(!RenderCropTransformPreview(roundedProxy, hugeExpand, {}, &renderErr) && !renderErr.empty());
    hugeExpand.expandLeftPx = 20000u;
    hugeExpand.expandRightPx = 0u;
    hugeExpand.expandTopPx = 20000u;
    CHECK(!RenderCropTransformPreview(roundedProxy, hugeExpand, {}, &renderErr) && !renderErr.empty());

    // The Inspector's logical dimensions must use the same limits as rendering.
    const auto rejectedResize = ResolveCropOutputDimensions(100u, 50u, roundedResize);
    CHECK(rejectedResize.width == 0u && rejectedResize.height == 0u);
    const auto rejectedExpand = ResolveCropOutputDimensions(100u, 50u, hugeExpand);
    CHECK(rejectedExpand.width == 0u && rejectedExpand.height == 0u);
    hugeExpand.expandLeftPx = 0xffffffffu;
    hugeExpand.expandRightPx = 1u;
    const auto rejectedOverflow = ResolveCropOutputDimensions(100u, 50u, hugeExpand);
    CHECK(rejectedOverflow.width == 0u && rejectedOverflow.height == 0u);
    CropTransformState combinedLimit;
    combinedLimit.resizeEnabled = true;
    combinedLimit.resizeWidthPx = 16000u;
    combinedLimit.resizeHeightPx = 16000u;
    const auto legalResize = ResolveCropOutputDimensions(100u, 50u, combinedLimit);
    CHECK(legalResize.width == 16000u && legalResize.height == 16000u);
    combinedLimit.expandEnabled = true;
    combinedLimit.expandRightPx = 1u;
    const auto illegalCombined = ResolveCropOutputDimensions(100u, 50u, combinedLimit);
    CHECK(illegalCombined.width == 0u && illegalCombined.height == 0u);
    // The combined output is rejected before either render stage is started.
    unsigned cancelChecks = 0u;
    auto rejectedChain = RenderCropTransformPreview(roundedProxy, combinedLimit,
        [&cancelChecks]() { ++cancelChecks; return false; }, &renderErr);
    CHECK(!rejectedChain && !renderErr.empty() && cancelChecks == 0u);

    // Non-symmetric, odd-pixel expansion preserves each full-resolution source
    // pixel at exactly (left, top), with a transparent border.
    DecodedImage asymmetricSource;
    asymmetricSource.width = 3u;
    asymmetricSource.height = 2u;
    asymmetricSource.srgbPixels = {1u, 2u, 3u, 255u, 4u, 5u, 6u, 255u, 7u, 8u, 9u, 255u,
        10u, 11u, 12u, 255u, 13u, 14u, 15u, 255u, 16u, 17u, 18u, 255u};
    CropTransformState asymmetric;
    asymmetric.expandEnabled = true;
    asymmetric.expandLeftPx = 1u;
    asymmetric.expandRightPx = 4u;
    asymmetric.expandTopPx = 2u;
    asymmetric.expandBottomPx = 5u;
    const auto asymmetricDims = ResolveCropOutputDimensions(3u, 2u, asymmetric);
    CHECK(asymmetricDims.width == 8u && asymmetricDims.height == 9u);
    auto asymmetricFrame = RenderCropTransformPreview(asymmetricSource, asymmetric, {}, &renderErr);
    CHECK(asymmetricFrame && asymmetricFrame->width == 8u && asymmetricFrame->height == 9u);
    if (asymmetricFrame && asymmetricFrame->width == 8u && asymmetricFrame->height == 9u) {
        CHECK(asymmetricFrame->outputWidth == 8u && asymmetricFrame->outputHeight == 9u);
        CHECK(!asymmetricFrame->displayProxy);
        for (unsigned y = 0u; y < 9u; ++y) {
            for (unsigned x = 0u; x < 8u; ++x) {
                const auto off = (y * 8u + x) * 4u;
                if (x >= 1u && x < 4u && y >= 2u && y < 4u) {
                    const auto srcOff = ((y - 2u) * 3u + x - 1u) * 4u;
                    for (unsigned c = 0u; c < 4u; ++c) {
                        CHECK(asymmetricFrame->srgbPixels[off + c] == asymmetricSource.srgbPixels[srcOff + c]);
                    }
                } else {
                    CHECK(asymmetricFrame->srgbPixels[off + 3u] == 0u);
                }
            }
        }
    }

    // Canvas proposals are value-only: no history or dirty state until a
    // caller deliberately installs the result and checkpoints the Session.
    DocumentSession proposalSession;
    proposalSession.Begin(1050u, 1417u);
    const RecipeDimensions proposalSource{1050u, 1417u};
    const auto initialProposal = static_cast<const DocumentSession&>(proposalSession).State().crop;
    const auto initialNodes = proposalSession.History().size();
    const auto initialVersion = proposalSession.StateVersion();
    const auto resizeProposal = ProjectCanvasResizeDraft(proposalSource, initialProposal,
        2100u, 2834u, CanvasResizeFitMode::Contain, false, 0xffffffu, 300u);
    CHECK(resizeProposal && resizeProposal->resizeWidthPx == 2100u &&
        resizeProposal->resizeHeightPx == 2834u && resizeProposal->outputDpi == 300u);
    CHECK(proposalSession.History().size() == initialNodes &&
        proposalSession.StateVersion() == initialVersion && !proposalSession.HasUnsavedChanges());
    CHECK(!ProjectCanvasResizeDraft(proposalSource, initialProposal, 20000u, 20000u,
        CanvasResizeFitMode::Contain, false, 0xffffffu, 0u));
    CHECK(!ProjectCanvasResizeDraft(proposalSource, initialProposal, 0u, 100u,
        CanvasResizeFitMode::Contain, false, 0xffffffu, 0u));
    CHECK(!ProjectCanvasResizeDraft(proposalSource, initialProposal, 100u, 100u,
        CanvasResizeFitMode::Contain, false, 0xffffffu, 2401u));
    if (resizeProposal) {
        proposalSession.State().crop = *resizeProposal;
        CHECK(proposalSession.Checkpoint(L"缩放变换"));
        const auto expandedProposal = ProjectCanvasExpandDraft(proposalSource, *resizeProposal,
            80u, 60u, 81u, 61u, false, 0xffffffu);
        CHECK(expandedProposal && expandedProposal->outputDpi == 300u &&
            expandedProposal->resizeWidthPx == 2100u);
        if (expandedProposal) {
            const auto dims = ResolveCropOutputDimensions(1050u, 1417u, *expandedProposal);
            CHECK(dims.width == 2261u && dims.height == 2955u);
            proposalSession.State().crop = *expandedProposal;
            CHECK(proposalSession.Checkpoint(L"扩展画布"));
            CHECK(proposalSession.Undo());
            CHECK(CropStateEqual(static_cast<const DocumentSession&>(proposalSession).State().crop, *resizeProposal));
            CHECK(proposalSession.Redo());
            CHECK(CropStateEqual(static_cast<const DocumentSession&>(proposalSession).State().crop, *expandedProposal));
        }
        CHECK(!ProjectCanvasExpandDraft(proposalSource, *resizeProposal,
            0xffffffffu, 0u, 1u, 0u, false, 0xffffffu));
        CHECK(!ProjectCanvasExpandDraft(proposalSource, *resizeProposal,
            20000u, 20000u, 0u, 0u, false, 0xffffffu));
    }
    std::uint32_t checkedInput = 17u;
    CHECK(TryRoundCanvasInput(80.5, 0u, 32768u, checkedInput) && checkedInput == 81u);
    CHECK(TryRoundCanvasInput(0.0, 0u, 32768u, checkedInput) && checkedInput == 0u);
    CHECK(TryRoundCanvasInput(65536.0, 1u, 65536u, checkedInput) && checkedInput == 65536u);
    CHECK(!TryRoundCanvasInput(65536.1, 1u, 65536u, checkedInput) && checkedInput == 65536u);
    CHECK(!TryRoundCanvasInput(-0.1, 0u, 32768u, checkedInput) && checkedInput == 65536u);
    CHECK(!TryRoundCanvasInput(1.9, 2u, 32768u, checkedInput) && checkedInput == 65536u);
    CHECK(!TryRoundCanvasInput(1e300, 0u, 32768u, checkedInput) && checkedInput == 65536u);
    CHECK(!TryRoundCanvasInput(std::numeric_limits<double>::infinity(), 0u, 32768u, checkedInput) && checkedInput == 65536u);
    CHECK(!TryRoundCanvasInput(std::numeric_limits<double>::quiet_NaN(), 0u, 32768u, checkedInput) && checkedInput == 65536u);
    CHECK(!TryRoundCanvasInput(4.0, 5u, 3u, checkedInput) && checkedInput == 65536u);
    CHECK(TryRoundCanvasInput(4294967295.0, 0u, 0xffffffffu, checkedInput) && checkedInput == 0xffffffffu);
    std::uint32_t leading = 99u, trailing = 98u;
    CHECK(ResolveCenteredCanvasMargins(1050u, 1211u, leading, trailing) &&
        leading == 80u && trailing == 81u);
    CHECK(ResolveCenteredCanvasMargins(1417u, 1538u, leading, trailing) &&
        leading == 60u && trailing == 61u);
    CHECK(!ResolveCenteredCanvasMargins(1417u, 1416u, leading, trailing) &&
        leading == 60u && trailing == 61u);
    CHECK(!ResolveCenteredCanvasMargins(1u, 0xffffffffu, leading, trailing) &&
        leading == 60u && trailing == 61u);
    CanvasExpandMargins centeredMargins{7u, 8u, 9u, 10u};
    CHECK(ResolveCenteredCanvasExpandMargins({1050u, 1417u}, {1211u, 1538u}, centeredMargins));
    CHECK(centeredMargins.left == 80u && centeredMargins.right == 81u &&
        centeredMargins.top == 60u && centeredMargins.bottom == 61u);
    CHECK(ResolveCenteredCanvasExpandMargins({1050u, 1417u}, {1210u, 1537u}, centeredMargins));
    CHECK(centeredMargins.left == 80u && centeredMargins.right == 80u &&
        centeredMargins.top == 60u && centeredMargins.bottom == 60u);
    const CanvasExpandMargins previousMargins = centeredMargins;
    CHECK(!ResolveCenteredCanvasExpandMargins({1050u, 1417u}, {1049u, 1537u}, centeredMargins));
    CHECK(centeredMargins.left == previousMargins.left && centeredMargins.top == previousMargins.top &&
        centeredMargins.right == previousMargins.right && centeredMargins.bottom == previousMargins.bottom);
    CHECK(!ResolveCenteredCanvasExpandMargins({1050u, 1417u}, {20000u, 20000u}, centeredMargins));
    CHECK(centeredMargins.left == previousMargins.left && centeredMargins.top == previousMargins.top &&
        centeredMargins.right == previousMargins.right && centeredMargins.bottom == previousMargins.bottom);

    // A neutral crop is also an identity when resize/expand/DPI is already
    // present. It must preserve the prior committed operation and history.
    DocumentSession neutralCrop;
    neutralCrop.Begin(100u, 50u);
    auto& existingTransform = neutralCrop.State().crop;
    existingTransform.resizeEnabled = true;
    existingTransform.resizeWidthPx = 200u;
    existingTransform.resizeHeightPx = 100u;
    existingTransform.expandEnabled = true;
    existingTransform.expandLeftPx = 10u;
    existingTransform.outputDpi = 300u;
    CHECK(neutralCrop.Checkpoint(L"缩放变换与扩展画布"));
    neutralCrop.MarkSaved();
    const auto neutralHistory = neutralCrop.History().size();
    neutralCrop.State().crop.enabled = true;
    CHECK(!neutralCrop.Checkpoint(L"裁剪"));
    CHECK(neutralCrop.History().size() == neutralHistory);
    CHECK(!neutralCrop.HasUnsavedChanges());
    neutralCrop.State().crop.right = 0.75f;
    CHECK(neutralCrop.Checkpoint(L"裁剪"));
    CHECK(neutralCrop.HasUnsavedChanges());
    CHECK(neutralCrop.Undo() && !neutralCrop.HasUnsavedChanges());
    CHECK(neutralCrop.State().crop.resizeWidthPx == 200u &&
        neutralCrop.State().crop.expandLeftPx == 10u &&
        neutralCrop.State().crop.outputDpi == 300u);

    // 5. Shared aspect-fit authority (`CanvasResizeNeedsFitChoice`)
    CHECK(!CanvasResizeNeedsFitChoice(1536u, 1024u, 1536u, 1024u));
    CHECK(!CanvasResizeNeedsFitChoice(1536u, 1024u, 768u, 512u));
    CHECK(!CanvasResizeNeedsFitChoice(1536u, 1024u, 800u, 533u));
    CHECK(CanvasResizeNeedsFitChoice(1536u, 1024u, 800u, 534u));
    CHECK(CanvasResizeNeedsFitChoice(1536u, 1024u, 1080u, 1080u));
    CHECK(CanvasResizeNeedsFitChoice(1536u, 1024u, 2480u, 3508u));
}

void TestNumericScrubAccumulator() {
    using namespace fasticc::numeric_scrub;
    NumericScrubStepSpec intSpec{};
    intSpec.minValue = -100.0;
    intSpec.maxValue = 100.0;
    intSpec.defaultValue = 0.0;
    intSpec.normalStep = 1.0;
    intSpec.normalPixelsPerStepDip = 3.0;
    intSpec.shiftStep = 10.0;
    intSpec.shiftPixelsPerStepDip = 12.0;
    intSpec.ctrlStep = 1.0;
    intSpec.ctrlPixelsPerStepDip = 12.0;

    NumericScrubAccumulator acc;
    acc.Reset(13.0);
    double out = 0.0;
    // Normal: 9 px at 1x DPI -> +3
    CHECK(acc.Advance(9, 1.0, ScrubModifier::Normal, intSpec, &out));
    CHECK(std::fabs(out - 16.0) < 1e-9);
    // Switching to Shift mid-drag snaps cleanly to next multiple of 10 (16 -> 20 -> 30)
    CHECK(acc.Advance(12, 1.0, ScrubModifier::ShiftCoarse, intSpec, &out));
    CHECK(std::fabs(out - 20.0) < 1e-9);
    CHECK(acc.Advance(12, 1.0, ScrubModifier::ShiftCoarse, intSpec, &out));
    CHECK(std::fabs(out - 30.0) < 1e-9);
    // Shift left from 23 -> 20 -> 10, and across 0 to -10
    acc.Reset(23.0);
    CHECK(acc.Advance(-12, 1.0, ScrubModifier::ShiftCoarse, intSpec, &out));
    CHECK(std::fabs(out - 20.0) < 1e-9);
    acc.Reset(-13.0);
    CHECK(acc.Advance(12, 1.0, ScrubModifier::ShiftCoarse, intSpec, &out));
    CHECK(std::fabs(out - (-10.0)) < 1e-9);
    CHECK(acc.Advance(-12, 1.0, ScrubModifier::ShiftCoarse, intSpec, &out));
    CHECK(std::fabs(out - (-20.0)) < 1e-9);

    // Sub-threshold remainder when switching Normal -> Ctrl does not carry over as a jump
    acc.Reset(0.0);
    CHECK(!acc.Advance(2, 1.0, ScrubModifier::Normal, intSpec, &out));
    CHECK(!acc.Advance(4, 1.0, ScrubModifier::CtrlFine, intSpec, &out));
    CHECK(acc.Advance(8, 1.0, ScrubModifier::CtrlFine, intSpec, &out));
    CHECK(std::fabs(out - 1.0) < 1e-9);

    // Clamping at boundaries
    acc.Reset(95.0);
    CHECK(acc.Advance(36, 1.0, ScrubModifier::ShiftCoarse, intSpec, &out));
    CHECK(std::fabs(out - 100.0) < 1e-9);
    CHECK(!acc.Advance(24, 1.0, ScrubModifier::ShiftCoarse, intSpec, &out));
    CHECK(acc.Advance(-12, 1.0, ScrubModifier::ShiftCoarse, intSpec, &out));
    CHECK(std::fabs(out - 90.0) < 1e-9);

    // Exposure fine Ctrl vs Normal vs Shift (fractional steps)
    NumericScrubStepSpec expSpec{};
    expSpec.minValue = -5.0;
    expSpec.maxValue = 5.0;
    expSpec.defaultValue = 0.0;
    expSpec.normalStep = 0.05;
    expSpec.normalPixelsPerStepDip = 3.0;
    expSpec.shiftStep = 0.5;
    expSpec.shiftPixelsPerStepDip = 14.0;
    expSpec.ctrlStep = 0.01;
    expSpec.ctrlPixelsPerStepDip = 6.0;
    acc.Reset(0.13);
    CHECK(acc.Advance(6, 1.0, ScrubModifier::CtrlFine, expSpec, &out));
    CHECK(std::fabs(out - 0.14) < 1e-9);
    CHECK(acc.Advance(14, 1.0, ScrubModifier::ShiftCoarse, expSpec, &out));
    CHECK(std::fabs(out - 0.5) < 1e-9);
}

void TestPopupButtonToggleGuard() {
    using fasticc::PopupButtonToggleGuard;
    HINSTANCE inst = GetModuleHandleW(nullptr);
    HWND parent = CreateWindowExW(
        0, L"STATIC", L"", WS_POPUP, 0, 0, 200, 100,
        nullptr, nullptr, inst, nullptr);
    CHECK(parent != nullptr);
    HWND btnA = CreateWindowExW(
        0, L"BUTTON", L"A", WS_CHILD, 0, 0, 50, 30,
        parent, nullptr, inst, nullptr);
    HWND btnB = CreateWindowExW(
        0, L"BUTTON", L"B", WS_CHILD, 60, 0, 50, 30,
        parent, nullptr, inst, nullptr);
    CHECK(btnA != nullptr && btnB != nullptr);

    CHECK(PostMessageW(btnA, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(4, 4)) != FALSE);
    CHECK(PostMessageW(btnA, WM_LBUTTONDBLCLK, MK_LBUTTON, MAKELPARAM(4, 4)) != FALSE);
    CHECK(PostMessageW(btnB, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(4, 4)) != FALSE);
    CHECK(PopupButtonToggleGuard::ConsumeQueuedTriggerClick(btnA));

    MSG msg{};
    CHECK(!PeekMessageW(&msg, btnA, WM_LBUTTONDOWN, WM_LBUTTONDOWN, PM_REMOVE));
    CHECK(!PeekMessageW(&msg, btnA, WM_LBUTTONDBLCLK, WM_LBUTTONDBLCLK, PM_REMOVE));
    CHECK(PeekMessageW(&msg, btnB, WM_LBUTTONDOWN, WM_LBUTTONDOWN, PM_REMOVE) != FALSE);

    PopupButtonToggleGuard guard;
    CHECK(PostMessageW(btnA, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(4, 4)) != FALSE);
    CHECK(!guard.OnModalPopupDismissed(btnA, true));
    CHECK(PeekMessageW(&msg, btnA, WM_LBUTTONDOWN, WM_LBUTTONDOWN, PM_REMOVE) != FALSE);

    SendMessageW(btnA, BM_SETSTATE, TRUE, 0);
    CHECK((SendMessageW(btnA, BM_GETSTATE, 0, 0) & BST_PUSHED) != 0);
    CHECK(guard.OnModalPopupDismissed(btnA, false));
    CHECK((SendMessageW(btnA, BM_GETSTATE, 0, 0) & BST_PUSHED) == 0);
    CHECK(guard.suppressedButton == nullptr);

    guard.suppressedButton = btnA;
    guard.suppressedAtMs = GetTickCount64();
    CHECK(!guard.HandleButtonMouseMessage(btnB, WM_LBUTTONDOWN));
    CHECK(guard.suppressedButton == nullptr);

    guard.suppressedButton = btnA;
    guard.suppressedAtMs = GetTickCount64();
    CHECK(!guard.HandleButtonMouseMessage(btnA, WM_LBUTTONUP));
    CHECK(guard.suppressedButton == nullptr);

    guard.suppressedButton = btnA;
    guard.suppressedAtMs = GetTickCount64();
    CHECK(guard.HandleButtonMouseMessage(btnA, WM_LBUTTONDOWN));
    CHECK(guard.suppressedButton == nullptr);
    CHECK(!guard.HandleButtonMouseMessage(btnA, WM_LBUTTONDOWN));

    guard.suppressedButton = btnA;
    guard.suppressedAtMs = GetTickCount64();
    CHECK(guard.ConsumePendingSuppress(btnA));
    CHECK(!guard.ConsumePendingSuppress(btnA));

    DestroyWindow(parent);
}

void TestCmykSessionAndUnsavedSummary() {
    using namespace fasticc;

    DocumentSession session;
    session.Begin(64u, 48u);
    CHECK(!session.HasUnsavedChanges());
    CHECK(FormatUnsavedEditsSummary(session.State(), session.SavedState()).empty());

    // 1) convertToCmyk participates in Dirty / Undo / Redo / MarkSaved.
    session.State().convertToCmyk = true;
    CHECK(session.Checkpoint(L"转换为 CMYK"));
    CHECK(session.HasUnsavedChanges());
    CHECK(FormatUnsavedEditsSummary(session.State(), session.SavedState()) ==
        L"图片已转换为 CMYK，尚未保存。");

    CHECK(session.Undo());
    CHECK(!session.State().convertToCmyk);
    CHECK(!session.HasUnsavedChanges());
    CHECK(FormatUnsavedEditsSummary(session.State(), session.SavedState()).empty());

    CHECK(session.Redo());
    CHECK(session.State().convertToCmyk);
    CHECK(session.HasUnsavedChanges());

    // 2) 1 item: CW 90° rotation.
    session.Undo();
    session.State().crop.RotateQuarterTurn(true);
    CHECK(session.Checkpoint(L"顺时针旋转"));
    CHECK(FormatUnsavedEditsSummary(session.State(), session.SavedState()) ==
        L"图片已顺时针旋转 90°，尚未保存。");

    // 3) Multiple color adjustments collapse into 1 category.
    session.Undo();
    session.State().color.exposureEv = 0.5f;
    CHECK(session.Checkpoint(L"曝光"));
    session.State().color.contrast = 20.0f;
    CHECK(session.Checkpoint(L"对比度"));
    session.State().color.saturation = 15.0f;
    CHECK(session.Checkpoint(L"饱和度"));
    const auto colorOnly = SummarizeUnsavedEditCategories(session.State(), session.SavedState());
    CHECK(colorOnly.size() == 1u);
    CHECK(FormatUnsavedEditsSummary(session.State(), session.SavedState()) ==
        L"图片已调整颜色，尚未保存。");

    // 4) 2-3 items: CMYK + CW 90° + Crop.
    session.State().color.Reset();
    CHECK(session.Checkpoint(L"重置颜色"));
    CHECK(FormatUnsavedEditsSummary(session.State(), session.SavedState()).empty());
    session.State().convertToCmyk = true;
    CHECK(session.Checkpoint(L"转换为 CMYK"));
    session.State().crop.RotateQuarterTurn(true);
    CHECK(session.Checkpoint(L"顺时针旋转"));
    session.State().crop.enabled = true;
    session.State().crop.left = 0.1f;
    session.State().crop.right = 0.9f;
    CHECK(session.Checkpoint(L"裁切"));
    CHECK(FormatUnsavedEditsSummary(session.State(), session.SavedState()) ==
        L"已转换为 CMYK、已旋转 90°、已裁切，尚未保存。");

    // 5) 4+ items collapse into unified summary.
    session.State().color.exposureEv = 0.3f;
    CHECK(session.Checkpoint(L"曝光"));
    CHECK(FormatUnsavedEditsSummary(session.State(), session.SavedState()) ==
        L"图片经过多项修改，尚未保存。");

    // 6) MarkSaved clears summary; subsequent edit reports only new delta.
    session.MarkSaved();
    CHECK(!session.HasUnsavedChanges());
    CHECK(FormatUnsavedEditsSummary(session.State(), session.SavedState()).empty());
    session.State().crop.flipHorizontal = true;
    CHECK(session.Checkpoint(L"水平翻转"));
    CHECK(FormatUnsavedEditsSummary(session.State(), session.SavedState()) ==
        L"图片已水平翻转，尚未保存。");

    // 7) Toggling convertToCmyk back to false clears unsaved changes; convertToRgb summarizes cleanly.
    DocumentSession toggleSession;
    toggleSession.Begin(64u, 48u);
    toggleSession.State().convertToCmyk = true;
    CHECK(toggleSession.Checkpoint(L"转换为 CMYK"));
    CHECK(toggleSession.HasUnsavedChanges());
    toggleSession.State().convertToCmyk = false;
    CHECK(toggleSession.Checkpoint(L"恢复为 RGB"));
    CHECK(!toggleSession.HasUnsavedChanges());
    CHECK(FormatUnsavedEditsSummary(toggleSession.State(), toggleSession.SavedState()).empty());

    toggleSession.State().convertToRgb = true;
    CHECK(toggleSession.Checkpoint(L"转换为 RGB"));
    CHECK(toggleSession.HasUnsavedChanges());
    CHECK(FormatUnsavedEditsSummary(toggleSession.State(), toggleSession.SavedState()) ==
        L"图片已转换为 RGB，尚未保存。");
}

}  // namespace

int main(int argc, char** argv) {
    std::string suite = "all";
    if (argc == 3 && std::string(argv[1]) == "--suite") {
        suite = argv[2];
    } else if (argc != 1) {
        std::cerr << "usage: QiewerCoreTests [--suite <name>]\n";
        return 2;
    }

    const bool all = suite == "all";
    const std::array<const char*, 9> suites = {
        "thumbnail_browse", "compare_split", "sequence_animation", "save_preview",
        "raster", "edit_restore", "thread_pool", "color_ui", "png"
    };
    if (!all && std::find_if(suites.begin(), suites.end(), [&](const char* name) {
            return suite == name;
        }) == suites.end()) {
        std::cerr << "unknown core test suite: " << suite << '\n';
        return 2;
    }

    if (all || suite == "thumbnail_browse") {
        TestThumbnailHandlerState();
        TestBrowseRuntime();
    }
    if (all || suite == "compare_split") {
        TestCompareFamilyParsing();
        TestCompareFollowerPlanning();
        TestRequestedSplitImage();
        TestSplitRuntime();
    }
    if (all || suite == "sequence_animation") {
        TestSequenceRuntime();
        TestSequenceRuntimeInvariants();
        TestAnimationRuntime();
        TestApngRuntime();
    }
    if (all || suite == "save_preview") {
        TestSavePolicy();
        TestConsolidatedPreviewSafety();
        TestGestureProxyReuseAndVisibleRegion();
        TestPreviewProxyAndRecipe();
    }
    if (all || suite == "raster") {
        TestExtendedXmpAndLateMarkers();
        TestRawStatusMetadataAndClippingPrecision();
        TestImageScale();
        TestFastJpegDecoder();
    }
    if (all || suite == "edit_restore") {
        TestChromaKey();
        TestAutoOptimize();
        TestSplitAutoOptimizeAndInvert();
        TestEditSessionStateEngine();
        TestCanvasTransformAndAlphaLoss();
        TestCmykSessionAndUnsavedSummary();
    }
    if (all || suite == "thread_pool") {
        TestThreadPoolPriority();
        TestThreadPoolExceptionPropagation();
        TestSubmitBatchAndJoinFailureInjection();
        TestParallelForNestedStarvation();
        TestParallelForFailureInjection();
        TestStage4ParallelAlgorithmEvidence();
        TestStage4ParallelSizingEvidence();
    }
    if (all || suite == "color_ui") {
        TestOklchBlackWhitePreview();
        TestNumericScrubAccumulator();
        TestPopupButtonToggleGuard();
    }
    if (all || suite == "png") {
        TestPngStructureValidation();
        TestPngRgbaQuantizer();
        TestPngPerceptualQuality();
    }
    std::cout << "core tests passed: " << suite << '\n';
    return 0;
}
