#include "compression_runtime.h"
#include "file_identity.h"

namespace fasticc {

void CompressionTransaction::Clear() noexcept {
    busy = false;
    sourcePath.clear();
    temporaryPath.clear();
    finalPath.clear();
    sourceBytes = 0u;
    sourceIdentity = {};
    candidateBytes = 0u;
    jpegQuality = 0;
    pngQuality = 0;
    pngColorCount = 0u;
    outputWidth = 0u;
    outputHeight = 0u;
    custom = false;
}

namespace {

CompressionSourceIdentity ToCompressionIdentity(const FileIdentityRecord& source) noexcept {
    CompressionSourceIdentity identity;
    identity.basic.fileSize = source.fileSize;
    identity.basic.lastWrite = source.lastWrite;
    identity.basic.valid = source.valid;
    identity.volumeSerialNumber = source.volumeSerialNumber;
    identity.fileIndex = source.fileIndex;
    identity.changeTime = source.changeTime;
    identity.hasStableFileId = source.hasStableFileId;
    identity.hasChangeTime = source.hasChangeTime;
    return identity;
}

bool SameBasicIdentity(
    const CompressionBasicIdentity& left,
    const CompressionBasicIdentity& right) noexcept {
    return left.valid && right.valid && left.fileSize == right.fileSize &&
        CompareFileTime(&left.lastWrite, &right.lastWrite) == 0;
}

} // namespace

CompressionSourceIdentity QueryCompressionSourceIdentity(const std::wstring& path) noexcept {
    return ToCompressionIdentity(QueryFileIdentity(path));
}

bool SameCompressionSourceIdentity(
    const CompressionSourceIdentity& left,
    const CompressionSourceIdentity& right) noexcept {
    if (!SameBasicIdentity(left.basic, right.basic)) return false;
    if (left.hasStableFileId && right.hasStableFileId &&
        (left.volumeSerialNumber != right.volumeSerialNumber ||
         left.fileIndex != right.fileIndex)) {
        return false;
    }
    if (left.hasChangeTime && right.hasChangeTime && left.changeTime != right.changeTime) {
        return false;
    }
    return true;
}

} // namespace fasticc
