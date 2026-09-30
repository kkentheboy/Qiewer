#include "ai_native_pdf_bridge.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <climits>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string_view>
#include <utility>

namespace qiewer::aiedit {
namespace {

constexpr std::array<std::uint8_t, 4> kZstdMagic{0x28u, 0xB5u, 0x2Fu, 0xFDu};
constexpr std::string_view kZstdMarker = "_ZStandard_Data";
constexpr unsigned long long kZstdContentSizeUnknown = ~0ull;
constexpr unsigned long long kZstdContentSizeError = ~0ull - 1ull;
constexpr std::uint64_t kMaximumNativeSourceBytes = 1024ull * 1024ull * 1024ull;
constexpr std::uint64_t kMaximumDecodedPrivateBytes = 1024ull * 1024ull * 1024ull;

std::wstring Utf8OrAsciiToWide(std::string_view text) {
    if (text.empty()) return {};
    int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
        static_cast<int>(std::min<std::size_t>(text.size(), static_cast<std::size_t>(INT_MAX))), nullptr, 0);
    UINT codePage = CP_UTF8;
    DWORD flags = MB_ERR_INVALID_CHARS;
    if (count <= 0) {
        codePage = CP_ACP;
        flags = 0;
        count = MultiByteToWideChar(codePage, flags, text.data(),
            static_cast<int>(std::min<std::size_t>(text.size(), static_cast<std::size_t>(INT_MAX))), nullptr, 0);
    }
    if (count <= 0) return {};
    std::wstring out(static_cast<std::size_t>(count), L'\0');
    MultiByteToWideChar(codePage, flags, text.data(), static_cast<int>(text.size()), out.data(), count);
    return out;
}

bool ReadFileBytes(const std::wstring& path, std::vector<std::uint8_t>& out, std::wstring& error) {
    out.clear();
    std::error_code ec;
    const auto bytes = std::filesystem::file_size(std::filesystem::path(path), ec);
    if (ec || bytes == 0u) {
        error = L"无法读取 Illustrator 文件";
        return false;
    }
    if (bytes > kMaximumNativeSourceBytes ||
        bytes > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
        error = L"Illustrator 私有矢量数据过大";
        return false;
    }
    std::ifstream stream(std::filesystem::path(path), std::ios::binary);
    if (!stream) {
        error = L"无法打开 Illustrator 文件";
        return false;
    }
    try {
        out.resize(static_cast<std::size_t>(bytes));
    } catch (...) {
        error = L"内存不足，无法读取 Illustrator 私有矢量数据";
        return false;
    }
    stream.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
    if (!stream || static_cast<std::size_t>(stream.gcount()) != out.size()) {
        out.clear();
        error = L"Illustrator 文件读取不完整";
        return false;
    }
    return true;
}

std::filesystem::path ModuleDirectory() {
    std::wstring buffer(32768u, L'\0');
    const DWORD count = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (!count || count >= buffer.size()) return {};
    buffer.resize(count);
    return std::filesystem::path(buffer).parent_path();
}

struct ZstdInBuffer {
    const void* src = nullptr;
    std::size_t size = 0;
    std::size_t pos = 0;
};

struct ZstdOutBuffer {
    void* dst = nullptr;
    std::size_t size = 0;
    std::size_t pos = 0;
};

class ZstdRuntime final {
public:
    using GetFrameContentSizeFn = unsigned long long (__cdecl*)(const void*, std::size_t);
    using FindFrameCompressedSizeFn = std::size_t (__cdecl*)(const void*, std::size_t);
    using DecompressFn = std::size_t (__cdecl*)(void*, std::size_t, const void*, std::size_t);
    using IsErrorFn = unsigned int (__cdecl*)(std::size_t);
    using GetErrorNameFn = const char* (__cdecl*)(std::size_t);
    using CreateDStreamFn = void* (__cdecl*)();
    using FreeDStreamFn = std::size_t (__cdecl*)(void*);
    using InitDStreamFn = std::size_t (__cdecl*)(void*);
    using DecompressStreamFn = std::size_t (__cdecl*)(void*, ZstdOutBuffer*, ZstdInBuffer*);

    ~ZstdRuntime() { if (module_) FreeLibrary(module_); }
    ZstdRuntime(const ZstdRuntime&) = delete;
    ZstdRuntime& operator=(const ZstdRuntime&) = delete;

