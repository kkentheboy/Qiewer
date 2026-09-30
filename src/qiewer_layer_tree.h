#pragma once

#include "qiewer_layer.h"

#include <utility>
#include <vector>

namespace fasticc {

// Persistent structural container only. It owns root/child topology and lookup;
// session state, undo, loaders, compositors and UI runtimes are intentionally absent.
class QiewerLayerTree {
public:
    void Reset() noexcept { roots_.clear(); }
    bool Empty() const noexcept { return roots_.empty(); }

    const std::vector<QiewerLayer>& Roots() const noexcept { return roots_; }

    QiewerLayer& AddRoot(QiewerLayer layer) {
        roots_.push_back(std::move(layer));
        return roots_.back();
    }

    QiewerLayer* Find(ObjectId id) noexcept {
        for (QiewerLayer& root : roots_) {
            if (QiewerLayer* found = FindRecursive(root, id)) return found;
        }
        return nullptr;
    }

    const QiewerLayer* Find(ObjectId id) const noexcept {
        for (const QiewerLayer& root : roots_) {
            if (const QiewerLayer* found = FindRecursive(root, id)) return found;
        }
        return nullptr;
    }

private:
    static QiewerLayer* FindRecursive(QiewerLayer& layer, ObjectId id) noexcept {
        if (layer.id == id) return &layer;
        for (QiewerLayer& child : layer.children) {
            if (QiewerLayer* found = FindRecursive(child, id)) return found;
        }
        return nullptr;
    }

    static const QiewerLayer* FindRecursive(const QiewerLayer& layer, ObjectId id) noexcept {
        if (layer.id == id) return &layer;
        for (const QiewerLayer& child : layer.children) {
            if (const QiewerLayer* found = FindRecursive(child, id)) return found;
        }
        return nullptr;
    }

    std::vector<QiewerLayer> roots_;
};

}  // namespace fasticc
