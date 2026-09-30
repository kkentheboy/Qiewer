#pragma once

#include <windows.h>
#include <objidl.h>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <string_view>
#include <vector>

namespace fasticc {

enum class ThumbnailStreamFormat : unsigned char {
    Unknown,
    Psd,
    Psb,
    Ai,
    Pdf,
};

constexpr std::size_t kMaximumThumbnailFormatSniffBytes = 64u * 1024u;

inline bool ThumbnailPrefixContains(
    const std::vector<BYTE>& prefix,
    std::string_view marker) noexcept {
    if (marker.empty() || prefix.size() < marker.size()) return false;
    const auto first = reinterpret_cast<const char*>(prefix.data());
    const std::string_view view(first, prefix.size());
    return view.find(marker) != std::string_view::npos;
}

inline bool ThumbnailPrefixStartsWith(
    const std::vector<BYTE>& prefix,
    std::string_view marker) noexcept {
    return marker.size() <= prefix.size() &&
        std::memcmp(prefix.data(), marker.data(), marker.size()) == 0;
}

inline ThumbnailStreamFormat DetectThumbnailFormatFromPrefix(
    const std::vector<BYTE>& prefix) noexcept {
    if (prefix.size() >= 6u && std::memcmp(prefix.data(), "8BPS", 4u) == 0) {
        if (prefix[4] == 0u && prefix[5] == 1u) return ThumbnailStreamFormat::Psd;
        if (prefix[4] == 0u && prefix[5] == 2u) return ThumbnailStreamFormat::Psb;
        return ThumbnailStreamFormat::Unknown;
    }

    const bool pdf = ThumbnailPrefixStartsWith(prefix, "%PDF-");
    const bool postscript = ThumbnailPrefixStartsWith(prefix, "%!PS-Adobe");
    if (pdf || postscript) {
        const bool illustrator =
            ThumbnailPrefixContains(prefix, "Adobe Illustrator") ||
            ThumbnailPrefixContains(prefix, "%%Creator: Adobe Illustrator") ||
            ThumbnailPrefixContains(prefix, "/AIPrivateData") ||
            ThumbnailPrefixContains(prefix, "http://ns.adobe.com/illustrator/");
        if (illustrator) return ThumbnailStreamFormat::Ai;
        if (pdf) return ThumbnailStreamFormat::Pdf;
    }
    return ThumbnailStreamFormat::Unknown;
}

inline const wchar_t* ThumbnailFormatLabel(ThumbnailStreamFormat format) noexcept {
    switch (format) {
    case ThumbnailStreamFormat::Psd: return L"PSD";
    case ThumbnailStreamFormat::Psb: return L"PSB";
    case ThumbnailStreamFormat::Ai: return L"AI";
    case ThumbnailStreamFormat::Pdf: return L"PDF";
    case ThumbnailStreamFormat::Unknown:
    default: return L"";
    }
}

inline ThumbnailStreamFormat SniffThumbnailStreamFormat(IStream* stream) noexcept {
    if (!stream) return ThumbnailStreamFormat::Unknown;

    LARGE_INTEGER zero{};
    ULARGE_INTEGER original{};
    if (FAILED(stream->Seek(zero, STREAM_SEEK_CUR, &original))) {
        return ThumbnailStreamFormat::Unknown;
    }

    struct PositionRestore final {
        IStream* stream = nullptr;
        ULARGE_INTEGER position{};
        ~PositionRestore() {
            if (!stream) return;
            LARGE_INTEGER absolute{};
            absolute.QuadPart = static_cast<LONGLONG>(position.QuadPart);
            (void)stream->Seek(absolute, STREAM_SEEK_SET, nullptr);
        }
    } restore{stream, original};

    if (FAILED(stream->Seek(zero, STREAM_SEEK_SET, nullptr))) {
        return ThumbnailStreamFormat::Unknown;
    }

    std::vector<BYTE> prefix;
    try {
        prefix.resize(kMaximumThumbnailFormatSniffBytes);
    } catch (...) {
        return ThumbnailStreamFormat::Unknown;
    }

    ULONG bytesRead = 0u;
    const HRESULT readHr = stream->Read(
        prefix.data(), static_cast<ULONG>(prefix.size()), &bytesRead);
    if (FAILED(readHr)) return ThumbnailStreamFormat::Unknown;
    prefix.resize(bytesRead);
    return DetectThumbnailFormatFromPrefix(prefix);
}

}  // namespace fasticc