    static std::unique_ptr<ZstdRuntime> Load(std::wstring& error) {
        error.clear();
        HMODULE module = nullptr;
        const auto directory = ModuleDirectory();
        if (!directory.empty()) {
            const auto bundled = directory / L"libzstd.dll";
            module = LoadLibraryW(bundled.wstring().c_str());
        }
        if (!module) module = LoadLibraryW(L"libzstd.dll");
        if (!module) {
            error = L"缺少 libzstd.dll，无法读取 Illustrator 私有矢量数据";
            return {};
        }
        auto runtime = std::unique_ptr<ZstdRuntime>(new ZstdRuntime(module));
#define LOAD_ZSTD(name, member) \
        runtime->member = reinterpret_cast<decltype(runtime->member)>(GetProcAddress(module, name)); \
        if (!runtime->member) { error = L"libzstd.dll 缺少必要接口"; return {}; }
        LOAD_ZSTD("ZSTD_getFrameContentSize", getFrameContentSize_)
        LOAD_ZSTD("ZSTD_findFrameCompressedSize", findFrameCompressedSize_)
        LOAD_ZSTD("ZSTD_decompress", decompress_)
        LOAD_ZSTD("ZSTD_isError", isError_)
        LOAD_ZSTD("ZSTD_getErrorName", getErrorName_)
        LOAD_ZSTD("ZSTD_createDStream", createDStream_)
        LOAD_ZSTD("ZSTD_freeDStream", freeDStream_)
        LOAD_ZSTD("ZSTD_initDStream", initDStream_)
        LOAD_ZSTD("ZSTD_decompressStream", decompressStream_)
#undef LOAD_ZSTD
        return runtime;
    }

    bool DecompressFrame(const std::uint8_t* source, std::size_t available,
        std::vector<std::uint8_t>& out, std::wstring& error) const {
        out.clear();
        if (!source || available < kZstdMagic.size()) {
            error = L"Illustrator Zstandard 数据不完整";
            return false;
        }
        const std::size_t compressed = findFrameCompressedSize_(source, available);
        if (isError_(compressed) || compressed == 0u || compressed > available) {
            error = L"无法定位 Illustrator Zstandard 数据帧";
            return false;
        }
        const unsigned long long decoded = getFrameContentSize_(source, compressed);
        if (decoded != kZstdContentSizeUnknown && decoded != kZstdContentSizeError && decoded > 0u) {
            if (decoded > kMaximumDecodedPrivateBytes ||
                decoded > static_cast<unsigned long long>(std::numeric_limits<std::size_t>::max())) {
                error = L"Illustrator 私有矢量解压尺寸过大";
                return false;
            }
            try {
                out.resize(static_cast<std::size_t>(decoded));
            } catch (...) {
                error = L"内存不足，无法解压 Illustrator 私有矢量数据";
                return false;
            }
            const std::size_t actual = decompress_(out.data(), out.size(), source, compressed);
            if (isError_(actual)) {
                const char* name = getErrorName_(actual);
                error = L"Illustrator Zstandard 解压失败";
                if (name && *name) error += L"：" + Utf8OrAsciiToWide(name);
                out.clear();
                return false;
            }
            if (actual == 0u || actual > out.size()) {
                error = L"Illustrator Zstandard 解压结果无效";
                out.clear();
                return false;
            }
            out.resize(actual);
            return true;
        }

        // Illustrator commonly omits the Zstandard frame content-size field.
        // Streaming decompression is required here; treating UNKNOWN as an error
        // is exactly what would reject otherwise valid current Illustrator files.
        void* stream = createDStream_();
        if (!stream) {
            error = L"无法创建 Illustrator Zstandard 解压器";
            return false;
        }
        const auto freeStream = [&] { freeDStream_(stream); };
        const std::size_t initialized = initDStream_(stream);
        if (isError_(initialized)) {
            freeStream();
            error = L"无法初始化 Illustrator Zstandard 解压器";
            return false;
        }
        ZstdInBuffer input{source, compressed, 0u};
        std::array<std::uint8_t, 128u * 1024u> chunk{};
        std::size_t remaining = 1u;
        while (remaining != 0u) {
            ZstdOutBuffer output{chunk.data(), chunk.size(), 0u};
            const std::size_t before = input.pos;
            remaining = decompressStream_(stream, &output, &input);
            if (isError_(remaining)) {
                const char* name = getErrorName_(remaining);
                freeStream();
                error = L"Illustrator Zstandard 流式解压失败";
                if (name && *name) error += L"：" + Utf8OrAsciiToWide(name);
                out.clear();
                return false;
            }
            if (output.pos) {
                if (out.size() > kMaximumDecodedPrivateBytes - output.pos) {
                    freeStream();
                    out.clear();
                    error = L"Illustrator 私有矢量解压结果过大";
                    return false;
                }
                out.insert(out.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(output.pos));
            }
            if (remaining != 0u && input.pos == before && output.pos == 0u) {
                freeStream();
                out.clear();
                error = L"Illustrator Zstandard 流式解压没有进展";
                return false;
            }
            if (input.pos >= input.size && remaining != 0u && output.pos == 0u) {
                freeStream();
                out.clear();
                error = L"Illustrator Zstandard 数据提前结束";
                return false;
            }
        }
        freeStream();
        if (out.empty()) {
            error = L"Illustrator Zstandard 解压结果为空";
            return false;
        }
        return true;
    }

private:
    explicit ZstdRuntime(HMODULE module) : module_(module) {}
    HMODULE module_ = nullptr;
    GetFrameContentSizeFn getFrameContentSize_ = nullptr;
    FindFrameCompressedSizeFn findFrameCompressedSize_ = nullptr;
    DecompressFn decompress_ = nullptr;
    IsErrorFn isError_ = nullptr;
    GetErrorNameFn getErrorName_ = nullptr;
    CreateDStreamFn createDStream_ = nullptr;
    FreeDStreamFn freeDStream_ = nullptr;
    InitDStreamFn initDStream_ = nullptr;
    DecompressStreamFn decompressStream_ = nullptr;
};

std::size_t FindBytes(const std::vector<std::uint8_t>& bytes, std::string_view needle,
    std::size_t start = 0u) {
    if (needle.empty() || start >= bytes.size() || needle.size() > bytes.size() - start)
        return std::string::npos;
    const auto first = bytes.begin() + static_cast<std::ptrdiff_t>(start);
    const auto found = std::search(first, bytes.end(), needle.begin(), needle.end());
    if (found == bytes.end()) return std::string::npos;
    return static_cast<std::size_t>(std::distance(bytes.begin(), found));
}

std::size_t FindZstdMagic(const std::vector<std::uint8_t>& bytes, std::size_t start) {
    if (start >= bytes.size()) return std::string::npos;
    const auto found = std::search(bytes.begin() + static_cast<std::ptrdiff_t>(start), bytes.end(),
        kZstdMagic.begin(), kZstdMagic.end());
    return found == bytes.end() ? std::string::npos :
        static_cast<std::size_t>(std::distance(bytes.begin(), found));
}

bool ExtractPrivatePostScript(const std::wstring& path, std::vector<std::uint8_t>& decoded,
    bool& usedZstd, std::wstring& error) {
    std::vector<std::uint8_t> file;
    if (!ReadFileBytes(path, file, error)) return false;
    usedZstd = false;

    // Illustrator 24+ stores the real editable source in an AIPrivateData stream
    // whose ASCII marker is immediately followed by a Zstandard frame.
    const std::size_t marker = FindBytes(file, kZstdMarker);
    if (marker != std::string::npos) {
        const std::size_t magic = FindZstdMagic(file, marker + kZstdMarker.size());
        if (magic != std::string::npos && magic - marker < 256u) {
            auto runtime = ZstdRuntime::Load(error);
            if (!runtime) return false;
            if (!runtime->DecompressFrame(file.data() + magic, file.size() - magic, decoded, error)) return false;
            usedZstd = true;
            return true;
        }
    }

    // Older Illustrator files are themselves PostScript. This path also keeps
    // native-vector recovery useful for legacy .ai rather than treating it as a
    // thumbnail-only format.
    const std::string_view view(reinterpret_cast<const char*>(file.data()), file.size());
    if (view.find("%!PS-Adobe-") != std::string_view::npos &&
        view.find("Adobe Illustrator") != std::string_view::npos) {
        decoded = std::move(file);
        return true;
    }

    error = L"AI 文件没有可恢复的 Illustrator 私有矢量数据";
    return false;
}

std::string_view Trim(std::string_view value) {
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.front()))) value.remove_prefix(1u);
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back()))) value.remove_suffix(1u);
    return value;
}

