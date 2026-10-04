#include "image_format_policy.h"
#include "path_utils.h"

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <unordered_map>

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
    using fasticc::MakeLogicalPathKey;
    using fasticc::PathCasePolicy;
    const auto insensitive = [](const std::wstring& path) {
        return MakeLogicalPathKey(path, L"C:\\Work", PathCasePolicy::Insensitive);
    };
    CHECK(insensitive(L"photo.JPG") == insensitive(L"c:/work/./x/../PHOTO.jpg"));
    CHECK(insensitive(L"Ä.jpg") == insensitive(L"ä.JPG"));
    CHECK(insensitive(L"ß.jpg") != insensitive(L"SS.jpg"));
    CHECK(insensitive(L"ß.jpg").CasePolicy() == PathCasePolicy::Insensitive);
    const auto exactSharpS = MakeLogicalPathKey(L"ß.jpg", L"C:\\Work");
    const auto foldedSharpS = insensitive(L"ß.jpg");
    if (exactSharpS == foldedSharpS)
        CHECK(std::hash<fasticc::LogicalPathKey>{}(exactSharpS) == std::hash<fasticc::LogicalPathKey>{}(foldedSharpS));
    CHECK(insensitive(L"C:\\..\\Photo.jpg") == insensitive(L"C:\\Photo.jpg"));
    CHECK(insensitive(L"\\\\server\\share\\a\\..\\photo.jpg") ==
        insensitive(L"\\\\SERVER\\SHARE\\photo.JPG"));
    CHECK(insensitive(L"\\\\server\\share\\..\\photo.jpg") ==
        insensitive(L"\\\\server\\share\\photo.jpg"));
    CHECK(insensitive(L"\\\\server\\share\\photo.jpg") != insensitive(L"\\\\server\\other\\photo.jpg"));
    CHECK(MakeLogicalPathKey(L"A.jpg", L"C:\\Work") != MakeLogicalPathKey(L"a.jpg", L"C:\\Work"));
    CHECK(MakeLogicalPathKey(L"A.jpg", L"C:\\Work", PathCasePolicy::Sensitive) !=
        MakeLogicalPathKey(L"a.jpg", L"C:\\Work", PathCasePolicy::Sensitive));
    CHECK(MakeLogicalPathKey(L"photo.jpg", L"C:\\First") != MakeLogicalPathKey(L"photo.jpg", L"C:\\Second"));
    CHECK(insensitive(L"C:photo.jpg").empty());
    CHECK(insensitive(L"\\photo.jpg").empty());
    CHECK(insensitive(L"C:\\Work\\photo.jpg.").empty());
    CHECK(insensitive(L"C:\\Work\\photo.jpg ").empty());
    CHECK(insensitive(L"\\\\?\\C:\\Work\\photo.jpg") != insensitive(L"C:\\Work\\photo.jpg"));
    CHECK(insensitive(L"\\\\?\\UNC\\server\\share\\photo.jpg") != insensitive(L"\\\\server\\share\\photo.jpg"));
    CHECK(insensitive(L"\\\\?\\C:\\Work\\A.jpg") != insensitive(L"\\\\?\\C:\\Work\\a.jpg"));
    CHECK(insensitive(L"\\\\?\\C:\\Work\\x\\..\\a.jpg") != insensitive(L"\\\\?\\C:\\Work\\a.jpg"));
    CHECK(insensitive(L"\\\\.\\C:\\Work\\photo.jpg") != insensitive(L"C:\\Work\\photo.jpg"));
    CHECK(!insensitive(L"\\\\?\\C:\\Work\\photo.jpg ").empty());
    const std::wstring longPath = L"\\\\?\\C:\\" + std::wstring(280u, L'x') + L"\\a.jpg";
    CHECK(insensitive(longPath).DisplayPath() == longPath);
    std::unordered_map<fasticc::LogicalPathKey, int> index;
    index[insensitive(L"photo.jpg")] = 1;
    index[insensitive(L"./PHOTO.JPG")] = 2;
    CHECK(index.size() == 1u && index.at(insensitive(L"c:/WORK/photo.jpg")) == 2);
    CHECK(fasticc::LogicalPathKey::PresentationToken(L"edit-preview://1") != insensitive(L"edit-preview://1"));
    CHECK(fasticc::ToLower(L"JpG-RAW") == L"jpg-raw");
    CHECK(fasticc::HasExtension(L"photo.JPEG", {L".jpg", L".jpeg"}));
    CHECK(!fasticc::HasExtension(L"photo.jpeg.tmp", {L".jpeg"}));

    // ExtensionView boundary and parity checks
    const auto checkParity = [](const std::wstring& p) {
        const std::wstring expected = std::filesystem::path(p).extension().wstring();
        const std::wstring_view actual = fasticc::ExtensionView(p);
        CHECK(actual == expected);
    };

    checkParity(L"");
    checkParity(L".");
    checkParity(L"..");
    checkParity(L".gitignore");
    checkParity(L".bashrc");
    checkParity(L"C:\\folder\\file");
    checkParity(L"C:\\folder\\file.txt");
    checkParity(L"C:\\my.dir.with.dots\\photo.JPG");
    checkParity(L"C:/forward/slashes/image.png");
    checkParity(L"C:\\trailing\\slash\\");
    checkParity(L"C:/trailing/slash/");
    checkParity(L"archive.tar.gz");
    checkParity(L"ends_with_dot.");
    checkParity(L"C:\\dir\\dot_at_end.");
    checkParity(L"multiple...dots.jpeg");
    checkParity(L"L:photo.jpeg");
    checkParity(L"photo.JPEG");
    checkParity(L"图片.JPEG");
    checkParity(L"日_本_語.png");
    checkParity(L"C:\\文件夹.with.dot\\测试.ARW");

    CHECK(fasticc::ExtensionView(L".gitignore").empty());
    CHECK(fasticc::ExtensionView(L"C:\\Work\\photo.JPEG") == L".JPEG");
    CHECK(fasticc::ExtensionView(L"photo.jpeg.tmp") == L".tmp");
    CHECK(fasticc::ExtensionView(L"no_ext").empty());
    CHECK(fasticc::ExtensionView(L"folder.name\\no_ext").empty());
    CHECK(fasticc::ExtensionView(L"file.") == L".");
    CHECK(fasticc::HasExtension(std::wstring_view(L"photo.JPEG"), {L".jpg", L".jpeg"}));
    CHECK(fasticc::HasExtension(L"IMAGE.PNG", {L".png"}));
    CHECK(fasticc::HasExtension(L"test.Cr3", {L".cr3"}));
    CHECK(fasticc::HasExtension(L"graphic.Ai", {L".ai"}));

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
