#include "qiewer_document.h"

#include <iostream>
#include <string>
#include <type_traits>

namespace {

int Fail(const char* message) {
    std::cerr << "FAIL: " << message << '\n';
    return 1;
}

}  // namespace

int main() {
    using namespace fasticc;

    static_assert(std::is_same<DocumentObject, QiewerLayer>::value,
                  "DocumentObject must remain a source-compatibility alias only");

    QiewerLayerTree tree;
    QiewerLayer group;
    group.id = ObjectId{10u};
    group.kind = DocumentObjectKind::Group;
    group.name = L"Group";
    QiewerLayer child;
    child.id = ObjectId{11u};
    child.kind = DocumentObjectKind::Raster;
    child.name = L"Child";
    group.children.push_back(child);
    tree.AddRoot(group);
    if (tree.Roots().size() != 1u) return Fail("layer tree root mismatch");
    if (!tree.Find(ObjectId{11u}) || tree.Find(ObjectId{11u})->name != L"Child") {
        return Fail("layer tree recursive lookup mismatch");
    }
    tree.Reset();
    if (!tree.Empty()) return Fail("layer tree reset mismatch");

    QiewerDocument document;
    if (document.Active()) return Fail("fresh document must be inactive");

    DocumentResourceReference resource;
    resource.uri = L"C:\\fixtures\\raster.png";
    document.BeginRaster(DocumentId{42u}, 1920u, 1080u, resource, L"Background");

    if (!document.Active()) return Fail("raster document did not become active");
    if (document.Id() != DocumentId{42u}) return Fail("document id mismatch");
    if (document.Canvas().width != 1920u || document.Canvas().height != 1080u) {
        return Fail("canvas mismatch");
    }
    if (document.Roots().size() != 1u) return Fail("raster root missing");
    if (document.LayerTree().Roots().size() != document.Roots().size()) {
        return Fail("document layer tree view mismatch");
    }

    const DocumentObject& root = document.Roots().front();
    if (!root.id || root.kind != DocumentObjectKind::Raster) return Fail("raster root identity mismatch");
    if (root.name != L"Background") return Fail("raster root name mismatch");
    if (root.resource.uri != L"C:\\fixtures\\raster.png") return Fail("resource reference mismatch");
    if (root.opacity != 1.0f || root.blendMode != DocumentBlendMode::Normal) {
        return Fail("default compositing mismatch");
    }
    if (document.Find(root.id) != &root) return Fail("object lookup mismatch");

    const DocumentSnapshot snapshot = document.Snapshot();
    if (snapshot.documentId != document.Id() || snapshot.roots.size() != 1u ||
        snapshot.canvas.width != 1920u || snapshot.canvas.height != 1080u ||
        snapshot.contentRevision != 1u) {
        return Fail("snapshot mismatch");
    }

    document.Reset();
    if (document.Active() || !document.Roots().empty() || !document.LayerTree().Empty() ||
        document.ContentRevision() != 0u) {
        return Fail("reset did not clear persistent content");
    }

    std::cout << "PASS QiewerDocument + QiewerLayerTree persistence/snapshot\n";
    return 0;
}
