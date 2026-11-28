#pragma once

namespace fasticc {

enum class TooltipId {
    QuickCompression,
    Invert,
    Chroma,
    Compare,
    AutoOptimize,
    SettingsJpegQuality,
    SettingsOverwriteOriginal,
    SettingsSaveOpaqueAsJpeg,
    SettingsEditDefaultSaveFormat,
    SettingsAutoSave,
    SettingsRecycleAfterConvert,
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
