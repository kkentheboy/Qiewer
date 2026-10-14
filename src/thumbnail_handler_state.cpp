#include "thumbnail_handler_state.h"

#include <cwctype>

namespace fasticc {
namespace {

bool IsSameText(const std::wstring& left, const std::wstring& right) {
    if (left.size() != right.size()) return false;
    for (std::size_t index = 0; index < left.size(); ++index) {
        if (std::towlower(left[index]) != std::towlower(right[index])) return false;
    }
    return true;
}

bool IsSameRegistryValue(const ThumbnailRegistryValue& left,
    const ThumbnailRegistryValue& right) {
    return left.present == right.present &&
        (!left.present || (left.type == right.type && left.data == right.data));
}

}  // namespace

bool IsSameThumbnailHandler(const std::wstring& left, const std::wstring& right) {
    return IsSameText(left, right);
}

bool IsValidThumbnailHandler(const std::wstring& value) {
    if (value.size() != 38u || value.front() != L'{' || value.back() != L'}') return false;
    for (std::size_t index = 1u; index + 1u < value.size(); ++index) {
        const bool separator = index == 9u || index == 14u || index == 19u || index == 24u;
        if (separator) {
            if (value[index] != L'-') return false;
        } else if (!std::iswxdigit(value[index])) {
            return false;
        }
    }
    return true;
}

bool EnableThumbnailHandler(ThumbnailHandlerRegistryBackend& backend,
    const std::wstring& extension, const std::wstring& qiewerHandler,
    bool preserveEffectiveThirdParty) {
    std::wstring current;
    const ThumbnailRegistryReadResult currentResult =
        backend.ReadCurrentHandler(extension, current);
    if (currentResult == ThumbnailRegistryReadResult::Error) return false;
    if (currentResult == ThumbnailRegistryReadResult::Present &&
        IsSameThumbnailHandler(current, qiewerHandler)) {
        return true;
    }

    if (preserveEffectiveThirdParty) {
        std::wstring effective;
        const ThumbnailRegistryReadResult effectiveResult =
            backend.ReadEffectiveHandler(extension, effective);
        if (effectiveResult == ThumbnailRegistryReadResult::Error) return false;
        if (effectiveResult == ThumbnailRegistryReadResult::Present &&
            IsValidThumbnailHandler(effective) &&
            !IsSameThumbnailHandler(effective, qiewerHandler)) {
            // The merged HKCR view is authoritative. In particular, a handler
            // inherited from HKLM must not be hidden by a new HKCU override.
            return true;
        }
    }

    ThumbnailRegistryValue previousHandler;
    if (currentResult == ThumbnailRegistryReadResult::Present) {
        const ThumbnailRegistryReadResult rawResult =
            backend.ReadCurrentHandlerValue(extension, previousHandler);
        if (rawResult != ThumbnailRegistryReadResult::Present) return false;
    }
    const ThumbnailRegistryValue capturedPrevious = previousHandler;
    bool hadPrevious = currentResult == ThumbnailRegistryReadResult::Present;
    bool backupCreated = false;
    const ThumbnailRegistryReadResult backupResult =
        backend.ReadBackup(extension, hadPrevious, previousHandler);
    if (backupResult == ThumbnailRegistryReadResult::Error) return false;
    if (backupResult == ThumbnailRegistryReadResult::Missing) {
        hadPrevious = currentResult == ThumbnailRegistryReadResult::Present;
        if (!backend.WriteBackup(extension, hadPrevious, capturedPrevious)) return false;
        backupCreated = true;
    }

    if (backend.WriteCurrentHandler(extension, qiewerHandler)) return true;
    // A failed write must never be reported as success. Remove only the backup
    // created by this call; an older backup belongs to a prior enable operation.
    if (backupCreated) backend.DeleteBackup(extension);
    return false;
}

bool RestoreThumbnailHandler(ThumbnailHandlerRegistryBackend& backend,
    const std::wstring& extension, const std::wstring& qiewerHandler) {
    std::wstring current;
    const ThumbnailRegistryReadResult currentResult =
        backend.ReadCurrentHandler(extension, current);
    if (currentResult == ThumbnailRegistryReadResult::Error) return false;
    if (currentResult != ThumbnailRegistryReadResult::Present ||
        !IsSameThumbnailHandler(current, qiewerHandler)) {
        // A third-party takeover, or a user deletion, is not ours to change.
        return true;
    }

    bool hadPrevious = false;
    ThumbnailRegistryValue previousHandler;
    const ThumbnailRegistryReadResult backupResult =
        backend.ReadBackup(extension, hadPrevious, previousHandler);
    if (backupResult == ThumbnailRegistryReadResult::Error) return false;

    const bool restored = hadPrevious
        ? previousHandler.present && backend.WriteCurrentHandlerValue(extension, previousHandler)
        : backend.DeleteCurrentHandler(extension, qiewerHandler);
    if (!restored) return false;

    ThumbnailRegistryValue verified;
    const ThumbnailRegistryReadResult verifiedResult =
        backend.ReadCurrentHandlerValue(extension, verified);
    const bool verifiedOk = hadPrevious
        ? verifiedResult == ThumbnailRegistryReadResult::Present &&
            IsSameRegistryValue(verified, previousHandler)
        : verifiedResult == ThumbnailRegistryReadResult::Missing;
    if (!verifiedOk) return false;

    // Only remove the backup after the requested state is observable.
    if (backupResult == ThumbnailRegistryReadResult::Present &&
        !backend.DeleteBackup(extension)) return false;
    return true;
}

}  // namespace fasticc
