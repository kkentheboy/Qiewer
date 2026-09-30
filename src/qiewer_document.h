#pragma once

#include "qiewer_layer_tree.h"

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

struct DocumentCanvas {
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
};

struct DocumentSnapshot {
    DocumentId documentId{};
    DocumentCanvas canvas{};
    std::vector<DocumentObject> roots;
    std::vector<DocumentMetadataEntry> metadata;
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
        metadata_.clear();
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

    // Read-only import/adaptation seam for structured formats. The imported tree
    // becomes persistent document content, while selection/Undo/dirty/save/runtime
    // ownership remains outside QiewerDocument. Missing ids are assigned here;
    // explicit nonzero ids are preserved and advance the local allocator.
    void BeginStructured(DocumentId id,
                         std::uint32_t width,
                         std::uint32_t height,
                         std::vector<QiewerLayer> roots,
                         std::vector<DocumentMetadataEntry> metadata = {}) {
        Reset();
        documentId_ = id;
        canvas_.width = width;
        canvas_.height = height;
        metadata_ = std::move(metadata);
        for (QiewerLayer& root : roots) {
            NormalizeObjectIds(root);
            layerTree_.AddRoot(std::move(root));
        }
        contentRevision_ = 1u;
    }

    bool Active() const noexcept {
        return static_cast<bool>(documentId_) && canvas_.width != 0u && canvas_.height != 0u;
    }

    DocumentId Id() const noexcept { return documentId_; }
    const DocumentCanvas& Canvas() const noexcept { return canvas_; }
    const std::vector<DocumentObject>& Roots() const noexcept { return layerTree_.Roots(); }
    const QiewerLayerTree& LayerTree() const noexcept { return layerTree_; }
    const std::vector<DocumentMetadataEntry>& Metadata() const noexcept { return metadata_; }
    std::uint64_t ContentRevision() const noexcept { return contentRevision_; }

    DocumentObject* Find(ObjectId id) noexcept { return layerTree_.Find(id); }
    const DocumentObject* Find(ObjectId id) const noexcept { return layerTree_.Find(id); }

    DocumentSnapshot Snapshot() const {
        DocumentSnapshot snapshot;
        snapshot.documentId = documentId_;
        snapshot.canvas = canvas_;
        snapshot.roots = layerTree_.Roots();
        snapshot.metadata = metadata_;
        snapshot.contentRevision = contentRevision_;
        return snapshot;
    }

private:
    ObjectId AllocateObjectId() noexcept { return ObjectId{nextObjectId_++}; }

    void NormalizeObjectIds(QiewerLayer& layer) noexcept {
        if (!layer.id) {
            layer.id = AllocateObjectId();
        } else {
            nextObjectId_ = std::max(nextObjectId_, layer.id.value + 1u);
        }
        for (QiewerLayer& child : layer.children) NormalizeObjectIds(child);
    }

    DocumentId documentId_{};
    DocumentCanvas canvas_{};
    QiewerLayerTree layerTree_{};
    std::vector<DocumentMetadataEntry> metadata_;
    std::uint64_t nextObjectId_ = 1u;
    std::uint64_t contentRevision_ = 0u;
};

}  // namespace fasticc
