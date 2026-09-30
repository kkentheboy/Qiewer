#include "ai_retained_scene.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_set>
#include <utility>

namespace qiewer::aiedit::detail {
namespace {

constexpr std::uint32_t kBvhLeafSize = 8u;
constexpr std::uint32_t kInvalidNode = std::numeric_limits<std::uint32_t>::max();

bool ContainsPoint(const AiRectF& bounds, float x, float y) noexcept {
    return bounds.Valid() && x >= bounds.left && x <= bounds.right &&
        y >= bounds.bottom && y <= bounds.top;
}

} // namespace

std::shared_ptr<AiRetainedScene> AiRetainedScene::Build(
    const AiNeutralDocument& neutral, const AiDocumentSnapshot& snapshot) {
    auto scene = std::shared_ptr<AiRetainedScene>(new AiRetainedScene());
    scene->pages_.reserve(snapshot.pages.size());

    std::unordered_map<std::uint32_t, std::unordered_map<std::uint64_t, bool>> fallbackByPage;
    for (const auto& page : neutral.pages) {
        auto& fallback = fallbackByPage[page.pageIndex];
        CollectNeutralFallbacks(page.roots, fallback);
    }

    for (const auto& snapshotPage : snapshot.pages) {
        Page page;
        page.pageIndex = snapshotPage.pageIndex;
        page.entries.reserve(snapshotPage.elements.size());
        page.byId.reserve(snapshotPage.elements.size());

        const auto fallbackPageIt = fallbackByPage.find(snapshotPage.pageIndex);
        for (const auto& element : snapshotPage.elements) {
            Entry entry;
            entry.id = element.id;
            entry.parentId = element.parentId;
            entry.paintOrder = element.paintOrder;
            entry.depth = element.depth;
            entry.bounds = element.bounds;
            entry.visible = element.visible;
            entry.hasChildren = element.hasChildren;
            entry.adjusted = !element.adjustment.IsIdentity();

            bool neutralKnown = false;
            bool neutralFallback = false;
            if (fallbackPageIt != fallbackByPage.end()) {
                const auto it = fallbackPageIt->second.find(element.id);
                if (it != fallbackPageIt->second.end()) {
                    neutralKnown = true;
                    neutralFallback = it->second;
                }
            }
            // A backend object that was not represented by PR09's neutral tree is
            // never culled. Keeping it conservative preserves PDFium fidelity.
            entry.conservativeFallback = !neutralKnown || neutralFallback || !entry.bounds.Valid();
            if (entry.adjusted) ++page.adjustedCount;
            if (!entry.hasChildren || entry.conservativeFallback) ++page.renderableObjectCount;
            page.byId.emplace(entry.id, page.entries.size());
            page.entries.push_back(std::move(entry));
        }

        RebuildSpatialIndex(page);
        scene->pages_.push_back(std::move(page));
    }
    return scene;
}

bool AiRetainedScene::HasPage(std::uint32_t pageIndex) const noexcept {
    return FindPage(pageIndex) != nullptr;
}

std::size_t AiRetainedScene::RenderableObjectCount(std::uint32_t pageIndex) const noexcept {
    const auto* page = FindPage(pageIndex);
    return page ? page->renderableObjectCount : 0u;
}

bool AiRetainedScene::PageHasAdjustments(std::uint32_t pageIndex) const noexcept {
    const auto* page = FindPage(pageIndex);
    return page && page->adjustedCount != 0u;
}

std::vector<std::uint64_t> AiRetainedScene::QueryVisible(
    std::uint32_t pageIndex, const AiRectF& pageBounds) const {
    std::vector<std::uint64_t> ids;
    const auto* page = FindPage(pageIndex);
    if (!page || !pageBounds.Valid()) return ids;

    std::vector<std::size_t> candidates;
    candidates.reserve(page->alwaysEntries.size() + 32u);
    candidates.insert(candidates.end(), page->alwaysEntries.begin(), page->alwaysEntries.end());
    if (!page->bvh.empty()) QueryBvh(*page, 0u, pageBounds, candidates);

    std::unordered_set<std::uint64_t> seen;
    seen.reserve(candidates.size());
    for (const auto index : candidates) {
        if (index >= page->entries.size()) continue;
        const auto& entry = page->entries[index];
        if (!EffectivelyVisible(*page, entry)) continue;
        if (!entry.conservativeFallback && !Intersects(entry.bounds, pageBounds)) continue;
        // Normal groups are structural. Rendering a visible leaf plus its
        // ancestors is enough; conservative fallback groups are retained whole.
        if (entry.hasChildren && !entry.conservativeFallback) continue;
        if (seen.insert(entry.id).second) ids.push_back(entry.id);
    }

    std::sort(ids.begin(), ids.end(), [page](std::uint64_t a, std::uint64_t b) {
        const auto ia = page->byId.find(a);
        const auto ib = page->byId.find(b);
        if (ia == page->byId.end() || ib == page->byId.end()) return a < b;
        return page->entries[ia->second].paintOrder < page->entries[ib->second].paintOrder;
    });
    return ids;
}

std::uint64_t AiRetainedScene::HitTest(std::uint32_t pageIndex, float pageX, float pageY) const {
    const auto* page = FindPage(pageIndex);
    if (!page) return 0;
    const AiRectF pointBounds{pageX, pageY, std::nextafter(pageX, std::numeric_limits<float>::infinity()),
        std::nextafter(pageY, std::numeric_limits<float>::infinity())};
    std::vector<std::size_t> candidates;
    if (!page->bvh.empty()) QueryBvh(*page, 0u, pointBounds, candidates);
    for (const auto index : page->alwaysEntries) {
        if (index < page->entries.size() && page->entries[index].bounds.Valid())
            candidates.push_back(index);
    }

    const Entry* best = nullptr;
    for (const auto index : candidates) {
        if (index >= page->entries.size()) continue;
        const auto& entry = page->entries[index];
        if (!EffectivelyVisible(*page, entry) || !ContainsPoint(entry.bounds, pageX, pageY)) continue;
        if (!best || entry.depth > best->depth ||
            (entry.depth == best->depth && entry.paintOrder > best->paintOrder)) best = &entry;
    }
    return best ? best->id : 0u;
}

void AiRetainedScene::SetVisibility(std::uint32_t pageIndex, std::uint64_t id, bool visible) {
    auto* page = FindPage(pageIndex);
    if (!page) return;
    const auto it = page->byId.find(id);
    if (it == page->byId.end()) return;
    auto& entry = page->entries[it->second];
    AddDirty(*page, entry.bounds);
    entry.visible = visible;
}

void AiRetainedScene::SetAdjustment(std::uint32_t pageIndex, std::uint64_t id, bool adjusted) {
    auto* page = FindPage(pageIndex);
    if (!page) return;
    const auto it = page->byId.find(id);
    if (it == page->byId.end()) return;
    auto& entry = page->entries[it->second];
    AddDirty(*page, entry.bounds);
    if (entry.adjusted == adjusted) return;
    if (adjusted) ++page->adjustedCount;
    else if (page->adjustedCount != 0u) --page->adjustedCount;
    entry.adjusted = adjusted;
}

void AiRetainedScene::MarkObjectDirty(std::uint32_t pageIndex, std::uint64_t id) {
    auto* page = FindPage(pageIndex);
    if (!page) return;
    const auto it = page->byId.find(id);
    if (it == page->byId.end()) { page->dirtyFullPage = true; return; }
    AddDirty(*page, page->entries[it->second].bounds);
}

void AiRetainedScene::MarkObjectsDirty(
    std::uint32_t pageIndex, const std::vector<std::uint64_t>& ids) {
    for (const auto id : ids) MarkObjectDirty(pageIndex, id);
}

void AiRetainedScene::SyncPage(const AiPageSnapshot& snapshotPage) {
    auto* page = FindPage(snapshotPage.pageIndex);
    if (!page) return;
    bool rebuild = false;
    for (const auto& element : snapshotPage.elements) {
        const auto it = page->byId.find(element.id);
        if (it == page->byId.end()) { page->dirtyFullPage = true; continue; }
        auto& entry = page->entries[it->second];
        const bool boundsChanged = entry.bounds.left != element.bounds.left ||
            entry.bounds.bottom != element.bounds.bottom || entry.bounds.right != element.bounds.right ||
            entry.bounds.top != element.bounds.top;
        if (boundsChanged) {
            AddDirty(*page, entry.bounds);
            AddDirty(*page, element.bounds);
            entry.bounds = element.bounds;
            rebuild = true;
        }
        entry.visible = element.visible;
        const bool adjusted = !element.adjustment.IsIdentity();
        if (adjusted != entry.adjusted) {
            if (adjusted) ++page->adjustedCount;
            else if (page->adjustedCount != 0u) --page->adjustedCount;
            entry.adjusted = adjusted;
        }
    }
    if (rebuild) RebuildSpatialIndex(*page);
}

bool AiRetainedScene::DirtyBounds(
    std::uint32_t pageIndex, AiRectF& bounds, bool& fullPage) const noexcept {
    bounds = {};
    fullPage = false;
    const auto* page = FindPage(pageIndex);
    if (!page) return false;
    bounds = page->dirtyBounds;
    fullPage = page->dirtyFullPage;
    return fullPage || bounds.Valid();
}

void AiRetainedScene::ClearDirty(std::uint32_t pageIndex) noexcept {
    auto* page = FindPage(pageIndex);
    if (!page) return;
    page->dirtyBounds = {};
    page->dirtyFullPage = false;
}

bool AiRetainedScene::Intersects(const AiRectF& a, const AiRectF& b) noexcept {
    return a.Valid() && b.Valid() && a.left <= b.right && a.right >= b.left &&
        a.bottom <= b.top && a.top >= b.bottom;
}

AiRectF AiRetainedScene::Union(const AiRectF& a, const AiRectF& b) noexcept {
    if (!a.Valid()) return b;
    if (!b.Valid()) return a;
    return AiRectF{std::min(a.left, b.left), std::min(a.bottom, b.bottom),
        std::max(a.right, b.right), std::max(a.top, b.top)};
}

float AiRetainedScene::CenterX(const AiRectF& bounds) noexcept {
    return (bounds.left + bounds.right) * 0.5f;
}

float AiRetainedScene::CenterY(const AiRectF& bounds) noexcept {
    return (bounds.bottom + bounds.top) * 0.5f;
}

bool AiRetainedScene::EffectivelyVisible(const Page& page, const Entry& entry) noexcept {
    if (!entry.visible) return false;
    std::uint64_t parentId = entry.parentId;
    std::size_t guard = 0;
    while (parentId && guard++ <= page.entries.size()) {
        const auto it = page.byId.find(parentId);
        if (it == page.byId.end()) break;
        const auto& parent = page.entries[it->second];
        if (!parent.visible) return false;
        parentId = parent.parentId;
    }
    return guard <= page.entries.size();
}

void AiRetainedScene::AddDirty(Page& page, const AiRectF& bounds) noexcept {
    if (!bounds.Valid()) { page.dirtyFullPage = true; return; }
    page.dirtyBounds = Union(page.dirtyBounds, bounds);
}

void AiRetainedScene::RebuildSpatialIndex(Page& page) {
    page.spatialEntries.clear();
    page.alwaysEntries.clear();
    page.bvh.clear();
    page.spatialEntries.reserve(page.entries.size());
    page.alwaysEntries.reserve(page.entries.size() / 8u + 1u);
    for (std::size_t i = 0; i < page.entries.size(); ++i) {
        const auto& entry = page.entries[i];
        if (entry.conservativeFallback) page.alwaysEntries.push_back(i);
        else if (entry.bounds.Valid()) page.spatialEntries.push_back(i);
        else page.alwaysEntries.push_back(i);
    }
    if (!page.spatialEntries.empty()) BuildBvh(page, 0u, static_cast<std::uint32_t>(page.spatialEntries.size()));
}

std::uint32_t AiRetainedScene::BuildBvh(Page& page, std::uint32_t begin, std::uint32_t end) {
    if (begin >= end) return kInvalidNode;
    BvhNode node;
    node.begin = begin;
    node.end = end;
    for (std::uint32_t i = begin; i < end; ++i)
        node.bounds = Union(node.bounds, page.entries[page.spatialEntries[i]].bounds);
    const std::uint32_t nodeIndex = static_cast<std::uint32_t>(page.bvh.size());
    page.bvh.push_back(node);

    if (end - begin <= kBvhLeafSize) return nodeIndex;
    const float width = node.bounds.right - node.bounds.left;
    const float height = node.bounds.top - node.bounds.bottom;
    const bool splitX = width >= height;
    const std::uint32_t middle = begin + (end - begin) / 2u;
    std::nth_element(page.spatialEntries.begin() + begin, page.spatialEntries.begin() + middle,
        page.spatialEntries.begin() + end, [&page, splitX](std::size_t a, std::size_t b) {
            const auto& left = page.entries[a].bounds;
            const auto& right = page.entries[b].bounds;
            return splitX ? CenterX(left) < CenterX(right) : CenterY(left) < CenterY(right);
        });
    const std::uint32_t left = BuildBvh(page, begin, middle);
    const std::uint32_t right = BuildBvh(page, middle, end);
    page.bvh[nodeIndex].leaf = false;
    page.bvh[nodeIndex].left = left;
    page.bvh[nodeIndex].right = right;
    return nodeIndex;
}

void AiRetainedScene::QueryBvh(const Page& page, std::uint32_t nodeIndex,
    const AiRectF& bounds, std::vector<std::size_t>& out) {
    if (nodeIndex == kInvalidNode || nodeIndex >= page.bvh.size()) return;
    const auto& node = page.bvh[nodeIndex];
    if (!Intersects(node.bounds, bounds)) return;
    if (node.leaf) {
        for (std::uint32_t i = node.begin; i < node.end; ++i) {
            const auto entryIndex = page.spatialEntries[i];
            if (entryIndex < page.entries.size() && Intersects(page.entries[entryIndex].bounds, bounds))
                out.push_back(entryIndex);
        }
        return;
    }
    QueryBvh(page, node.left, bounds, out);
    QueryBvh(page, node.right, bounds, out);
}

void AiRetainedScene::CollectNeutralFallbacks(const std::vector<AiNeutralNode>& nodes,
    std::unordered_map<std::uint64_t, bool>& fallbackById) {
    for (const auto& node : nodes) {
        const bool fallback = node.localRasterFallback || node.clipMask.knownUnsupported ||
            !node.clipMask.clipKey.empty() || !node.clipMask.maskKey.empty();
        if (node.provenance.backendObjectId)
            fallbackById[node.provenance.backendObjectId] = fallback;
        for (const auto id : node.provenance.contributingObjectIds)
            fallbackById[id] = fallback;
        CollectNeutralFallbacks(node.children, fallbackById);
    }
}

AiRetainedScene::Page* AiRetainedScene::FindPage(std::uint32_t pageIndex) noexcept {
    for (auto& page : pages_) if (page.pageIndex == pageIndex) return &page;
    return nullptr;
}

const AiRetainedScene::Page* AiRetainedScene::FindPage(std::uint32_t pageIndex) const noexcept {
    for (const auto& page : pages_) if (page.pageIndex == pageIndex) return &page;
    return nullptr;
}

} // namespace qiewer::aiedit::detail
