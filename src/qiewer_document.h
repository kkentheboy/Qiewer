#pragma once

#include "qiewer_layer_tree.h"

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

struct DocumentCanvas {
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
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
        layerTree_.Reset();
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

        QiewerLayer root;
        root.id = AllocateObjectId();
        root.kind = DocumentObjectKind::Raster;
        root.name = std::move(name);
        root.resource = std::move(resource);
        layerTree_.AddRoot(std::move(root));
        contentRevision_ = 1u;
    }

    bool Active() const noexcept {
        return static_cast<bool>(documentId_) && canvas_.width != 0u && canvas_.height != 0u;
    }

    DocumentId Id() const noexcept { return documentId_; }
    const DocumentCanvas& Canvas() const noexcept { return canvas_; }
    const std::vector<DocumentObject>& Roots() const noexcept { return layerTree_.Roots(); }
    const QiewerLayerTree& LayerTree() const noexcept { return layerTree_; }
    std::uint64_t ContentRevision() const noexcept { return contentRevision_; }

    DocumentObject* Find(ObjectId id) noexcept { return layerTree_.Find(id); }
    const DocumentObject* Find(ObjectId id) const noexcept { return layerTree_.Find(id); }

    DocumentSnapshot Snapshot() const {
        DocumentSnapshot snapshot;
        snapshot.documentId = documentId_;
        snapshot.canvas = canvas_;
        snapshot.roots = layerTree_.Roots();
        snapshot.contentRevision = contentRevision_;
        return snapshot;
    }

private:
    ObjectId AllocateObjectId() noexcept { return ObjectId{nextObjectId_++}; }

    DocumentId documentId_{};
    DocumentCanvas canvas_{};
    QiewerLayerTree layerTree_{};
    std::uint64_t nextObjectId_ = 1u;
    std::uint64_t contentRevision_ = 0u;
};

}  // namespace fasticc
