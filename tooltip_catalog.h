#pragma once

namespace fasticc {

enum class TooltipId {
    QuickCompression,
    CustomCompression,
    Invert,
    Chroma,
    Compare,
    AutoOptimize,
    OptimizeMaster,
    OptimizeLuminance,
    OptimizeColor,
    CustomUnitPixels,
    CustomUnitCentimeters,
    CustomMaximumSize,
    CustomNext,
    SettingsJpegQuality,
    SettingsOverwriteOriginal,
    SettingsAutoSave,
    SettingsRecycleAfterConvert,
    SettingsRotateAutoSave,
    SettingsPreferRaster,
    SettingsAssociations,
    SettingsPsdAssociation,
    SettingsAiAssociation,
    SettingsClearCache,
    SettingsDetectEditors,
    SequenceFps,
    SequenceFrame
};

const wchar_t* TooltipText(TooltipId id) noexcept;

} // namespace fasticc
