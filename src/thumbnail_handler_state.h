#pragma once

#include <string>

namespace fasticc {

enum class ThumbnailRegistryReadResult {
    Missing,
    Present,
    Error,
};

class ThumbnailHandlerRegistryBackend {
public:
    virtual ~ThumbnailHandlerRegistryBackend() = default;

    virtual ThumbnailRegistryReadResult ReadCurrentHandler(
        const std::wstring& extension, std::wstring& value) = 0;
    virtual ThumbnailRegistryReadResult ReadEffectiveHandler(
        const std::wstring& extension, std::wstring& value) = 0;
    virtual bool WriteCurrentHandler(
        const std::wstring& extension, const std::wstring& value) = 0;
    virtual bool DeleteCurrentHandler(const std::wstring& extension) = 0;

    virtual ThumbnailRegistryReadResult ReadBackup(
        const std::wstring& extension, bool& hadPrevious, std::wstring& previousHandler) = 0;
    virtual bool WriteBackup(const std::wstring& extension, bool hadPrevious,
        const std::wstring& previousHandler) = 0;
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
