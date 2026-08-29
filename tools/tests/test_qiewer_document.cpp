#include "qiewer_document.h"

#include <iostream>
#include <string>

namespace {

int Fail(const char* message) {
    std::cerr << "FAIL: " << message << '\n';
    return 1;
}

}  // namespace

int main() {
    using namespace fasticc;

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
    if (document.Active() || !document.Roots().empty() || document.ContentRevision() != 0u) {
        return Fail("reset did not clear persistent content");
    }

    std::cout << "PASS QiewerDocument raster persistence/snapshot\n";
    return 0;
}
