#include "image_format_policy.h"
#include "path_utils.h"

#include <cstdlib>
#include <iostream>

namespace qiewer::integration {

bool ShouldIncludeInBrowse(const std::wstring& path) {
    return fasticc::SamePath(path, L"document.qiewer-preview");
}

}  // namespace qiewer::integration

namespace {

void Check(bool condition, const char* expression, int line) {
    if (!condition) {
        std::cerr << "CHECK failed: " << expression << " at line " << line << '\n';
        std::exit(EXIT_FAILURE);
    }
}

#define CHECK(expression) Check(static_cast<bool>(expression), #expression, __LINE__)

}  // namespace

int main() {
    CHECK(fasticc::ToLower(L"JpG-RAW") == L"jpg-raw");
    CHECK(fasticc::HasExtension(L"photo.JPEG", {L".jpg", L".jpeg"}));
    CHECK(!fasticc::HasExtension(L"photo.jpeg.tmp", {L".jpeg"}));
    CHECK(fasticc::FullPath(L"").empty());
    CHECK(!fasticc::FullPath(L".").empty());
    CHECK(fasticc::SamePath(L"C:\\Work\\Photo.JPG", L"c:\\work\\photo.jpg"));
    CHECK(!fasticc::SamePath(L"C:\\Work\\PhotoA.JPG", L"C:\\Work\\PhotoB.JPG"));

    CHECK(fasticc::IsRawExtension(L"capture.CR3"));
    CHECK(fasticc::IsPsdExtension(L"layout.PSB"));
    CHECK(fasticc::IsAiExtension(L"logo.AI"));
    CHECK(fasticc::IsEditableExtension(L"photo.JFIF"));
    CHECK(!fasticc::IsEditableExtension(L"capture.raw"));
    CHECK(fasticc::IsAlphaCapableEditableExtension(L"alpha.PNG"));
    CHECK(!fasticc::IsAlphaCapableEditableExtension(L"photo.jpg"));
    CHECK(fasticc::IsImageExtension(L"image.HEIC"));
    CHECK(fasticc::IsImageExtension(L"painting.psd"));
    CHECK(!fasticc::IsImageExtension(L"notes.txt"));
    CHECK(fasticc::IsBrowseableFileExtension(L"document.qiewer-preview"));
    CHECK(!fasticc::IsBrowseableFileExtension(L"notes.txt"));

    std::cout << "path utility tests passed\n";
    return 0;
}
