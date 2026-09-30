#include "ai_retained_scene.h"

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <vector>

using namespace qiewer::aiedit;
using namespace qiewer::aiedit::detail;

namespace {

AiElementSnapshot Element(std::uint64_t id, std::uint64_t parentId, AiRectF bounds,
    std::uint32_t depth, std::uint64_t paintOrder, bool hasChildren = false) {
    AiElementSnapshot out;
    out.id = id;
    out.parentId = parentId;
    out.bounds = bounds;
    out.depth = depth;
    out.paintOrder = paintOrder;
    out.hasChildren = hasChildren;
    out.type = hasChildren ? AiElementType::Group : AiElementType::Path;
    return out;
}

AiNeutralNode Neutral(std::uint64_t id, AiRectF bounds, bool fallback = false) {
    AiNeutralNode node;
    node.id = id;
    node.kind = AiNeutralNodeKind::Path;
    node.bounds = bounds;
    node.provenance.backendObjectId = id;
    node.provenance.contributingObjectIds.push_back(id);
    node.localRasterFallback = fallback;
    return node;
}

bool Has(const std::vector<std::uint64_t>& ids, std::uint64_t id) {
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}

int Fail(const char* message) {
    std::cerr << "retained scene selftest: " << message << '\n';
    return 1;
}

} // namespace

int main() {
    AiDocumentSnapshot snapshot;
    AiPageSnapshot page;
    page.pageIndex = 0;
    page.elements.push_back(Element(1, 0, {0, 0, 100, 100}, 0, 1, true));
    page.elements.push_back(Element(2, 1, {0, 0, 10, 10}, 1, 2));
    page.elements.push_back(Element(3, 1, {60, 60, 70, 70}, 1, 3));
    page.elements.push_back(Element(4, 0, {500, 500, 510, 510}, 0, 4));
    // Missing from neutral model: must remain conservative and never be culled.
    page.elements.push_back(Element(5, 0, {900, 900, 910, 910}, 0, 5));
    snapshot.pages.push_back(page);

    AiNeutralDocument neutral;
    AiNeutralPage neutralPage;
    neutralPage.pageIndex = 0;
    AiNeutralNode group;
    group.id = 1;
    group.kind = AiNeutralNodeKind::Group;
    group.bounds = {0, 0, 100, 100};
    group.provenance.backendObjectId = 1;
    group.provenance.contributingObjectIds.push_back(1);
    group.children.push_back(Neutral(2, {0, 0, 10, 10}));
    group.children.push_back(Neutral(3, {60, 60, 70, 70}));
    neutralPage.roots.push_back(group);
    neutralPage.roots.push_back(Neutral(4, {500, 500, 510, 510}, true));
    neutral.pages.push_back(neutralPage);

    auto scene = AiRetainedScene::Build(neutral, snapshot);
    if (!scene || !scene->HasPage(0)) return Fail("build/page missing");
    const auto nearOrigin = scene->QueryVisible(0, {-1, -1, 20, 20});
    if (!Has(nearOrigin, 2) || Has(nearOrigin, 3)) return Fail("BVH viewport culling mismatch");
    if (!Has(nearOrigin, 4) || !Has(nearOrigin, 5)) return Fail("fallback objects were incorrectly culled");

    if (scene->HitTest(0, 5, 5) != 2) return Fail("deepest visible hit was not selected");
    scene->SetVisibility(0, 1, false);
    if (scene->HitTest(0, 5, 5) != 0) return Fail("hidden ancestor did not suppress child hit");
    scene->SetVisibility(0, 1, true);
    scene->ClearDirty(0);

    AiPageSnapshot moved = snapshot.pages.front();
    moved.elements[1].bounds = {200, 200, 210, 210};
    scene->SyncPage(moved);
    if (Has(scene->QueryVisible(0, {-1, -1, 20, 20}), 2)) return Fail("moved object remained in old spatial cell");
    if (!Has(scene->QueryVisible(0, {195, 195, 215, 215}), 2)) return Fail("moved object missing from rebuilt BVH");

    AiRectF dirty{};
    bool fullPage = false;
    if (!scene->DirtyBounds(0, dirty, fullPage) || fullPage || !dirty.Valid())
        return Fail("transform dirty bounds were not retained");
    scene->ClearDirty(0);
    if (scene->DirtyBounds(0, dirty, fullPage)) return Fail("dirty state did not clear");

    scene->SetAdjustment(0, 2, true);
    if (!scene->PageHasAdjustments(0)) return Fail("software adjustment guard missing");
    scene->SetAdjustment(0, 2, false);
    if (scene->PageHasAdjustments(0)) return Fail("software adjustment guard did not clear");

    std::cout << "AI retained scene: PASS\n";
    return 0;
}
