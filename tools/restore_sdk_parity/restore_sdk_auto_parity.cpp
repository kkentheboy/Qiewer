#include "../../src/auto_optimize.h"
#include "../../third_party/restore_sdk/include/restore_sdk.h"

#include <opencv2/core.hpp>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#include <windows.h>

namespace {

[[noreturn]] void Fail(const std::string& message) {
    std::cerr << "[FAIL] " << message << '\n';
    std::exit(1);
}

std::filesystem::path EnvPath(const wchar_t* name) {
    const DWORD needed = GetEnvironmentVariableW(name, nullptr, 0);
    if (needed <= 1u) return {};
    std::wstring value(static_cast<std::size_t>(needed), L'\0');
    const DWORD written = GetEnvironmentVariableW(name, value.data(), needed);
    if (written == 0u || written >= needed) return {};
    value.resize(written);
    return std::filesystem::path(value);
}

std::string WideToUtf8(const std::wstring& text) {
    const int size = WideCharToMultiByte(
        CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
        nullptr, 0, nullptr, nullptr);
    if (size <= 0) return {};
    std::string output(static_cast<std::size_t>(size), '\0');
    if (WideCharToMultiByte(
            CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
            output.data(), size, nullptr, nullptr) <= 0) return {};
    return output;
}

struct DirectSdk {
    HMODULE module = nullptr;
    RestoreContext* context = nullptr;
    decltype(&restore_sdk_abi_major) abiMajor = nullptr;
    decltype(&restore_sdk_abi_minor) abiMinor = nullptr;
    decltype(&restore_context_config_init) configInit = nullptr;
    decltype(&restore_process_request_init) requestInit = nullptr;
    decltype(&restore_context_create_result_init) createResultInit = nullptr;
    decltype(&restore_process_result_init) processResultInit = nullptr;
    decltype(&restore_context_create) contextCreate = nullptr;
    decltype(&restore_context_destroy) contextDestroy = nullptr;
    decltype(&restore_context_process) contextProcess = nullptr;

    ~DirectSdk() {
        if (context && contextDestroy) contextDestroy(context);
        if (module) FreeLibrary(module);
    }

    template <typename T>
    void Load(T& target, const char* name) {
        target = reinterpret_cast<T>(GetProcAddress(module, name));
        if (!target) Fail(std::string("missing direct SDK export: ") + name);
    }

    void Open() {
        const auto dll = EnvPath(L"QIEWER_RESTORE_SDK_DLL");
        const auto cascades = EnvPath(L"QIEWER_RESTORE_CASCADE_ROOT");
        if (dll.empty() || cascades.empty()) Fail("Restore SDK environment paths are missing");
        module = LoadLibraryW(dll.c_str());
        if (!module) Fail("direct LoadLibraryW failed");
        Load(abiMajor, "restore_sdk_abi_major");
        Load(abiMinor, "restore_sdk_abi_minor");
        Load(configInit, "restore_context_config_init");
        Load(requestInit, "restore_process_request_init");
        Load(createResultInit, "restore_context_create_result_init");
        Load(processResultInit, "restore_process_result_init");
        Load(contextCreate, "restore_context_create");
        Load(contextDestroy, "restore_context_destroy");
        Load(contextProcess, "restore_context_process");
        if (abiMajor() != 1u || abiMinor() < 1u) Fail("direct SDK ABI mismatch");

        const std::string cascadeUtf8 = WideToUtf8(cascades.wstring());
        RestoreContextConfig config{};
        configInit(&config);
        config.backend = RESTORE_BACKEND_AUTO;
        config.cascade_root_utf8 = cascadeUtf8.c_str();

        RestoreContextCreateResult created{};
        createResultInit(&created);
        if (contextCreate(&config, &created, &context) != RESTORE_STATUS_OK || !context) {
            Fail(std::string("direct SDK context creation failed: ") + created.error_message);
        }
    }

