#include "../../src/animated_image_decode.h"

#include <windows.h>
#include <wincodec.h>

#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

int g_failures = 0;

#define CHECK(condition) \
    do { \
        if (!(condition)) { \
            std::fprintf(stderr, "CHECK failed: %s (%s:%d)\n", #condition, __FILE__, __LINE__); \
            ++g_failures; \
        } \
    } while (false)

void AppendLittleEndian32(std::vector<BYTE>& bytes, std::uint32_t value) {
    bytes.push_back(static_cast<BYTE>(value));
    bytes.push_back(static_cast<BYTE>(value >> 8u));
    bytes.push_back(static_cast<BYTE>(value >> 16u));
    bytes.push_back(static_cast<BYTE>(value >> 24u));
}

void SetLittleEndian32(std::vector<BYTE>& bytes, std::size_t offset, std::uint32_t value) {
    CHECK(offset + 4u <= bytes.size());
    if (offset + 4u > bytes.size()) return;
    bytes[offset] = static_cast<BYTE>(value);
    bytes[offset + 1u] = static_cast<BYTE>(value >> 8u);
    bytes[offset + 2u] = static_cast<BYTE>(value >> 16u);
    bytes[offset + 3u] = static_cast<BYTE>(value >> 24u);
}

void AppendChunk(
    std::vector<BYTE>& bytes,
    const std::array<BYTE, 4>& id,
    const std::vector<BYTE>& payload) {
    bytes.insert(bytes.end(), id.begin(), id.end());
    AppendLittleEndian32(bytes, static_cast<std::uint32_t>(payload.size()));
    bytes.insert(bytes.end(), payload.begin(), payload.end());
    if ((payload.size() & 1u) != 0u) bytes.push_back(0u);
}

std::vector<BYTE> FinishRiff(std::vector<BYTE> bytes) {
    CHECK(bytes.size() >= 8u);
    if (bytes.size() >= 8u) {
        SetLittleEndian32(bytes, 4u, static_cast<std::uint32_t>(bytes.size() - 8u));
    }
    return bytes;
}

std::vector<BYTE> MakeWebpWithDurations(
    const std::vector<std::uint32_t>& durations,
    std::size_t oddFrameIndex = static_cast<std::size_t>(-1)) {
    std::vector<BYTE> bytes = {'R', 'I', 'F', 'F', 0u, 0u, 0u, 0u, 'W', 'E', 'B', 'P'};
    // An odd-sized non-frame chunk exercises padding before the first ANMF.
    AppendChunk(bytes, {'V', 'P', '8', 'X'}, {1u});
    for (std::size_t index = 0u; index < durations.size(); ++index) {
        std::vector<BYTE> frameHeader(16u, 0u);
        frameHeader[12u] = static_cast<BYTE>(durations[index]);
        frameHeader[13u] = static_cast<BYTE>(durations[index] >> 8u);
        frameHeader[14u] = static_cast<BYTE>(durations[index] >> 16u);
        if (index == oddFrameIndex) frameHeader.push_back(0xA5u);
        AppendChunk(bytes, {'A', 'N', 'M', 'F'}, frameHeader);
    }
    return FinishRiff(std::move(bytes));
}

std::vector<BYTE> MakeShortAnmfWebp() {
    std::vector<BYTE> bytes = {'R', 'I', 'F', 'F', 0u, 0u, 0u, 0u, 'W', 'E', 'B', 'P'};
    AppendChunk(bytes, {'A', 'N', 'M', 'F'}, std::vector<BYTE>(15u, 0u));
    return FinishRiff(std::move(bytes));
}

std::vector<BYTE> MakeOversizedAnmfWebp() {
    std::vector<BYTE> bytes = {'R', 'I', 'F', 'F', 0u, 0u, 0u, 0u, 'W', 'E', 'B', 'P'};
    bytes.insert(bytes.end(), {'A', 'N', 'M', 'F'});
    AppendLittleEndian32(bytes, 0xFFFFFFFFu);
    bytes.insert(bytes.end(), 16u, 0u);
    return FinishRiff(std::move(bytes));
}

bool WriteBytes(const std::filesystem::path& path, const std::vector<BYTE>& bytes) {
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    if (!stream.good()) return false;
    stream.write(reinterpret_cast<const char*>(bytes.data()),
        static_cast<std::streamsize>(bytes.size()));
    return stream.good();
}

std::filesystem::path FixtureRoot() {
    const std::filesystem::path root = std::filesystem::current_path() / L"out" /
        (L"animated_image_decode_test_" + std::to_wstring(GetCurrentProcessId()));
    std::error_code error;
    std::filesystem::create_directories(root, error);
    CHECK(!error);
    return root;
}

fasticc::AnimatedImageDecodeRequest AnimatedRequest() {
    fasticc::AnimatedImageDecodeRequest request;
    request.sourceWidth = 800u;
    request.sourceHeight = 600u;
    request.frameCount = 12u;
    request.maximumBytes = 64u * 1024u * 1024u;
    return request;
}

void TestForegroundUsesFullAnimation() {
    const auto plan = fasticc::PlanAnimatedImageDecode(AnimatedRequest());
    CHECK(plan.disposition == fasticc::AnimatedImageDecodeDisposition::FullAnimation);
    CHECK(plan.status == S_OK);
    CHECK(plan.proxyPlan.playable);
    CHECK(!plan.markDisplayProxy);

    int fullCalls = 0;
    int firstCalls = 0;
    const HRESULT result = fasticc::RunAnimatedImageDecode(
        AnimatedRequest(),
        { [&fullCalls](const fasticc::AnimationProxyPlan& proxy, const std::function<bool()>&) {
              ++fullCalls;
              CHECK(proxy.playable);
              return S_OK;
          },
          [&firstCalls](bool, const std::function<bool()>&) {
              ++firstCalls;
              return E_FAIL;
          } });
    CHECK(result == S_OK);
    CHECK(fullCalls == 1);
    CHECK(firstCalls == 0);
}

void TestBackgroundUsesFirstFrameProxy() {
    auto request = AnimatedRequest();
    request.mode = fasticc::AnimatedImageDecodeMode::BackgroundPrefetch;
    const auto plan = fasticc::PlanAnimatedImageDecode(request);
    CHECK(plan.disposition == fasticc::AnimatedImageDecodeDisposition::FirstFrameProxy);
    CHECK(plan.status == S_OK);
    CHECK(plan.markDisplayProxy);

    bool sawProxy = false;
    const HRESULT result = fasticc::RunAnimatedImageDecode(
        request,
        { {}, [&sawProxy](bool markDisplayProxy, const std::function<bool()>&) {
              sawProxy = markDisplayProxy;
              return S_OK;
          } });
    CHECK(result == S_OK);
    CHECK(sawProxy);
}

void TestCancellationAndFailurePropagation() {
    auto cancelled = AnimatedRequest();
    cancelled.shouldCancel = [] { return true; };
    const auto cancelledPlan = fasticc::PlanAnimatedImageDecode(cancelled);
    CHECK(cancelledPlan.disposition == fasticc::AnimatedImageDecodeDisposition::Cancelled);
    CHECK(cancelledPlan.status == HRESULT_FROM_WIN32(ERROR_CANCELLED));

    bool cancelAfterCallback = false;
    auto request = AnimatedRequest();
    request.shouldCancel = [&cancelAfterCallback] { return cancelAfterCallback; };
    fasticc::AnimatedImageDecodePlan completed;
    const HRESULT cancellation = fasticc::RunAnimatedImageDecode(
        request,
        { [&cancelAfterCallback](const fasticc::AnimationProxyPlan&, const std::function<bool()>&) {
              cancelAfterCallback = true;
              return S_OK;
          }, {} },
        &completed);
    CHECK(cancellation == HRESULT_FROM_WIN32(ERROR_CANCELLED));
    CHECK(completed.disposition == fasticc::AnimatedImageDecodeDisposition::Cancelled);

    const HRESULT decoderFailure = fasticc::RunAnimatedImageDecode(
        AnimatedRequest(), { [](const fasticc::AnimationProxyPlan&, const std::function<bool()>&) {
            return WINCODEC_ERR_BADIMAGE;
        }, {} });
    CHECK(decoderFailure == WINCODEC_ERR_BADIMAGE);
}

void TestStaticAndInvalidInputsDoNotDispatch() {
    auto staticImage = AnimatedRequest();
    staticImage.frameCount = 1u;
    CHECK(fasticc::PlanAnimatedImageDecode(staticImage).disposition ==
        fasticc::AnimatedImageDecodeDisposition::NotAnimated);

    auto invalid = AnimatedRequest();
    invalid.maximumBytes = 0u;
    const auto invalidPlan = fasticc::PlanAnimatedImageDecode(invalid);
    CHECK(invalidPlan.disposition == fasticc::AnimatedImageDecodeDisposition::Rejected);
    CHECK(invalidPlan.status == E_INVALIDARG);
    CHECK(fasticc::RunAnimatedImageDecode(invalid, {}) == E_INVALIDARG);
}

void TestValidDurationsAndOddPadding(const std::filesystem::path& root) {
    const auto path = root / L"valid-odd-padding.webp";
    CHECK(WriteBytes(path, MakeWebpWithDurations({120u, 160u, 200u}, 1u)));
    std::vector<std::uint32_t> delays = {999u};
    const HRESULT hr = fasticc::ReadWebpAnimationDelays(path.wstring(), 3u, delays);
    CHECK(hr == S_OK);
    CHECK(delays == std::vector<std::uint32_t>({120u, 160u, 200u}));

    auto withTrailingData = MakeWebpWithDurations({120u, 160u, 200u}, 1u);
    withTrailingData.insert(withTrailingData.end(), {0xDEu, 0xADu, 0xBEu, 0xEFu});
    const auto trailingPath = root / L"valid-with-trailing-data.webp";
    CHECK(WriteBytes(trailingPath, withTrailingData));
    delays = {998u};
    const HRESULT trailingHr = fasticc::ReadWebpAnimationDelays(
        trailingPath.wstring(), 3u, delays);
    CHECK(trailingHr == S_OK);
    CHECK(delays == std::vector<std::uint32_t>({120u, 160u, 200u}));
}

void TestTruncationAndFrameCountMismatch(const std::filesystem::path& root) {
    const auto valid = MakeWebpWithDurations({120u, 160u, 200u}, 1u);

    auto truncated = valid;
    truncated.pop_back();
    const auto truncatedPath = root / L"truncated.webp";
    CHECK(WriteBytes(truncatedPath, truncated));
    std::vector<std::uint32_t> output = {77u};
    CHECK(fasticc::ReadWebpAnimationDelays(truncatedPath.wstring(), 3u, output) ==
        WINCODEC_ERR_BADIMAGE);
    CHECK(output == std::vector<std::uint32_t>({77u}));

    const auto countPath = root / L"count-mismatch.webp";
    CHECK(WriteBytes(countPath, valid));
    output = {88u};
    CHECK(fasticc::ReadWebpAnimationDelays(countPath.wstring(), 2u, output) ==
        WINCODEC_ERR_BADIMAGE);
    CHECK(output == std::vector<std::uint32_t>({88u}));
    output = {89u};
    CHECK(fasticc::ReadWebpAnimationDelays(countPath.wstring(), 4u, output) ==
        WINCODEC_ERR_BADIMAGE);
    CHECK(output == std::vector<std::uint32_t>({89u}));

    const auto shortPath = root / L"short-anmf.webp";
    CHECK(WriteBytes(shortPath, MakeShortAnmfWebp()));
    output = {90u};
    CHECK(fasticc::ReadWebpAnimationDelays(shortPath.wstring(), 1u, output) ==
        WINCODEC_ERR_BADIMAGE);
    CHECK(output == std::vector<std::uint32_t>({90u}));

    const auto oversizedPath = root / L"oversized-anmf.webp";
    CHECK(WriteBytes(oversizedPath, MakeOversizedAnmfWebp()));
    output = {91u};
    CHECK(fasticc::ReadWebpAnimationDelays(oversizedPath.wstring(), 1u, output) ==
        WINCODEC_ERR_BADIMAGE);
    CHECK(output == std::vector<std::uint32_t>({91u}));
}

void TestCancellationAndInvalidContainer(const std::filesystem::path& root) {
    const auto path = root / L"cancel.webp";
    CHECK(WriteBytes(path, MakeWebpWithDurations({120u, 160u, 200u})));

    std::vector<std::uint32_t> output = {42u};
    const HRESULT beforeOpen = fasticc::ReadWebpAnimationDelays(
        path.wstring(), 3u, output, [] { return true; });
    CHECK(beforeOpen == HRESULT_FROM_WIN32(ERROR_CANCELLED));
    CHECK(output == std::vector<std::uint32_t>({42u}));

    int checks = 0;
    output = {43u};
    const HRESULT duringRead = fasticc::ReadWebpAnimationDelays(
        path.wstring(), 3u, output, [&checks] { return ++checks >= 5; });
    CHECK(duringRead == HRESULT_FROM_WIN32(ERROR_CANCELLED));
    CHECK(output == std::vector<std::uint32_t>({43u}));

    const auto invalidPath = root / L"not-webp.webp";
    CHECK(WriteBytes(invalidPath, {'R', 'I', 'F', 'F', 0u, 0u, 0u, 0u, 'N', 'O', 'P', 'E'}));
    output = {44u};
    CHECK(fasticc::ReadWebpAnimationDelays(invalidPath.wstring(), 1u, output) == S_FALSE);
    CHECK(output == std::vector<std::uint32_t>({44u}));

    output = {45u};
    CHECK(fasticc::ReadWebpAnimationDelays(invalidPath.wstring(), 0u, output) == E_INVALIDARG);
    CHECK(output == std::vector<std::uint32_t>({45u}));
}

}  // namespace

int main() {
    const auto root = FixtureRoot();
    TestForegroundUsesFullAnimation();
    TestBackgroundUsesFirstFrameProxy();
    TestCancellationAndFailurePropagation();
    TestStaticAndInvalidInputsDoNotDispatch();
    TestValidDurationsAndOddPadding(root);
    TestTruncationAndFrameCountMismatch(root);
    TestCancellationAndInvalidContainer(root);
    return g_failures == 0 ? 0 : 1;
}