std::vector<double> ParseNumbers(std::string_view text) {
    std::vector<double> values;
    const char* p = text.data();
    const char* const end = p + text.size();
    while (p < end) {
        while (p < end && !(std::isdigit(static_cast<unsigned char>(*p)) || *p == '-' || *p == '+' || *p == '.')) ++p;
        if (p >= end) break;
        const char* begin = p;
        if (*p == '-' || *p == '+') ++p;
        bool digits = false;
        while (p < end && std::isdigit(static_cast<unsigned char>(*p))) { ++p; digits = true; }
        if (p < end && *p == '.') {
            ++p;
            while (p < end && std::isdigit(static_cast<unsigned char>(*p))) { ++p; digits = true; }
        }
        if (!digits) { p = begin + 1; continue; }
        if (p < end && (*p == 'e' || *p == 'E')) {
            const char* exponent = p++;
            if (p < end && (*p == '-' || *p == '+')) ++p;
            bool exponentDigits = false;
            while (p < end && std::isdigit(static_cast<unsigned char>(*p))) { ++p; exponentDigits = true; }
            if (!exponentDigits) p = exponent;
        }
        double value = 0.0;
        std::string token(begin, p);
        std::istringstream stream(token);
        stream.imbue(std::locale::classic());
        if (stream >> value && std::isfinite(value)) values.push_back(value);
    }
    return values;
}

