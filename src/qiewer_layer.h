#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace fasticc {

struct ObjectId {
    std::uint64_t value = 0u;
    explicit operator bool() const noexcept { return value != 0u; }
    friend bool operator==(ObjectId a, ObjectId b) noexcept { return a.value == b.value; }
    friend bool operator!=(ObjectId a, ObjectId b) noexcept { return !(a == b); }
};

struct DocumentTransform {
    double translateX = 0.0;
    double translateY = 0.0;
    double scaleX = 1.0;
    double scaleY = 1.0;
    double rotationDegrees = 0.0;
};

struct DocumentMaskReference {
    std::wstring key;
    bool Empty() const noexcept { return key.empty(); }
};

struct DocumentResourceReference {
    std::wstring uri;
    bool Empty() const noexcept { return uri.empty(); }
};

struct DocumentMetadataEntry {
    std::wstring key;
    std::wstring value;
};

enum class DocumentBlendMode {
    Normal,
    Multiply,
    Screen,
    Overlay,
};

enum class DocumentObjectKind {
    Raster,
    Group,
    Vector,
    Text,
    PlacedImage,
};

// Persistent layer/content node only. Loader/editor/runtime ownership stays outside
// this core type; backend-specific provenance/fallback hints may be carried only
// as inert metadata and never become a second writable authority.
struct QiewerLayer {
    ObjectId id{};
    DocumentObjectKind kind = DocumentObjectKind::Raster;
    std::wstring name;
    bool visible = true;
    DocumentTransform transform{};
    DocumentMaskReference mask{};
    DocumentResourceReference resource{};
    DocumentBlendMode blendMode = DocumentBlendMode::Normal;
    float opacity = 1.0f;
    std::vector<DocumentMetadataEntry> metadata;
    std::vector<QiewerLayer> children;
};

// Source-compatibility name for the PR07 API. It is an alias only, not a second
// content model or ownership path.
using DocumentObject = QiewerLayer;

}  // namespace fasticc
