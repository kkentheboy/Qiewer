#include "save_policy.h"

namespace fasticc {

bool CanUseLosslessSourceTransform(
    bool imageMatchesSource,
    bool autoOptimizeEnabled,
    int autoOptimizeStrength) {
    return imageMatchesSource && (!autoOptimizeEnabled || autoOptimizeStrength <= 0);
}

SavePolicyDecision ResolveSavePolicy(const SavePolicyInput& input) {
    SavePolicyDecision decision;

    if (input.sourceKind == SaveSourceKind::StaticRaster &&
        input.overwriteOriginal && input.sourceFormatWritable &&
        (!input.hasMeaningfulAlpha || input.sourceFormatSupportsAlpha)) {
        decision.overwriteSource = true;
        decision.besideSource = true;
        decision.format = SaveFormat::PreserveSource;
        return decision;
    }

    switch (input.sourceKind) {
        case SaveSourceKind::RawPreview:
        case SaveSourceKind::PsdPreview:
            decision.besideSource = input.overwriteOriginal || input.savePreviewBesideSource;
            // RAW/PSD sources are never replaced, but a keyed preview with alpha
            // still has to use an alpha-capable output container.
            decision.format = input.hasMeaningfulAlpha ? SaveFormat::Png : SaveFormat::Jpeg;
            decision.suffix = L"_preview";
            break;
        case SaveSourceKind::AnimatedImage:
        case SaveSourceKind::SequenceFrame:
            decision.besideSource = input.overwriteOriginal || input.savePreviewBesideSource;
            decision.format = input.hasMeaningfulAlpha ? SaveFormat::Png : SaveFormat::Jpeg;
            decision.suffix = L"_frame";
            break;
        case SaveSourceKind::StaticRaster:
        default:
            decision.besideSource = true;
            if (input.hasMeaningfulAlpha && !input.sourceFormatSupportsAlpha) {
                // Transparency cannot be represented by formats such as JPEG.
                // Save a same-stem PNG so the caller can optionally replace the
                // source file transactionally after the PNG has been verified.
                decision.format = SaveFormat::Png;
                decision.suffix.clear();
                decision.formatConversion = true;
            } else {
                decision.format = input.hasMeaningfulAlpha ? SaveFormat::Png : SaveFormat::Jpeg;
                decision.suffix = L"_edited";
            }
            break;
    }
    return decision;
}

}  // namespace fasticc
