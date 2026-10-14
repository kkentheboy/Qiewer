#include "compression_runtime.h"

namespace fasticc {

void CompressionTransaction::Clear() noexcept {
    busy = false;
    sourcePath.clear();
    temporaryPath.clear();
    finalPath.clear();
    sourceBytes = 0u;
    sourceIdentity = {};
    stagedIdentity = {};
    candidateBytes = 0u;
    jpegQuality = 0;
    pngQuality = 0;
    pngColorCount = 0u;
    outputWidth = 0u;
    outputHeight = 0u;
    custom = false;
}

} // namespace fasticc
