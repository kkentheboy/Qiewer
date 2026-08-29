#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace fasticc {

struct DocumentId {
    std::uint64_t value = 0u;
    explicit operator bool() const noexcept { return value != 0u; }
    friend bool operator==(DocumentId a, DocumentId b) noexcept { return a.value == b.value; }
    friend bool operator!=(DocumentId a, DocumentId b) noexcept { return !(a == b); }
};

struct ObjectId {
    std::uint64_t value = 0u;
    explicit operator bool() const noexcept { return value != 0u; }
    friend bool operator==(ObjectId a, ObjectId b) noexcept { return a.value == b.value; }
    friend bool operator!=(ObjectId a, ObjectId b) noexcept { return !(a == b); }
};

struct DocumentCanvas {
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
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

struct DocumentObject {
    ObjectId id{};
    DocumentObjectKind kind = DocumentObjectKind::Raster;
    std::wstring name;
    bool visible = true;
    DocumentTransform transform{};
    DocumentMaskReference mask{};
    DocumentResourceReference resource{};
    DocumentBlendMode blendMode = DocumentBlendMode::Normal;
    float opacity = 1.0f;
    std::vector<DocumentObject> children;
};

struct DocumentSnapshot {
    DocumentId documentId{};
    DocumentCanvas canvas{};
    std::vector<DocumentObject> roots;
    std::uint64_t contentRevision = 0u;
};

// Persistent document content only. Session-only concepts such as selection,
// tools, Undo/Redo cursors, dirty state, busy flags and worker lifetime belong
// to DocumentSession / workspace runtimes, never to QiewerDocument.
class QiewerDocument {
public:
    void Reset() noexcept {
        documentId_ = {};
        canvas_ = {};
        roots_.clear();
        nextObjectId_ = 1u;
        contentRevision_ = 0u;
    }

    void BeginRaster(DocumentId id,
                     std::uint32_t width,
                     std::uint32_t height,
                     DocumentResourceReference resource,
                     std::wstring name = L"Raster") {
        Reset();
        documentId_ = id;
        canvas_.width = width;
        canvas_.height = height;

        DocumentObject root;
        root.id = AllocateObjectId();
        root.kind = DocumentObjectKind::Raster;
        root.name = std::move(name);
        root.resource = std::move(resource);
        roots_.push_back(std::move(root));
        contentRevision_ = 1u;
    }

    bool Active() const noexcept {
        return static_cast<bool>(documentId_) && canvas_.width != 0u && canvas_.height != 0u;
    }

    DocumentId Id() const noexcept { return documentId_; }
    const DocumentCanvas& Canvas() const noexcept { return canvas_; }
    const std::vector<DocumentObject>& Roots() const noexcept { return roots_; }
    std::uint64_t ContentRevision() const noexcept { return contentRevision_; }

    DocumentObject* Find(ObjectId id) noexcept {
        for (DocumentObject& root : roots_) {
            if (DocumentObject* found = FindRecursive(root, id)) return found;
        }
        return nullptr;
    }

    const DocumentObject* Find(ObjectId id) const noexcept {
        for (const DocumentObject& root : roots_) {
            if (const DocumentObject* found = FindRecursive(root, id)) return found;
        }
        return nullptr;
    }

    DocumentSnapshot Snapshot() const {
        DocumentSnapshot snapshot;
        snapshot.documentId = documentId_;
        snapshot.canvas = canvas_;
        snapshot.roots = roots_;
        snapshot.contentRevision = contentRevision_;
        return snapshot;
    }

private:
    ObjectId AllocateObjectId() noexcept { return ObjectId{nextObjectId_++}; }

    static DocumentObject* FindRecursive(DocumentObject& object, ObjectId id) noexcept {
        if (object.id == id) return &object;
        for (DocumentObject& child : object.children) {
            if (DocumentObject* found = FindRecursive(child, id)) return found;
        }
        return nullptr;
    }

    static const DocumentObject* FindRecursive(const DocumentObject& object, ObjectId id) noexcept {
        if (object.id == id) return &object;
        for (const DocumentObject& child : object.children) {
            if (const DocumentObject* found = FindRecursive(child, id)) return found;
        }
        return nullptr;
    }

    DocumentId documentId_{};
    DocumentCanvas canvas_{};
    std::vector<DocumentObject> roots_;
    std::uint64_t nextObjectId_ = 1u;
    std::uint64_t contentRevision_ = 0u;
};

}  // namespace fasticc