bool ParseCommentRect(std::string_view text, std::string_view marker, AiRectF& out) {
    const std::size_t pos = text.find(marker);
    if (pos == std::string_view::npos) return false;
    const std::size_t lineEnd = text.find_first_of("\r\n", pos + marker.size());
    const auto values = ParseNumbers(text.substr(pos + marker.size(),
        lineEnd == std::string_view::npos ? std::string_view::npos : lineEnd - pos - marker.size()));
    if (values.size() < 4u) return false;
    out = AiRectF{static_cast<float>(values[0]), static_cast<float>(values[1]),
        static_cast<float>(values[2]), static_cast<float>(values[3])};
    return out.Valid();
}

std::optional<std::pair<std::string, std::size_t>> ParseParenthesized(std::string_view line, std::size_t start) {
    const std::size_t open = line.find('(', start);
    if (open == std::string_view::npos) return std::nullopt;
    std::string value;
    int depth = 1;
    bool escaped = false;
    for (std::size_t i = open + 1u; i < line.size(); ++i) {
        const char ch = line[i];
        if (escaped) { value.push_back(ch); escaped = false; continue; }
        if (ch == '\\') { escaped = true; value.push_back(ch); continue; }
        if (ch == '(') { ++depth; value.push_back(ch); continue; }
        if (ch == ')') {
            if (--depth == 0) return std::pair<std::string, std::size_t>{std::move(value), i + 1u};
            value.push_back(ch);
            continue;
        }
        value.push_back(ch);
    }
    return std::nullopt;
}

struct RgbColor {
    double r = 0.0;
    double g = 0.0;
    double b = 0.0;
};

struct GradientDefinition {
    std::vector<RgbColor> colors;
};

struct GradientPaint {
    std::string name;
    double angleDegrees = 0.0;
};

struct GradientPattern {
    AiRectF bounds{};
    double angleDegrees = 0.0;
    RgbColor start{};
    RgbColor end{};
};

std::string PdfNumber(double value) {
    if (std::fabs(value) < 0.0000000001) value = 0.0;
    std::ostringstream stream;
    stream.imbue(std::locale::classic());
    stream << std::fixed << std::setprecision(8) << value;
    std::string text = stream.str();
    while (text.size() > 1u && text.back() == '0') text.pop_back();
    if (!text.empty() && text.back() == '.') text.pop_back();
    if (text == "-0") text = "0";
    return text;
}

AiRectF UnionRect(const AiRectF& a, const AiRectF& b) {
    if (!a.Valid()) return b;
    if (!b.Valid()) return a;
    return AiRectF{std::min(a.left, b.left), std::min(a.bottom, b.bottom),
        std::max(a.right, b.right), std::max(a.top, b.top)};
}

AiRectF BoundsFromPath(const std::vector<std::string>& commands) {
    AiRectF bounds{};
    bool initialized = false;
    for (const auto& command : commands) {
        const auto values = ParseNumbers(command);
        for (std::size_t i = 0; i + 1u < values.size(); i += 2u) {
            const float x = static_cast<float>(values[i]);
            const float y = static_cast<float>(values[i + 1u]);
            if (!initialized) {
                bounds = AiRectF{x, y, x, y};
                initialized = true;
            } else {
                bounds.left = std::min(bounds.left, x);
                bounds.bottom = std::min(bounds.bottom, y);
                bounds.right = std::max(bounds.right, x);
                bounds.top = std::max(bounds.top, y);
            }
        }
    }
    // A path with zero width/height is not useful as an artwork bound.
    return initialized && bounds.right > bounds.left && bounds.top > bounds.bottom ? bounds : AiRectF{};
}

std::string JoinPath(const std::vector<std::string>& commands) {
    std::string out;
    for (const auto& command : commands) {
        if (!out.empty()) out.push_back('\n');
        out += command;
    }
    return out;
}

bool EndsWithOperator(std::string_view line, std::string_view op) {
    line = Trim(line);
    if (line.size() < op.size()) return false;
    if (line.substr(line.size() - op.size()) != op) return false;
    return line.size() == op.size() || std::isspace(static_cast<unsigned char>(line[line.size() - op.size() - 1u]));
}

struct NativeParseResult {
    std::string content;
    std::vector<GradientPattern> patterns;
    AiRectF artboard{};
    AiRectF artwork{};
    std::size_t pathCount = 0;
};

