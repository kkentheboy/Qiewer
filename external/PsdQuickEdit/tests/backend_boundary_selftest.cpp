#include "psd_backend.h"
#include "psd_document_adapter.h"

#include <cassert>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

void Append16(std::vector<std::uint8_t>& bytes, std::uint16_t value) {
    bytes.push_back(static_cast<std::uint8_t>((value >> 8u) & 0xffu));
    bytes.push_back(static_cast<std::uint8_t>(value & 0xffu));
}

void Append32(std::vector<std::uint8_t>& bytes, std::uint32_t value) {
    bytes.push_back(static_cast<std::uint8_t>((value >> 24u) & 0xffu));
    bytes.push_back(static_cast<std::uint8_t>((value >> 16u) & 0xffu));
    bytes.push_back(static_cast<std::uint8_t>((value >> 8u) & 0xffu));
    bytes.push_back(static_cast<std::uint8_t>(value & 0xffu));
}

std::filesystem::path WriteTinyPsd() {
    std::vector<std::uint8_t> bytes;
    bytes.insert(bytes.end(), {'8', 'B', 'P', 'S'});
    Append16(bytes, 1u);
    bytes.insert(bytes.end(), 6u, 0u);
    Append16(bytes, 3u);
    Append32(bytes, 1u);
    Append32(bytes, 1u);
    Append16(bytes, 8u);
    Append16(bytes, 3u);
    Append32(bytes, 0u);  // color mode data
    Append32(bytes, 0u);  // image resources
    Append32(bytes, 0u);  // layer/mask information
    Append16(bytes, 0u);  // raw merged image compression
    bytes.push_back(10u);
    bytes.push_back(20u);
    bytes.push_back(30u);

    const auto path = std::filesystem::temp_directory_path() / "qiewer_psd_backend_boundary.psd";
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    stream.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    stream.close();
    return path;
}

bool HasMetadata(const std::vector<fasticc::DocumentMetadataEntry>& metadata,
                 const std::wstring& key,
                 const std::wstring& value) {
    for (const auto& entry : metadata) {
        if (entry.key == key && entry.value == value) return true;
    }
    return false;
}

}  // namespace

int main() {
    qiewer::psdbackend::CurrentBackend backend;
    const auto capabilities = backend.GetCapabilities();
    assert(std::string(backend.Name()) == "CurrentBackend");
    assert(capabilities.psd && capabilities.psb && capabilities.layerTree);
    assert(capabilities.pixelMaskReference && capabilities.vectorMaskReference);
    assert(capabilities.textPlaceholder && capabilities.smartObjectReference);
    assert(capabilities.lazyLayerPixels && capabilities.currentRoundTripSave);

    const auto tinyPath = WriteTinyPsd();
    const auto current = backend.OpenStructure(tinyPath);
    assert(current.fileVersion == 1u);
    assert(current.depth == 8u);
    assert(current.colorMode == 3u);
    assert(current.width == 1u && current.height == 1u);
    assert(!current.negativeLayerCount);
    assert(current.supportsCompositeRefresh);
    assert(current.layers.empty());
    const auto missing = current.LayerOperationCapability(0, psdtext::LayerOperation::Rename);
    assert(!missing.canCommitEdit && !missing.commitReason.empty());
    const auto missingFont = current.TextSaveCapability(0, false, "MissingFontPS");
    assert(!missingFont.canSavePSD && missingFont.saveReason.find("MissingFontPS") != std::string::npos);
    std::filesystem::remove(tinyPath);

    qiewer::psdbackend::DocumentSnapshot snapshot;
    snapshot.sourcePath = L"synthetic.psd";
    snapshot.fileVersion = 1u;
    snapshot.depth = 16u;
    snapshot.colorMode = 3u;
    snapshot.width = 640u;
    snapshot.height = 480u;
    snapshot.capabilities = capabilities;

    qiewer::psdbackend::LayerRecord groupEnd;
    groupEnd.stackIndex = 0u;
    groupEnd.section = qiewer::psdbackend::LayerSection::GroupEnd;
    snapshot.layers.push_back(groupEnd);

    qiewer::psdbackend::LayerRecord child;
    child.nameUtf8 = "Child raster";
    child.stackIndex = 1u;
    child.parentIndex = 2u;
    child.stableId = 42u;
    child.kind = qiewer::psdbackend::LayerKind::Raster;
    child.visible = false;
    child.pixelMask = true;
    child.blendMode = "mul ";
    child.opacity = 0.5f;
    child.protectionFlags = 4u;
    child.bounds = {10, 20, 110, 220, true};
    psdtext::LayerMaskInfo childMask;
    childMask.bounds = {10, 20, 110, 220};
    childMask.relative_to_layer = true;
    childMask.default_value = 0;
    child.metadata.user_mask = childMask;
    snapshot.layers.push_back(child);

    qiewer::psdbackend::LayerRecord group;
    group.nameUtf8 = "Group";
    group.stackIndex = 2u;
    group.kind = qiewer::psdbackend::LayerKind::Group;
    group.section = qiewer::psdbackend::LayerSection::GroupOpen;
    group.blendMode = "pass";
    snapshot.layers.push_back(group);

    qiewer::psdbackend::LayerRecord text;
    text.nameUtf8 = "Title";
    text.stackIndex = 3u;
    text.kind = qiewer::psdbackend::LayerKind::Text;
    text.vectorMask = true;
    psdtext::VectorMaskInfo textVectorMask;
    textVectorMask.valid = true;
    textVectorMask.linked_to_layer = false;
    text.metadata.vector_mask = textVectorMask;
    text.fallbackMetadata.push_back({"psd.text.warped", "1"});
    snapshot.layers.push_back(text);

    const auto document = qiewer::psdbackend::ToQiewerDocument(snapshot, fasticc::DocumentId{77u});
    assert(document.Active());
    assert(document.Id() == fasticc::DocumentId{77u});
    assert(document.Canvas().width == 640u && document.Canvas().height == 480u);
    assert(document.Roots().size() == 2u);
    assert(document.Roots()[0].kind == fasticc::DocumentObjectKind::Text);
    assert(document.Roots()[0].name == L"Title");
    assert(document.Roots()[0].mask.key == L"psd-current://mask/3");
    assert(HasMetadata(document.Roots()[0].metadata, L"psd.vector_mask.linked", L"0"));
    assert(document.Roots()[1].kind == fasticc::DocumentObjectKind::Group);
    assert(HasMetadata(document.Roots()[1].metadata, L"psd.group.pass_through", L"1"));
    assert(document.Roots()[1].children.size() == 1u);
    const auto& mappedChild = document.Roots()[1].children[0];
    assert(mappedChild.id == fasticc::ObjectId{42u});
    assert(!mappedChild.visible);
    assert(mappedChild.blendMode == fasticc::DocumentBlendMode::Multiply);
    assert(mappedChild.mask.key == L"psd-current://mask/1");
    assert(HasMetadata(mappedChild.metadata, L"psd.pixel_mask.relative", L"1"));
    assert(HasMetadata(mappedChild.metadata, L"psd.pixel_mask.default", L"0"));
    assert(mappedChild.resource.uri == L"psd-current://layer/1");
    assert(HasMetadata(mappedChild.metadata, L"psd.protection_flags", L"4"));
    assert(document.Find(fasticc::ObjectId{42u}) != nullptr);
    assert(HasMetadata(document.Metadata(), L"source.backend", L"CurrentBackend"));
    assert(HasMetadata(document.Metadata(), L"psd.depth", L"16"));
    assert(HasMetadata(document.Metadata(), L"psd.save_authority", L"existing-current-path"));

    return 0;
}
