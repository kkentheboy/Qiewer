#include "animated_image_decode.h"

#include <array>
#include <cstring>
#include <limits>
#include <new>
#include <utility>

#include <wincodec.h>

namespace fasticc {
namespace {

bool IsCancelled(const std::function<bool()>& shouldCancel) {
    return shouldCancel && shouldCancel();
}

HRESULT CancelledHr() {
    return HRESULT_FROM_WIN32(ERROR_CANCELLED);
}

HRESULT BadWebpHr() {
    return WINCODEC_ERR_BADIMAGE;
}

class ScopedFile final {
public:
    explicit ScopedFile(HANDLE handle) noexcept : handle_(handle) {}
    ~ScopedFile() {
        if (handle_ != INVALID_HANDLE_VALUE) CloseHandle(handle_);
    }
    ScopedFile(const ScopedFile&) = delete;
    ScopedFile& operator=(const ScopedFile&) = delete;
    HANDLE get() const noexcept { return handle_; }

private:
    HANDLE handle_ = INVALID_HANDLE_VALUE;
};

HRESULT ReadExact(
    HANDLE file,
    void* destination,
    DWORD bytes,
    const std::function<bool()>& shouldCancel) {
    auto* output = static_cast<BYTE*>(destination);
    DWORD remaining = bytes;
    while (remaining != 0u) {
        if (IsCancelled(shouldCancel)) return CancelledHr();
        DWORD read = 0u;
        if (!ReadFile(file, output, remaining, &read, nullptr)) {
            return HRESULT_FROM_WIN32(GetLastError());
        }
        if (read == 0u) return BadWebpHr();
        output += read;
        remaining -= read;
    }
    return IsCancelled(shouldCancel) ? CancelledHr() : S_OK;
}

HRESULT SeekAbsolute(
    HANDLE file,
    std::uint64_t offset,
    const std::function<bool()>& shouldCancel) {
    if (IsCancelled(shouldCancel)) return CancelledHr();
    if (offset > static_cast<std::uint64_t>(std::numeric_limits<LONGLONG>::max())) {
        return BadWebpHr();
    }
    LARGE_INTEGER distance{};
    distance.QuadPart = static_cast<LONGLONG>(offset);
    if (!SetFilePointerEx(file, distance, nullptr, FILE_BEGIN)) {
        return HRESULT_FROM_WIN32(GetLastError());
    }
    return IsCancelled(shouldCancel) ? CancelledHr() : S_OK;
}

bool AddWithin(
    std::uint64_t left,
    std::uint64_t right,
    std::uint64_t limit,
    std::uint64_t& result) {
    if (right > limit || left > limit - right) return false;
    result = left + right;
    return true;
}

std::uint32_t ReadLittleEndian32(const BYTE* bytes) {
    return static_cast<std::uint32_t>(bytes[0]) |
        (static_cast<std::uint32_t>(bytes[1]) << 8u) |
        (static_cast<std::uint32_t>(bytes[2]) << 16u) |
        (static_cast<std::uint32_t>(bytes[3]) << 24u);
}

std::uint32_t ReadLittleEndian24(const BYTE* bytes) {
    return static_cast<std::uint32_t>(bytes[0]) |
        (static_cast<std::uint32_t>(bytes[1]) << 8u) |
        (static_cast<std::uint32_t>(bytes[2]) << 16u);
}

}  // namespace

AnimatedImageDecodePlan PlanAnimatedImageDecode(const AnimatedImageDecodeRequest& request) {
    AnimatedImageDecodePlan plan;
    if (IsCancelled(request.shouldCancel)) {
        plan.disposition = AnimatedImageDecodeDisposition::Cancelled;
        plan.status = CancelledHr();
        return plan;
    }
    if (request.frameCount <= 1u) {
        return plan;
    }
    if (request.sourceWidth == 0u || request.sourceHeight == 0u || request.maximumBytes == 0u) {
        plan.disposition = AnimatedImageDecodeDisposition::Rejected;
        plan.status = E_INVALIDARG;
        return plan;
    }
    if (request.mode == AnimatedImageDecodeMode::BackgroundPrefetch) {
        plan.disposition = AnimatedImageDecodeDisposition::FirstFrameProxy;
        plan.markDisplayProxy = true;
        plan.status = S_OK;
        return plan;
    }

    plan.proxyPlan = BuildAnimationProxyPlan(
        request.sourceWidth,
        request.sourceHeight,
        request.frameCount,
        request.maximumBytes,
        request.maximumEdge,
        request.minimumScale);
    if (!plan.proxyPlan.playable) {
        plan.disposition = AnimatedImageDecodeDisposition::Rejected;
        plan.status = S_FALSE;
        return plan;
    }
    plan.disposition = AnimatedImageDecodeDisposition::FullAnimation;
    plan.status = S_OK;
    return plan;
}

HRESULT RunAnimatedImageDecode(
    const AnimatedImageDecodeRequest& request,
    const AnimatedImageDecodeCallbacks& callbacks,
    AnimatedImageDecodePlan* completedPlan) {
    AnimatedImageDecodePlan plan = PlanAnimatedImageDecode(request);
    if (completedPlan) *completedPlan = plan;
    if (plan.disposition == AnimatedImageDecodeDisposition::Cancelled ||
        plan.disposition == AnimatedImageDecodeDisposition::Rejected ||
        plan.disposition == AnimatedImageDecodeDisposition::NotAnimated) {
        return plan.status;
    }

    HRESULT result = E_NOTIMPL;
    if (plan.disposition == AnimatedImageDecodeDisposition::FullAnimation) {
        if (callbacks.decodeFullAnimation) {
            result = callbacks.decodeFullAnimation(plan.proxyPlan, request.shouldCancel);
        }
    } else if (plan.disposition == AnimatedImageDecodeDisposition::FirstFrameProxy) {
        if (callbacks.decodeFirstFrame) {
            result = callbacks.decodeFirstFrame(plan.markDisplayProxy, request.shouldCancel);
        }
    }
    if (IsCancelled(request.shouldCancel)) {
        plan.disposition = AnimatedImageDecodeDisposition::Cancelled;
        plan.status = CancelledHr();
        if (completedPlan) *completedPlan = plan;
        return plan.status;
    }
    plan.status = result;
    if (completedPlan) *completedPlan = plan;
    return result;
}

HRESULT ReadWebpAnimationDelays(
    const std::wstring& path,
    std::uint32_t expectedFrameCount,
    std::vector<std::uint32_t>& delaysMs,
    const std::function<bool()>& shouldCancel) {
    if (path.empty() || expectedFrameCount == 0u) {
        return E_INVALIDARG;
    }
    if (IsCancelled(shouldCancel)) return CancelledHr();

    ScopedFile file(CreateFileW(
        path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (file.get() == INVALID_HANDLE_VALUE) {
        return HRESULT_FROM_WIN32(GetLastError());
    }

    LARGE_INTEGER fileSize{};
    if (!GetFileSizeEx(file.get(), &fileSize)) {
        return HRESULT_FROM_WIN32(GetLastError());
    }
    // A renamed PNG or another non-WebP file is not this parser's format;
    // let the existing content decoder keep ownership of that case.
    if (fileSize.QuadPart < 12) return S_FALSE;
    const std::uint64_t fileBytes = static_cast<std::uint64_t>(fileSize.QuadPart);

    HRESULT hr = SeekAbsolute(file.get(), 0u, shouldCancel);
    if (FAILED(hr)) return hr;
    std::array<BYTE, 12> riffHeader{};
    hr = ReadExact(file.get(), riffHeader.data(), static_cast<DWORD>(riffHeader.size()), shouldCancel);
    if (FAILED(hr)) return hr;
    if (std::memcmp(riffHeader.data(), "RIFF", 4u) != 0 ||
        std::memcmp(riffHeader.data() + 8u, "WEBP", 4u) != 0) {
        return S_FALSE;
    }

    const std::uint64_t riffPayloadBytes = ReadLittleEndian32(riffHeader.data() + 4u);
    std::uint64_t riffEnd = 0u;
    if (riffPayloadBytes < 4u || !AddWithin(8u, riffPayloadBytes, fileBytes, riffEnd) ||
        riffEnd < 12u) {
        return BadWebpHr();
    }

    // A complete ANMF chunk consumes at least an 8-byte chunk header and a
    // 16-byte frame header.  Bound the caller-provided count before reserve;
    // the caller has already applied its normal animation budget policy.
    const std::uint64_t minimumAnmfBytes =
        static_cast<std::uint64_t>(expectedFrameCount) * 24u;
    if (minimumAnmfBytes > riffEnd - 12u) return BadWebpHr();

    std::vector<std::uint32_t> parsedDelays;
    try {
        parsedDelays.reserve(expectedFrameCount);
    } catch (const std::bad_alloc&) {
        return E_OUTOFMEMORY;
    }
    std::uint64_t offset = 12u;
    while (offset < riffEnd) {
        if (IsCancelled(shouldCancel)) return CancelledHr();
        std::uint64_t headerEnd = 0u;
        if (!AddWithin(offset, 8u, riffEnd, headerEnd)) return BadWebpHr();
        hr = SeekAbsolute(file.get(), offset, shouldCancel);
        if (FAILED(hr)) return hr;
        std::array<BYTE, 8> chunkHeader{};
        hr = ReadExact(file.get(), chunkHeader.data(), static_cast<DWORD>(chunkHeader.size()), shouldCancel);
        if (FAILED(hr)) return hr;

        const std::uint64_t chunkBytes = ReadLittleEndian32(chunkHeader.data() + 4u);
        const std::uint64_t dataStart = headerEnd;
        std::uint64_t dataEnd = 0u;
        if (!AddWithin(dataStart, chunkBytes, riffEnd, dataEnd)) return BadWebpHr();
        const std::uint64_t paddingBytes = chunkBytes & 1u;
        std::uint64_t nextOffset = 0u;
        if (!AddWithin(dataEnd, paddingBytes, riffEnd, nextOffset) || nextOffset <= offset) {
            return BadWebpHr();
        }

        if (std::memcmp(chunkHeader.data(), "ANMF", 4u) == 0) {
            if (chunkBytes < 16u || parsedDelays.size() >= expectedFrameCount) {
                return BadWebpHr();
            }
            hr = SeekAbsolute(file.get(), dataStart, shouldCancel);
            if (FAILED(hr)) return hr;
            std::array<BYTE, 16> frameHeader{};
            hr = ReadExact(file.get(), frameHeader.data(), static_cast<DWORD>(frameHeader.size()), shouldCancel);
            if (FAILED(hr)) return hr;
            parsedDelays.push_back(ReadLittleEndian24(frameHeader.data() + 12u));
        }
        offset = nextOffset;
    }

    if (IsCancelled(shouldCancel)) return CancelledHr();
    if (parsedDelays.size() != expectedFrameCount) return BadWebpHr();
    delaysMs = std::move(parsedDelays);
    return S_OK;
}

}  // namespace fasticc