bool TranslatePrivatePostScript(std::string_view source, NativeParseResult& out, std::wstring& error) {
    out = {};
    if (!ParseCommentRect(source, "%AI3_Cropmarks:", out.artboard)) {
        // Some older files only expose a %%BoundingBox. Keep them editable by
        // treating the artwork bounds as the artboard rather than rejecting.
        ParseCommentRect(source, "%%BoundingBox:", out.artboard);
    }
    if (!ParseCommentRect(source, "%%HiResBoundingBox:", out.artwork))
        ParseCommentRect(source, "%%BoundingBox:", out.artwork);
    if (!out.artwork.Valid()) {
        error = L"Illustrator 私有数据没有有效的矢量边界";
        return false;
    }
    if (!out.artboard.Valid()) out.artboard = out.artwork;

    std::map<std::string, GradientDefinition> gradients;
    std::string currentGradientName;
    GradientDefinition currentGradient;

    std::size_t lineStart = 0u;
    while (lineStart < source.size()) {
        std::size_t lineEnd = source.find_first_of("\r\n", lineStart);
        if (lineEnd == std::string_view::npos) lineEnd = source.size();
        std::string_view line = Trim(source.substr(lineStart, lineEnd - lineStart));
        if (line.rfind("%AI5_BeginGradient:", 0u) == 0u) {
            if (const auto value = ParseParenthesized(line, 0u)) {
                currentGradientName = value->first;
                currentGradient = {};
            }
        } else if (!currentGradientName.empty() && line.find("%_BS") != std::string_view::npos) {
            const auto values = ParseNumbers(line);
            // Illustrator's RGB gradient stop record includes alternate CMYK
            // values first; entries 4..6 are the explicit RGB stop values.
            if (values.size() >= 12u) {
                currentGradient.colors.push_back(RgbColor{
                    std::clamp(values[4], 0.0, 1.0),
                    std::clamp(values[5], 0.0, 1.0),
                    std::clamp(values[6], 0.0, 1.0)});
            }
        } else if (line.rfind("%AI5_EndGradient", 0u) == 0u && !currentGradientName.empty()) {
            if (currentGradient.colors.size() >= 2u) gradients[currentGradientName] = currentGradient;
            currentGradientName.clear();
            currentGradient = {};
        }
        if (lineEnd == source.size()) break;
        lineStart = lineEnd + 1u;
        if (lineStart < source.size() && source[lineEnd] == '\r' && source[lineStart] == '\n') ++lineStart;
    }

    const std::size_t beginContent = source.find("%AI5_BeginLayer");
    const std::size_t endContent = source.rfind("%AI5_EndLayer");
    if (beginContent == std::string_view::npos || endContent == std::string_view::npos || endContent <= beginContent) {
        error = L"Illustrator 私有数据没有可转换的图层内容";
        return false;
    }

    RgbColor fill{0.0, 0.0, 0.0};
    RgbColor stroke{0.0, 0.0, 0.0};
    double lineWidth = 1.0;
    std::optional<GradientPaint> activeGradient;
    std::vector<std::string> path;
    std::vector<std::string> compoundPath;
    bool compound = false;
    std::string content;

    const auto append = [&](std::string_view text) {
        if (!content.empty()) content.push_back('\n');
        content.append(text.data(), text.size());
    };

    const auto emitFill = [&](std::vector<std::string>& commands, bool evenOdd) {
        if (commands.empty()) return;
        const AiRectF bounds = BoundsFromPath(commands);
        if (!bounds.Valid()) { commands.clear(); activeGradient.reset(); return; }
        const std::string joined = JoinPath(commands);
        if (activeGradient) {
            const auto found = gradients.find(activeGradient->name);
            if (found != gradients.end() && found->second.colors.size() >= 2u) {
                const std::size_t patternIndex = out.patterns.size() + 1u;
                out.patterns.push_back(GradientPattern{bounds, activeGradient->angleDegrees,
                    found->second.colors.front(), found->second.colors[1u]});
                append("q /Pattern cs /P" + std::to_string(patternIndex) + " scn\n" + joined +
                    "\n" + (evenOdd ? "f*" : "f") + "\nQ");
            } else {
                append(PdfNumber(fill.r) + " " + PdfNumber(fill.g) + " " + PdfNumber(fill.b) +
                    " rg\n" + joined + "\n" + (evenOdd ? "f*" : "f"));
            }
        } else {
            append(PdfNumber(fill.r) + " " + PdfNumber(fill.g) + " " + PdfNumber(fill.b) +
                " rg\n" + joined + "\n" + (evenOdd ? "f*" : "f"));
        }
        out.artwork = UnionRect(out.artwork, bounds);
        ++out.pathCount;
        commands.clear();
        activeGradient.reset();
    };

    const auto emitStroke = [&](std::vector<std::string>& commands) {
        if (commands.empty()) return;
        const AiRectF bounds = BoundsFromPath(commands);
        if (!bounds.Valid()) { commands.clear(); return; }
        append(PdfNumber(stroke.r) + " " + PdfNumber(stroke.g) + " " + PdfNumber(stroke.b) +
            " RG\n" + PdfNumber(lineWidth) + " w\n" + JoinPath(commands) + "\nS");
        out.artwork = UnionRect(out.artwork, bounds);
        ++out.pathCount;
        commands.clear();
    };

    lineStart = beginContent;
    while (lineStart < endContent) {
        std::size_t lineEnd = source.find_first_of("\r\n", lineStart);
        if (lineEnd == std::string_view::npos || lineEnd > endContent) lineEnd = endContent;
        const std::string_view line = Trim(source.substr(lineStart, lineEnd - lineStart));
        lineStart = lineEnd + 1u;
        if (line.empty() || line.front() == '%') continue;

        if (line == "*u") {
            compound = true;
            compoundPath.clear();
            path.clear();
            continue;
        }
        if (line == "*U") {
            emitFill(compoundPath, true);
            compound = false;
            compoundPath.clear();
            path.clear();
            continue;
        }
        if (line == "u") { append("q"); continue; }
        if (line == "U") { append("Q"); continue; }

        auto& target = compound ? compoundPath : path;
        const auto values = ParseNumbers(line);
        auto addPathOperator = [&](std::string_view op, std::size_t needed) {
            if (!EndsWithOperator(line, op) || values.size() < needed) return false;
            std::string command;
            for (std::size_t i = 0; i < needed; ++i) {
                if (i) command.push_back(' ');
                command += PdfNumber(values[i]);
            }
            command += " ";
            command += op;
            target.push_back(std::move(command));
            return true;
        };
        if (addPathOperator("m", 2u) || addPathOperator("l", 2u) || addPathOperator("c", 6u) ||
            addPathOperator("v", 4u) || addPathOperator("y", 4u)) continue;
        if (line == "h") { target.emplace_back("h"); continue; }

        if (EndsWithOperator(line, "Xa") && values.size() >= 3u) {
            fill = RgbColor{std::clamp(values[values.size() - 3u], 0.0, 1.0),
                std::clamp(values[values.size() - 2u], 0.0, 1.0),
                std::clamp(values.back(), 0.0, 1.0)};
            continue;
        }
        if (EndsWithOperator(line, "XA") && values.size() >= 3u) {
            stroke = RgbColor{std::clamp(values[values.size() - 3u], 0.0, 1.0),
                std::clamp(values[values.size() - 2u], 0.0, 1.0),
                std::clamp(values.back(), 0.0, 1.0)};
            continue;
        }
        if (EndsWithOperator(line, "rg") && values.size() >= 3u) {
            fill = RgbColor{std::clamp(values[0], 0.0, 1.0), std::clamp(values[1], 0.0, 1.0),
                std::clamp(values[2], 0.0, 1.0)};
            continue;
        }
        if (EndsWithOperator(line, "RG") && values.size() >= 3u) {
            stroke = RgbColor{std::clamp(values[0], 0.0, 1.0), std::clamp(values[1], 0.0, 1.0),
                std::clamp(values[2], 0.0, 1.0)};
            continue;
        }
        if (EndsWithOperator(line, "g") && !values.empty()) {
            const double gray = std::clamp(values[0], 0.0, 1.0);
            fill = RgbColor{gray, gray, gray};
            continue;
        }
        if (EndsWithOperator(line, "G") && !values.empty()) {
            const double gray = std::clamp(values[0], 0.0, 1.0);
            stroke = RgbColor{gray, gray, gray};
            continue;
        }
        if (EndsWithOperator(line, "k") && values.size() >= 4u) {
            const double c = std::clamp(values[0], 0.0, 1.0);
            const double m = std::clamp(values[1], 0.0, 1.0);
            const double y = std::clamp(values[2], 0.0, 1.0);
            const double k = std::clamp(values[3], 0.0, 1.0);
            fill = RgbColor{1.0 - std::min(1.0, c + k), 1.0 - std::min(1.0, m + k),
                1.0 - std::min(1.0, y + k)};
            continue;
        }
        if (EndsWithOperator(line, "K") && values.size() >= 4u) {
            const double c = std::clamp(values[0], 0.0, 1.0);
            const double m = std::clamp(values[1], 0.0, 1.0);
            const double y = std::clamp(values[2], 0.0, 1.0);
            const double k = std::clamp(values[3], 0.0, 1.0);
            stroke = RgbColor{1.0 - std::min(1.0, c + k), 1.0 - std::min(1.0, m + k),
                1.0 - std::min(1.0, y + k)};
            continue;
        }
        if (EndsWithOperator(line, "w") && !values.empty()) {
            lineWidth = std::max(0.0, values[0]);
            continue;
        }
        if (EndsWithOperator(line, "cm") && values.size() >= 6u) {
            append(PdfNumber(values[0]) + " " + PdfNumber(values[1]) + " " + PdfNumber(values[2]) +
                " " + PdfNumber(values[3]) + " " + PdfNumber(values[4]) + " " + PdfNumber(values[5]) + " cm");
            continue;
        }
        if (EndsWithOperator(line, "Bg")) {
            const auto named = ParseParenthesized(line, 0u);
            if (named) {
                const auto suffixNumbers = ParseNumbers(line.substr(named->second));
                // Illustrator Bg: flag (name) type originX originY angle ...
                const double angle = suffixNumbers.size() >= 3u ? suffixNumbers[2u] : 0.0;
                activeGradient = GradientPaint{named->first, angle};
            }
            continue;
        }

        if (line == "f" || line == "F") {
            if (!compound) emitFill(path, false);
            continue;
        }
        if (line == "s" || line == "S") {
            if (!compound) emitStroke(path);
            continue;
        }
        if (line == "b" || line == "B") {
            if (!compound) {
                // PDFium editability is more important than preserving an exotic
                // mixed-paint operator as a single opaque object. Emit the fill
                // path; stroke-only Illustrator art is handled by s/S above.
                emitFill(path, false);
            }
            continue;
        }
        if (line == "n" || line == "N") {
            if (!compound) path.clear();
            continue;
        }
    }

    if (!compound && !path.empty()) path.clear();
    if (out.pathCount == 0u || content.empty()) {
        error = L"Illustrator 私有数据已解压，但没有识别到可编辑矢量路径";
        return false;
    }
    out.content = std::move(content);
    return true;
}

