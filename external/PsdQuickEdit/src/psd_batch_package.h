#pragma once

#include "../../../src/file_identity.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace qiewer::psdbatch {

inline constexpr int kPackageFormatVersion = 1;
inline constexpr wchar_t kWorkbookFileName[] = L"替换清单.xlsx";
inline constexpr wchar_t kImagesFolderName[] = L"图片";

enum class TextRowAction : uint8_t {
    Keep = 0,
    Replace = 1,
    Clear = 2,
    Invalid = 3,
};

enum class ImageRowFit : uint8_t {
    Inherit = 0,
    Cover = 1,
    Contain = 2,
    Invalid = 3,
};

struct BatchSourceIdentity {
    bool valid = false;
    bool hasStableFileId = false;
    bool hasChangeTime = false;
    uint32_t volumeSerial = 0;
    uint64_t fileId = 0;
    uint64_t bytes = 0;
    uint32_t lastWriteLow = 0;
    uint32_t lastWriteHigh = 0;
    int64_t changeTime = 0;
    std::wstring pathHint;
    uint32_t docWidth = 0;
    uint32_t docHeight = 0;
    std::wstring exportSessionToken;
};

struct BatchExportTextRow {
    std::wstring layerKey;
    std::wstring groupPath;
    std::wstring layerName;
    std::wstring currentText;
    std::wstring referenceBox;
    std::wstring currentFontSize;
    std::wstring newText;
    std::wstring action;
};

struct BatchExportImageRow {
    std::wstring layerKey;
    std::wstring groupPath;
    std::wstring layerName;
    std::wstring targetArea;
    std::wstring matchStem;
    std::wstring imageFile;
    std::wstring fit;
};

struct BatchExportTarget {
    std::wstring layerKey;
    std::wstring kind; // L"text" or L"image"
    bool fallbackKey = false;
};

struct BatchExportRequest {
    std::filesystem::path workbookPath;
    BatchSourceIdentity source;
    std::vector<BatchExportTextRow> textRows;
    std::vector<BatchExportImageRow> imageRows;
    std::vector<BatchExportTarget> targets;
};

struct BatchImportTextRow {
    int excelRow = 0;
    std::wstring layerKey;
    std::wstring layerName;
    std::wstring newText;
    std::wstring actionText;
    TextRowAction action = TextRowAction::Keep;
    bool hasError = false;
    std::wstring error;
};

struct BatchImportImageRow {
    int excelRow = 0;
    std::wstring layerKey;
    std::wstring layerName;
    std::wstring matchStem;
    std::wstring imageFile;
    std::wstring fitText;
    ImageRowFit fit = ImageRowFit::Inherit;
    bool hasError = false;
    std::wstring error;
};

struct BatchImportResult {
    bool ok = false;
    std::wstring error;
    int formatVersion = 0;
    BatchSourceIdentity source;
    std::vector<BatchExportTarget> exportedTargets;
    std::vector<BatchImportTextRow> textRows;
    std::vector<BatchImportImageRow> imageRows;
    std::vector<std::wstring> warnings;
};

struct BatchLayerKeyInfo {
    std::wstring key;
    bool fallbackKey = false;
};

BatchLayerKeyInfo MakeBatchLayerKey(
    const std::optional<uint32_t>& photoshopId,
    bool photoshopIdUnique,
    uint64_t stableId,
    const std::wstring& exportSessionToken);

std::wstring MakeExportSessionToken(const BatchSourceIdentity& source);

BatchSourceIdentity MakeBatchSourceIdentity(
    const fasticc::FileIdentityRecord& identity,
    const std::wstring& pathHint,
    uint32_t docWidth,
    uint32_t docHeight,
    const std::wstring& exportSessionToken = {});

enum class SourceMatchStatus : uint8_t {
    ExactMatch = 0,
    LayoutChanged = 1,
    Mismatch = 2,
};

SourceMatchStatus CompareBatchSourceIdentity(
    const BatchSourceIdentity& exported,
    const BatchSourceIdentity& current,
    std::wstring* outMessage = nullptr);

std::wstring SanitizeBatchAssetStem(size_t sequenceOneBased, const std::wstring& layerName);
std::filesystem::path SuggestUniqueBatchPackageDir(
    const std::filesystem::path& parentDir,
    const std::wstring& psdStem);

bool ExportBatchPackageXlsx(const BatchExportRequest& request, std::wstring& outError);
BatchImportResult ImportBatchPackageXlsx(const std::filesystem::path& workbookPath);

// Resolves a user-provided relative path strictly under imagesDir.
// Rejects absolute paths, drive letters, UNC paths, traversal (..), and symlink escapes.
bool ResolveSafePackageAssetPath(
    const std::filesystem::path& imagesDir,
    const std::wstring& relativePath,
    std::filesystem::path& outResolved,
    std::wstring& outError);

// Looks up imagesDir/<matchStem>.<ext> case-insensitively across supportedExts (lowercase with dot, e.g. ".png").
// Returns true with outResolved populated if a unique match exists.
// Returns true with outResolved empty if no match exists.
// Returns false with outError populated if multiple matching files exist or path error occurs.
bool AutoMatchImageInDir(
    const std::filesystem::path& imagesDir,
    const std::wstring& matchStem,
    const std::vector<std::wstring>& supportedExts,
    std::filesystem::path& outResolved,
    std::wstring& outError);

// Computes the fraction of the placed image area that is cropped out of a rectangular target frame.
// Returns value in [0.0, 1.0]. For non-rectangular / complex masks callers should show a manual-check warning.
double EstimateImageCropFraction(
    double sourceWidth,
    double sourceHeight,
    double targetWidth,
    double targetHeight,
    double placedWidth,
    double placedHeight,
    double offsetX,
    double offsetY,
    double rotationDegrees = 0.0) noexcept;

// Finds the largest supported font size in [minFontSize, startFontSize] (step-quantized)
// for which fitsPredicate(size) returns true.
// Returns std::nullopt if no size in the range fits.
std::optional<double> ComputeAutoFitFontSize(
    double startFontSize,
    double minFontSize,
    double step,
    const std::function<bool(double)>& fitsPredicate);

std::wstring FormatBatchDim(double w, double h);
std::wstring FormatBatchFontSize(double pt);
std::wstring TextRowActionLabel(TextRowAction action);
std::wstring ImageRowFitLabel(ImageRowFit fit);

}  // namespace qiewer::psdbatch
