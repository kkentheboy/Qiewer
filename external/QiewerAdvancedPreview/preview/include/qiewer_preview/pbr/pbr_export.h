#pragma once

#include <qiewer_preview/pbr/pbr_generator.h>

#include <cstdint>
#include <string>
#include <vector>

namespace qiewer::preview::pbr {

enum class ExportFormat : std::uint8_t {
    Png,
    Jpeg,
    Tga,
};

struct ExportOptions {
    std::string projectName = "PBR_Texture";
    ExportFormat format = ExportFormat::Png;
    int jpegQuality = 90;
    Map include = AllMaps();
    // Source tool omits Metallic from the ZIP when map generation is disabled.
    bool includeUniformMetallic = false;
};

struct EncodedFile {
    std::string filename;
    std::vector<std::uint8_t> bytes;
};

// Encodes one generated map. PNG/JPEG use Windows WIC on Qiewer builds; TGA is
// implemented internally and has no OS dependency.
bool EncodeSingle(
    Map map,
    const Result& result,
    ExportFormat format,
    int jpegQuality,
    EncodedFile& out,
    std::string* error = nullptr);

// Creates individually encoded map files using the source tool's naming scheme.
bool EncodeMapSet(
    const Result& result,
    const ExportOptions& options,
    std::vector<EncodedFile>& out,
    std::string* error = nullptr);

// Builds a valid ZIP32 archive using STORE entries. No miniz/zlib dependency.
bool BuildZipBundle(
    const std::vector<EncodedFile>& files,
    const std::string& folderName,
    std::vector<std::uint8_t>& zipBytes,
    std::string* error = nullptr);

} // namespace qiewer::preview::pbr
