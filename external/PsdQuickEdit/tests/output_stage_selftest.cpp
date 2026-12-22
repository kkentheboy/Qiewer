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
    // S5-1 fault-injection suite: original bytes 100% preserved and zero leftover temp files.
    {
        const auto faultRoot = root / L"s5_fault_injection";
        assert(std::filesystem::create_directories(faultRoot));
        auto countDirEntries = [&](const std::filesystem::path& dir) {
            std::size_t n = 0;
            for (const auto& entry : std::filesystem::directory_iterator(dir)) {
                (void)entry;
                ++n;
            }
            return n;
        };
        auto makeMinimalRgb8Psd = []() {
            auto a16 = [](std::vector<uint8_t>& o, uint16_t v) { o.push_back(uint8_t(v >> 8)); o.push_back(uint8_t(v & 0xff)); };
            auto a32 = [](std::vector<uint8_t>& o, uint32_t v) {
                o.push_back(uint8_t(v >> 24)); o.push_back(uint8_t((v >> 16) & 0xff));
                o.push_back(uint8_t((v >> 8) & 0xff)); o.push_back(uint8_t(v & 0xff));
            };
            std::vector<uint8_t> rec;
            a32(rec, 0); a32(rec, 0); a32(rec, 2); a32(rec, 2);
            a16(rec, 4);
            for (int16_t id : {int16_t{-1}, int16_t{0}, int16_t{1}, int16_t{2}}) { a16(rec, uint16_t(id)); a32(rec, 6); }
            rec.insert(rec.end(), {'8','B','I','M','n','o','r','m',255,0,0,0});
            std::vector<uint8_t> extra;
            a32(extra, 0); a32(extra, 0);
            extra.push_back(1); extra.push_back('L'); extra.push_back(0); extra.push_back(0);
            a32(rec, uint32_t(extra.size()));
            rec.insert(rec.end(), extra.begin(), extra.end());
            std::vector<uint8_t> li;
            a16(li, 1);
            li.insert(li.end(), rec.begin(), rec.end());
            for (int c = 0; c < 4; ++c) { a16(li, 0); li.insert(li.end(), 4, c == 0 ? 255 : 100); }
            if (li.size() & 1) li.push_back(0);
            std::vector<uint8_t> lm;
            a32(lm, uint32_t(li.size()));
            lm.insert(lm.end(), li.begin(), li.end());
            a32(lm, 0);
            std::vector<uint8_t> out{'8','B','P','S'};
            a16(out, 1); out.insert(out.end(), 6, 0);
            a16(out, 3); a32(out, 2); a32(out, 2); a16(out, 8); a16(out, 3);
            a32(out, 0); a32(out, 0);
            a32(out, uint32_t(lm.size()));
            out.insert(out.end(), lm.begin(), lm.end());
            a16(out, 0);
            out.insert(out.end(), 12, 100);
            return out;
        };

        const auto origPath = faultRoot / L"orig.psd";
        const auto origBytes = makeMinimalRgb8Psd();
        {
            std::ofstream out(origPath, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<const char*>(origBytes.data()), static_cast<std::streamsize>(origBytes.size()));
            out.close();
            assert(out.good());
        }
        const auto readBytes = [](const std::filesystem::path& p) {
            std::ifstream in(p, std::ios::binary);
            assert(in.good());
            return std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
        };
        const std::string origSnapshot = readBytes(origPath);
        auto doc = psdtext::Document::load(origPath);
        const psdtext::RgbRaster goodComposite{2, 2, std::vector<uint8_t>(12, 120)};
        const psdtext::RgbRaster badSizeComposite{1, 1, std::vector<uint8_t>(3, 120)};
        psdtext::RgbRaster badAlphaComposite{2, 2, std::vector<uint8_t>(12, 120)};
        badAlphaComposite.alpha = {255, 128, 255, 255};

        // Fault 1: Forced write failure on locked stage path.
        {
            PsdOutputStage stage(origPath);
            HANDLE lock = CreateFileW(stage.Path().c_str(), GENERIC_READ, FILE_SHARE_READ,
                nullptr, OPEN_EXISTING, 0, nullptr);
            assert(lock != INVALID_HANDLE_VALUE);
            bool failed = false;
            try { doc.saveAs(stage.Path(), EncodeJpegRgbWic, false, &goodComposite, nullptr, true); }
            catch (const std::exception&) { failed = true; }
            CloseHandle(lock);
            assert(failed);
        }
        assert(readBytes(origPath) == origSnapshot && countDirEntries(faultRoot) == 1u);

        // Fault 2: Forced merged composite & thumbnail encoding failures.
        {
            PsdOutputStage stage(origPath);
            bool wrongSizeFailed = false, alphaFailed = false, emptyThumbFailed = false, throwThumbFailed = false;
            try { doc.saveAs(stage.Path(), EncodeJpegRgbWic, false, &badSizeComposite, nullptr, true); }
            catch (const std::exception&) { wrongSizeFailed = true; }
            try { doc.saveAs(stage.Path(), EncodeJpegRgbWic, false, &badAlphaComposite, nullptr, true); }
            catch (const std::exception&) { alphaFailed = true; }
            try { doc.saveAs(stage.Path(), [](const auto&, uint32_t, uint32_t) { return std::vector<uint8_t>{}; }, false, &goodComposite, nullptr, true); }
            catch (const std::exception&) { emptyThumbFailed = true; }
            try { doc.saveAs(stage.Path(), [](const auto&, uint32_t, uint32_t) -> std::vector<uint8_t> { throw std::runtime_error("boom"); }, false, &goodComposite, nullptr, true); }
            catch (const std::exception&) { throwThumbFailed = true; }
            assert(wrongSizeFailed && alphaFailed && emptyThumbFailed && throwThumbFailed);
        }
        assert(readBytes(origPath) == origSnapshot && countDirEntries(faultRoot) == 1u);

        // Fault 3: External modification conflict via PsdOutputStage.
        const auto acceptedId = fasticc::QueryFileIdentity(origPath.wstring());
        const auto externalBytes = origSnapshot + "EXTERNAL";
        {
            PsdOutputStage stage(origPath);
            doc.saveAs(stage.Path(), EncodeJpegRgbWic, false, &goodComposite, nullptr, true);
            Write(origPath, externalBytes);
            const auto res = stage.Publish(origPath, &acceptedId);
            assert(!res.committed);
        }
        assert(readBytes(origPath) == externalBytes && countDirEntries(faultRoot) == 1u);

        // Fault 4: External modification conflict via FileCommitTransaction::ReplaceSource + owned cleanup.
        const auto staleForReplace = fasticc::QueryFileIdentity(origPath.wstring());
        const auto tempPath = faultRoot / L".manual-stage.psd";
        const auto replaceReport = doc.saveAs(tempPath, EncodeJpegRgbWic, true, &goodComposite, nullptr, true);
        const auto externalBytes2 = externalBytes + "_V2";
        Write(origPath, externalBytes2);
        const auto pub = fasticc::FileCommitTransaction::ReplaceSource(
            origPath.wstring(), tempPath.wstring(), &staleForReplace, false, &replaceReport.stagedIdentity);
        assert(!pub.committed && pub.recoveryPath.empty() && !pub.publicationUnknown);
        const auto cleanupId = pub.retainedStagedIdentity.valid ? pub.retainedStagedIdentity : replaceReport.stagedIdentity;
        assert(fasticc::FileCommitTransaction::DeleteOwnedFile(tempPath.wstring(), cleanupId));
        assert(readBytes(origPath) == externalBytes2 && countDirEntries(faultRoot) == 1u);

        // Positive commit after faults succeeds cleanly with zero leftover temp files.
        Write(origPath, origSnapshot);
        const auto validId = fasticc::QueryFileIdentity(origPath.wstring());
        {
            PsdOutputStage stage(origPath);
            const auto report = doc.saveAs(stage.Path(), EncodeJpegRgbWic, false, &goodComposite, nullptr, true);
            assert(report.merged_composite_refreshed && report.thumbnail_refreshed);
            assert(stage.Publish(origPath, &validId).committed);
        }
        assert(countDirEntries(faultRoot) == 1u);
        const auto reopened = psdtext::Document::load(origPath);
        std::string note;
        assert(reopened.mergedCompositePreview(0, note)->rgb == goodComposite.rgb);
        std::cout << "S5_1_FAULT_INJECTION_AND_CLEANUP: PASS\n";
    }
    std::filesystem::remove_all(root);
}
