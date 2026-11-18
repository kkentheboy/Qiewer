#pragma once

#include "image_surface.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <cstdint>
using BYTE = std::uint8_t;
using UINT = std::uint32_t;
#endif

#include <cstdint>
#include <vector>

namespace fasticc {

// Legacy production payload for the current viewer decode/cache/display path.
// PR03 intentionally keeps this authority intact; new consumers bridge through
// decoded_image_surface_adapter.h. Display preparation reuses the shared color
// descriptor so identity sRGB display does not require a second pixel copy.
struct DecodedImage {
    UINT width = 0;
    UINT height = 0;
    // Original/source dimensions before a bounded browsing proxy was generated.
    // Zero means unknown. Full-resolution images keep these equal to width/height.
    UINT sourceWidth = 0;
    UINT sourceHeight = 0;
    // True when this pixel buffer is known to span the full, oriented source
    // image. A reduced preview may have integer-rounded dimensions whose ratio
    // differs slightly from the source; ordinary JPEG browsing can still use
    // the verified source geometry for Fit and view-coordinate mapping.
    bool sourceGeometryVerified = false;
    // The edge actually decoded into this object. Zero means that the object
    // is a full-resolution result; a non-zero value is the bounded decoded
    // level used by the viewer. This is intentionally separate from the
    // immutable source dimensions above.
    UINT maximumDecodedEdge = 0;
    // Final dimensions after replaying an edit recipe. For an ordinary image
    // these remain zero and the source dimensions are authoritative.
    UINT outputWidth = 0;
    UINT outputHeight = 0;
    bool editPreview = false;
    std::uint64_t recipeRevision = 0;
    std::vector<BYTE> srgbPixels;
    std::vector<BYTE> displayPixels;
    ColorDescriptor displayColor{};
    std::vector<std::vector<BYTE>> animationSrgbFrames;
    std::vector<std::vector<BYTE>> animationDisplayFrames;
    std::vector<UINT> animationDelaysMs;
    bool usedEmbeddedIcc = false;
    bool ignoredBrokenIcc = false;
    // Source color-model provenance used only for decode-cost/admission policy.
    // Pixels stored in this object remain Qiewer sRGB/display-prepared pixels.
    bool sourceCmyk = false;
    bool fromRawPreview = false;
    bool fromPsdPreview = false;
    bool psdEmbeddedResource = false;
    bool sequenceProxy = false;
    bool displayProxy = false;
    bool progressiveDraft = false;
    // A complete, source-identified browse first frame whose sampling/output
    // budget is below the requested quality. Foreground work is terminal here;
    // the existing upgrade lane supplies settled Fit/Native quality.
    bool firstFrameOnly = false;
    // True when the source container has multiple embedded frames even if a
    // speculative/thumbnail decode intentionally retained only frame 0.
    bool animationSource = false;

    bool IsAnimated() const noexcept {
        return animationSrgbFrames.size() > 1 &&
            animationSrgbFrames.size() == animationDelaysMs.size();
    }
};

}  // namespace fasticc
