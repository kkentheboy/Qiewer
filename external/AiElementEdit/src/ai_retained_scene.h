#pragma once

#include "ai_element_model.h"
#include "ai_neutral_model.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

namespace qiewer::aiedit::detail {

class AiRetainedScene final {
public:
    static std::shared_ptr<AiRetainedScene> Build(
        const AiNeutralDocument& neutral, const AiDocumentSnapshot& snapshot);

    bool HasPage(std::uint32_t pageIndex) const noexcept;
    std::size_t RenderableObjectCount(std::uint32_t pageIndex) const noexcept;
    bool PageHasAdjustments(std::uint32_t pageIndex) const noexcept;

    std::vector<std::uint64_t> QueryVisible(
        std::uint32_t pageIndex, const AiRectF& pageBounds) const;
    std::uint64_t HitTest(std::uint32_t pageIndex, float pageX, float pageY) const;

    void SetVisibility(std::uint32_t pageIndex, std::uint64_t id, bool visible);
    void SetAdjustment(std::uint32_t pageIndex, std::uint64_t id, bool adjusted);
    void MarkObjectDirty(std::uint32_t pageIndex, std::uint64_t id);
    void MarkObjectsDirty(std::uint32_t pageIndex, const std::vector<std::uint64_t>& ids);
    void SyncPage(const AiPageSnapshot& snapshotPage);

    bool DirtyBounds(std::uint32_t pageIndex, AiRectF& bounds, bool& fullPage) const noexcept;
    void ClearDirty(std::uint32_t pageIndex) noexcept;

private:
    struct Entry {
        std::uint64_t id = 0;
        std::uint64_t parentId = 0;
        std::uint64_t paintOrder = 0;
        std::uint32_t depth = 0;
        AiRectF bounds{};
        bool visible = true;
        bool hasChildren = false;
        bool adjusted = false;
        bool conservativeFallback = false;
    };

    struct BvhNode {
        AiRectF bounds{};
        std::uint32_t begin = 0;
        std::uint32_t end = 0;
        std::uint32_t left = 0;
        std::uint32_t right = 0;
        bool leaf = true;
    };

    struct Page {
        std::uint32_t pageIndex = 0;
        std::vector<Entry> entries;
        std::unordered_map<std::uint64_t, std::size_t> byId;
        std::vector<std::size_t> spatialEntries;
        std::vector<std::size_t> alwaysEntries;
        std::vector<BvhNode> bvh;
        std::size_t renderableObjectCount = 0;
        std::size_t adjustedCount = 0;
        AiRectF dirtyBounds{};
        bool dirtyFullPage = false;
    };

    static bool Intersects(const AiRectF& a, const AiRectF& b) noexcept;
    static AiRectF Union(const AiRectF& a, const AiRectF& b) noexcept;
    static float CenterX(const AiRectF& bounds) noexcept;
    static float CenterY(const AiRectF& bounds) noexcept;
    static bool EffectivelyVisible(const Page& page, const Entry& entry) noexcept;
    static void AddDirty(Page& page, const AiRectF& bounds) noexcept;
    static void RebuildSpatialIndex(Page& page);
    static std::uint32_t BuildBvh(Page& page, std::uint32_t begin, std::uint32_t end);
    static void QueryBvh(const Page& page, std::uint32_t nodeIndex,
        const AiRectF& bounds, std::vector<std::size_t>& out);
    static void CollectNeutralFallbacks(const std::vector<AiNeutralNode>& nodes,
        std::unordered_map<std::uint64_t, bool>& fallbackById);

    Page* FindPage(std::uint32_t pageIndex) noexcept;
    const Page* FindPage(std::uint32_t pageIndex) const noexcept;

    std::vector<Page> pages_;
};

} // namespace qiewer::aiedit::detail
