#include "image_format_policy.h"
#include "path_utils.h"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <vector>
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

    // D1: the lexical view must preserve std::filesystem::path::extension()
    // semantics for Qiewer's valid filename/path inputs while avoiding owning
    // temporary strings in the production hot path.
    const auto checkExtensionParity = [](const std::wstring& path) {
        const std::wstring expected = std::filesystem::path(path).extension().wstring();
        CHECK(fasticc::ExtensionView(path) == expected);
    };
    for (const std::wstring& value : {
            L"", L".", L"..", L".gitignore", L"C:\\folder\\file",
            L"C:\\folder\\file.txt", L"C:\\my.dir\\photo.JPG",
            L"C:/forward/image.png", L"C:\\trailing\\", L"archive.tar.gz",
            L"ends_with_dot.", L"multiple...dots.jpeg", L"L:photo.jpeg",
            L"图片.JPEG", L"C:\\文件夹.with.dot\\测试.ARW"}) {
        checkExtensionParity(value);
    }
    CHECK(fasticc::ExtensionView(L".gitignore").empty());
    CHECK(fasticc::ExtensionView(L"C:\\Work\\photo.JPEG") == L".JPEG");
    CHECK(fasticc::ExtensionView(L"file.") == L".");

    // Non-gating same-process measurement: compare the old owning extension
    // classifier with the new view classifier on the same inputs. The numbers
    // are emitted for Stage 4 evidence, never used as a frozen timing gate.
    std::vector<std::wstring> benchmarkPaths;
    benchmarkPaths.reserve(12000u);
    for (std::size_t i = 0; i < 12000u; ++i) {
        benchmarkPaths.push_back(L"C:\\photos\\set." + std::to_wstring(i % 17u) +
            (i % 5u == 0u ? L"\\image.JPEG" : L"\\note.tmp"));
    }
    volatile std::size_t legacyMatches = 0u;
    const auto legacyStart = std::chrono::steady_clock::now();
    for (const auto& value : benchmarkPaths) {
        const std::wstring extension = fasticc::ToLower(std::filesystem::path(value).extension().wstring());
        if (extension == L".jpg" || extension == L".jpeg") ++legacyMatches;
    }
    const auto legacyUs = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - legacyStart).count();
    volatile std::size_t viewMatches = 0u;
    const auto viewStart = std::chrono::steady_clock::now();
    for (const auto& value : benchmarkPaths) {
        if (fasticc::HasExtension(value, {L".jpg", L".jpeg"})) ++viewMatches;
    }
    const auto viewUs = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - viewStart).count();
    CHECK(legacyMatches == viewMatches);
    std::cout << "D1_EXTENSION_BENCH legacy_us=" << legacyUs
              << " view_us=" << viewUs << " inputs=" << benchmarkPaths.size() << '\n';
    CHECK(fasticc::FullPath(L"").empty());
    CHECK(!fasticc::FullPath(L".").empty());
    CHECK(fasticc::SamePath(L"C:\\Work\\Photo.JPG", L"c:\\work\\photo.jpg"));
    CHECK(!fasticc::SamePath(L"C:\\Work\\PhotoA.JPG", L"C:\\Work\\PhotoB.JPG"));

    CHECK(fasticc::IsRawExtension(L"capture.CR3"));
    CHECK(fasticc::IsPsdExtension(L"layout.PSB"));
    CHECK(fasticc::IsAiExtension(L"logo.AI"));
    for (const wchar_t* supported : {
             L"artwork.psd", L"banner.PSB", L"logo.Ai", L"C:\\Work\\shot.cr2",
             L"shot.CR3", L"shot.nef", L"shot.ARW", L"shot.dng", L"shot.RAF",
             L"shot.rw2", L"shot.Orf", L"shot.srw", L"shot.RAW"}) {
        CHECK(fasticc::IsAutoExportImageExtension(supported));
    }
    for (const wchar_t* unsupported : {
             L"", L"photo.jpg", L"photo.JPEG", L"alpha.png", L"frame.bmp",
             L"scan.tiff", L"web.webp", L"doc.pdf", L"mesh.fbx"}) {
        CHECK(!fasticc::IsAutoExportImageExtension(unsupported));
    }
    CHECK(fasticc::IsJpegFamilyExtension(L".jpg"));
    CHECK(fasticc::IsJpegFamilyExtension(L"C:\\Work\\Photo.JPEG"));
    CHECK(fasticc::IsJpegFamilyExtension(L"photo.JpE"));
    CHECK(fasticc::IsJpegFamilyExtension(L"photo.JFIF"));
    CHECK(!fasticc::IsJpegFamilyExtension(L"notes.txt"));
    for (const wchar_t* extension : {
             L".bmp", L".dib", L".rle", L".jpg", L".jpeg", L".jpe", L".jfif",
             L".png", L".tif", L".tiff", L".wdp", L".jxr", L".hdp"}) {
        CHECK(fasticc::IsEditableExtension(extension));
    }
    CHECK(fasticc::IsEditableExtension(L"C:\\Work\\Photo.TIFF"));
    CHECK(!fasticc::IsEditableExtension(L"capture.raw"));
    CHECK(!fasticc::IsEditableExtension(L"image.webp"));
    for (const wchar_t* extension : {L".png", L".tif", L".tiff", L".wdp", L".jxr", L".hdp"}) {
        CHECK(fasticc::IsAlphaCapableEditableExtension(extension));
    }
    CHECK(fasticc::IsAlphaCapableEditableExtension(L"C:\\Work\\alpha.JXR"));
    CHECK(!fasticc::IsAlphaCapableEditableExtension(L"photo.jpg"));
    CHECK(fasticc::IsImageExtension(L"image.HEIC"));
    CHECK(fasticc::IsImageExtension(L"painting.psd"));
    CHECK(!fasticc::IsImageExtension(L"notes.txt"));
    CHECK(fasticc::IsBrowseableFileExtension(L"document.qiewer-preview"));
    CHECK(!fasticc::IsBrowseableFileExtension(L"notes.txt"));

    std::cout << "path utility tests passed\n";
    return 0;
}