    cv::Mat Process(const cv::Mat& input) {
        cv::Mat output(input.size(), CV_8UC3);
        RestoreProcessRequest request{};
        requestInit(&request);
        request.input.data = input.ptr<std::uint8_t>();
        request.input.stride_bytes = input.step;
        request.input.width = static_cast<std::uint32_t>(input.cols);
        request.input.height = static_cast<std::uint32_t>(input.rows);
        request.input.format = RESTORE_PIXEL_FORMAT_BGR8;
        request.output.data = output.ptr<std::uint8_t>();
        request.output.stride_bytes = output.step;
        request.output.width = static_cast<std::uint32_t>(output.cols);
        request.output.height = static_cast<std::uint32_t>(output.rows);
        request.output.format = RESTORE_PIXEL_FORMAT_BGR8;
        RestoreProcessResult result{};
        processResultInit(&result);
        const RestoreStatus status = contextProcess(context, &request, &result);
        if (status != RESTORE_STATUS_OK) {
            Fail(std::string("direct SDK process failed: ") + result.error_message);
        }
        return output;
    }
};

fasticc::DecodedImage MakeOpaqueFixture(cv::Mat& straightBgr) {
    constexpr int width = 256;
    constexpr int height = 192;
    straightBgr.create(height, width, CV_8UC3);
    fasticc::DecodedImage image;
    image.width = width;
    image.height = height;
    image.sourceWidth = width;
    image.sourceHeight = height;
    image.srgbPixels.resize(static_cast<std::size_t>(width) * height * 4u);
    for (int y = 0; y < height; ++y) {
        cv::Vec3b* row = straightBgr.ptr<cv::Vec3b>(y);
        for (int x = 0; x < width; ++x) {
            const std::uint8_t b = static_cast<std::uint8_t>((x * 3 + y * 5 + 17) & 255);
            const std::uint8_t g = static_cast<std::uint8_t>((x * 7 + y * 2 + 53) & 255);
            const std::uint8_t r = static_cast<std::uint8_t>((x * 2 + y * 9 + 101) & 255);
            row[x] = cv::Vec3b(b, g, r);
            const std::size_t offset =
                (static_cast<std::size_t>(y) * width + static_cast<std::size_t>(x)) * 4u;
            image.srgbPixels[offset + 0u] = b;
            image.srgbPixels[offset + 1u] = g;
            image.srgbPixels[offset + 2u] = r;
            image.srgbPixels[offset + 3u] = 255u;
        }
    }
    image.displayPixels = image.srgbPixels;
    return image;
}

void CheckOpaqueParity() {
    cv::Mat input;
    fasticc::DecodedImage image = MakeOpaqueFixture(input);

    DirectSdk direct;
    direct.Open();
    const cv::Mat reference = direct.Process(input);

    fasticc::AutoOptimizePlan plan;
    if (!fasticc::BuildAutoOptimizePlan(image, plan)) Fail("Qiewer Auto plan failed");
    if (!plan.restoreEngineActive || plan.mode != "restore_sdk_1_1") {
        Fail("Qiewer Auto plan is not formal SDK mode");
    }
    const auto qiewer = fasticc::ApplyAutoOptimizeSplit(image, plan, 1.0f, 1.0f);
    if (!qiewer) Fail("Qiewer Auto 100/100 returned no image");
    if (qiewer->srgbPixels.size() != image.srgbPixels.size()) Fail("Qiewer output size mismatch");

    double maxDiff = 0.0;
    for (int y = 0; y < reference.rows; ++y) {
        const cv::Vec3b* row = reference.ptr<cv::Vec3b>(y);
        for (int x = 0; x < reference.cols; ++x) {
            const std::size_t offset =
                (static_cast<std::size_t>(y) * reference.cols + static_cast<std::size_t>(x)) * 4u;
            for (int channel = 0; channel < 3; ++channel) {
                const int q = qiewer->srgbPixels[offset + static_cast<std::size_t>(channel)];
                const int d = row[x][channel];
                maxDiff = std::max(maxDiff, static_cast<double>(std::abs(q - d)));
            }
            if (qiewer->srgbPixels[offset + 3u] != 255u) Fail("opaque alpha changed");
        }
    }
    if (maxDiff != 0.0) Fail("Qiewer Auto Base differs from direct official Restore SDK");
    std::cout << "[PASS] direct Restore SDK == Qiewer Auto 100/100, max BGR diff 0\n";
}

void CheckAlphaContract() {
    fasticc::DecodedImage image;
    image.width = 32u;
    image.height = 32u;
    image.srgbPixels.resize(32u * 32u * 4u, 0u);
    for (std::size_t i = 0; i < 32u * 32u; ++i) {
        const std::uint8_t alpha = static_cast<std::uint8_t>((i * 29u) & 255u);
        const std::size_t offset = i * 4u;
        image.srgbPixels[offset + 0u] = static_cast<std::uint8_t>((40u * alpha + 127u) / 255u);
        image.srgbPixels[offset + 1u] = static_cast<std::uint8_t>((90u * alpha + 127u) / 255u);
        image.srgbPixels[offset + 2u] = static_cast<std::uint8_t>((160u * alpha + 127u) / 255u);
        image.srgbPixels[offset + 3u] = alpha;
    }
    image.displayPixels = image.srgbPixels;

    fasticc::AutoOptimizePlan plan;
    if (!fasticc::BuildAutoOptimizePlan(image, plan)) Fail("alpha fixture Auto plan failed");
    const auto output = fasticc::ApplyAutoOptimizeSplit(image, plan, 1.0f, 1.0f);
    if (!output) Fail("alpha fixture Auto output missing");
    for (std::size_t offset = 3u; offset < image.srgbPixels.size(); offset += 4u) {
        if (output->srgbPixels[offset] != image.srgbPixels[offset]) {
            Fail("Qiewer alpha ownership changed");
        }
    }
    std::cout << "[PASS] Qiewer alpha bytes preserved exactly\n";
}

} // namespace

int main() {
    CheckOpaqueParity();
    CheckAlphaContract();
    return 0;
}