std::vector<std::uint8_t> BuildPdf(const NativeParseResult& parsed, bool fitArtworkForPreview) {
    std::vector<std::string> objects;
    auto addObject = [&](std::string data) -> std::size_t {
        objects.push_back(std::move(data));
        return objects.size();
    };

    addObject("<< /Type /Catalog /Pages 2 0 R >>");
    addObject(""); // /Pages patched after the Page object is allocated.

    std::vector<std::pair<std::size_t, std::size_t>> patternObjects;
    for (std::size_t i = 0; i < parsed.patterns.size(); ++i) {
        const auto& pattern = parsed.patterns[i];
        const double cx = (static_cast<double>(pattern.bounds.left) + pattern.bounds.right) * 0.5;
        const double cy = (static_cast<double>(pattern.bounds.bottom) + pattern.bounds.top) * 0.5;
        // Illustrator's angle uses the opposite Y convention from PDF. Negating
        // it makes -90 degrees run from the bottom stop to the top stop, matching
        // the original Illustrator gradient and the shipped Qiewer SVG.
        const double radians = -pattern.angleDegrees * 3.14159265358979323846 / 180.0;
        const double dx = std::cos(radians);
        const double dy = std::sin(radians);
        const double half = std::fabs(dx) * (pattern.bounds.right - pattern.bounds.left) * 0.5 +
            std::fabs(dy) * (pattern.bounds.top - pattern.bounds.bottom) * 0.5;
        const double x0 = cx - dx * half;
        const double y0 = cy - dy * half;
        const double x1 = cx + dx * half;
        const double y1 = cy + dy * half;
        const std::size_t shading = addObject(
            "<< /ShadingType 2 /ColorSpace /DeviceRGB /Coords [" + PdfNumber(x0) + " " + PdfNumber(y0) +
            " " + PdfNumber(x1) + " " + PdfNumber(y1) + "] /Function << /FunctionType 2 /Domain [0 1] /C0 [" +
            PdfNumber(pattern.start.r) + " " + PdfNumber(pattern.start.g) + " " + PdfNumber(pattern.start.b) +
            "] /C1 [" + PdfNumber(pattern.end.r) + " " + PdfNumber(pattern.end.g) + " " + PdfNumber(pattern.end.b) +
            "] /N 1 >> /Extend [true true] >>");
        const std::size_t patternObject = addObject(
            "<< /Type /Pattern /PatternType 2 /Shading " + std::to_string(shading) + " 0 R >>");
        patternObjects.emplace_back(i + 1u, patternObject);
    }

    std::string formResources = "<< /ProcSet [/PDF] /Pattern <<";
    for (const auto& [index, object] : patternObjects)
        formResources += " /P" + std::to_string(index) + " " + std::to_string(object) + " 0 R";
    formResources += " >> >>";
    const std::size_t formResourcesObject = addObject(std::move(formResources));

    // Put recovered artwork inside one Form XObject rather than flattening it
    // directly into the page stream. PDFium then exposes a real Group object at
    // the page level and the recovered paths as its children, so selection,
    // group export, visibility isolation and subtree bounds keep using the same
    // code path as normal Illustrator PDF Forms.
    const std::size_t formObject = addObject(
        "<< /Type /XObject /Subtype /Form /FormType 1 /BBox [" + PdfNumber(parsed.artwork.left) + " " +
        PdfNumber(parsed.artwork.bottom) + " " + PdfNumber(parsed.artwork.right) + " " + PdfNumber(parsed.artwork.top) +
        "] /Resources " + std::to_string(formResourcesObject) + " 0 R /Length " +
        std::to_string(parsed.content.size()) + " >>\nstream\n" + parsed.content + "\nendstream");

    const std::string pageContent = "q\n/AI0 Do\nQ";
    const std::size_t pageContentObject = addObject(
        "<< /Length " + std::to_string(pageContent.size()) + " >>\nstream\n" + pageContent + "\nendstream");
    const std::size_t pageResourcesObject = addObject(
        "<< /ProcSet [/PDF] /XObject << /AI0 " + std::to_string(formObject) + " 0 R >> >>");

    // Preview PDFs must expose the recovered artwork itself as the physical
    // page.  Keeping the full artboard/workspace only in MediaBox makes some
    // renderers ignore CropBox and re-introduce a huge blank margin.  The
    // editor build still keeps the union workspace so off-artboard vectors
    // remain pannable/editable.
    const AiRectF workspace = fitArtworkForPreview
        ? parsed.artwork
        : UnionRect(parsed.artboard, parsed.artwork);
    const AiRectF crop = fitArtworkForPreview ? parsed.artwork : parsed.artboard;
    const std::size_t pageObject = addObject(
        "<< /Type /Page /Parent 2 0 R /MediaBox [" + PdfNumber(workspace.left) + " " +
        PdfNumber(workspace.bottom) + " " + PdfNumber(workspace.right) + " " + PdfNumber(workspace.top) +
        "] /CropBox [" + PdfNumber(crop.left) + " " + PdfNumber(crop.bottom) + " " +
        PdfNumber(crop.right) + " " + PdfNumber(crop.top) + "] /ArtBox [" +
        PdfNumber(fitArtworkForPreview ? parsed.artwork.left : parsed.artboard.left) + " " +
        PdfNumber(fitArtworkForPreview ? parsed.artwork.bottom : parsed.artboard.bottom) + " " +
        PdfNumber(fitArtworkForPreview ? parsed.artwork.right : parsed.artboard.right) + " " +
        PdfNumber(fitArtworkForPreview ? parsed.artwork.top : parsed.artboard.top) + "] /Resources " +
        std::to_string(pageResourcesObject) + " 0 R /Contents " + std::to_string(pageContentObject) + " 0 R >>");
    objects[1u] = "<< /Type /Pages /Count 1 /Kids [" + std::to_string(pageObject) + " 0 R] >>";

    std::string pdf = "%PDF-1.7\n%\xE2\xE3\xCF\xD3\n";
    std::vector<std::size_t> offsets(objects.size() + 1u, 0u);
    for (std::size_t i = 0; i < objects.size(); ++i) {
        offsets[i + 1u] = pdf.size();
        pdf += std::to_string(i + 1u) + " 0 obj\n" + objects[i] + "\nendobj\n";
    }
    const std::size_t xref = pdf.size();
    pdf += "xref\n0 " + std::to_string(objects.size() + 1u) + "\n0000000000 65535 f \n";
    for (std::size_t i = 1u; i < offsets.size(); ++i) {
        std::ostringstream offset;
        offset.imbue(std::locale::classic());
        offset << std::setw(10) << std::setfill('0') << offsets[i];
        pdf += offset.str() + " 00000 n \n";
    }
    pdf += "trailer\n<< /Size " + std::to_string(objects.size() + 1u) + " /Root 1 0 R >>\nstartxref\n" +
        std::to_string(xref) + "\n%%EOF\n";
    return std::vector<std::uint8_t>(pdf.begin(), pdf.end());
}

} // namespace

bool BuildNativeIllustratorPdf(const std::wstring& path, AiNativePdfResult& out, std::wstring& error,
    bool fitArtworkForPreview) {
    out = {};
    error.clear();
    std::vector<std::uint8_t> privateData;
    bool usedZstd = false;
    if (!ExtractPrivatePostScript(path, privateData, usedZstd, error)) return false;
    if (privateData.empty()) {
        error = L"Illustrator 私有矢量数据为空";
        return false;
    }
    const std::string_view source(reinterpret_cast<const char*>(privateData.data()), privateData.size());
    NativeParseResult parsed;
    if (!TranslatePrivatePostScript(source, parsed, error)) return false;
    out.pdfBytes = BuildPdf(parsed, fitArtworkForPreview);
    out.artboardBounds = parsed.artboard;
    out.artworkBounds = parsed.artwork;
    out.pathCount = parsed.pathCount;
    out.usedZstdPrivateData = usedZstd;
    if (!out.Valid()) {
        out = {};
        error = L"Illustrator 私有矢量转换结果无效";
        return false;
    }
    return true;
}

} // namespace qiewer::aiedit
