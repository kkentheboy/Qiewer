#pragma once

#include <string>

namespace fasticc {

enum class SaveSourceKind {
    StaticRaster,
    PsdPreview,
    RawPreview,
    AnimatedImage,
    SequenceFrame
};

enum class SaveFormat {
    PreserveSource,
    Jpeg,
    Png
};

struct SavePolicyInput {
    SaveSourceKind sourceKind = SaveSourceKind::StaticRaster;
    bool overwriteOriginal = false;
    bool sourceFormatWritable = false;
    bool sourceFormatSupportsAlpha = false;
    bool hasMeaningfulAlpha = false;
    bool savePreviewBesideSource = true;
};

struct SavePolicyDecision {
    bool overwriteSource = false;
    bool besideSource = false;
    SaveFormat format = SaveFormat::Jpeg;
    std::wstring suffix;
    bool formatConversion = false;
};

SavePolicyDecision ResolveSavePolicy(const SavePolicyInput& input);
bool CanUseLosslessSourceTransform(
    bool imageMatchesSource,
    bool autoOptimizeEnabled,
    int autoOptimizeStrength);

}  // namespace fasticc
