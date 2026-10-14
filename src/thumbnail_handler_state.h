#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace fasticc {

enum class ThumbnailRegistryReadResult {
    Missing,
    Present,
    Error,
};

// A registry value is carried as its original type and byte payload.  The
// handler state machine only needs strings when deciding ownership, while the
// backup path must be able to restore the value exactly (including
// REG_EXPAND_SZ and future non-string values) without expanding or coercing it.
struct ThumbnailRegistryValue final {
    bool present = false;
    std::uint32_t type = 0;
    std::vector<std::uint8_t> data;
};

class ThumbnailHandlerRegistryBackend {
public:
    virtual ~ThumbnailHandlerRegistryBackend() = default;

    virtual ThumbnailRegistryReadResult ReadCurrentHandler(
        const std::wstring& extension, std::wstring& value) = 0;
    virtual ThumbnailRegistryReadResult ReadCurrentHandlerValue(
        const std::wstring& extension, ThumbnailRegistryValue& value) = 0;
    virtual ThumbnailRegistryReadResult ReadEffectiveHandler(
        const std::wstring& extension, std::wstring& value) = 0;
    virtual bool WriteCurrentHandler(
        const std::wstring& extension, const std::wstring& value) = 0;
    virtual bool WriteCurrentHandlerValue(
        const std::wstring& extension, const ThumbnailRegistryValue& value) = 0;
    virtual bool DeleteCurrentHandler(const std::wstring& extension,
        const std::wstring& expectedOwned) = 0;

    virtual ThumbnailRegistryReadResult ReadBackup(
        const std::wstring& extension, bool& hadPrevious,
        ThumbnailRegistryValue& previousHandler) = 0;
    virtual bool WriteBackup(const std::wstring& extension, bool hadPrevious,
        const ThumbnailRegistryValue& previousHandler) = 0;
    virtual bool DeleteBackup(const std::wstring& extension) = 0;
};

bool IsSameThumbnailHandler(const std::wstring& left, const std::wstring& right);
bool IsValidThumbnailHandler(const std::wstring& value);
bool EnableThumbnailHandler(ThumbnailHandlerRegistryBackend& backend,
    const std::wstring& extension, const std::wstring& qiewerHandler,
    bool preserveEffectiveThirdParty = false);
bool RestoreThumbnailHandler(ThumbnailHandlerRegistryBackend& backend,
    const std::wstring& extension, const std::wstring& qiewerHandler);

}  // namespace fasticc
