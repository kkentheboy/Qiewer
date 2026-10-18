#include "psd_output_stage.h"
#include "thumbnail_encoder_win.h"
#include "psd_text_core.h"
#include <iostream>
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace {
void Write(const std::filesystem::path& path, const std::string& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << bytes;
    out.close();
    assert(out.good());
}
std::string Read(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    assert(in.good());
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
}

int wmain(int argc, wchar_t** argv) {
    using namespace qiewer::psdedit::detail;
    const auto root = std::filesystem::current_path() / L"test_artifacts" /
        (L"psd-output-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    assert(std::filesystem::create_directories(root));
    const std::vector<std::uint8_t> rgb{255u, 64u, 32u};
    const std::vector<std::uint8_t> alpha{127u};
    // All three helpers must release COM objects before their own apartment.
    const auto jpeg = EncodeJpegRgbWic(rgb, 1u, 1u);
    assert(jpeg.size() > 2u && jpeg[0] == 0xffu && jpeg[1] == 0xd8u);

    const wchar_t* expectedExtensions[] = {L".png", L".jpg", L".tif"};
    for (unsigned int filter = 1u; filter <= 3u; ++filter) {
        const auto dialogPath = root / (L"export-" + std::to_wstring(filter) + (filter == 1u ? L".jpg" : L".png"));
        const auto target = NormalizePreviewExportPath(dialogPath, filter);
        assert(target.extension() == expectedExtensions[filter - 1u]);
        Write(target, "unconfirmed-existing-output");
        assert(!std::filesystem::exists(dialogPath));
        const auto authorized = fasticc::QueryFileIdentity(target.wstring());
        {
            PsdOutputStage stage(target);
            assert(!DeleteFileW(stage.Path().c_str())); // stage is object-protected during encoding
            SaveRgbaImageWic(stage.Path(), rgb, alpha, 1u, 1u);
            assert(Read(target) == "unconfirmed-existing-output");
            const auto result = stage.Publish(target, &authorized);
            assert(result.committed);
        }
        const auto encoded = Read(target);
        assert(encoded.size() > 4u && encoded != "unconfirmed-existing-output");
        if (filter == 1u) assert(encoded.substr(1u, 3u) == "PNG");
        if (filter == 2u) assert(static_cast<unsigned char>(encoded[0]) == 0xffu);
        if (filter == 3u) assert(encoded.substr(0u, 2u) == "II" || encoded.substr(0u, 2u) == "MM");

        // A later external write to the actual confirmed target is rejected.
        const auto stale = fasticc::QueryFileIdentity(target.wstring());
        Write(target, "external-new-version");
        {
            PsdOutputStage stage(target);
            SaveRgbImageWic(stage.Path(), rgb, 1u, 1u);
            assert(!stage.Publish(target, &stale).committed);
        }
        assert(Read(target) == "external-new-version");

        // A real WIC stream-open failure can only affect the owned stage.
        {
            PsdOutputStage stage(target);
            HANDLE lock = CreateFileW(stage.Path().c_str(), GENERIC_READ,
                FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
            assert(lock != INVALID_HANDLE_VALUE);
            bool failed = false;
            try { SaveRgbImageWic(stage.Path(), rgb, 1u, 1u); }
            catch (const std::exception&) { failed = true; }
            CloseHandle(lock);
            assert(failed && Read(target) == "external-new-version");
        }
    }
    const auto original = root / L"opened.psd";
    Write(original, "opened-version");
    const auto opened = fasticc::QueryFileIdentity(original.wstring());
    assert(DeleteFileW(original.c_str()));
    {
        PsdOutputStage stage(original);
        Write(stage.Path(), "edited-version");
        assert(!stage.Publish(original, &opened).committed);
        assert(!std::filesystem::exists(original));
    }
    if (argc == 3 && std::wstring(argv[1]) == L"--real-psd") {
        // Read the caller-supplied real fixture; only its project-local copy is
        // ever changed. Use the same serializer/reopen/stage commit as native save.
        const auto realCopy = root / L"real-copy.psd";
        assert(CopyFileW(argv[2], realCopy.c_str(), TRUE));
        const auto acceptedOpen = fasticc::QueryFileIdentity(realCopy.wstring());
        auto document = psdtext::Document::load(realCopy);
        const auto check = [&](const std::filesystem::path& path) {
            const auto reopened = psdtext::Document::load(path);
            assert(reopened.width() == document.width() && reopened.height() == document.height());
            assert(reopened.layerRecordCount() == document.layerRecordCount());
            assert(reopened.textLayerCount() == document.textLayerCount());
        };
        {
            PsdOutputStage stage(realCopy);
            document.saveAs(stage.Path(), EncodeJpegRgbWic);
            check(stage.Path());
            assert(stage.Publish(realCopy, &acceptedOpen).committed);
        }
        check(realCopy);
        // The identity accepted at open must not authorize a later replacement.
        const auto newer = fasticc::QueryFileIdentity(realCopy.wstring());
        {
            PsdOutputStage stage(realCopy);
            document.saveAs(stage.Path(), EncodeJpegRgbWic);
            check(stage.Path());
            assert(!stage.Publish(realCopy, &acceptedOpen).committed);
        }
        assert(fasticc::SameFileIdentity(newer, fasticc::QueryFileIdentity(realCopy.wstring())));
        std::cout << "REAL_PSD_SERIALIZE_REOPEN_COMMIT_AND_STALE_REFUSAL: PASS\n";
    } else {
        assert(argc == 1);
    }
    std::filesystem::remove_all(root);
}
