#include "parity_checkpoint.h"

#include <cstdint>
#include <fstream>
#include <sstream>
#include <vector>

namespace restore::parity {
namespace fs = std::filesystem;

bool writeText(const fs::path& path, const std::string& text, std::string* error) {
    try {
        fs::create_directories(path.parent_path());
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        if (!f) { if (error) *error = "open failed"; return false; }
        f.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!f) { if (error) *error = "write failed"; return false; }
        return true;
    } catch (const std::exception& e) {
        if (error) *error = e.what();
        return false;
    }
}

bool writeNpyF32(const fs::path& path, const cv::Mat& mat, std::string* error) {
    try {
        if (mat.empty() || mat.depth() != CV_32F) {
            if (error) *error = "checkpoint must be non-empty CV_32F";
            return false;
        }
        cv::Mat c = mat.isContinuous() ? mat : mat.clone();
        fs::create_directories(path.parent_path());
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        if (!f) { if (error) *error = "open failed"; return false; }

        const char magic[] = {char(0x93),'N','U','M','P','Y'};
        f.write(magic, 6);
        const unsigned char ver[2] = {1, 0};
        f.write(reinterpret_cast<const char*>(ver), 2);

        std::ostringstream hs;
        hs << "{'descr': '<f4', 'fortran_order': False, 'shape': (" << c.rows << ", " << c.cols;
        if (c.channels() > 1) hs << ", " << c.channels();
        hs << "), }";
        std::string header = hs.str();
        // NPY v1.0: magic(6)+version(2)+hlen(2)+header must align to 16 bytes.
        const std::size_t preamble = 10;
        std::size_t pad = 16 - ((preamble + header.size() + 1) % 16);
        if (pad == 16) pad = 0;
        header.append(pad, ' ');
        header.push_back('\n');
        const auto hlen = static_cast<std::uint16_t>(header.size());
        const unsigned char hbytes[2] = {
            static_cast<unsigned char>(hlen & 0xffU),
            static_cast<unsigned char>((hlen >> 8U) & 0xffU)
        };
        f.write(reinterpret_cast<const char*>(hbytes), 2);
        f.write(header.data(), static_cast<std::streamsize>(header.size()));

        const std::size_t count = c.total() * static_cast<std::size_t>(c.channels());
        f.write(reinterpret_cast<const char*>(c.ptr<float>()),
                static_cast<std::streamsize>(count * sizeof(float)));
        if (!f) { if (error) *error = "write failed"; return false; }
        return true;
    } catch (const std::exception& e) {
        if (error) *error = e.what();
        return false;
    }
}

void emit(const fs::path& dir, const char* name, const cv::Mat& mat) noexcept {
    if (dir.empty() || !name || !*name || mat.empty()) return;
    try { (void)writeNpyF32(dir / (std::string(name) + ".npy"), mat, nullptr); }
    catch (...) {}
}

} // namespace restore::parity
