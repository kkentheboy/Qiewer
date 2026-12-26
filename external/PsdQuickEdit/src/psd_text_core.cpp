#include "psd_text_core.h"
#include "psd_viewport_compositor.h"

#include "../../../src/performance_metrics.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <limits>
#include <locale>
#include <set>
#include <sstream>
#include <stdexcept>
#include <span>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <unordered_set>

namespace psdtext {
namespace {

[[noreturn]] void fail(const std::string& message) {
    throw std::runtime_error(message);
}

bool rangeWithin(std::size_t size, std::size_t offset, std::uint64_t length) noexcept {
    return offset <= size && length <= static_cast<std::uint64_t>(size - offset);
}

std::size_t checkedRangeEnd(std::size_t size, std::size_t offset, std::uint64_t length, const char* message) {
    if (!rangeWithin(size, offset, length)) fail(message);
    return offset + static_cast<std::size_t>(length);
}

uint16_t be16(const std::vector<uint8_t>& d, std::size_t o) {
    if (!rangeWithin(d.size(), o, 2u)) fail("Unexpected end of PSD while reading uint16.");
    return static_cast<uint16_t>((static_cast<uint16_t>(d[o]) << 8) | d[o + 1]);
}

int16_t bei16(const std::vector<uint8_t>& d, std::size_t o) {
    return static_cast<int16_t>(be16(d, o));
}

uint32_t be32(const std::vector<uint8_t>& d, std::size_t o) {
    if (!rangeWithin(d.size(), o, 4u)) fail("Unexpected end of PSD while reading uint32.");
    return (static_cast<uint32_t>(d[o]) << 24) |
           (static_cast<uint32_t>(d[o + 1]) << 16) |
           (static_cast<uint32_t>(d[o + 2]) << 8) |
           static_cast<uint32_t>(d[o + 3]);
}

int32_t bei32(const std::vector<uint8_t>& d, std::size_t o) {
    return static_cast<int32_t>(be32(d, o));
}

uint64_t be64(const std::vector<uint8_t>& d, std::size_t o) {
    if (!rangeWithin(d.size(), o, 8u)) fail("Unexpected end of PSD while reading uint64.");
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v = (v << 8) | d[o + static_cast<std::size_t>(i)];
    return v;
}

double beDouble(const std::vector<uint8_t>& d, std::size_t o) {
    if (!rangeWithin(d.size(), o, 8u)) fail("Unexpected end of PSD while reading double.");
    uint64_t bits = be64(d, o);
    double v = 0.0;
    static_assert(sizeof(v) == sizeof(bits));
    std::memcpy(&v, &bits, sizeof(v));
    return v;
}

void append16(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xff));
    out.push_back(static_cast<uint8_t>(v & 0xff));
}

void append32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xff));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xff));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xff));
    out.push_back(static_cast<uint8_t>(v & 0xff));
}

void append64(std::vector<uint8_t>& out, uint64_t v) {
    for (int s = 56; s >= 0; s -= 8) out.push_back(static_cast<uint8_t>((v >> s) & 0xff));
}

void patch32(std::vector<uint8_t>& d, std::size_t o, uint32_t v) {
    if (!rangeWithin(d.size(), o, 4u)) fail("Internal patch32 out of range.");
    d[o] = static_cast<uint8_t>((v >> 24) & 0xff);
    d[o + 1] = static_cast<uint8_t>((v >> 16) & 0xff);
    d[o + 2] = static_cast<uint8_t>((v >> 8) & 0xff);
    d[o + 3] = static_cast<uint8_t>(v & 0xff);
}

void patch64(std::vector<uint8_t>& d, std::size_t o, uint64_t v) {
    if (!rangeWithin(d.size(), o, 8u)) fail("Internal patch64 out of range.");
    for (int s = 56, i = 0; s >= 0; s -= 8, ++i) {
        d[o + static_cast<std::size_t>(i)] = static_cast<uint8_t>((v >> s) & 0xff);
    }
}

std::size_t paddingFor(std::size_t dataSize, std::size_t alignment) {
    if (alignment <= 1) return 0;
    return (alignment - (dataSize % alignment)) % alignment;
}


std::vector<uint8_t> slice(const std::vector<uint8_t>& d, std::size_t a, std::size_t b) {
    if (a > b || b > d.size()) fail("Internal PSD slice out of range.");
    return {d.begin() + static_cast<std::ptrdiff_t>(a), d.begin() + static_cast<std::ptrdiff_t>(b)};
}

bool asciiAt(const std::vector<uint8_t>& d, std::size_t o, std::string_view s) {
    if (!rangeWithin(d.size(), o, s.size())) return false;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (d[o + i] != static_cast<uint8_t>(s[i])) return false;
    }
    return true;
}

std::optional<std::size_t> findAscii(const std::vector<uint8_t>& d, std::string_view s, std::size_t start = 0) {
    if (s.empty() || start > d.size() || s.size() > d.size() - start) return std::nullopt;
    for (std::size_t i = start; i + s.size() <= d.size(); ++i) {
        if (asciiAt(d, i, s)) return i;
    }
    return std::nullopt;
}

std::array<uint8_t, 256> naturalCubicCurveLut(
    std::vector<std::pair<uint16_t, uint16_t>> points) {
    // Photoshop stores curve points as (output, input).  psd-tools' current
    // compositor uses a natural cubic spline for Curves; mirror that small,
    // dependency-free here so renderer deltas pass through the same adjustment
    // instead of subtracting pre-adjustment pixels from Photoshop's merged image.
    std::array<uint8_t, 256> lut{};
    if (points.size() < 2) {
        for (int i = 0; i < 256; ++i) lut[static_cast<std::size_t>(i)] = static_cast<uint8_t>(i);
        return lut;
    }

    std::sort(points.begin(), points.end(), [](const auto& a, const auto& b) {
        return a.second < b.second;
    });
    points.erase(std::unique(points.begin(), points.end(), [](const auto& a, const auto& b) {
        return a.second == b.second;
    }), points.end());
    if (points.size() < 2) {
        for (int i = 0; i < 256; ++i) lut[static_cast<std::size_t>(i)] = static_cast<uint8_t>(i);
        return lut;
    }

    const std::size_t n = points.size();
    std::vector<double> x(n), y(n), y2(n, 0.0), u(n, 0.0);
    for (std::size_t i = 0; i < n; ++i) {
        x[i] = points[i].second;
        y[i] = points[i].first;
    }
    // Natural spline boundary conditions: second derivative = 0 at endpoints.
    for (std::size_t i = 1; i + 1 < n; ++i) {
        const double h0 = x[i] - x[i - 1];
        const double h1 = x[i + 1] - x[i];
        const double span = x[i + 1] - x[i - 1];
        if (h0 <= 0.0 || h1 <= 0.0 || span <= 0.0) continue;
        const double sig = h0 / span;
        const double p = sig * y2[i - 1] + 2.0;
        y2[i] = (sig - 1.0) / p;
        const double d = (y[i + 1] - y[i]) / h1 - (y[i] - y[i - 1]) / h0;
        u[i] = (6.0 * d / span - sig * u[i - 1]) / p;
    }
    for (std::size_t k = n - 1; k-- > 0;) {
        y2[k] = y2[k] * y2[k + 1] + u[k];
    }

    for (int q = 0; q < 256; ++q) {
        const double xv = static_cast<double>(q);
        if (xv <= x.front()) {
            lut[static_cast<std::size_t>(q)] = static_cast<uint8_t>(std::clamp(std::lround(y.front()), 0l, 255l));
            continue;
        }
        if (xv >= x.back()) {
            lut[static_cast<std::size_t>(q)] = static_cast<uint8_t>(std::clamp(std::lround(y.back()), 0l, 255l));
            continue;
        }
        auto it = std::upper_bound(x.begin(), x.end(), xv);
        std::size_t hi = static_cast<std::size_t>(it - x.begin());
        std::size_t lo = hi - 1;
        const double h = x[hi] - x[lo];
        const double a = (x[hi] - xv) / h;
        const double b = (xv - x[lo]) / h;
        const double value =
            a * y[lo] + b * y[hi] +
            ((a * a * a - a) * y2[lo] + (b * b * b - b) * y2[hi]) * (h * h) / 6.0;
        lut[static_cast<std::size_t>(q)] = static_cast<uint8_t>(
            std::clamp(std::lround(value), 0l, 255l));
    }
    return lut;
}

bool parseCurvesAdjustment(const std::vector<uint8_t>& data, CurvesAdjustmentInfo& out) {
    if (data.size() < 7) return false;
    const bool isMap = data[0] != 0;
    const uint16_t version = be16(data, 1);
    const uint32_t countMap = be32(data, 3);
    if (version != 1 && version != 4) return false;

    std::size_t p = 7;
    std::vector<std::vector<std::pair<uint16_t, uint16_t>>> primary;
    uint32_t bitmapCount = 0;
    for (uint32_t bits = countMap; bits != 0; bits >>= 1u) bitmapCount += bits & 1u;
    const uint32_t count = version == 1 ? bitmapCount : countMap;
    if (count == 0 || count > 32) return false;

    if (isMap) {
        if (p + static_cast<std::size_t>(count) * 256u > data.size()) return false;
        for (uint32_t c = 0; c < count; ++c) {
            std::vector<std::pair<uint16_t, uint16_t>> pts;
            pts.reserve(256);
            for (uint16_t x = 0; x < 256; ++x) {
                pts.emplace_back(data[p++], x);
            }
            primary.push_back(std::move(pts));
        }
    } else {
        for (uint32_t c = 0; c < count; ++c) {
            if (p + 2 > data.size()) return false;
            const uint16_t pointCount = be16(data, p); p += 2;
            if (pointCount < 2 || pointCount > 19 || p + static_cast<std::size_t>(pointCount) * 4u > data.size()) {
                return false;
            }
            std::vector<std::pair<uint16_t, uint16_t>> pts;
            pts.reserve(pointCount);
            for (uint16_t i = 0; i < pointCount; ++i) {
                const uint16_t output = be16(data, p); p += 2;
                const uint16_t input = be16(data, p); p += 2;
                pts.emplace_back(output, input);
            }
            primary.push_back(std::move(pts));
        }
    }

    // Version-1 data commonly carries a Crv<space> extra marker containing
    // explicit channel ids. Prefer it, because it removes bitmap-order ambiguity.
    bool usedExtra = false;
    if (version == 1 && p + 10 <= data.size() && asciiAt(data, p, "Crv ")) {
        p += 4;
        const uint16_t extraVersion = be16(data, p); p += 2;
        const uint32_t extraCount = be32(data, p); p += 4;
        if ((extraVersion == 3 || extraVersion == 4) && extraCount <= 32) {
            for (uint32_t i = 0; i < extraCount; ++i) {
                if (p + 4 > data.size()) break;
                const uint16_t channelId = be16(data, p); p += 2;
                const uint16_t pointCount = be16(data, p); p += 2;
                if (pointCount < 2 || pointCount > 256 || p + static_cast<std::size_t>(pointCount) * 4u > data.size()) break;
                std::vector<std::pair<uint16_t, uint16_t>> pts;
                pts.reserve(pointCount);
                for (uint16_t k = 0; k < pointCount; ++k) {
                    const uint16_t output = be16(data, p); p += 2;
                    const uint16_t input = be16(data, p); p += 2;
                    pts.emplace_back(output, input);
                }
                if (channelId < 4) {
                    out.lut[channelId] = naturalCubicCurveLut(std::move(pts));
                    out.has_lut[channelId] = true;
                    usedExtra = true;
                }
            }
        }
    }

    if (!usedExtra) {
        // Primary order starts with composite/master, then active channels.
        for (std::size_t i = 0; i < primary.size() && i < 4; ++i) {
            out.lut[i] = naturalCubicCurveLut(std::move(primary[i]));
            out.has_lut[i] = true;
        }
    }
    out.valid = std::any_of(out.has_lut.begin(), out.has_lut.end(), [](bool v) { return v; });
    return out.valid;
}

bool isWs(uint8_t c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\0';
}

std::size_t skipWs(const std::vector<uint8_t>& d, std::size_t p, std::size_t end) {
    end = std::min(end, d.size());
    while (p < end && isWs(d[p])) ++p;
    return p;
}

std::optional<std::pair<std::size_t, std::size_t>> literalContentRange(
    const std::vector<uint8_t>& d, std::size_t openParen, std::size_t end) {
    if (openParen >= d.size() || d[openParen] != '(') return std::nullopt;
    int depth = 1;
    bool escaped = false;
    for (std::size_t i = openParen + 1; i < std::min(end, d.size()); ++i) {
        uint8_t c = d[i];
        if (escaped) { escaped = false; continue; }
        if (c == '\\') { escaped = true; continue; }
        if (c == '(') { ++depth; continue; }
        if (c == ')') {
            --depth;
            if (depth == 0) return std::pair{openParen + 1, i};
        }
    }
    return std::nullopt;
}

std::size_t skipLiteral(const std::vector<uint8_t>& d, std::size_t openParen, std::size_t end) {
    auto r = literalContentRange(d, openParen, end);
    return r ? r->second + 1 : std::min(end, d.size());
}

std::optional<std::size_t> matchingArrayEnd(const std::vector<uint8_t>& d, std::size_t open, std::size_t end) {
    if (open >= d.size() || d[open] != '[') return std::nullopt;
    int depth = 1;
    for (std::size_t i = open + 1; i < std::min(end, d.size()); ) {
        if (d[i] == '(') { i = skipLiteral(d, i, end); continue; }
        if (d[i] == '[') { ++depth; ++i; continue; }
        if (d[i] == ']') {
            --depth; ++i;
            if (depth == 0) return i;
            continue;
        }
        ++i;
    }
    return std::nullopt;
}

std::optional<std::size_t> matchingDictionaryEnd(
    const std::vector<uint8_t>& d, std::size_t open, std::size_t end) {
    end = std::min(end, d.size());
    if (open + 1 >= end || !asciiAt(d, open, "<<")) return std::nullopt;
    int depth = 1;
    for (std::size_t i = open + 2; i < end; ) {
        if (d[i] == '(') { i = skipLiteral(d, i, end); continue; }
        if (i + 1 < end && asciiAt(d, i, "<<")) { ++depth; i += 2; continue; }
        if (i + 1 < end && asciiAt(d, i, ">>")) {
            --depth;
            i += 2;
            if (depth == 0) return i;
            continue;
        }
        ++i;
    }
    return std::nullopt;
}

bool isPsDelimiter(uint8_t c) {
    return isWs(c) || c == '/' || c == '[' || c == ']' ||
           c == '<' || c == '>' || c == '(' || c == ')';
}

std::optional<std::size_t> findExactPsKey(
    const std::vector<uint8_t>& d,
    std::string_view key,
    std::size_t start,
    std::size_t end) {
    end = std::min(end, d.size());
    std::size_t search = start;
    while (search < end) {
        auto p = findAscii(d, key, search);
        if (!p || *p >= end) return std::nullopt;
        const std::size_t after = *p + key.size();
        if (after <= end && (after == end || isPsDelimiter(d[after]))) return p;
        search = *p + 1;
    }
    return std::nullopt;
}

std::optional<int32_t> parseIntAfterKey(
    const std::vector<uint8_t>& d,
    std::string_view key,
    std::size_t start,
    std::size_t end) {
    auto k = findExactPsKey(d, key, start, end);
    if (!k) return std::nullopt;
    std::size_t p = skipWs(d, *k + key.size(), end);
    if (p >= end) return std::nullopt;
    bool neg = false;
    if (d[p] == '-') { neg = true; ++p; }
    if (p >= end || d[p] < '0' || d[p] > '9') return std::nullopt;
    int64_t value = 0;
    while (p < end && d[p] >= '0' && d[p] <= '9') {
        value = value * 10 + (d[p] - '0');
        if (value > static_cast<int64_t>(std::numeric_limits<int32_t>::max()) + 1) return std::nullopt;
        ++p;
    }
    if (neg) value = -value;
    if (value < std::numeric_limits<int32_t>::min() || value > std::numeric_limits<int32_t>::max()) {
        return std::nullopt;
    }
    return static_cast<int32_t>(value);
}

std::optional<double> parseDoubleAfterKey(
    const std::vector<uint8_t>& d,
    std::string_view key,
    std::size_t start,
    std::size_t end) {
    auto k = findExactPsKey(d, key, start, end);
    if (!k) return std::nullopt;
    std::size_t p = skipWs(d, *k + key.size(), end);
    if (p >= end) return std::nullopt;
    std::size_t q = p;
    while (q < end && !isPsDelimiter(d[q])) ++q;
    if (q == p) return std::nullopt;
    std::string token(reinterpret_cast<const char*>(d.data() + p), q - p);
    char* tail = nullptr;
    const double value = std::strtod(token.c_str(), &tail);
    if (tail == token.c_str() || (tail && *tail != '\0') || !std::isfinite(value)) return std::nullopt;
    return value;
}

std::optional<bool> parseBoolAfterKey(
    const std::vector<uint8_t>& d,
    std::string_view key,
    std::size_t start,
    std::size_t end) {
    auto k = findExactPsKey(d, key, start, end);
    if (!k) return std::nullopt;
    std::size_t p = skipWs(d, *k + key.size(), end);
    if (p + 4 <= end && asciiAt(d, p, "true") &&
        (p + 4 == end || isPsDelimiter(d[p + 4]))) return true;
    if (p + 5 <= end && asciiAt(d, p, "false") &&
        (p + 5 == end || isPsDelimiter(d[p + 5]))) return false;
    return std::nullopt;
}

std::vector<double> parseNumberArrayAfterKey(
    const std::vector<uint8_t>& d,
    std::string_view key,
    std::size_t start,
    std::size_t end) {
    std::vector<double> values;
    auto k = findExactPsKey(d, key, start, end);
    if (!k) return values;
    std::size_t p = skipWs(d, *k + key.size(), end);
    if (p >= end || d[p] != '[') return values;
    auto arrEnd = matchingArrayEnd(d, p, end);
    if (!arrEnd) return values;
    ++p;
    while (p + 1 < *arrEnd) {
        p = skipWs(d, p, *arrEnd - 1);
        if (p >= *arrEnd - 1) break;
        std::size_t q = p;
        while (q < *arrEnd - 1 && !isPsDelimiter(d[q])) ++q;
        if (q == p) { ++p; continue; }
        std::string token(reinterpret_cast<const char*>(d.data() + p), q - p);
        char* tail = nullptr;
        const double value = std::strtod(token.c_str(), &tail);
        if (tail != token.c_str() && tail && *tail == '\0' && std::isfinite(value)) {
            values.push_back(value);
        }
        p = q;
    }
    return values;
}

std::vector<uint8_t> unescapePsLiteral(const std::vector<uint8_t>& d, std::size_t a, std::size_t b) {
    std::vector<uint8_t> out;
    for (std::size_t i = a; i < b; ++i) {
        uint8_t c = d[i];
        if (c != '\\' || i + 1 >= b) { out.push_back(c); continue; }
        uint8_t n = d[++i];
        switch (n) {
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case '\n': break;
            case '\r': if (i + 1 < b && d[i + 1] == '\n') ++i; break;
            default:
                if (n >= '0' && n <= '7') {
                    int value = n - '0';
                    int count = 1;
                    while (count < 3 && i + 1 < b && d[i + 1] >= '0' && d[i + 1] <= '7') {
                        value = value * 8 + (d[++i] - '0');
                        ++count;
                    }
                    out.push_back(static_cast<uint8_t>(value & 0xff));
                } else {
                    out.push_back(n);
                }
                break;
        }
    }
    return out;
}

std::vector<uint8_t> escapePsLiteral(const std::vector<uint8_t>& raw) {
    std::vector<uint8_t> out;
    out.reserve(raw.size() + 16);
    for (uint8_t c : raw) {
        if (c == '(' || c == ')' || c == '\\') out.push_back('\\');
        out.push_back(c);
    }
    return out;
}

bool decodeUtf8(const std::string& s, std::u16string& out) {
    out.clear();
    for (std::size_t i = 0; i < s.size();) {
        uint32_t cp = 0;
        uint8_t c = static_cast<uint8_t>(s[i]);
        std::size_t n = 0;
        if (c < 0x80) { cp = c; n = 1; }
        else if ((c & 0xe0) == 0xc0) { cp = c & 0x1f; n = 2; }
        else if ((c & 0xf0) == 0xe0) { cp = c & 0x0f; n = 3; }
        else if ((c & 0xf8) == 0xf0) { cp = c & 0x07; n = 4; }
        else return false;
        if (i + n > s.size()) return false;
        for (std::size_t j = 1; j < n; ++j) {
            uint8_t cc = static_cast<uint8_t>(s[i + j]);
            if ((cc & 0xc0) != 0x80) return false;
            cp = (cp << 6) | (cc & 0x3f);
        }
        if ((n == 2 && cp < 0x80) || (n == 3 && cp < 0x800) || (n == 4 && cp < 0x10000) || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) return false;
        if (cp <= 0xffff) out.push_back(static_cast<char16_t>(cp));
        else {
            cp -= 0x10000;
            out.push_back(static_cast<char16_t>(0xd800 + (cp >> 10)));
            out.push_back(static_cast<char16_t>(0xdc00 + (cp & 0x3ff)));
        }
        i += n;
    }
    return true;
}

std::string encodeUtf8(const std::u16string& s) {
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        uint32_t cp = s[i];
        if (cp >= 0xd800 && cp <= 0xdbff && i + 1 < s.size()) {
            uint32_t lo = s[i + 1];
            if (lo >= 0xdc00 && lo <= 0xdfff) {
                cp = 0x10000 + ((cp - 0xd800) << 10) + (lo - 0xdc00);
                ++i;
            }
        }
        if (cp < 0x80) out.push_back(static_cast<char>(cp));
        else if (cp < 0x800) {
            out.push_back(static_cast<char>(0xc0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
        } else if (cp < 0x10000) {
            out.push_back(static_cast<char>(0xe0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
        } else {
            out.push_back(static_cast<char>(0xf0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3f)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
        }
    }
    return out;
}

std::u16string decodeUtf16Be(const std::vector<uint8_t>& raw, bool* hadBom = nullptr) {
    std::size_t p = 0;
    bool bom = raw.size() >= 2 && raw[0] == 0xfe && raw[1] == 0xff;
    if (bom) p = 2;
    if (hadBom) *hadBom = bom;
    std::u16string out;
    for (; p + 1 < raw.size(); p += 2) out.push_back(static_cast<char16_t>((raw[p] << 8) | raw[p + 1]));
    return out;
}

std::vector<uint8_t> encodeUtf16Be(const std::u16string& s, bool bom) {
    std::vector<uint8_t> out;
    out.reserve(s.size() * 2 + (bom ? 2 : 0));
    if (bom) { out.push_back(0xfe); out.push_back(0xff); }
    for (char16_t ch : s) {
        uint16_t u = static_cast<uint16_t>(ch);
        out.push_back(static_cast<uint8_t>((u >> 8) & 0xff));
        out.push_back(static_cast<uint8_t>(u & 0xff));
    }
    return out;
}

std::string latin1ToUtf8(const std::string& s) {
    std::string out;
    for (unsigned char c : s) {
        if (c < 0x80) out.push_back(static_cast<char>(c));
        else {
            out.push_back(static_cast<char>(0xc0 | (c >> 6)));
            out.push_back(static_cast<char>(0x80 | (c & 0x3f)));
        }
    }
    return out;
}

bool psbEightByteLengthKey(const std::string& key) {
    static const std::set<std::string> keys = {
        "LMsk", "Lr16", "Lr32", "Layr", "Mt16", "Mt32", "Mtrn",
        "Alph", "FMsk", "lnk2", "FEid", "FXid", "PxSD"
    };
    return keys.find(key) != keys.end();
}

struct TextSpan {
    std::size_t count_offset = 0;
    std::size_t value_offset = 0;
    std::size_t code_units = 0;
    std::size_t plain_units = 0;
    std::size_t trailing_null_units = 0;
    std::u16string text;
};

std::optional<TextSpan> parseDescriptorText(const std::vector<uint8_t>& tysh) {
    auto m = findAscii(tysh, "Txt TEXT");
    if (!m) return std::nullopt;
    std::size_t count = *m + 8;
    if (count + 4 > tysh.size()) return std::nullopt;
    uint32_t units = be32(tysh, count);
    std::size_t value = count + 4;
    if (value + static_cast<std::size_t>(units) * 2 > tysh.size()) return std::nullopt;
    std::u16string all;
    all.reserve(units);
    for (std::size_t i = 0; i < units; ++i) all.push_back(static_cast<char16_t>((tysh[value + i * 2] << 8) | tysh[value + i * 2 + 1]));
    std::size_t plain = all.size();
    while (plain > 0 && all[plain - 1] == 0) --plain;
    TextSpan r;
    r.count_offset = count;
    r.value_offset = value;
    r.code_units = units;
    r.plain_units = plain;
    r.trailing_null_units = units - plain;
    r.text.assign(all.begin(), all.begin() + static_cast<std::ptrdiff_t>(plain));
    return r;
}

struct EngineSpan {
    std::size_t length_offset = 0;
    std::size_t value_offset = 0;
    std::size_t byte_count = 0;
};

std::optional<EngineSpan> findEngineSpan(const std::vector<uint8_t>& tysh) {
    constexpr std::string_view marker = "EngineDatatdta";
    auto m = findAscii(tysh, marker);
    if (!m) return std::nullopt;
    std::size_t lo = *m + marker.size();
    if (lo + 4 > tysh.size()) return std::nullopt;
    uint32_t n = be32(tysh, lo);
    std::size_t vo = lo + 4;
    if (vo + n > tysh.size()) return std::nullopt;
    return EngineSpan{lo, vo, n};
}

struct EditorText {
    std::size_t content_start = 0;
    std::size_t content_end = 0;
    std::vector<uint8_t> raw;
    std::u16string utf16;
    bool bom = false;
};

std::optional<EditorText> parseEngineEditorText(const std::vector<uint8_t>& payload) {
    std::size_t search = 0;
    if (auto ed = findAscii(payload, "/Editor")) search = *ed;
    auto t = findAscii(payload, "/Text", search);
    if (!t) return std::nullopt;
    std::size_t p = skipWs(payload, *t + 5, payload.size());
    if (p >= payload.size() || payload[p] != '(') return std::nullopt;
    auto r = literalContentRange(payload, p, payload.size());
    if (!r) return std::nullopt;
    EditorText out;
    out.content_start = r->first;
    out.content_end = r->second;
    out.raw = unescapePsLiteral(payload, r->first, r->second);
    out.utf16 = decodeUtf16Be(out.raw, &out.bom);
    return out;
}

struct ArrayPatch {
    std::size_t start = 0;
    std::size_t end = 0;
    std::vector<int32_t> values;
};

std::vector<ArrayPatch> findRunLengthArrays(const std::vector<uint8_t>& payload) {
    std::vector<ArrayPatch> out;
    std::size_t search = 0;
    constexpr std::string_view marker = "/RunLengthArray";
    while (auto m = findAscii(payload, marker, search)) {
        std::size_t p = skipWs(payload, *m + marker.size(), payload.size());
        if (p >= payload.size() || payload[p] != '[') { search = *m + 1; continue; }
        auto end = matchingArrayEnd(payload, p, payload.size());
        if (!end) break;
        ArrayPatch a;
        a.start = p + 1;
        a.end = *end - 1;
        std::size_t q = a.start;
        while (q < a.end) {
            q = skipWs(payload, q, a.end);
            if (q >= a.end) break;
            bool neg = false;
            if (payload[q] == '-') { neg = true; ++q; }
            if (q >= a.end || payload[q] < '0' || payload[q] > '9') { ++q; continue; }
            int64_t v = 0;
            while (q < a.end && payload[q] >= '0' && payload[q] <= '9') {
                v = v * 10 + (payload[q++] - '0');
                if (v > std::numeric_limits<int32_t>::max()) break;
            }
            if (neg) v = -v;
            if (v >= std::numeric_limits<int32_t>::min() && v <= std::numeric_limits<int32_t>::max()) a.values.push_back(static_cast<int32_t>(v));
        }
        if (!a.values.empty()) out.push_back(std::move(a));
        search = *end;
    }
    return out;
}

std::size_t mapBoundary(std::size_t oldIndex, std::size_t oldPlain, std::size_t newPlain) {
    if (oldIndex <= oldPlain) return std::min(oldIndex, newPlain);
    return newPlain + (oldIndex - oldPlain);
}

std::vector<int32_t> remapLengths(const std::vector<int32_t>& old, std::size_t oldPlain, std::size_t newPlain) {
    if (old.empty()) return {};
    std::vector<std::size_t> b{0};
    for (int32_t v : old) {
        if (v < 0) return {};
        b.push_back(b.back() + static_cast<std::size_t>(v));
    }
    std::vector<std::size_t> nb;
    for (std::size_t x : b) {
        std::size_t m = mapBoundary(x, oldPlain, newPlain);
        if (!nb.empty() && m < nb.back()) m = nb.back();
        nb.push_back(m);
    }
    std::vector<int32_t> out;
    for (std::size_t i = 1; i < nb.size(); ++i) {
        auto diff = nb[i] - nb[i - 1];
        if (diff > static_cast<std::size_t>(std::numeric_limits<int32_t>::max())) return {};
        out.push_back(static_cast<int32_t>(diff));
    }
    return out;
}

std::vector<uint8_t> formatIntArray(const std::vector<int32_t>& v) {
    std::string s = " ";
    for (std::size_t i = 0; i < v.size(); ++i) {
        if (i) s += ' ';
        s += std::to_string(v[i]);
    }
    s += ' ';
    return {s.begin(), s.end()};
}

void replaceRange(std::vector<uint8_t>& d, std::size_t a, std::size_t b, const std::vector<uint8_t>& r) {
    if (a > b || b > d.size()) fail("Internal replacement range invalid.");
    d.erase(d.begin() + static_cast<std::ptrdiff_t>(a), d.begin() + static_cast<std::ptrdiff_t>(b));
    d.insert(d.begin() + static_cast<std::ptrdiff_t>(a), r.begin(), r.end());
}

void patchDouble(std::vector<uint8_t>& d, std::size_t o, double v) {
    uint64_t bits = 0;
    static_assert(sizeof(bits) == sizeof(v));
    std::memcpy(&bits, &v, sizeof(v));
    patch64(d, o, bits);
}


std::optional<std::string> descriptorUnicodeTextAfterMarker(
    const std::vector<uint8_t>& data,
    std::string_view marker) {
    auto m = findAscii(data, marker);
    if (!m) return std::nullopt;
    const std::size_t countPos = *m + marker.size();
    if (countPos + 4 > data.size()) return std::nullopt;
    const uint32_t units = be32(data, countPos);
    const std::size_t valuePos = countPos + 4;
    if (units > (data.size() - valuePos) / 2u) return std::nullopt;
    std::u16string s;
    s.reserve(units);
    for (uint32_t i = 0; i < units; ++i) {
        s.push_back(static_cast<char16_t>(
            (static_cast<uint16_t>(data[valuePos + static_cast<std::size_t>(i) * 2u]) << 8) |
            data[valuePos + static_cast<std::size_t>(i) * 2u + 1u]));
    }
    while (!s.empty() && s.back() == 0) s.pop_back();
    return encodeUtf8(s);
}

std::optional<double> descriptorDoubleAfterMarker(
    const std::vector<uint8_t>& data,
    std::string_view marker) {
    auto m = findAscii(data, marker);
    if (!m) return std::nullopt;
    const std::size_t p = *m + marker.size();
    if (p + 8u > data.size()) return std::nullopt;
    const double value = beDouble(data, p);
    if (!std::isfinite(value)) return std::nullopt;
    return value;
}

std::optional<std::string> smartObjectIdFromPlacedLayer(
    const std::vector<uint8_t>& data) {
    if (data.size() < 9 || !asciiAt(data, 0, "plcL")) return std::nullopt;
    const uint32_t version = be32(data, 4);
    if (version != 3) return std::nullopt;
    const uint8_t n = data[8];
    if (9u + n > data.size()) return std::nullopt;
    return std::string(
        reinterpret_cast<const char*>(data.data() + 9),
        reinterpret_cast<const char*>(data.data() + 9 + n));
}

std::optional<std::array<double, 8>> placedLayerTransform(
    const std::vector<uint8_t>& data) {
    if (data.size() < 9 || !asciiAt(data, 0, "plcL") || be32(data, 4) != 3) {
        return std::nullopt;
    }
    const std::size_t uuidBytes = data[8];
    const std::size_t transformPos = 9u + uuidBytes + 16u;
    if (transformPos + 64u > data.size()) return std::nullopt;
    std::array<double, 8> q{};
    for (std::size_t i = 0; i < q.size(); ++i) {
        q[i] = beDouble(data, transformPos + i * 8u);
    }
    return q;
}

struct LinkedLayerRecordView {
    std::size_t length_pos = 0;
    std::size_t record_pos = 0;
    std::size_t record_length = 0;
    std::size_t padded_end = 0;

    std::string kind;
    uint32_t version = 0;
    std::string uuid;
    std::string filename_utf8;
    std::string filetype;

    std::size_t uuid_end = 0;       // absolute offset in block data
    std::size_t creator_pos = 0;    // 4 bytes
    std::size_t open_file_pos = 0;  // 1 byte
    std::size_t descriptor_start = 0;
    std::size_t data_start = 0;
    std::size_t data_size = 0;
    std::size_t data_end = 0;
    std::size_t suffix_start = 0;

    bool embedded() const noexcept { return kind == "liFD"; }
    bool external() const noexcept { return kind == "liFE"; }
};

std::optional<LinkedLayerRecordView> parseLinkedLayerRecordAt(
    const std::vector<uint8_t>& block,
    std::size_t lengthPos) {
    if (lengthPos + 8 > block.size()) return std::nullopt;
    const uint64_t len64 = be64(block, lengthPos);
    if (len64 > static_cast<uint64_t>(std::numeric_limits<std::size_t>::max())) {
        return std::nullopt;
    }
    const std::size_t len = static_cast<std::size_t>(len64);
    const std::size_t rec = lengthPos + 8;
    if (len > block.size() - rec || len < 8) return std::nullopt;
    const std::size_t end = rec + len;

    LinkedLayerRecordView out;
    out.length_pos = lengthPos;
    out.record_pos = rec;
    out.record_length = len;
    out.padded_end = end + paddingFor(len, 4);
    if (out.padded_end > block.size()) return std::nullopt;

    out.kind.assign(
        reinterpret_cast<const char*>(block.data() + rec),
        reinterpret_cast<const char*>(block.data() + rec + 4));
    out.version = be32(block, rec + 4);
    if (out.version < 1 || out.version > 8) return std::nullopt;

    std::size_t p = rec + 8;
    if (p >= end) return std::nullopt;
    const uint8_t uuidLen = block[p++];
    if (p + uuidLen > end) return std::nullopt;
    out.uuid.assign(
        reinterpret_cast<const char*>(block.data() + p),
        reinterpret_cast<const char*>(block.data() + p + uuidLen));
    p += uuidLen;
    out.uuid_end = p;

    if (p + 4 > end) return std::nullopt;
    const uint32_t nameUnits = be32(block, p);
    p += 4;
    if (nameUnits > (end - p) / 2u) return std::nullopt;
    std::u16string filename;
    filename.reserve(nameUnits);
    for (uint32_t i = 0; i < nameUnits; ++i) {
        filename.push_back(static_cast<char16_t>(
            (static_cast<uint16_t>(block[p + static_cast<std::size_t>(i) * 2u]) << 8) |
            block[p + static_cast<std::size_t>(i) * 2u + 1u]));
    }
    while (!filename.empty() && filename.back() == 0) filename.pop_back();
    out.filename_utf8 = encodeUtf8(filename);
    p += static_cast<std::size_t>(nameUnits) * 2u;

    // filetype[4], creator[4], datasize[8], open_file[1]
    if (p + 17 > end) return std::nullopt;
    out.filetype.assign(
        reinterpret_cast<const char*>(block.data() + p),
        reinterpret_cast<const char*>(block.data() + p + 4));
    p += 4;
    out.creator_pos = p;
    p += 4;
    const uint64_t dataSize64 = be64(block, p);
    p += 8;
    if (dataSize64 > static_cast<uint64_t>(std::numeric_limits<std::size_t>::max())) {
        return std::nullopt;
    }
    out.data_size = static_cast<std::size_t>(dataSize64);
    out.open_file_pos = p;
    ++p;
    out.descriptor_start = p;

    if (!out.embedded()) {
        // For this editor we only need exact payload boundaries for embedded
        // liFD records. External/alias records are still identified for UI.
        return out;
    }

    std::size_t suffixStart = end;
    if (out.version >= 5) {
        const std::size_t fixedTail =
            (out.version >= 6 ? 8u : 0u) +
            (out.version >= 7 ? 1u : 0u);
        if (end < fixedTail + 4u) return std::nullopt;
        const std::size_t unicodeTailEnd = end - fixedTail;

        // child_id is a Unicode string placed immediately after embedded data.
        // Find its count field by validating count*2 exactly against the tail.
        const std::size_t scanFloor =
            unicodeTailEnd > 131072u ? unicodeTailEnd - 131072u : p;
        bool found = false;
        for (std::size_t s = unicodeTailEnd - 4u;; --s) {
            if (s < p || s < scanFloor) break;
            const uint32_t units = be32(block, s);
            const uint64_t expectedEnd =
                static_cast<uint64_t>(s) + 4ull + static_cast<uint64_t>(units) * 2ull;
            if (expectedEnd == unicodeTailEnd) {
                suffixStart = s;
                found = true;
                break;
            }
            if (s == 0) break;
        }
        if (!found) return std::nullopt;
    }

    if (out.data_size > suffixStart - p) return std::nullopt;
    out.data_end = suffixStart;
    out.data_start = out.data_end - out.data_size;
    if (out.data_start < p) return std::nullopt;
    out.suffix_start = suffixStart;
    return out;
}

std::optional<LinkedLayerRecordView> findLinkedLayerRecord(
    const std::vector<uint8_t>& block,
    const std::string& uuid) {
    std::size_t p = 0;
    while (p + 8 <= block.size()) {
        auto view = parseLinkedLayerRecordAt(block, p);
        if (!view) return std::nullopt;
        if (view->uuid == uuid) return view;
        if (view->padded_end <= p) return std::nullopt;
        p = view->padded_end;
    }
    return std::nullopt;
}

std::vector<uint8_t> encodeLinkedUnicodeFilename(const std::string& utf8) {
    std::u16string s;
    if (!decodeUtf8(utf8, s)) fail("Smart Object filename is not valid UTF-8.");
    // Photoshop commonly stores a trailing NUL in this field. Preserve that
    // convention for replacement sources written by this editor.
    if (s.empty() || s.back() != 0) s.push_back(0);
    std::vector<uint8_t> out;
    append32(out, static_cast<uint32_t>(s.size()));
    auto raw = encodeUtf16Be(s, false);
    out.insert(out.end(), raw.begin(), raw.end());
    return out;
}

bool replaceEmbeddedLinkedLayerRecord(
    std::vector<uint8_t>& block,
    const std::string& uuid,
    const std::vector<uint8_t>& sourceBytes,
    const std::string& filenameUtf8,
    const std::string& fileTypeFourCC) {
    if (fileTypeFourCC.size() != 4) {
        fail("Smart Object file-type code must contain exactly four bytes.");
    }
    auto v = findLinkedLayerRecord(block, uuid);
    if (!v || !v->embedded() || v->data_start == 0) return false;

    const std::size_t recEnd = v->record_pos + v->record_length;
    std::vector<uint8_t> rec;
    rec.reserve(v->record_length - v->data_size + sourceBytes.size() + 64u);

    // Kind/version/Pascal UUID.
    rec.insert(
        rec.end(),
        block.begin() + static_cast<std::ptrdiff_t>(v->record_pos),
        block.begin() + static_cast<std::ptrdiff_t>(v->uuid_end));

    auto filename = encodeLinkedUnicodeFilename(filenameUtf8);
    rec.insert(rec.end(), filename.begin(), filename.end());

    rec.insert(rec.end(), fileTypeFourCC.begin(), fileTypeFourCC.end());
    rec.insert(
        rec.end(),
        block.begin() + static_cast<std::ptrdiff_t>(v->creator_pos),
        block.begin() + static_cast<std::ptrdiff_t>(v->creator_pos + 4u));
    append64(rec, static_cast<uint64_t>(sourceBytes.size()));
    rec.push_back(block[v->open_file_pos]);

    // Preserve the open-file descriptor and all opaque metadata before data.
    rec.insert(
        rec.end(),
        block.begin() + static_cast<std::ptrdiff_t>(v->descriptor_start),
        block.begin() + static_cast<std::ptrdiff_t>(v->data_start));
    rec.insert(rec.end(), sourceBytes.begin(), sourceBytes.end());

    // Preserve child_id/mod_time/lock_state exactly.
    rec.insert(
        rec.end(),
        block.begin() + static_cast<std::ptrdiff_t>(v->data_end),
        block.begin() + static_cast<std::ptrdiff_t>(recEnd));

    std::vector<uint8_t> rebuilt;
    rebuilt.reserve(
        block.size() - (v->padded_end - v->length_pos) + 8u + rec.size() + 4u);
    rebuilt.insert(
        rebuilt.end(),
        block.begin(),
        block.begin() + static_cast<std::ptrdiff_t>(v->length_pos));
    append64(rebuilt, static_cast<uint64_t>(rec.size()));
    rebuilt.insert(rebuilt.end(), rec.begin(), rec.end());
    rebuilt.insert(rebuilt.end(), paddingFor(rec.size(), 4u), 0);
    rebuilt.insert(
        rebuilt.end(),
        block.begin() + static_cast<std::ptrdiff_t>(v->padded_end),
        block.end());
    block = std::move(rebuilt);
    return true;
}

std::vector<uint8_t> packBitsRow(const uint8_t* src, std::size_t n) {
    std::vector<uint8_t> out;
    std::size_t i = 0;
    while (i < n) {
        std::size_t run = 1;
        while (i + run < n && run < 128 && src[i + run] == src[i]) ++run;
        if (run >= 3) {
            out.push_back(static_cast<uint8_t>(257u - run)); // signed 1-run
            out.push_back(src[i]);
            i += run;
            continue;
        }

        const std::size_t litStart = i;
        std::size_t lit = 0;
        while (i < n && lit < 128) {
            run = 1;
            while (i + run < n && run < 128 && src[i + run] == src[i]) ++run;
            if (run >= 3 && lit > 0) break;
            if (run >= 3 && lit == 0) break;
            ++i;
            ++lit;
        }
        if (lit == 0) continue;
        out.push_back(static_cast<uint8_t>(lit - 1));
        out.insert(out.end(), src + litStart, src + litStart + lit);
    }
    return out;
}

std::vector<uint8_t> encodeRleChannel(
    const std::vector<uint8_t>& pixels,
    std::size_t width,
    std::size_t height,
    bool psb) {
    if (width == 0 || height == 0 || pixels.size() != width * height) {
        fail("Invalid raster dimensions while encoding PSD channel.");
    }

    std::vector<std::vector<uint8_t>> rows;
    rows.reserve(height);
    for (std::size_t y = 0; y < height; ++y) {
        auto row = packBitsRow(pixels.data() + y * width, width);
        if ((!psb && row.size() > 0xffffu) || row.size() > 0xffffffffull) {
            fail("RLE row is too large for PSD/PSB row-length table.");
        }
        rows.push_back(std::move(row));
    }

    std::vector<uint8_t> out;
    append16(out, 1); // PackBits RLE
    if (psb) {
        for (const auto& row : rows) append32(out, static_cast<uint32_t>(row.size()));
    } else {
        for (const auto& row : rows) append16(out, static_cast<uint16_t>(row.size()));
    }
    for (const auto& row : rows) out.insert(out.end(), row.begin(), row.end());
    return out;
}


std::vector<uint8_t> encodeRleChannel16From8(
    const std::vector<uint8_t>& pixels,
    std::size_t width,
    std::size_t height,
    bool psb) {
    if (width == 0 || height == 0 || pixels.size() != width * height ||
        width > std::numeric_limits<std::size_t>::max() / 2u) {
        fail("Invalid 16-bit raster dimensions while encoding PSD channel.");
    }

    const std::size_t rowBytes = width * 2u;
    std::vector<std::vector<uint8_t>> rows;
    rows.reserve(height);
    std::vector<uint8_t> raw(rowBytes);
    for (std::size_t y = 0; y < height; ++y) {
        for (std::size_t x = 0; x < width; ++x) {
            // Expand 8-bit coverage/color to 16-bit using v*257. In big-endian
            // bytes that is simply [v, v], preserving the exact 0/255 endpoints.
            const uint8_t v = pixels[y * width + x];
            raw[x * 2u] = v;
            raw[x * 2u + 1u] = v;
        }
        auto row = packBitsRow(raw.data(), rowBytes);
        if ((!psb && row.size() > 0xffffu) || row.size() > 0xffffffffull) {
            fail("16-bit RLE row is too large for PSD/PSB row-length table.");
        }
        rows.push_back(std::move(row));
    }

    std::vector<uint8_t> out;
    append16(out, 1);
    if (psb) {
        for (const auto& row : rows) append32(out, static_cast<uint32_t>(row.size()));
    } else {
        for (const auto& row : rows) append16(out, static_cast<uint16_t>(row.size()));
    }
    for (const auto& row : rows) out.insert(out.end(), row.begin(), row.end());
    return out;
}


bool decodePackBitsRow(std::span<const uint8_t> data, std::span<uint8_t> output) {
    std::size_t input = 0;
    std::size_t written = 0;
    while (input < data.size() && written < output.size()) {
        const int8_t control = static_cast<int8_t>(data[input++]);
        if (control >= 0) {
            const std::size_t count = static_cast<std::size_t>(control) + 1u;
            if (count > data.size() - input || count > output.size() - written) return false;
            std::copy_n(data.data() + input, count, output.data() + written);
            input += count;
            written += count;
        } else if (control >= -127) {
            const std::size_t count = static_cast<std::size_t>(1 - static_cast<int>(control));
            if (input == data.size() || count > output.size() - written) return false;
            std::fill_n(output.data() + written, count, data[input++]);
            written += count;
        }
    }
    return input == data.size() && written == output.size();
}

struct ChannelRegion {
    std::size_t x, y, width, height, step;
};

std::vector<uint8_t> decodeChannelSamples(
    const std::vector<uint8_t>& channel,
    std::size_t width,
    std::size_t height,
    bool psb,
    const ChannelRegion* region,
    std::size_t bytesPerSample) {
    if (width == 0 || height == 0 || width > std::numeric_limits<std::size_t>::max() / bytesPerSample ||
        height > std::numeric_limits<std::size_t>::max() / (width * bytesPerSample)) {
        return {};
    }
    const std::size_t rowBytes = width * bytesPerSample;
    const std::size_t expected = rowBytes * height;
    if (channel.size() < 2) return {};
    const uint16_t compression = be16(channel, 0);
    const ChannelRegion full{0, 0, width, height, 1};
    const auto& sample = region ? *region : full;
    if (!sample.step || !sample.width || !sample.height || sample.x >= width || sample.y >= height ||
        sample.width > width - sample.x || sample.height > height - sample.y) return {};
    const std::size_t columns = 1 + (sample.width - 1) / sample.step;
    const std::size_t rows = 1 + (sample.height - 1) / sample.step;
    const auto sampleOffset = [&](std::size_t index, std::size_t extent) {
        return std::min(index * sample.step + sample.step / 2u, extent - 1);
    };
    const auto copySamples = [&](std::span<uint8_t> output, const uint8_t* source) {
        source += sample.x * bytesPerSample;
        if (sample.step == 1) {
            std::copy_n(source, columns * bytesPerSample, output.data());
        } else {
            for (std::size_t x = 0; x < columns; ++x)
                std::copy_n(source + sampleOffset(x, sample.width) * bytesPerSample,
                    bytesPerSample, output.data() + x * bytesPerSample);
        }
    };
    const std::size_t sampleRowBytes = columns * bytesPerSample;
    if (compression == 0) {
        if (expected > channel.size() - 2) return {};
        if (!region) return slice(channel, 2, 2 + expected);
        std::vector<uint8_t> out(sampleRowBytes * rows);
        for (std::size_t y = 0; y < rows; ++y) {
            copySamples(std::span(out).subspan(y * sampleRowBytes, sampleRowBytes),
                channel.data() + 2 + (sample.y + sampleOffset(y, sample.height)) * rowBytes);
        }
        return out;
    }
    if (compression != 1) return {}; // ZIP/ZIP-prediction not needed for current text-layer refresh path.

    const std::size_t lenBytes = psb ? 4u : 2u;
    if (height > (channel.size() - 2) / lenBytes) return {};
    const std::size_t tableEnd = 2 + height * lenBytes;
    std::vector<std::size_t> rowOffsets(height + 1);
    rowOffsets[0] = tableEnd;
    for (std::size_t y = 0; y < height; ++y) {
        const std::size_t table = 2 + y * lenBytes;
        const std::size_t n = psb ? static_cast<std::size_t>(be32(channel, table))
                                  : static_cast<std::size_t>(be16(channel, table));
        if (n > channel.size() - rowOffsets[y]) return {};
        rowOffsets[y + 1] = rowOffsets[y] + n;
    }
    std::vector<uint8_t> out(sampleRowBytes * rows);
    const bool wholeRow = columns == width && sample.x == 0 && sample.step == 1;
    std::vector<uint8_t> scratch(wholeRow ? 0 : rowBytes);
    for (std::size_t y = 0; y < rows; ++y) {
        const auto source = sample.y + sampleOffset(y, sample.height);
        const auto packed = std::span(channel).subspan(rowOffsets[source],
            rowOffsets[source + 1] - rowOffsets[source]);
        auto output = std::span(out).subspan(y * sampleRowBytes, sampleRowBytes);
        if (!decodePackBitsRow(packed, wholeRow ? output : std::span(scratch))) return {};
        if (!wholeRow) copySamples(output, scratch.data());
    }
    return out;
}

std::vector<uint8_t> decode8BitChannel(
    const std::vector<uint8_t>& channel,
    std::size_t width,
    std::size_t height,
    bool psb,
    const ChannelRegion* region = nullptr) {
    return decodeChannelSamples(channel, width, height, psb, region, 1);
}

std::vector<uint8_t> decode16BitChannelTo8(
    const std::vector<uint8_t>& channel,
    std::size_t width,
    std::size_t height,
    bool psb) {
    if (width == 0 || height == 0 || width > std::numeric_limits<std::size_t>::max() / height ||
        width > std::numeric_limits<std::size_t>::max() / 2u) {
        return {};
    }
    const std::size_t rowBytes = width * 2u;
    if (height > std::numeric_limits<std::size_t>::max() / rowBytes) return {};
    const std::size_t expectedBytes = rowBytes * height;
    if (channel.size() < 2) return {};
    const uint16_t compression = be16(channel, 0);
    std::vector<uint8_t> raw;

    if (compression == 0) {
        if (channel.size() < 2 + expectedBytes) return {};
        raw = slice(channel, 2, 2 + expectedBytes);
    } else if (compression == 1) {
        const std::size_t lenBytes = psb ? 4u : 2u;
        if (height > (channel.size() - 2) / lenBytes) return {};
        std::size_t table = 2;
        std::vector<std::size_t> rowLen(height);
        std::size_t total = 0;
        for (std::size_t y = 0; y < height; ++y) {
            const std::size_t n = psb ? static_cast<std::size_t>(be32(channel, table))
                                      : static_cast<std::size_t>(be16(channel, table));
            table += lenBytes;
            if (n > channel.size() - table - total) return {};
            rowLen[y] = n;
            total += n;
        }
        if (table + total > channel.size()) return {};

        raw.assign(expectedBytes, 0);
        std::size_t src = table;
        for (std::size_t y = 0; y < height; ++y) {
            const std::size_t rowEnd = src + rowLen[y];
            std::size_t x = 0;
            while (src < rowEnd && x < rowBytes) {
                const int8_t n = static_cast<int8_t>(channel[src++]);
                if (n >= 0) {
                    const std::size_t count = static_cast<std::size_t>(n) + 1u;
                    if (count > rowEnd - src || count > rowBytes - x) return {};
                    std::copy_n(channel.begin() + static_cast<std::ptrdiff_t>(src), count,
                                raw.begin() + static_cast<std::ptrdiff_t>(y * rowBytes + x));
                    src += count;
                    x += count;
                } else if (n >= -127) {
                    const std::size_t count = static_cast<std::size_t>(1 - static_cast<int>(n));
                    if (src >= rowEnd || count > rowBytes - x) return {};
                    std::fill_n(raw.begin() + static_cast<std::ptrdiff_t>(y * rowBytes + x), count, channel[src++]);
                    x += count;
                }
            }
            if (src != rowEnd || x != rowBytes) return {};
        }
    } else {
        return {};
    }

    std::vector<uint8_t> out(width * height);
    for (std::size_t i = 0; i < out.size(); ++i) {
        out[i] = raw[i * 2u]; // high byte, sufficient for visual calibration/preview
    }
    return out;
}

bool patchTyShBoundingBox(
    std::vector<uint8_t>& tysh,
    double left,
    double top,
    double right,
    double bottom) {
    auto box = findAscii(tysh, "boundingBoxObjc", 0);
    if (!box) return false;
    auto engine = findAscii(tysh, "EngineDatatdta", *box);
    const std::size_t end = engine ? *engine : tysh.size();

    struct K { std::string_view marker; double value; };
    const K keys[] = {
        {"LeftUntF#Pxl", left},
        {"Top UntF#Pxl", top},
        {"RghtUntF#Pxl", right},
        {"BtomUntF#Pxl", bottom},
    };
    std::size_t search = *box;
    for (const auto& k : keys) {
        auto p = findAscii(tysh, k.marker, search);
        if (!p || *p + k.marker.size() + 8 > end) return false;
        patchDouble(tysh, *p + k.marker.size(), k.value);
        search = *p + k.marker.size() + 8;
    }
    return true;
}


std::optional<std::array<double, 4>> readTyShBoundingBox(const std::vector<uint8_t>& tysh) {
    auto box = findAscii(tysh, "boundingBoxObjc", 0);
    if (!box) return std::nullopt;
    auto engine = findAscii(tysh, "EngineDatatdta", *box);
    const std::size_t end = engine ? *engine : tysh.size();

    std::array<double, 4> values{};
    const std::string_view keys[] = {
        "LeftUntF#Pxl",
        "Top UntF#Pxl",
        "RghtUntF#Pxl",
        "BtomUntF#Pxl",
    };
    std::size_t search = *box;
    for (std::size_t i = 0; i < std::size(keys); ++i) {
        auto p = findAscii(tysh, keys[i], search);
        if (!p || *p + keys[i].size() + 8 > end) return std::nullopt;
        values[i] = beDouble(tysh, *p + keys[i].size());
        search = *p + keys[i].size() + 8;
    }
    return values;
}

std::vector<std::string> extractFontsFromPayload(const std::vector<uint8_t>& payload) {
    // FontSet is a resource table, not "fonts currently used by this layer".
    // Read its entries by index, then resolve only the font indices referenced
    // by StyleRun/RunArray. This avoids false missing-font warnings from stale
    // or fallback resources left in FontSet by Photoshop.
    std::vector<std::string> fontByIndex;

    auto fs = findExactPsKey(payload, "/FontSet", 0, payload.size());
    if (fs) {
        std::size_t open = skipWs(payload, *fs + std::string_view("/FontSet").size(), payload.size());
        if (open < payload.size() && payload[open] == '[') {
            if (auto arrEnd = matchingArrayEnd(payload, open, payload.size())) {
                std::size_t q = open + 1;
                while (q + 1 < *arrEnd - 1) {
                    q = skipWs(payload, q, *arrEnd - 1);
                    if (q + 1 >= *arrEnd - 1) break;
                    if (!asciiAt(payload, q, "<<")) { ++q; continue; }
                    auto dictEnd = matchingDictionaryEnd(payload, q, *arrEnd - 1);
                    if (!dictEnd) break;

                    std::string name;
                    if (auto n = findExactPsKey(payload, "/Name", q, *dictEnd)) {
                        std::size_t p = skipWs(payload, *n + std::string_view("/Name").size(), *dictEnd);
                        if (p < *dictEnd && payload[p] == '(') {
                            if (auto lr = literalContentRange(payload, p, *dictEnd)) {
                                auto raw = unescapePsLiteral(payload, lr->first, lr->second);
                                name = encodeUtf8(decodeUtf16Be(raw));
                            }
                        }
                    }
                    fontByIndex.push_back(std::move(name));
                    q = *dictEnd;
                }
            }
        }
    }

    if (fontByIndex.empty()) return {};

    std::vector<std::size_t> usedIndices;
    std::set<std::size_t> seenIndex;

    std::size_t styleSearch = 0;
    while (auto style = findExactPsKey(payload, "/StyleRun", styleSearch, payload.size())) {
        std::size_t styleOpen = skipWs(
            payload, *style + std::string_view("/StyleRun").size(), payload.size());
        if (styleOpen + 1 >= payload.size() || !asciiAt(payload, styleOpen, "<<")) {
            styleSearch = *style + 1;
            continue;
        }
        auto styleEnd = matchingDictionaryEnd(payload, styleOpen, payload.size());
        if (!styleEnd) break;

        auto runArray = findExactPsKey(payload, "/RunArray", styleOpen, *styleEnd);
        if (runArray) {
            std::size_t arrOpen = skipWs(
                payload, *runArray + std::string_view("/RunArray").size(), *styleEnd);
            if (arrOpen < *styleEnd && payload[arrOpen] == '[') {
                if (auto arrEnd = matchingArrayEnd(payload, arrOpen, *styleEnd)) {
                    std::size_t q = arrOpen + 1;
                    while (q + 1 < *arrEnd - 1) {
                        q = skipWs(payload, q, *arrEnd - 1);
                        if (q + 1 >= *arrEnd - 1) break;
                        if (!asciiAt(payload, q, "<<")) { ++q; continue; }
                        auto runEnd = matchingDictionaryEnd(payload, q, *arrEnd - 1);
                        if (!runEnd) break;

                        if (auto idx = parseIntAfterKey(payload, "/Font", q, *runEnd);
                            idx && *idx >= 0) {
                            const auto u = static_cast<std::size_t>(*idx);
                            if (u < fontByIndex.size() && seenIndex.insert(u).second) {
                                usedIndices.push_back(u);
                            }
                        }
                        q = *runEnd;
                    }
                }
            }
        }
        styleSearch = *styleEnd;
    }

    // Some older/simple EngineData does not expose a per-run Font property.
    // In that case use only the first real FontSet entry as the primary font;
    // never report every resource-table entry as "used".
    if (usedIndices.empty()) {
        for (std::size_t i = 0; i < fontByIndex.size(); ++i) {
            if (!fontByIndex[i].empty() && fontByIndex[i] != "AdobeInvisFont") {
                usedIndices.push_back(i);
                break;
            }
        }
    }

    std::vector<std::string> fonts;
    std::set<std::string> seenName;
    for (std::size_t idx : usedIndices) {
        if (idx >= fontByIndex.size()) continue;
        const auto& name = fontByIndex[idx];
        if (name.empty() || name == "AdobeInvisFont") continue;
        if (seenName.insert(name).second) fonts.push_back(name);
    }
    return fonts;
}


std::optional<std::pair<std::size_t, std::size_t>> firstStyleRunDictionary(
    const std::vector<uint8_t>& payload) {
    auto style = findExactPsKey(payload, "/StyleRun", 0, payload.size());
    if (!style) return std::nullopt;
    std::size_t styleOpen = skipWs(payload, *style + std::string_view("/StyleRun").size(), payload.size());
    if (styleOpen >= payload.size() || !asciiAt(payload, styleOpen, "<<")) return std::nullopt;
    auto styleEnd = matchingDictionaryEnd(payload, styleOpen, payload.size());
    if (!styleEnd) return std::nullopt;
    auto runArray = findExactPsKey(payload, "/RunArray", styleOpen, *styleEnd);
    if (!runArray) return std::nullopt;
    std::size_t arrOpen = skipWs(payload, *runArray + std::string_view("/RunArray").size(), *styleEnd);
    if (arrOpen >= *styleEnd || payload[arrOpen] != '[') return std::nullopt;
    auto arrEnd = matchingArrayEnd(payload, arrOpen, *styleEnd);
    if (!arrEnd) return std::nullopt;
    std::size_t q = skipWs(payload, arrOpen + 1, *arrEnd - 1);
    while (q + 1 < *arrEnd - 1) {
        if (asciiAt(payload, q, "<<")) {
            auto runEnd = matchingDictionaryEnd(payload, q, *arrEnd - 1);
            if (runEnd) return std::make_pair(q, *runEnd);
            return std::nullopt;
        }
        ++q;
        q = skipWs(payload, q, *arrEnd - 1);
    }
    return std::nullopt;
}

std::optional<std::pair<std::size_t, std::size_t>> firstParagraphRunDictionary(
    const std::vector<uint8_t>& payload) {
    auto para = findExactPsKey(payload, "/ParagraphRun", 0, payload.size());
    if (!para) return std::nullopt;
    std::size_t paraOpen = skipWs(payload, *para + std::string_view("/ParagraphRun").size(), payload.size());
    if (paraOpen >= payload.size() || !asciiAt(payload, paraOpen, "<<")) return std::nullopt;
    auto paraEnd = matchingDictionaryEnd(payload, paraOpen, payload.size());
    if (!paraEnd) return std::nullopt;
    auto runArray = findExactPsKey(payload, "/RunArray", paraOpen, *paraEnd);
    if (!runArray) return std::nullopt;
    std::size_t arrOpen = skipWs(payload, *runArray + std::string_view("/RunArray").size(), *paraEnd);
    if (arrOpen >= *paraEnd || payload[arrOpen] != '[') return std::nullopt;
    auto arrEnd = matchingArrayEnd(payload, arrOpen, *paraEnd);
    if (!arrEnd) return std::nullopt;
    std::size_t q = skipWs(payload, arrOpen + 1, *arrEnd - 1);
    while (q + 1 < *arrEnd - 1) {
        if (asciiAt(payload, q, "<<")) {
            auto runEnd = matchingDictionaryEnd(payload, q, *arrEnd - 1);
            if (runEnd) return std::make_pair(q, *runEnd);
            return std::nullopt;
        }
        ++q;
        q = skipWs(payload, q, *arrEnd - 1);
    }
    return std::nullopt;
}

std::optional<std::pair<std::size_t, std::size_t>> firstTextShapeDictionary(
    const std::vector<uint8_t>& payload) {
    auto shapes = findExactPsKey(payload, "/Shapes", 0, payload.size());
    if (!shapes) return std::nullopt;
    std::size_t shapesOpen = skipWs(payload, *shapes + std::string_view("/Shapes").size(), payload.size());
    if (shapesOpen >= payload.size() || !asciiAt(payload, shapesOpen, "<<")) return std::nullopt;
    auto shapesEnd = matchingDictionaryEnd(payload, shapesOpen, payload.size());
    if (!shapesEnd) return std::nullopt;
    auto children = findExactPsKey(payload, "/Children", shapesOpen, *shapesEnd);
    if (!children) return std::nullopt;
    std::size_t arrOpen = skipWs(payload, *children + std::string_view("/Children").size(), *shapesEnd);
    if (arrOpen >= *shapesEnd || payload[arrOpen] != '[') return std::nullopt;
    auto arrEnd = matchingArrayEnd(payload, arrOpen, *shapesEnd);
    if (!arrEnd) return std::nullopt;
    std::size_t q = skipWs(payload, arrOpen + 1, *arrEnd - 1);
    while (q + 1 < *arrEnd - 1) {
        if (asciiAt(payload, q, "<<")) {
            auto childEnd = matchingDictionaryEnd(payload, q, *arrEnd - 1);
            if (childEnd) return std::make_pair(q, *childEnd);
            return std::nullopt;
        }
        ++q;
        q = skipWs(payload, q, *arrEnd - 1);
    }
    return std::nullopt;
}


std::size_t textRunArrayCount(
    const std::vector<uint8_t>& payload,
    std::string_view containerKey) {
    auto key = findExactPsKey(payload, containerKey, 0, payload.size());
    if (!key) return 0;
    std::size_t dictOpen = skipWs(payload, *key + containerKey.size(), payload.size());
    if (dictOpen >= payload.size() || !asciiAt(payload, dictOpen, "<<")) return 0;
    auto dictEnd = matchingDictionaryEnd(payload, dictOpen, payload.size());
    if (!dictEnd) return 0;
    auto runKey = findExactPsKey(payload, "/RunArray", dictOpen, *dictEnd);
    if (!runKey) return 0;
    std::size_t arrOpen = skipWs(payload, *runKey + std::string_view("/RunArray").size(), *dictEnd);
    if (arrOpen >= *dictEnd || payload[arrOpen] != '[') return 0;
    auto arrEnd = matchingArrayEnd(payload, arrOpen, *dictEnd);
    if (!arrEnd) return 0;

    std::size_t count = 0;
    std::size_t q = skipWs(payload, arrOpen + 1, *arrEnd - 1);
    while (q < *arrEnd - 1) {
        if (asciiAt(payload, q, "<<")) {
            auto itemEnd = matchingDictionaryEnd(payload, q, *arrEnd - 1);
            if (!itemEnd) break;
            ++count;
            q = *itemEnd;
        } else {
            ++q;
        }
        q = skipWs(payload, q, *arrEnd - 1);
    }
    return count;
}

bool nonZeroDoubleAfterKey(
    const std::vector<uint8_t>& payload,
    std::string_view key,
    std::size_t start,
    std::size_t end,
    double eps = 1e-6) {
    auto v = parseDoubleAfterKey(payload, key, start, end);
    return v && std::fabs(*v) > eps;
}

bool nonZeroIntAfterKey(
    const std::vector<uint8_t>& payload,
    std::string_view key,
    std::size_t start,
    std::size_t end) {
    auto v = parseIntAfterKey(payload, key, start, end);
    return v && *v != 0;
}

TextRenderSpec extractRenderSpecFromTySh(const std::vector<uint8_t>& tysh) {
    TextRenderSpec spec;
    if (auto text = parseDescriptorText(tysh)) {
        spec.text_utf8 = encodeUtf8(text->text);
        spec.original_text_utf8 = spec.text_utf8;
    }

    if (tysh.size() >= 50) {
        spec.transform_xx = beDouble(tysh, 2);
        spec.transform_xy = beDouble(tysh, 10);
        spec.transform_yx = beDouble(tysh, 18);
        spec.transform_yy = beDouble(tysh, 26);
        spec.origin_x = beDouble(tysh, 34);
        spec.origin_y = beDouble(tysh, 42);
        spec.nontrivial_transform =
            std::fabs(spec.transform_xx - 1.0) > 1e-6 ||
            std::fabs(spec.transform_yy - 1.0) > 1e-6 ||
            std::fabs(spec.transform_xy) > 1e-6 ||
            std::fabs(spec.transform_yx) > 1e-6;
        // Positive axis-aligned scaling is safe in v21 because the existing
        // Photoshop alpha cache calibrates local text units back to document
        // pixels. Rotation/skew/reflection still needs a transformed raster.
        spec.rotated_or_skewed =
            std::fabs(spec.transform_xy) > 1e-6 ||
            std::fabs(spec.transform_yx) > 1e-6 ||
            spec.transform_xx <= 0.0 || spec.transform_yy <= 0.0;
    }
    // Photoshop writes warpStyle/warpNone even on unwarped text. Any warpStyle
    // without the warpNone token is conservatively treated as real text warp.
    spec.warped_text = findAscii(tysh, "warpStyle", 0).has_value() &&
                       !findAscii(tysh, "warpNone", 0).has_value();

    const auto orientationEnd = std::min<std::size_t>(tysh.size(), 550);
    if (auto vrtc = findAscii(tysh, "Vrtc", 0); vrtc && *vrtc < orientationEnd) {
        spec.horizontal = false;
    }

    auto engine = findEngineSpan(tysh);
    if (!engine) return spec;
    auto payload = slice(tysh, engine->value_offset, engine->value_offset + engine->byte_count);
    const auto fonts = extractFontsFromPayload(payload);
    if (!fonts.empty()) {
        spec.font_postscript_name = fonts.front();
        spec.original_font_postscript_name = fonts.front();
    }
    if (auto bbox = readTyShBoundingBox(tysh)) {
        spec.has_bounding_box = true;
        spec.bounding_left = (*bbox)[0];
        spec.bounding_top = (*bbox)[1];
        spec.bounding_right = (*bbox)[2];
        spec.bounding_bottom = (*bbox)[3];
    }

    if (auto shape = firstTextShapeDictionary(payload)) {
        const auto [shapeStart, shapeEnd] = *shape;
        if (auto type = parseIntAfterKey(payload, "/ShapeType", shapeStart, shapeEnd)) {
            spec.paragraph_text = *type == 1;
            spec.path_text = *type == 2;
        }
        if (spec.paragraph_text) {
            auto box = parseNumberArrayAfterKey(payload, "/BoxBounds", shapeStart, shapeEnd);
            if (box.size() >= 4 && box[2] > box[0] && box[3] > box[1]) {
                spec.has_text_box = true;
                spec.text_box_left = box[0];
                spec.text_box_top = box[1];
                spec.text_box_right = box[2];
                spec.text_box_bottom = box[3];
            }
        }
    }

    spec.multiple_style_runs = textRunArrayCount(payload, "/StyleRun") > 1;
    spec.multiple_paragraph_runs = textRunArrayCount(payload, "/ParagraphRun") > 1;

    if (auto para = firstParagraphRunDictionary(payload)) {
        const auto [paraStart, paraEnd] = *para;
        if (auto v = parseIntAfterKey(payload, "/Justification", paraStart, paraEnd)) {
            spec.justification = std::clamp(*v, 0, 6);
        }
        // These materially affect paragraph geometry but are not yet mapped to
        // DirectWrite by the local raster cache. Detect rather than silently
        // producing pixels that only correct after entering Photoshop edit.
        if (nonZeroDoubleAfterKey(payload, "/FirstLineIndent", paraStart, paraEnd) ||
            nonZeroDoubleAfterKey(payload, "/StartIndent", paraStart, paraEnd) ||
            nonZeroDoubleAfterKey(payload, "/EndIndent", paraStart, paraEnd) ||
            nonZeroDoubleAfterKey(payload, "/SpaceBefore", paraStart, paraEnd) ||
            nonZeroDoubleAfterKey(payload, "/SpaceAfter", paraStart, paraEnd)) {
            spec.advanced_text_style = true;
        }
    }

    auto run = firstStyleRunDictionary(payload);
    if (!run) return spec;
    const auto [runStart, runEnd] = *run;

    if (auto v = parseDoubleAfterKey(payload, "/FontSize", runStart, runEnd)) spec.font_size = *v;
    spec.original_font_size = spec.font_size;
    if (auto v = parseDoubleAfterKey(payload, "/Tracking", runStart, runEnd)) spec.tracking = *v;
    if (auto v = parseDoubleAfterKey(payload, "/HorizontalScale", runStart, runEnd)) spec.horizontal_scale = *v;
    if (auto v = parseDoubleAfterKey(payload, "/VerticalScale", runStart, runEnd)) spec.vertical_scale = *v;
    if (auto v = parseBoolAfterKey(payload, "/FauxBold", runStart, runEnd)) spec.faux_bold = *v;
    if (auto v = parseBoolAfterKey(payload, "/FauxItalic", runStart, runEnd)) spec.faux_italic = *v;
    if (auto v = parseBoolAfterKey(payload, "/AutoLeading", runStart, runEnd)) spec.auto_leading = *v;
    if (auto v = parseDoubleAfterKey(payload, "/Leading", runStart, runEnd)) spec.leading = *v;

    if (auto v = parseBoolAfterKey(payload, "/Underline", runStart, runEnd)) spec.underline = *v;
    if (auto v = parseIntAfterKey(payload, "/UnderlinePosition", runStart, runEnd); v && *v != 0) spec.underline = true;
    if (auto v = parseBoolAfterKey(payload, "/Strikethrough", runStart, runEnd)) spec.strikethrough = *v;
    if (auto v = parseIntAfterKey(payload, "/StrikethroughPosition", runStart, runEnd); v && *v != 0) spec.strikethrough = true;

    // Detect single-run character features that change glyph geometry/painting
    // but are not yet reproduced by this lightweight DirectWrite cache.
    if (nonZeroDoubleAfterKey(payload, "/BaselineShift", runStart, runEnd) ||
        nonZeroDoubleAfterKey(payload, "/CharacterRotation", runStart, runEnd) ||
        nonZeroDoubleAfterKey(payload, "/Tsume", runStart, runEnd) ||
        nonZeroDoubleAfterKey(payload, "/LeftAki", runStart, runEnd) ||
        nonZeroDoubleAfterKey(payload, "/RightAki", runStart, runEnd) ||
        nonZeroDoubleAfterKey(payload, "/JiDori", runStart, runEnd) ||
        nonZeroIntAfterKey(payload, "/FontCaps", runStart, runEnd) ||
        nonZeroIntAfterKey(payload, "/FontBaseline", runStart, runEnd) ||
        nonZeroIntAfterKey(payload, "/FontOTPosition", runStart, runEnd)) {
        spec.advanced_text_style = true;
    }
    if (auto stroke = parseBoolAfterKey(payload, "/StrokeFlag", runStart, runEnd); stroke && *stroke) {
        spec.advanced_text_style = true;
    }
    if (auto strokeVisible = parseBoolAfterKey(payload, "/StrokeVisibleFlag", runStart, runEnd); strokeVisible && *strokeVisible) {
        spec.advanced_text_style = true;
    }
    if (auto fillVisible = parseBoolAfterKey(payload, "/FillVisibleFlag", runStart, runEnd); fillVisible && !*fillVisible) {
        spec.advanced_text_style = true;
    }
    if (auto noBreak = parseBoolAfterKey(payload, "/NoBreak", runStart, runEnd); noBreak && *noBreak) {
        spec.advanced_text_style = true;
    }
    if (auto wari = parseBoolAfterKey(payload, "/EnableWariChu", runStart, runEnd); wari && *wari) {
        spec.advanced_text_style = true;
    }

    if (auto fill = findExactPsKey(payload, "/FillColor", runStart, runEnd)) {
        std::size_t fillOpen = skipWs(payload, *fill + std::string_view("/FillColor").size(), runEnd);
        if (fillOpen < runEnd && asciiAt(payload, fillOpen, "<<")) {
            if (auto fillEnd = matchingDictionaryEnd(payload, fillOpen, runEnd)) {
                auto values = parseNumberArrayAfterKey(payload, "/Values", fillOpen, *fillEnd);
                if (values.size() >= 4) {
                    spec.fill_a = std::clamp(values[0], 0.0, 1.0);
                    spec.fill_r = std::clamp(values[1], 0.0, 1.0);
                    spec.fill_g = std::clamp(values[2], 0.0, 1.0);
                    spec.fill_b = std::clamp(values[3], 0.0, 1.0);
                }
            }
        }
    }
    return spec;
}

struct IntTokenSpan {
    std::size_t start = 0;
    std::size_t end = 0;
    int32_t value = 0;
};

std::optional<IntTokenSpan> intTokenAfterKey(
    const std::vector<uint8_t>& d,
    std::string_view key,
    std::size_t start,
    std::size_t end) {
    auto k = findExactPsKey(d, key, start, end);
    if (!k) return std::nullopt;
    std::size_t p = skipWs(d, *k + key.size(), end);
    if (p >= end) return std::nullopt;
    const std::size_t tokenStart = p;
    bool neg = false;
    if (d[p] == '-') { neg = true; ++p; }
    if (p >= end || d[p] < '0' || d[p] > '9') return std::nullopt;
    int64_t value = 0;
    while (p < end && d[p] >= '0' && d[p] <= '9') {
        value = value * 10 + (d[p] - '0');
        if (value > static_cast<int64_t>(std::numeric_limits<int32_t>::max()) + 1) return std::nullopt;
        ++p;
    }
    if (neg) value = -value;
    if (value < std::numeric_limits<int32_t>::min() || value > std::numeric_limits<int32_t>::max()) {
        return std::nullopt;
    }
    return IntTokenSpan{tokenStart, p, static_cast<int32_t>(value)};
}

struct FontSetEntrySpan {
    std::size_t dict_start = 0;
    std::size_t dict_end = 0;
    std::string name;
};

struct FontSetSpan {
    std::size_t array_open = 0;
    std::size_t array_end = 0; // one past ']'
    std::vector<FontSetEntrySpan> entries;
};

std::vector<FontSetSpan> findFontSets(const std::vector<uint8_t>& payload) {
    std::vector<FontSetSpan> sets;
    std::size_t search = 0;
    constexpr std::string_view marker = "/FontSet";
    while (auto fs = findExactPsKey(payload, marker, search, payload.size())) {
        std::size_t open = skipWs(payload, *fs + marker.size(), payload.size());
        if (open >= payload.size() || payload[open] != '[') {
            search = *fs + 1;
            continue;
        }
        auto arrEnd = matchingArrayEnd(payload, open, payload.size());
        if (!arrEnd) break;

        FontSetSpan set;
        set.array_open = open;
        set.array_end = *arrEnd;
        std::size_t q = open + 1;
        while (q + 1 < *arrEnd - 1) {
            q = skipWs(payload, q, *arrEnd - 1);
            if (q + 1 >= *arrEnd - 1) break;
            if (!asciiAt(payload, q, "<<")) { ++q; continue; }
            auto dictEnd = matchingDictionaryEnd(payload, q, *arrEnd - 1);
            if (!dictEnd) break;

            FontSetEntrySpan e;
            e.dict_start = q;
            e.dict_end = *dictEnd;
            if (auto n = findExactPsKey(payload, "/Name", q, *dictEnd)) {
                std::size_t p = skipWs(payload, *n + std::string_view("/Name").size(), *dictEnd);
                if (p < *dictEnd && payload[p] == '(') {
                    if (auto lr = literalContentRange(payload, p, *dictEnd)) {
                        auto raw = unescapePsLiteral(payload, lr->first, lr->second);
                        e.name = encodeUtf8(decodeUtf16Be(raw));
                    }
                }
            }
            set.entries.push_back(std::move(e));
            q = *dictEnd;
        }
        sets.push_back(std::move(set));
        search = *arrEnd;
    }
    return sets;
}

std::optional<std::vector<uint8_t>> cloneFontEntryWithName(
    const std::vector<uint8_t>& payload,
    const FontSetEntrySpan& source,
    const std::string& postscript) {
    if (source.dict_start >= source.dict_end || source.dict_end > payload.size()) return std::nullopt;
    std::vector<uint8_t> entry = slice(payload, source.dict_start, source.dict_end);
    auto n = findExactPsKey(entry, "/Name", 0, entry.size());
    if (!n) return std::nullopt;
    std::size_t p = skipWs(entry, *n + std::string_view("/Name").size(), entry.size());
    if (p >= entry.size() || entry[p] != '(') return std::nullopt;
    auto lr = literalContentRange(entry, p, entry.size());
    if (!lr) return std::nullopt;

    std::u16string u16;
    if (!decodeUtf8(postscript, u16)) return std::nullopt;
    auto replacement = escapePsLiteral(encodeUtf16Be(u16, true));
    replaceRange(entry, lr->first, lr->second, replacement);
    return entry;
}

std::vector<uint8_t> intTokenBytes(int32_t value) {
    const auto s = std::to_string(value);
    return {s.begin(), s.end()};
}

std::vector<uint8_t> doubleTokenBytes(double value) {
    if (!std::isfinite(value)) return {};
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << std::fixed << std::setprecision(6) << value;
    std::string text = oss.str();
    while (text.size() > 1 && text.back() == '0') text.pop_back();
    if (!text.empty() && text.back() == '.') text.pop_back();
    if (text == "-0") text = "0";
    return {text.begin(), text.end()};
}

struct NumberTokenSpan {
    std::size_t start = 0;
    std::size_t end = 0;
};

std::optional<NumberTokenSpan> numberTokenAfterKey(
    const std::vector<uint8_t>& d,
    std::string_view key,
    std::size_t start,
    std::size_t end) {
    auto k = findExactPsKey(d, key, start, end);
    if (!k) return std::nullopt;
    std::size_t p = skipWs(d, *k + key.size(), end);
    if (p >= end) return std::nullopt;
    const std::size_t tokenStart = p;
    while (p < end && !isPsDelimiter(d[p])) ++p;
    if (p == tokenStart) return std::nullopt;
    std::string token(reinterpret_cast<const char*>(d.data() + tokenStart), p - tokenStart);
    char* tail = nullptr;
    const double parsed = std::strtod(token.c_str(), &tail);
    if (tail == token.c_str() || (tail && *tail != '\0') || !std::isfinite(parsed)) return std::nullopt;
    return NumberTokenSpan{tokenStart, p};
}

bool patchStyleRunFonts(
    const std::vector<uint8_t>& payload,
    int32_t newIndex,
    std::vector<std::tuple<std::size_t, std::size_t, std::vector<uint8_t>>>& patches) {
    bool touched = false;
    std::size_t styleSearch = 0;
    while (auto style = findExactPsKey(payload, "/StyleRun", styleSearch, payload.size())) {
        std::size_t styleOpen = skipWs(payload, *style + std::string_view("/StyleRun").size(), payload.size());
        if (styleOpen + 1 >= payload.size() || !asciiAt(payload, styleOpen, "<<")) {
            styleSearch = *style + 1;
            continue;
        }
        auto styleEnd = matchingDictionaryEnd(payload, styleOpen, payload.size());
        if (!styleEnd) break;
        auto runArray = findExactPsKey(payload, "/RunArray", styleOpen, *styleEnd);
        if (runArray) {
            std::size_t arrOpen = skipWs(payload, *runArray + std::string_view("/RunArray").size(), *styleEnd);
            if (arrOpen < *styleEnd && payload[arrOpen] == '[') {
                if (auto arrEnd = matchingArrayEnd(payload, arrOpen, *styleEnd)) {
                    std::size_t q = arrOpen + 1;
                    while (q + 1 < *arrEnd - 1) {
                        q = skipWs(payload, q, *arrEnd - 1);
                        if (q + 1 >= *arrEnd - 1) break;
                        if (!asciiAt(payload, q, "<<")) { ++q; continue; }
                        auto runEnd = matchingDictionaryEnd(payload, q, *arrEnd - 1);
                        if (!runEnd) break;
                        if (auto font = intTokenAfterKey(payload, "/Font", q, *runEnd)) {
                            patches.push_back({font->start, font->end, intTokenBytes(newIndex)});
                            touched = true;
                        }
                        q = *runEnd;
                    }
                }
            }
        }
        styleSearch = *styleEnd;
    }
    return touched;
}

bool patchStyleRunFontSizes(
    const std::vector<uint8_t>& payload,
    double newSize,
    std::vector<std::tuple<std::size_t, std::size_t, std::vector<uint8_t>>>& patches) {
    const auto replacement = doubleTokenBytes(newSize);
    if (replacement.empty()) return false;
    bool touched = false;
    std::size_t styleSearch = 0;
    while (auto style = findExactPsKey(payload, "/StyleRun", styleSearch, payload.size())) {
        std::size_t styleOpen = skipWs(payload, *style + std::string_view("/StyleRun").size(), payload.size());
        if (styleOpen + 1 >= payload.size() || !asciiAt(payload, styleOpen, "<<")) {
            styleSearch = *style + 1;
            continue;
        }
        auto styleEnd = matchingDictionaryEnd(payload, styleOpen, payload.size());
        if (!styleEnd) break;
        auto runArray = findExactPsKey(payload, "/RunArray", styleOpen, *styleEnd);
        if (runArray) {
            std::size_t arrOpen = skipWs(payload, *runArray + std::string_view("/RunArray").size(), *styleEnd);
            if (arrOpen < *styleEnd && payload[arrOpen] == '[') {
                if (auto arrEnd = matchingArrayEnd(payload, arrOpen, *styleEnd)) {
                    std::size_t q = arrOpen + 1;
                    while (q + 1 < *arrEnd - 1) {
                        q = skipWs(payload, q, *arrEnd - 1);
                        if (q + 1 >= *arrEnd - 1) break;
                        if (!asciiAt(payload, q, "<<")) { ++q; continue; }
                        auto runEnd = matchingDictionaryEnd(payload, q, *arrEnd - 1);
                        if (!runEnd) break;
                        if (auto size = numberTokenAfterKey(payload, "/FontSize", q, *runEnd)) {
                            patches.push_back({size->start, size->end, replacement});
                            touched = true;
                        }
                        q = *runEnd;
                    }
                }
            }
        }
        styleSearch = *styleEnd;
    }
    return touched;
}

bool patchNormalStyleFont(
    const std::vector<uint8_t>& payload,
    int32_t newIndex,
    std::vector<std::tuple<std::size_t, std::size_t, std::vector<uint8_t>>>& patches) {
    auto normalIndex = parseIntAfterKey(payload, "/TheNormalStyleSheet", 0, payload.size());
    if (!normalIndex || *normalIndex < 0) return false;

    auto styleSet = findExactPsKey(payload, "/StyleSheetSet", 0, payload.size());
    if (!styleSet) return false;
    std::size_t open = skipWs(payload, *styleSet + std::string_view("/StyleSheetSet").size(), payload.size());
    if (open >= payload.size() || payload[open] != '[') return false;
    auto arrEnd = matchingArrayEnd(payload, open, payload.size());
    if (!arrEnd) return false;

    std::size_t q = open + 1;
    int32_t index = 0;
    while (q + 1 < *arrEnd - 1) {
        q = skipWs(payload, q, *arrEnd - 1);
        if (q + 1 >= *arrEnd - 1) break;
        if (!asciiAt(payload, q, "<<")) { ++q; continue; }
        auto dictEnd = matchingDictionaryEnd(payload, q, *arrEnd - 1);
        if (!dictEnd) break;
        if (index == *normalIndex) {
            if (auto font = intTokenAfterKey(payload, "/Font", q, *dictEnd)) {
                patches.push_back({font->start, font->end, intTokenBytes(newIndex)});
                return true;
            }
            return false;
        }
        ++index;
        q = *dictEnd;
    }
    return false;
}

bool setFontInPayload(std::vector<uint8_t>& payload, const std::string& postscript) {
    auto sets = findFontSets(payload);
    if (sets.empty() || sets.front().entries.empty()) return false;

    // FontSet indices are resources. Never rename existing entries: Photoshop may
    // reuse those indices while rebuilding other text layers. Instead select an
    // existing matching entry or append a new one, then point only this TySh's
    // style runs / normal style at that index.
    int32_t newIndex = -1;
    for (std::size_t i = 0; i < sets.front().entries.size(); ++i) {
        if (sets.front().entries[i].name == postscript) {
            newIndex = static_cast<int32_t>(i);
            break;
        }
    }

    struct Patch { std::size_t a, b; std::vector<uint8_t> r; };
    std::vector<Patch> patches;

    if (newIndex < 0) {
        if (sets.front().entries.size() > static_cast<std::size_t>(std::numeric_limits<int32_t>::max())) return false;
        newIndex = static_cast<int32_t>(sets.front().entries.size());

        // Clone a real existing font entry to preserve Script / FontType / Synthetic
        // fields, replacing only its Name. Prefer the primary used font entry.
        const FontSetEntrySpan* templateEntry = nullptr;
        auto used = extractFontsFromPayload(payload);
        if (!used.empty()) {
            for (const auto& e : sets.front().entries) {
                if (e.name == used.front()) { templateEntry = &e; break; }
            }
        }
        if (!templateEntry) {
            for (const auto& e : sets.front().entries) {
                if (!e.name.empty() && e.name != "AdobeInvisFont") { templateEntry = &e; break; }
            }
        }
        if (!templateEntry) templateEntry = &sets.front().entries.front();
        auto newEntry = cloneFontEntryWithName(payload, *templateEntry, postscript);
        if (!newEntry) return false;

        std::vector<uint8_t> insertion;
        insertion.push_back(' ');
        insertion.insert(insertion.end(), newEntry->begin(), newEntry->end());
        insertion.push_back(' ');

        // ResourceDict/FontSet and DocumentResources/FontSet are mirrors. Append
        // the new resource; do not change any existing names or indices.
        for (const auto& set : sets) {
            const bool alreadyPresent = std::any_of(set.entries.begin(), set.entries.end(),
                [&](const FontSetEntrySpan& e){ return e.name == postscript; });
            if (!alreadyPresent) {
                patches.push_back({set.array_end - 1, set.array_end - 1, insertion});
            }
        }
    }

    std::vector<std::tuple<std::size_t, std::size_t, std::vector<uint8_t>>> stylePatches;
    const bool runsTouched = patchStyleRunFonts(payload, newIndex, stylePatches);
    const bool normalTouched = patchNormalStyleFont(payload, newIndex, stylePatches);
    if (!runsTouched && !normalTouched) return false;
    for (auto& p : stylePatches) {
        patches.push_back({std::get<0>(p), std::get<1>(p), std::move(std::get<2>(p))});
    }

    std::sort(patches.begin(), patches.end(), [](const Patch& a, const Patch& b){
        if (a.a != b.a) return a.a > b.a;
        return a.b > b.b;
    });
    for (const auto& p : patches) replaceRange(payload, p.a, p.b, p.r);
    return true;
}


bool setFontSizeInPayload(std::vector<uint8_t>& payload, double size) {
    if (!(size > 0.0) || !std::isfinite(size)) return false;
    std::vector<std::tuple<std::size_t, std::size_t, std::vector<uint8_t>>> patches;
    if (!patchStyleRunFontSizes(payload, size, patches)) return false;
    std::sort(patches.begin(), patches.end(), [](const auto& a, const auto& b) {
        if (std::get<0>(a) != std::get<0>(b)) return std::get<0>(a) > std::get<0>(b);
        return std::get<1>(a) > std::get<1>(b);
    });
    for (const auto& p : patches) {
        replaceRange(payload, std::get<0>(p), std::get<1>(p), std::get<2>(p));
    }
    return true;
}

bool setTextColorInPayload(std::vector<uint8_t>& payload, double r, double g, double b) {
    if (!std::isfinite(r) || !std::isfinite(g) || !std::isfinite(b)) return false;
    r = std::clamp(r, 0.0, 1.0); g = std::clamp(g, 0.0, 1.0); b = std::clamp(b, 0.0, 1.0);
    auto run = firstStyleRunDictionary(payload);
    if (!run) return false;
    const auto [runStart, runEnd] = *run;
    auto fill = findExactPsKey(payload, "/FillColor", runStart, runEnd);
    if (!fill) return false;
    std::size_t fillOpen = skipWs(payload, *fill + std::string_view("/FillColor").size(), runEnd);
    if (fillOpen >= runEnd || !asciiAt(payload, fillOpen, "<<")) return false;
    auto fillEnd = matchingDictionaryEnd(payload, fillOpen, runEnd);
    if (!fillEnd) return false;
    auto valuesKey = findExactPsKey(payload, "/Values", fillOpen, *fillEnd);
    if (!valuesKey) return false;
    std::size_t arrStart = skipWs(payload, *valuesKey + std::string_view("/Values").size(), *fillEnd);
    if (arrStart >= *fillEnd || payload[arrStart] != '[') return false;
    auto arrEnd = matchingArrayEnd(payload, arrStart, *fillEnd);
    if (!arrEnd) return false;
    std::vector<uint8_t> repl{'[','1',' '};
    auto appendToken = [&](double v) {
        auto t = doubleTokenBytes(v);
        repl.insert(repl.end(), t.begin(), t.end());
        repl.push_back(' ');
    };
    appendToken(r); appendToken(g); appendToken(b);
    repl.back() = ']';
    replaceRange(payload, arrStart, *arrEnd, repl);
    return true;
}

bool setTextJustificationInPayload(std::vector<uint8_t>& payload, int justification) {
    justification = std::clamp(justification, 0, 6);
    auto para = firstParagraphRunDictionary(payload);
    if (!para) return false;
    const auto [start, end] = *para;
    auto token = intTokenAfterKey(payload, "/Justification", start, end);
    if (!token) return false;
    replaceRange(payload, token->start, token->end, intTokenBytes(justification));
    return true;
}

// -----------------------------------------------------------------------------
// Document-level Txt2 synchronization
// -----------------------------------------------------------------------------
// Photoshop stores a second, document-level text-engine representation in the
// Txt2 tagged block.  Deleting Txt2 is a useful fallback because Photoshop will
// rebuild it, but that necessarily triggers the "Update text layers" dialog.
// v21 keeps Txt2, patches the selected TextObject, refreshes View/RenderedData, and also refreshes layer pixels.

struct PsValueSpan {
    enum class Kind { Dictionary, Array, Literal, Name, Token, HexString };
    std::size_t start = 0;
    std::size_t end = 0; // exclusive
    Kind kind = Kind::Token;
};

std::optional<PsValueSpan> parsePsValueSpan(
    const std::vector<uint8_t>& d, std::size_t p, std::size_t end) {
    end = std::min(end, d.size());
    p = skipWs(d, p, end);
    if (p >= end) return std::nullopt;

    if (p + 1 < end && asciiAt(d, p, "<<")) {
        auto e = matchingDictionaryEnd(d, p, end);
        if (!e) return std::nullopt;
        return PsValueSpan{p, *e, PsValueSpan::Kind::Dictionary};
    }
    if (d[p] == '[') {
        auto e = matchingArrayEnd(d, p, end);
        if (!e) return std::nullopt;
        return PsValueSpan{p, *e, PsValueSpan::Kind::Array};
    }
    if (d[p] == '(') {
        auto lr = literalContentRange(d, p, end);
        if (!lr) return std::nullopt;
        return PsValueSpan{p, lr->second + 1, PsValueSpan::Kind::Literal};
    }
    if (d[p] == '<' && !(p + 1 < end && d[p + 1] == '<')) {
        std::size_t q = p + 1;
        while (q < end && d[q] != '>') ++q;
        if (q >= end) return std::nullopt;
        return PsValueSpan{p, q + 1, PsValueSpan::Kind::HexString};
    }
    if (d[p] == '/') {
        std::size_t q = p + 1;
        while (q < end && !isPsDelimiter(d[q])) ++q;
        return PsValueSpan{p, q, PsValueSpan::Kind::Name};
    }

    std::size_t q = p;
    while (q < end && !isPsDelimiter(d[q])) ++q;
    if (q == p) return std::nullopt;
    return PsValueSpan{p, q, PsValueSpan::Kind::Token};
}

std::optional<std::string_view> psNameView(
    const std::vector<uint8_t>& d, std::size_t p, std::size_t end) {
    end = std::min(end, d.size());
    if (p >= end || d[p] != '/') return std::nullopt;
    std::size_t q = p + 1;
    while (q < end && !isPsDelimiter(d[q])) ++q;
    return std::string_view(reinterpret_cast<const char*>(d.data() + p), q - p);
}

std::optional<PsValueSpan> immediateKeyValueInRange(
    const std::vector<uint8_t>& d,
    std::size_t bodyStart,
    std::size_t bodyEnd,
    std::string_view key) {
    bodyEnd = std::min(bodyEnd, d.size());
    std::size_t p = bodyStart;
    while (p < bodyEnd) {
        p = skipWs(d, p, bodyEnd);
        if (p >= bodyEnd) break;

        auto keyView = psNameView(d, p, bodyEnd);
        if (!keyView) {
            // Be tolerant of isolated separators/padding in unknown Txt2 versions.
            ++p;
            continue;
        }
        const std::size_t keyEnd = p + keyView->size();
        auto value = parsePsValueSpan(d, keyEnd, bodyEnd);
        if (!value) return std::nullopt;
        if (*keyView == key) return value;
        p = value->end;
    }
    return std::nullopt;
}

std::optional<PsValueSpan> immediateDictValue(
    const std::vector<uint8_t>& d, const PsValueSpan& dict, std::string_view key) {
    if (dict.kind != PsValueSpan::Kind::Dictionary || dict.end < dict.start + 4) return std::nullopt;
    return immediateKeyValueInRange(d, dict.start + 2, dict.end - 2, key);
}

std::optional<PsValueSpan> txt2RootValue(
    const std::vector<uint8_t>& d, std::string_view key) {
    return immediateKeyValueInRange(d, 0, d.size(), key);
}

std::vector<PsValueSpan> immediateArrayValues(
    const std::vector<uint8_t>& d, const PsValueSpan& array) {
    std::vector<PsValueSpan> out;
    if (array.kind != PsValueSpan::Kind::Array || array.end < array.start + 2) return out;
    std::size_t p = array.start + 1;
    const std::size_t end = array.end - 1;
    while (p < end) {
        p = skipWs(d, p, end);
        if (p >= end) break;
        auto value = parsePsValueSpan(d, p, end);
        if (!value) break;
        out.push_back(*value);
        p = value->end;
    }
    return out;
}

std::optional<int32_t> tokenToInt(const std::vector<uint8_t>& d, const PsValueSpan& v) {
    if (v.kind != PsValueSpan::Kind::Token || v.start >= v.end || v.end > d.size()) return std::nullopt;
    bool neg = false;
    std::size_t p = v.start;
    if (d[p] == '-') { neg = true; ++p; }
    if (p >= v.end) return std::nullopt;
    int64_t n = 0;
    for (; p < v.end; ++p) {
        if (d[p] < '0' || d[p] > '9') return std::nullopt;
        n = n * 10 + (d[p] - '0');
        if (n > static_cast<int64_t>(std::numeric_limits<int32_t>::max()) + 1) return std::nullopt;
    }
    if (neg) n = -n;
    if (n < std::numeric_limits<int32_t>::min() || n > std::numeric_limits<int32_t>::max()) return std::nullopt;
    return static_cast<int32_t>(n);
}

std::optional<std::u16string> literalToUtf16(const std::vector<uint8_t>& d, const PsValueSpan& v) {
    if (v.kind != PsValueSpan::Kind::Literal || v.end < v.start + 2) return std::nullopt;
    auto raw = unescapePsLiteral(d, v.start + 1, v.end - 1);
    return decodeUtf16Be(raw);
}

std::vector<uint8_t> utf16LiteralValueBytes(const std::u16string& text) {
    auto escaped = escapePsLiteral(encodeUtf16Be(text, true));
    std::vector<uint8_t> out;
    out.reserve(escaped.size() + 2);
    out.push_back('(');
    out.insert(out.end(), escaped.begin(), escaped.end());
    out.push_back(')');
    return out;
}

std::optional<int32_t> parseTyShTextIndex(const std::vector<uint8_t>& tysh) {
    constexpr std::string_view marker = "TextIndexlong";
    auto p = findAscii(tysh, marker);
    if (!p) return std::nullopt;
    const std::size_t value = *p + marker.size();
    if (value + 4 > tysh.size()) return std::nullopt;
    const uint32_t raw = be32(tysh, value);
    if (raw > static_cast<uint32_t>(std::numeric_limits<int32_t>::max())) return std::nullopt;
    return static_cast<int32_t>(raw);
}

std::optional<PsValueSpan> txt2TextObjectsArray(const std::vector<uint8_t>& payload) {
    auto documentObjects = txt2RootValue(payload, "/1");
    if (!documentObjects || documentObjects->kind != PsValueSpan::Kind::Dictionary) return std::nullopt;
    auto textObjects = immediateDictValue(payload, *documentObjects, "/1");
    if (!textObjects || textObjects->kind != PsValueSpan::Kind::Array) return std::nullopt;
    return textObjects;
}

std::optional<PsValueSpan> txt2TextObject(
    const std::vector<uint8_t>& payload, int32_t textIndex) {
    if (textIndex < 0) return std::nullopt;
    auto array = txt2TextObjectsArray(payload);
    if (!array) return std::nullopt;
    auto objects = immediateArrayValues(payload, *array);
    const auto idx = static_cast<std::size_t>(textIndex);
    if (idx >= objects.size() || objects[idx].kind != PsValueSpan::Kind::Dictionary) return std::nullopt;
    return objects[idx];
}

std::optional<PsValueSpan> txt2TextModel(
    const std::vector<uint8_t>& payload, int32_t textIndex) {
    auto object = txt2TextObject(payload, textIndex);
    if (!object) return std::nullopt;
    auto model = immediateDictValue(payload, *object, "/0");
    if (!model || model->kind != PsValueSpan::Kind::Dictionary) return std::nullopt;
    return model;
}

std::optional<PsValueSpan> txt2TextView(
    const std::vector<uint8_t>& payload, int32_t textIndex) {
    auto object = txt2TextObject(payload, textIndex);
    if (!object) return std::nullopt;
    auto view = immediateDictValue(payload, *object, "/1");
    if (!view || view->kind != PsValueSpan::Kind::Dictionary) return std::nullopt;
    return view;
}

struct Txt2RunLengthRef {
    PsValueSpan token;
    int32_t value = 0;
};

std::vector<Txt2RunLengthRef> txt2RunLengths(
    const std::vector<uint8_t>& payload,
    const PsValueSpan& model,
    std::string_view runKey) {
    std::vector<Txt2RunLengthRef> out;
    auto runContainer = immediateDictValue(payload, model, runKey);
    if (!runContainer || runContainer->kind != PsValueSpan::Kind::Dictionary) return out;
    auto runArray = immediateDictValue(payload, *runContainer, "/0");
    if (!runArray || runArray->kind != PsValueSpan::Kind::Array) return out;
    for (const auto& run : immediateArrayValues(payload, *runArray)) {
        if (run.kind != PsValueSpan::Kind::Dictionary) continue;
        auto length = immediateDictValue(payload, run, "/1");
        if (!length) continue;
        auto n = tokenToInt(payload, *length);
        if (!n) continue;
        out.push_back(Txt2RunLengthRef{*length, *n});
    }
    return out;
}

bool patchTxt2RunLengths(
    std::vector<uint8_t>& payload,
    int32_t textIndex,
    std::string_view runKey,
    std::size_t oldPlain,
    std::size_t newPlain,
    std::size_t expectedOldTotal) {
    auto model = txt2TextModel(payload, textIndex);
    if (!model) return false;
    auto refs = txt2RunLengths(payload, *model, runKey);
    if (refs.empty()) return false;
    std::vector<int32_t> old;
    std::size_t sum = 0;
    for (const auto& r : refs) {
        if (r.value < 0) return false;
        old.push_back(r.value);
        sum += static_cast<std::size_t>(r.value);
    }
    if (sum != expectedOldTotal) return false;
    auto mapped = remapLengths(old, oldPlain, newPlain);
    if (mapped.size() != refs.size()) return false;

    struct Patch { std::size_t a, b; std::vector<uint8_t> r; };
    std::vector<Patch> patches;
    for (std::size_t i = 0; i < refs.size(); ++i) {
        patches.push_back({refs[i].token.start, refs[i].token.end, intTokenBytes(mapped[i])});
    }
    std::sort(patches.begin(), patches.end(), [](const Patch& a, const Patch& b){ return a.a > b.a; });
    for (const auto& p : patches) replaceRange(payload, p.a, p.b, p.r);
    return true;
}

std::size_t txt2LineCountFromUtf16(const std::u16string& text) {
    if (text.empty()) return 1u;
    std::size_t lines = 1u;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char16_t c = text[i];
        if (c == u'\r') {
            ++lines;
            if (i + 1u < text.size() && text[i + 1u] == u'\n') ++i;
        } else if (c == u'\n') {
            ++lines;
        }
    }
    return lines;
}

bool patchTxt2RenderedData(
    std::vector<uint8_t>& payload,
    int32_t textIndex,
    std::size_t textLength,
    std::size_t lineCount) {

    auto view = txt2TextView(payload, textIndex);
    if (!view) return false;

    auto rendered = immediateDictValue(payload, *view, "/RenderedData");
    if (!rendered) {
        // Match Krita's current PSD text writer: View may omit precomputed
        // Strikes but must still carry RenderedData describing the text run.
        std::string s =
            " /RenderedData << /RunArray [ << /RunData << /LineCount " +
            std::to_string(lineCount) +
            " >> /Length " +
            std::to_string(textLength) +
            " >> ] >> ";
        std::vector<uint8_t> bytes(s.begin(), s.end());
        replaceRange(payload, view->end - 2u, view->end - 2u, bytes);
        return true;
    }

    if (rendered->kind != PsValueSpan::Kind::Dictionary) return false;
    auto runArray = immediateDictValue(payload, *rendered, "/RunArray");
    if (!runArray || runArray->kind != PsValueSpan::Kind::Array) return false;
    auto runs = immediateArrayValues(payload, *runArray);
    if (runs.empty() || runs[0].kind != PsValueSpan::Kind::Dictionary) return false;

    auto runData = immediateDictValue(payload, runs[0], "/RunData");
    auto length = immediateDictValue(payload, runs[0], "/Length");
    if (!runData || runData->kind != PsValueSpan::Kind::Dictionary ||
        !length || length->kind != PsValueSpan::Kind::Token) {
        return false;
    }

    auto line = immediateDictValue(payload, *runData, "/LineCount");
    if (!line || line->kind != PsValueSpan::Kind::Token) return false;

    struct Patch { std::size_t a, b; std::vector<uint8_t> r; };
    std::vector<Patch> patches;
    patches.push_back({length->start, length->end, intTokenBytes(static_cast<int32_t>(textLength))});
    patches.push_back({line->start, line->end, intTokenBytes(static_cast<int32_t>(lineCount))});
    std::sort(patches.begin(), patches.end(), [](const Patch& a, const Patch& b){ return a.a > b.a; });
    for (const auto& p : patches) replaceRange(payload, p.a, p.b, p.r);
    return true;
}

bool refreshTxt2TargetView(
    std::vector<uint8_t>& payload,
    int32_t textIndex,
    const std::u16string& plainText) {

    auto view = txt2TextView(payload, textIndex);
    if (!view) return false;

    // Compressed Txt2 key /2 is View/Strikes. v14 cleared this cache but did
    // not write the companion RenderedData block, which left Photoshop with
    // an incomplete view state and forced the user to enter text-edit mode.
    //
    // Krita's current PSD writer intentionally emits text objects without
    // precomputed Strikes and adds RenderedData instead. Mirror that state:
    // clear stale glyph geometry + explicitly describe rendered run length.
    auto strikes = immediateDictValue(payload, *view, "/2");
    if (strikes && strikes->kind == PsValueSpan::Kind::Array) {
        const std::vector<uint8_t> empty{'[', ' ', ']'};
        replaceRange(payload, strikes->start, strikes->end, empty);
    }

    return patchTxt2RenderedData(
        payload,
        textIndex,
        plainText.size(),
        txt2LineCountFromUtf16(plainText));
}

std::optional<std::u16string> txt2PlainTextForView(
    const std::vector<uint8_t>& payload,
    int32_t textIndex) {
    auto model = txt2TextModel(payload, textIndex);
    if (!model) return std::nullopt;
    auto textValue = immediateDictValue(payload, *model, "/0");
    if (!textValue || textValue->kind != PsValueSpan::Kind::Literal) return std::nullopt;
    auto engine = literalToUtf16(payload, *textValue);
    if (!engine) return std::nullopt;

    // Photoshop text engine usually keeps a trailing CR in the model. For
    // RenderedData, use the visible/plain portion by dropping only trailing
    // NUL units; preserve CR/LF because they affect line count and run length.
    while (!engine->empty() && engine->back() == 0) engine->pop_back();
    // The EngineData model normally carries one terminal CR sentinel after the
    // visible text. It participates in Style/Paragraph run totals but should
    // not turn RenderedData into an extra visible line.
    if (!engine->empty() && engine->back() == u'\r') engine->pop_back();
    return engine;
}

std::optional<PsValueSpan> namedTxt2TextModel(
    const std::vector<uint8_t>& payload, int32_t textIndex) {
    if (textIndex < 0) return std::nullopt;
    auto keyPos = findAscii(payload, "/TextObjects", 0);
    if (!keyPos) return std::nullopt;
    auto objects = parsePsValueSpan(payload, *keyPos + std::string_view("/TextObjects").size(), payload.size());
    if (!objects || objects->kind != PsValueSpan::Kind::Array) return std::nullopt;
    auto values = immediateArrayValues(payload, *objects);
    const auto idx = static_cast<std::size_t>(textIndex);
    if (idx >= values.size() || values[idx].kind != PsValueSpan::Kind::Dictionary) return std::nullopt;
    auto model = immediateDictValue(payload, values[idx], "/Model");
    if (!model || model->kind != PsValueSpan::Kind::Dictionary) return std::nullopt;
    return model;
}

bool patchNamedTxt2RunLengths(
    std::vector<uint8_t>& payload,
    const PsValueSpan& model,
    std::string_view runKey,
    std::size_t oldPlain,
    std::size_t newPlain,
    std::size_t expectedOldTotal) {
    auto runContainer = immediateDictValue(payload, model, runKey);
    if (!runContainer || runContainer->kind != PsValueSpan::Kind::Dictionary) return false;
    auto runArray = immediateDictValue(payload, *runContainer, "/RunArray");
    if (!runArray || runArray->kind != PsValueSpan::Kind::Array) return false;
    struct Ref { PsValueSpan token; int32_t value = 0; };
    std::vector<Ref> refs;
    std::size_t sum = 0;
    for (const auto& run : immediateArrayValues(payload, *runArray)) {
        if (run.kind != PsValueSpan::Kind::Dictionary) continue;
        auto length = immediateDictValue(payload, run, "/Length");
        if (!length || length->kind != PsValueSpan::Kind::Token) continue;
        auto value = tokenToInt(payload, *length);
        if (!value || *value < 0) return false;
        refs.push_back({*length, *value});
        sum += static_cast<std::size_t>(*value);
    }
    if (refs.empty() || sum != expectedOldTotal) return false;
    std::vector<int32_t> old;
    old.reserve(refs.size());
    for (const auto& r : refs) old.push_back(r.value);
    auto mapped = remapLengths(old, oldPlain, newPlain);
    if (mapped.size() != refs.size()) return false;
    struct Patch { std::size_t a, b; std::vector<uint8_t> r; };
    std::vector<Patch> patches;
    for (std::size_t i = 0; i < refs.size(); ++i)
        patches.push_back({refs[i].token.start, refs[i].token.end, intTokenBytes(mapped[i])});
    std::sort(patches.begin(), patches.end(), [](const Patch& a, const Patch& b){ return a.a > b.a; });
    for (const auto& p : patches) replaceRange(payload, p.a, p.b, p.r);
    return true;
}

bool mutateTxt2Text(
    std::vector<uint8_t>& payload,
    int32_t textIndex,
    const std::string& oldUtf8,
    const std::string& newUtf8) {
    std::u16string oldPlain;
    std::u16string newPlain;
    if (!decodeUtf8(oldUtf8, oldPlain) || !decodeUtf8(newUtf8, newPlain)) return false;

    const bool numeric = txt2TextModel(payload, textIndex).has_value();
    auto model = numeric ? txt2TextModel(payload, textIndex) : namedTxt2TextModel(payload, textIndex);
    if (!model) return false;
    auto textValue = immediateDictValue(payload, *model, numeric ? "/0" : "/Text");
    if (!textValue || textValue->kind != PsValueSpan::Kind::Literal) return false;
    auto oldEngineOpt = literalToUtf16(payload, *textValue);
    if (!oldEngineOpt) return false;
    const auto& oldEngine = *oldEngineOpt;
    if (oldEngine.size() < oldPlain.size() ||
        !std::equal(oldPlain.begin(), oldPlain.end(), oldEngine.begin())) {
        return false;
    }

    std::u16string newEngine = newPlain;
    newEngine.append(oldEngine.begin() + static_cast<std::ptrdiff_t>(oldPlain.size()), oldEngine.end());
    const std::size_t oldTotal = oldEngine.size();

    // Patch run lengths before the text literal so all offsets are from one
    // internally consistent representation. Re-parse between operations.
    if (numeric) {
        (void)patchTxt2RunLengths(payload, textIndex, "/5", oldPlain.size(), newPlain.size(), oldTotal); // ParagraphRun
        (void)patchTxt2RunLengths(payload, textIndex, "/6", oldPlain.size(), newPlain.size(), oldTotal); // StyleRun
        model = txt2TextModel(payload, textIndex);
        if (!model) return false;
        textValue = immediateDictValue(payload, *model, "/0");
    } else {
        (void)patchNamedTxt2RunLengths(payload, *model, "/ParagraphRun", oldPlain.size(), newPlain.size(), oldTotal);
        // The first patch can change the decimal width of a run length, which
        // shifts every following byte. Re-parse the named model before patching
        // StyleRun so its offsets refer to the updated payload.
        model = namedTxt2TextModel(payload, textIndex);
        if (!model) return false;
        (void)patchNamedTxt2RunLengths(payload, *model, "/StyleRun", oldPlain.size(), newPlain.size(), oldTotal);
        model = namedTxt2TextModel(payload, textIndex);
        if (!model) return false;
        textValue = immediateDictValue(payload, *model, "/Text");
    }
    if (!textValue || textValue->kind != PsValueSpan::Kind::Literal) return false;
    replaceRange(payload, textValue->start, textValue->end, utf16LiteralValueBytes(newEngine));

    if (numeric) (void)refreshTxt2TargetView(payload, textIndex, newPlain);
    return true;
}

struct Txt2FontResource {
    PsValueSpan array_element;
    std::string name;
};

std::optional<PsValueSpan> txt2FontResourcesArray(const std::vector<uint8_t>& payload) {
    auto documentResources = txt2RootValue(payload, "/0");
    if (!documentResources || documentResources->kind != PsValueSpan::Kind::Dictionary) return std::nullopt;
    auto fontSet = immediateDictValue(payload, *documentResources, "/1");
    if (!fontSet || fontSet->kind != PsValueSpan::Kind::Dictionary) return std::nullopt;
    auto resources = immediateDictValue(payload, *fontSet, "/0");
    if (!resources || resources->kind != PsValueSpan::Kind::Array) return std::nullopt;
    return resources;
}

std::optional<PsValueSpan> txt2FontNameValue(
    const std::vector<uint8_t>& payload, const PsValueSpan& arrayElement) {
    if (arrayElement.kind != PsValueSpan::Kind::Dictionary) return std::nullopt;
    auto resource = immediateDictValue(payload, arrayElement, "/0");
    if (!resource || resource->kind != PsValueSpan::Kind::Dictionary) return std::nullopt;
    auto identifier = immediateDictValue(payload, *resource, "/0");
    if (!identifier || identifier->kind != PsValueSpan::Kind::Dictionary) return std::nullopt;
    auto name = immediateDictValue(payload, *identifier, "/0");
    if (!name || name->kind != PsValueSpan::Kind::Literal) return std::nullopt;
    return name;
}

std::vector<Txt2FontResource> txt2FontResources(const std::vector<uint8_t>& payload) {
    std::vector<Txt2FontResource> out;
    auto array = txt2FontResourcesArray(payload);
    if (!array) return out;
    for (const auto& element : immediateArrayValues(payload, *array)) {
        auto nameValue = txt2FontNameValue(payload, element);
        if (!nameValue) { out.push_back({element, {}}); continue; }
        auto name16 = literalToUtf16(payload, *nameValue);
        out.push_back({element, name16 ? encodeUtf8(*name16) : std::string{}});
    }
    return out;
}

std::optional<PsValueSpan> namedTxt2FontResourcesArray(const std::vector<uint8_t>& payload) {
    auto key = findAscii(payload, "/DocumentResources", 0);
    if (!key) return std::nullopt;
    auto docRes = parsePsValueSpan(payload,
        *key + std::string_view("/DocumentResources").size(), payload.size());
    if (!docRes || docRes->kind != PsValueSpan::Kind::Dictionary) return std::nullopt;
    auto fontSet = immediateDictValue(payload, *docRes, "/FontSet");
    if (!fontSet || fontSet->kind != PsValueSpan::Kind::Dictionary) return std::nullopt;
    auto resources = immediateDictValue(payload, *fontSet, "/Resources");
    if (!resources || resources->kind != PsValueSpan::Kind::Array) return std::nullopt;
    return resources;
}

std::optional<PsValueSpan> namedTxt2FontNameValue(
    const std::vector<uint8_t>& payload, const PsValueSpan& arrayElement) {
    if (arrayElement.kind != PsValueSpan::Kind::Dictionary) return std::nullopt;
    auto resource = immediateDictValue(payload, arrayElement, "/Resource");
    if (!resource || resource->kind != PsValueSpan::Kind::Dictionary) return std::nullopt;
    auto identifier = immediateDictValue(payload, *resource, "/Identifier");
    if (!identifier || identifier->kind != PsValueSpan::Kind::Dictionary) return std::nullopt;
    auto name = immediateDictValue(payload, *identifier, "/Name");
    if (!name || name->kind != PsValueSpan::Kind::Literal) return std::nullopt;
    return name;
}

std::vector<Txt2FontResource> namedTxt2FontResources(const std::vector<uint8_t>& payload) {
    std::vector<Txt2FontResource> out;
    auto array = namedTxt2FontResourcesArray(payload);
    if (!array) return out;
    for (const auto& element : immediateArrayValues(payload, *array)) {
        auto nameValue = namedTxt2FontNameValue(payload, element);
        if (!nameValue) { out.push_back({element, {}}); continue; }
        auto name16 = literalToUtf16(payload, *nameValue);
        out.push_back({element, name16 ? encodeUtf8(*name16) : std::string{}});
    }
    return out;
}

std::vector<PsValueSpan> namedTxt2StyleFeatures(
    const std::vector<uint8_t>& payload, int32_t textIndex) {
    std::vector<PsValueSpan> out;
    auto model = namedTxt2TextModel(payload, textIndex);
    if (!model) return out;
    auto styleRun = immediateDictValue(payload, *model, "/StyleRun");
    if (!styleRun || styleRun->kind != PsValueSpan::Kind::Dictionary) return out;
    auto runArray = immediateDictValue(payload, *styleRun, "/RunArray");
    if (!runArray || runArray->kind != PsValueSpan::Kind::Array) return out;
    for (const auto& run : immediateArrayValues(payload, *runArray)) {
        if (run.kind != PsValueSpan::Kind::Dictionary) continue;
        auto runData = immediateDictValue(payload, run, "/RunData");
        if (!runData || runData->kind != PsValueSpan::Kind::Dictionary) continue;
        auto styleSheet = immediateDictValue(payload, *runData, "/StyleSheet");
        if (!styleSheet || styleSheet->kind != PsValueSpan::Kind::Dictionary) continue;
        auto features = immediateDictValue(payload, *styleSheet, "/Features");
        if (features && features->kind == PsValueSpan::Kind::Dictionary) out.push_back(*features);
    }
    return out;
}

bool mutateNamedTxt2Font(
    std::vector<uint8_t>& payload,
    int32_t textIndex,
    const std::string& postscript) {
    auto resources = namedTxt2FontResources(payload);
    if (resources.empty()) return false;
    int32_t newIndex = -1;
    for (std::size_t i = 0; i < resources.size(); ++i) {
        if (resources[i].name == postscript) { newIndex = static_cast<int32_t>(i); break; }
    }
    if (newIndex < 0) {
        if (resources.size() > static_cast<std::size_t>(std::numeric_limits<int32_t>::max())) return false;
        std::vector<uint8_t> clone = slice(payload,
            resources[0].array_element.start, resources[0].array_element.end);
        auto clonedSpan = parsePsValueSpan(clone, 0, clone.size());
        if (!clonedSpan) return false;
        auto clonedName = namedTxt2FontNameValue(clone, *clonedSpan);
        if (!clonedName) return false;
        std::u16string name16;
        if (!decodeUtf8(postscript, name16)) return false;
        replaceRange(clone, clonedName->start, clonedName->end, utf16LiteralValueBytes(name16));
        auto array = namedTxt2FontResourcesArray(payload);
        if (!array) return false;
        std::vector<uint8_t> insertion{' '};
        insertion.insert(insertion.end(), clone.begin(), clone.end());
        insertion.push_back(' ');
        replaceRange(payload, array->end - 1, array->end - 1, insertion);
        newIndex = static_cast<int32_t>(resources.size());
    }
    struct Patch { std::size_t a, b; std::vector<uint8_t> r; };
    std::vector<Patch> patches;
    auto featuresList = namedTxt2StyleFeatures(payload, textIndex);
    for (const auto& features : featuresList) {
        auto font = immediateDictValue(payload, features, "/Font");
        if (!font || font->kind != PsValueSpan::Kind::Token || !tokenToInt(payload, *font)) continue;
        patches.push_back({font->start, font->end, intTokenBytes(newIndex)});
    }
    if (patches.empty()) return false;
    std::sort(patches.begin(), patches.end(), [](const Patch& a, const Patch& b){ return a.a > b.a; });
    for (const auto& p : patches) replaceRange(payload, p.a, p.b, p.r);
    return true;
}

std::optional<PsValueSpan> txt2TargetStyleFontToken(
    const std::vector<uint8_t>& payload,
    int32_t textIndex,
    const PsValueSpan& run) {
    if (run.kind != PsValueSpan::Kind::Dictionary) return std::nullopt;
    auto runData = immediateDictValue(payload, run, "/0");
    if (!runData || runData->kind != PsValueSpan::Kind::Dictionary) return std::nullopt;
    auto styleSheet = immediateDictValue(payload, *runData, "/0");
    if (!styleSheet || styleSheet->kind != PsValueSpan::Kind::Dictionary) return std::nullopt;
    auto features = immediateDictValue(payload, *styleSheet, "/6");
    if (!features || features->kind != PsValueSpan::Kind::Dictionary) return std::nullopt;
    auto font = immediateDictValue(payload, *features, "/0");
    if (!font || font->kind != PsValueSpan::Kind::Token || !tokenToInt(payload, *font)) return std::nullopt;
    (void)textIndex;
    return font;
}

std::optional<PsValueSpan> txt2TargetStyleFontSizeToken(
    const std::vector<uint8_t>& payload,
    int32_t textIndex,
    const PsValueSpan& run) {
    if (run.kind != PsValueSpan::Kind::Dictionary) return std::nullopt;
    auto runData = immediateDictValue(payload, run, "/0");
    if (!runData || runData->kind != PsValueSpan::Kind::Dictionary) return std::nullopt;
    auto styleSheet = immediateDictValue(payload, *runData, "/0");
    if (!styleSheet || styleSheet->kind != PsValueSpan::Kind::Dictionary) return std::nullopt;
    auto features = immediateDictValue(payload, *styleSheet, "/6");
    if (!features || features->kind != PsValueSpan::Kind::Dictionary) return std::nullopt;
    auto size = immediateDictValue(payload, *features, "/1");
    if (!size || size->kind != PsValueSpan::Kind::Token) return std::nullopt;
    std::string token(reinterpret_cast<const char*>(payload.data() + size->start), size->end - size->start);
    char* tail = nullptr;
    const double parsed = std::strtod(token.c_str(), &tail);
    if (tail == token.c_str() || (tail && *tail != '\0') || !std::isfinite(parsed)) return std::nullopt;
    (void)textIndex;
    return size;
}

std::vector<PsValueSpan> txt2StyleRuns(const std::vector<uint8_t>& payload, int32_t textIndex) {
    std::vector<PsValueSpan> out;
    auto model = txt2TextModel(payload, textIndex);
    if (!model) return out;
    auto container = immediateDictValue(payload, *model, "/6");
    if (!container || container->kind != PsValueSpan::Kind::Dictionary) return out;
    auto array = immediateDictValue(payload, *container, "/0");
    if (!array || array->kind != PsValueSpan::Kind::Array) return out;
    for (const auto& run : immediateArrayValues(payload, *array)) {
        if (run.kind == PsValueSpan::Kind::Dictionary) out.push_back(run);
    }
    return out;
}

std::optional<int32_t> txt2PrimaryStyleFontIndex(const std::vector<uint8_t>& payload, int32_t textIndex) {
    auto runs = txt2StyleRuns(payload, textIndex);
    for (const auto& run : runs) {
        auto font = txt2TargetStyleFontToken(payload, textIndex, run);
        if (!font) continue;
        auto n = tokenToInt(payload, *font);
        if (n && *n >= 0) return n;
    }
    return std::nullopt;
}

std::optional<int32_t> ensureTxt2FontResource(
    std::vector<uint8_t>& payload,
    int32_t textIndex,
    const std::string& postscript) {
    auto resources = txt2FontResources(payload);
    if (resources.empty()) return std::nullopt;
    for (std::size_t i = 0; i < resources.size(); ++i) {
        if (resources[i].name == postscript) return static_cast<int32_t>(i);
    }

    auto oldIndex = txt2PrimaryStyleFontIndex(payload, textIndex);
    std::size_t templateIndex = 0;
    if (oldIndex && *oldIndex >= 0 && static_cast<std::size_t>(*oldIndex) < resources.size()) {
        templateIndex = static_cast<std::size_t>(*oldIndex);
    } else {
        for (std::size_t i = 0; i < resources.size(); ++i) {
            if (!resources[i].name.empty() && resources[i].name != "AdobeInvisFont") {
                templateIndex = i;
                break;
            }
        }
    }

    std::vector<uint8_t> clone = slice(
        payload, resources[templateIndex].array_element.start, resources[templateIndex].array_element.end);
    // Re-parse the isolated clone as a one-element value and replace only its
    // Identifier/Name, preserving font type/script/UUID fields.
    auto clonedSpan = parsePsValueSpan(clone, 0, clone.size());
    if (!clonedSpan) return std::nullopt;
    auto clonedName = txt2FontNameValue(clone, *clonedSpan);
    if (!clonedName) return std::nullopt;
    std::u16string name16;
    if (!decodeUtf8(postscript, name16)) return std::nullopt;
    replaceRange(clone, clonedName->start, clonedName->end, utf16LiteralValueBytes(name16));

    auto array = txt2FontResourcesArray(payload);
    if (!array) return std::nullopt;
    std::vector<uint8_t> insertion{' '};
    insertion.insert(insertion.end(), clone.begin(), clone.end());
    insertion.push_back(' ');
    replaceRange(payload, array->end - 1, array->end - 1, insertion);

    if (resources.size() > static_cast<std::size_t>(std::numeric_limits<int32_t>::max())) return std::nullopt;
    return static_cast<int32_t>(resources.size());
}

bool mutateTxt2Font(
    std::vector<uint8_t>& payload,
    int32_t textIndex,
    const std::string& postscript) {
    if (txt2StyleRuns(payload, textIndex).empty()) {
        if (!namedTxt2TextModel(payload, textIndex)) return false;
        return mutateNamedTxt2Font(payload, textIndex, postscript);
    }
    auto newIndex = ensureTxt2FontResource(payload, textIndex, postscript);
    if (!newIndex) return false;

    auto runs = txt2StyleRuns(payload, textIndex);
    if (runs.empty()) return false;
    struct Patch { std::size_t a, b; std::vector<uint8_t> r; };
    std::vector<Patch> patches;
    for (const auto& run : runs) {
        auto font = txt2TargetStyleFontToken(payload, textIndex, run);
        if (!font) continue;
        patches.push_back({font->start, font->end, intTokenBytes(*newIndex)});
    }
    if (patches.empty()) return false;
    std::sort(patches.begin(), patches.end(), [](const Patch& a, const Patch& b){ return a.a > b.a; });
    for (const auto& p : patches) replaceRange(payload, p.a, p.b, p.r);

    if (auto currentText = txt2PlainTextForView(payload, textIndex)) {
        (void)refreshTxt2TargetView(payload, textIndex, *currentText);
    }
    return true;
}

bool mutateTxt2FontSize(
    std::vector<uint8_t>& payload,
    int32_t textIndex,
    double size) {
    const auto replacement = doubleTokenBytes(size);
    if (replacement.empty()) return false;
    if (txt2StyleRuns(payload, textIndex).empty()) {
        if (!namedTxt2TextModel(payload, textIndex)) return false;
        struct Patch { std::size_t a, b; std::vector<uint8_t> r; };
        std::vector<Patch> patches;
        for (const auto& features : namedTxt2StyleFeatures(payload, textIndex)) {
            auto token = immediateDictValue(payload, features, "/FontSize");
            if (!token || token->kind != PsValueSpan::Kind::Token) continue;
            std::string value(reinterpret_cast<const char*>(payload.data() + token->start),
                              token->end - token->start);
            char* tail = nullptr;
            const double parsed = std::strtod(value.c_str(), &tail);
            if (tail == value.c_str() || (tail && *tail != '\0') || !std::isfinite(parsed)) continue;
            patches.push_back({token->start, token->end, replacement});
        }
        if (patches.empty()) return false;
        std::sort(patches.begin(), patches.end(), [](const Patch& a, const Patch& b) { return a.a > b.a; });
        for (const auto& p : patches) replaceRange(payload, p.a, p.b, p.r);
        return true;
    }
    auto runs = txt2StyleRuns(payload, textIndex);
    if (runs.empty()) return false;
    struct Patch { std::size_t a, b; std::vector<uint8_t> r; };
    std::vector<Patch> patches;
    for (const auto& run : runs) {
        auto token = txt2TargetStyleFontSizeToken(payload, textIndex, run);
        if (!token) continue;
        patches.push_back({token->start, token->end, replacement});
    }
    if (patches.empty()) return false;
    std::sort(patches.begin(), patches.end(), [](const Patch& a, const Patch& b) { return a.a > b.a; });
    for (const auto& p : patches) replaceRange(payload, p.a, p.b, p.r);
    return true;
}

bool mutateTyShText(std::vector<uint8_t>& tysh, const std::string& utf8) {
    auto old = parseDescriptorText(tysh);
    if (!old) return false;
    std::u16string newText;
    if (!decodeUtf8(utf8, newText)) return false;

    auto originalEngineSpan = findEngineSpan(tysh);
    std::vector<uint8_t> enginePayload;
    std::optional<EditorText> oldEditor;
    if (originalEngineSpan) {
        enginePayload = slice(tysh, originalEngineSpan->value_offset, originalEngineSpan->value_offset + originalEngineSpan->byte_count);
        oldEditor = parseEngineEditorText(enginePayload);
    }

    // Replace descriptor Txt unicode string.
    std::vector<uint8_t> newDesc = encodeUtf16Be(newText, false);
    newDesc.resize(newDesc.size() + old->trailing_null_units * 2, 0);
    replaceRange(tysh, old->value_offset, old->value_offset + old->code_units * 2, newDesc);
    patch32(tysh, old->count_offset, static_cast<uint32_t>(newText.size() + old->trailing_null_units));

    if (!originalEngineSpan || !oldEditor) return true; // descriptor-only fallback

    if (oldEditor->utf16.size() < old->plain_units || !std::equal(old->text.begin(), old->text.end(), oldEditor->utf16.begin())) {
        return true; // keep descriptor edit rather than corrupt unknown EngineData
    }

    std::u16string newEngine = newText;
    newEngine.append(oldEditor->utf16.begin() + static_cast<std::ptrdiff_t>(old->plain_units), oldEditor->utf16.end());

    struct Patch { std::size_t a, b; std::vector<uint8_t> r; };
    std::vector<Patch> patches;
    patches.push_back({oldEditor->content_start, oldEditor->content_end,
                       escapePsLiteral(encodeUtf16Be(newEngine, oldEditor->bom))});

    auto arrays = findRunLengthArrays(enginePayload);
    for (const auto& a : arrays) {
        std::size_t sum = 0;
        bool valid = true;
        for (int32_t v : a.values) { if (v < 0) { valid = false; break; } sum += static_cast<std::size_t>(v); }
        if (!valid || sum != oldEditor->utf16.size()) continue;
        auto mapped = remapLengths(a.values, old->plain_units, newText.size());
        if (!mapped.empty()) patches.push_back({a.start, a.end, formatIntArray(mapped)});
    }
    std::sort(patches.begin(), patches.end(), [](const Patch& a, const Patch& b){ return a.a > b.a; });
    for (const auto& p : patches) replaceRange(enginePayload, p.a, p.b, p.r);

    auto newEngineSpan = findEngineSpan(tysh);
    if (!newEngineSpan) return false;
    replaceRange(tysh, newEngineSpan->value_offset, newEngineSpan->value_offset + newEngineSpan->byte_count, enginePayload);
    patch32(tysh, newEngineSpan->length_offset, static_cast<uint32_t>(enginePayload.size()));
    return true;
}

bool mutateTyShFont(std::vector<uint8_t>& tysh, const std::string& psName) {
    auto span = findEngineSpan(tysh);
    if (!span) return false;
    auto payload = slice(tysh, span->value_offset, span->value_offset + span->byte_count);
    if (!setFontInPayload(payload, psName)) return false;
    replaceRange(tysh, span->value_offset, span->value_offset + span->byte_count, payload);
    patch32(tysh, span->length_offset, static_cast<uint32_t>(payload.size()));
    return true;
}

bool mutateTyShFontSize(std::vector<uint8_t>& tysh, double size) {
    auto span = findEngineSpan(tysh);
    if (!span) return false;
    auto payload = slice(tysh, span->value_offset, span->value_offset + span->byte_count);
    if (!setFontSizeInPayload(payload, size)) return false;
    replaceRange(tysh, span->value_offset, span->value_offset + span->byte_count, payload);
    patch32(tysh, span->length_offset, static_cast<uint32_t>(payload.size()));
    return true;
}

bool mutateTyShTextColor(std::vector<uint8_t>& tysh, double r, double g, double b) {
    auto span = findEngineSpan(tysh);
    if (!span) return false;
    auto payload = slice(tysh, span->value_offset, span->value_offset + span->byte_count);
    if (!setTextColorInPayload(payload, r, g, b)) return false;
    replaceRange(tysh, span->value_offset, span->value_offset + span->byte_count, payload);
    patch32(tysh, span->length_offset, static_cast<uint32_t>(payload.size()));
    return true;
}

bool mutateTyShTextJustification(std::vector<uint8_t>& tysh, int justification) {
    auto span = findEngineSpan(tysh);
    if (!span) return false;
    auto payload = slice(tysh, span->value_offset, span->value_offset + span->byte_count);
    if (!setTextJustificationInPayload(payload, justification)) return false;
    replaceRange(tysh, span->value_offset, span->value_offset + span->byte_count, payload);
    patch32(tysh, span->length_offset, static_cast<uint32_t>(payload.size()));
    return true;
}

std::string formatPsBoxFloat(double value) {
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << std::fixed << std::setprecision(3) << value;
    std::string s = oss.str();
    while (s.size() > 2 && s.back() == '0' && s[s.size() - 2] != '.') s.pop_back();
    return s;
}

bool mutateTyShBoxBounds(
    std::vector<uint8_t>& tysh,
    double left,
    double top,
    double right,
    double bottom) {
    auto span = findEngineSpan(tysh);
    if (!span) return false;
    auto payload = slice(tysh, span->value_offset, span->value_offset + span->byte_count);
    auto shape = firstTextShapeDictionary(payload);
    if (!shape) return false;
    const auto [shapeStart, shapeEnd] = *shape;
    auto keyPos = findExactPsKey(payload, "/BoxBounds", shapeStart, shapeEnd);
    if (!keyPos) return false;
    std::size_t open = skipWs(payload, *keyPos + std::string_view("/BoxBounds").size(), shapeEnd);
    if (open >= shapeEnd || payload[open] != '[') return false;
    std::size_t close = open + 1;
    while (close < shapeEnd && payload[close] != ']') ++close;
    if (close >= shapeEnd) return false;

    const std::string replacement = "[ " +
        formatPsBoxFloat(left) + " " + formatPsBoxFloat(top) + " " +
        formatPsBoxFloat(right) + " " + formatPsBoxFloat(bottom) + " ]";
    std::vector<uint8_t> bytes(replacement.begin(), replacement.end());
    replaceRange(payload, open, close + 1, bytes);
    replaceRange(tysh, span->value_offset, span->value_offset + span->byte_count, payload);
    patch32(tysh, span->length_offset, static_cast<uint32_t>(payload.size()));
    return true;
}

bool mutateTxt2BoxBounds(
    std::vector<uint8_t>& txt2,
    int32_t textIndex,
    double left,
    double top,
    double right,
    double bottom) {
    if (textIndex < 0) return false;
    std::size_t search = 0;
    std::size_t arrayOpen = std::string::npos;
    while (auto k8 = findExactPsKey(txt2, "/8", search, txt2.size())) {
        search = *k8 + 2;
        std::size_t p0 = skipWs(txt2, search, txt2.size());
        if (p0 + 1 >= txt2.size() || txt2[p0] != '<' || txt2[p0 + 1] != '<') continue;
        std::size_t p1 = skipWs(txt2, p0 + 2, txt2.size());
        if (p1 + 2 >= txt2.size() || txt2[p1] != '/' || txt2[p1 + 1] != '0') continue;
        std::size_t p2 = skipWs(txt2, p1 + 2, txt2.size());
        if (p2 < txt2.size() && txt2[p2] == '[') {
            arrayOpen = p2 + 1;
            break;
        }
    }
    if (arrayOpen == std::string::npos) return false;
    std::size_t p = arrayOpen;
    int32_t cur = 0;
    std::size_t elemStart = 0, elemEnd = 0;
    bool found = false;
    while (p < txt2.size()) {
        p = skipWs(txt2, p, txt2.size());
        if (p >= txt2.size() || txt2[p] == ']') break;
        if (p + 1 >= txt2.size() || txt2[p] != '<' || txt2[p + 1] != '<') break;
        const std::size_t start = p;
        int depth = 1;
        p += 2;
        while (p + 1 < txt2.size() && depth > 0) {
            if (txt2[p] == '<' && txt2[p + 1] == '<') { ++depth; p += 2; continue; }
            if (txt2[p] == '>' && txt2[p + 1] == '>') { --depth; p += 2; continue; }
            ++p;
        }
        if (depth != 0) return false;
        if (cur == textIndex) {
            elemStart = start;
            elemEnd = p;
            found = true;
            break;
        }
        ++cur;
    }
    if (!found) return false;
    auto shapeKey = findExactPsKey(txt2, "/1", elemStart, elemEnd);
    if (!shapeKey) return false;
    std::size_t s = skipWs(txt2, *shapeKey + 2, elemEnd);
    if (s + 1 >= elemEnd || txt2[s] != '<' || txt2[s + 1] != '<') return false;
    auto ptsKey = findExactPsKey(txt2, "/0", s + 2, elemEnd);
    if (!ptsKey) return false;
    std::size_t open = skipWs(txt2, *ptsKey + 2, elemEnd);
    if (open >= elemEnd || txt2[open] != '[') return false;
    std::size_t close = open + 1;
    while (close < elemEnd && txt2[close] != ']') ++close;
    if (close >= elemEnd) return false;

    std::string existing(reinterpret_cast<const char*>(txt2.data() + open + 1), close - open - 1);
    std::istringstream iss(existing);
    iss.imbue(std::locale::classic());
    double num = 0.0;
    std::size_t count = 0;
    while (iss >> num) ++count;
    iss.clear(); iss >> std::ws; if (count != 32u || !iss.eof()) return false;

    const std::string l = formatPsBoxFloat(left);
    const std::string t = formatPsBoxFloat(top);
    const std::string r = formatPsBoxFloat(right);
    const std::string b = formatPsBoxFloat(bottom);
    const std::string bez = "[ " +
        l + " " + t + " " + l + " " + t + " " + r + " " + t + " " + r + " " + t + " " +
        r + " " + t + " " + r + " " + t + " " + r + " " + b + " " + r + " " + b + " " +
        r + " " + b + " " + r + " " + b + " " + l + " " + b + " " + l + " " + b + " " +
        l + " " + b + " " + l + " " + b + " " + l + " " + t + " " + l + " " + t + " ]";
    std::vector<uint8_t> bytes(bez.begin(), bez.end());
    replaceRange(txt2, open, close + 1, bytes);
    return true;
}

std::string extractTyShTextUtf8(const std::vector<uint8_t>& tysh) {
    auto s = parseDescriptorText(tysh);
    return s ? encodeUtf8(s->text) : std::string{};
}

std::vector<std::string> extractTyShFonts(const std::vector<uint8_t>& tysh) {
    auto span = findEngineSpan(tysh);
    if (!span) return {};
    auto payload = slice(tysh, span->value_offset, span->value_offset + span->byte_count);
    return extractFontsFromPayload(payload);
}

std::string decodeLuni(const std::vector<uint8_t>& d) {
    if (d.size() < 4) return {};
    uint32_t n = be32(d, 0);
    if (4ull + static_cast<uint64_t>(n) * 2ull > d.size()) return {};
    std::u16string s;
    for (std::size_t i = 0; i < n; ++i) s.push_back(static_cast<char16_t>((d[4 + i * 2] << 8) | d[5 + i * 2]));
    while (!s.empty() && s.back() == 0) s.pop_back();
    return encodeUtf8(s);
}

std::vector<uint8_t> encodeLuni(const std::string& utf8) {
    std::u16string s;
    if (!decodeUtf8(utf8, s)) fail("Layer name is not valid UTF-8.");
    std::vector<uint8_t> out;
    append32(out, static_cast<uint32_t>(s.size()));
    auto raw = encodeUtf16Be(s, false);
    out.insert(out.end(), raw.begin(), raw.end());
    return out;
}

std::string pascalFallbackFromUtf8(const std::string& utf8) {
    std::u16string s;
    if (!decodeUtf8(utf8, s)) fail("Layer name is not valid UTF-8.");
    std::string out;
    out.reserve(std::min<std::size_t>(255, s.size()));
    for (char16_t ch : s) {
        if (out.size() >= 255) break;
        if (ch >= 0x20 && ch <= 0x7e) out.push_back(static_cast<char>(ch));
        else if (ch >= 0xa0 && ch <= 0xff) out.push_back(static_cast<char>(ch));
        else out.push_back('?');
    }
    return out;
}

std::vector<uint8_t> readAll(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) fail("Cannot open PSD/PSB file.");
    f.seekg(0, std::ios::end);
    auto n = f.tellg();
    if (n < 0) fail("Cannot determine PSD file size.");
    constexpr std::uint64_t kMaximumInMemoryDocumentBytes = 1024ull * 1024ull * 1024ull;
    const auto fileBytes = static_cast<std::uint64_t>(n);
    if (fileBytes > kMaximumInMemoryDocumentBytes || fileBytes > std::numeric_limits<std::size_t>::max())
        fail("PSD/PSB exceeds the 1 GiB in-memory quick-edit safety limit.");
    f.seekg(0, std::ios::beg);
    std::vector<uint8_t> d(static_cast<std::size_t>(fileBytes));
    if (!d.empty()) f.read(reinterpret_cast<char*>(d.data()), static_cast<std::streamsize>(d.size()));
    if (!f && !d.empty()) fail("Failed while reading PSD file.");
    return d;
}

fasticc::FileIdentityRecord writeAll(const std::filesystem::path& p, const std::vector<uint8_t>& d, bool createNew) {
    std::wstring context;
    try {
        context = L"bytes=" + std::to_wstring(static_cast<std::uint64_t>(d.size()));
    } catch (...) {
        context.clear();
    }
    fasticc::ScopedPerformanceStage timing(
        fasticc::PerformanceStage::PsdSaveWrite, context);
    try {
        if (createNew) {
            HANDLE file = CreateFileW(p.c_str(), GENERIC_WRITE | FILE_READ_ATTRIBUTES | DELETE,
                FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr);
            if (file == INVALID_HANDLE_VALUE) fail("Cannot create owned PSD stage; path already exists or is inaccessible.");
            struct CloseFile { HANDLE file; ~CloseFile() { CloseHandle(file); } } owned{file};
            std::size_t offset = 0u;
            while (offset < d.size()) {
                const DWORD count = static_cast<DWORD>(std::min<std::size_t>(d.size() - offset, 1024u * 1024u));
                DWORD written = 0u;
                if (!WriteFile(file, d.data() + offset, count, &written, nullptr) || written != count) {
                    FILE_DISPOSITION_INFO remove{}; remove.DeleteFile = TRUE;
                    SetFileInformationByHandle(file, FileDispositionInfo, &remove, sizeof(remove));
                    fail("Failed writing owned PSD stage; original unchanged.");
                }
                offset += written;
            }
            FILETIME finished{}; GetSystemTimeAsFileTime(&finished);
            if (!SetFileTime(file, nullptr, nullptr, &finished) || !FlushFileBuffers(file))
                fail("Cannot flush owned PSD stage.");
            const auto identity = fasticc::QueryFileHandleIdentity(file);
            if (!identity.valid || !identity.hasStableFileId || identity.fileSize != d.size())
                fail("Cannot identify complete owned PSD stage.");
            return identity;
        }
        std::ofstream f(p, std::ios::binary | std::ios::trunc);
        if (!f) fail("Cannot create output PSD/PSB file.");
        if (!d.empty()) f.write(reinterpret_cast<const char*>(d.data()), static_cast<std::streamsize>(d.size()));
        if (!f) fail("Failed while writing PSD/PSB file.");
        return {};
    } catch (...) {
        fasticc::PerformanceMetrics::Global().EmitEvent(
            fasticc::PerformanceStage::PsdSaveWrite, context, L"failed");
        throw;
    }
}

std::wstring PsdCoreMetricsContext(
    std::uint32_t width,
    std::uint32_t height,
    std::size_t layers,
    std::uint64_t bytes) noexcept {
    if (!fasticc::PerformanceMetrics::Global().EventSinkEnabled()) return {};
    try {
        return L"dims=" + std::to_wstring(width) + L"x" + std::to_wstring(height) +
            L" layers=" + std::to_wstring(layers) +
            L" bytes=" + std::to_wstring(bytes);
    } catch (...) {
        return {};
    }
}

bool replaceEmbeddedThumbnail(
    std::vector<uint8_t>& file,
    const std::vector<uint8_t>& jpeg,
    uint32_t width,
    uint32_t height,
    std::string& note) {
    if (file.size() < 30 || !asciiAt(file, 0, "8BPS")) {
        note = "output is not a PSD/PSB";
        return false;
    }
    std::size_t p = 26;
    const uint32_t colorLen = be32(file, p);
    p += 4;
    if (p + colorLen + 4 > file.size()) {
        note = "invalid color-mode section";
        return false;
    }
    p += colorLen;

    const std::size_t resLenPos = p;
    const uint32_t oldResLen = be32(file, p);
    p += 4;
    const std::size_t resStart = p;
    const std::size_t resEnd = resStart + static_cast<std::size_t>(oldResLen);
    if (resEnd > file.size()) {
        note = "invalid image-resource section";
        return false;
    }

    std::vector<uint8_t> resources;
    while (p < resEnd) {
        const std::size_t blockStart = p;
        if (p + 7 > resEnd || !asciiAt(file, p, "8BIM")) {
            note = "unsupported image-resource block";
            return false;
        }
        p += 4;
        const uint16_t id = be16(file, p);
        p += 2;

        const uint8_t nameLen = file[p++];
        if (p + nameLen > resEnd) {
            note = "truncated image-resource name";
            return false;
        }
        p += nameLen;
        const std::size_t nameFieldSize = 1u + static_cast<std::size_t>(nameLen);
        if (nameFieldSize & 1u) {
            if (p >= resEnd) {
                note = "truncated image-resource name padding";
                return false;
            }
            ++p;
        }

        if (p + 4 > resEnd) {
            note = "truncated image-resource payload length";
            return false;
        }
        const uint32_t size = be32(file, p);
        p += 4;
        if (p + size > resEnd) {
            note = "truncated image-resource payload";
            return false;
        }
        p += size;
        if (size & 1u) {
            if (p >= resEnd) {
                note = "truncated image-resource payload padding";
                return false;
            }
            ++p;
        }
        const std::size_t blockEnd = p;

        // 1033 is the legacy raw thumbnail and 1036 is the Photoshop 5+
        // JPEG thumbnail. Remove stale copies of both and write one fresh 1036.
        if (id != 1033 && id != 1036) {
            resources.insert(
                resources.end(),
                file.begin() + static_cast<std::ptrdiff_t>(blockStart),
                file.begin() + static_cast<std::ptrdiff_t>(blockEnd));
        }
    }

    std::vector<uint8_t> thumbData;
    append32(thumbData, 1); // kJpegRGB
    append32(thumbData, width);
    append32(thumbData, height);
    const uint32_t widthBytes = ((width * 24u + 31u) / 32u) * 4u;
    append32(thumbData, widthBytes);
    append32(thumbData, widthBytes * height);
    append32(thumbData, static_cast<uint32_t>(jpeg.size()));
    append16(thumbData, 24);
    append16(thumbData, 1);
    thumbData.insert(thumbData.end(), jpeg.begin(), jpeg.end());

    resources.insert(resources.end(), {'8','B','I','M'});
    append16(resources, 1036);
    // Empty Pascal name is one zero byte plus one padding byte.
    resources.push_back(0);
    resources.push_back(0);
    append32(resources, static_cast<uint32_t>(thumbData.size()));
    resources.insert(resources.end(), thumbData.begin(), thumbData.end());
    if (thumbData.size() & 1u) resources.push_back(0);

    if (resources.size() > 0xffffffffull) {
        note = "thumbnail image-resource section became too large";
        return false;
    }

    std::vector<uint8_t> rebuilt;
    rebuilt.reserve(file.size() - oldResLen + resources.size());
    rebuilt.insert(
        rebuilt.end(),
        file.begin(),
        file.begin() + static_cast<std::ptrdiff_t>(resLenPos));
    append32(rebuilt, static_cast<uint32_t>(resources.size()));
    rebuilt.insert(rebuilt.end(), resources.begin(), resources.end());
    rebuilt.insert(
        rebuilt.end(),
        file.begin() + static_cast<std::ptrdiff_t>(resEnd),
        file.end());
    file = std::move(rebuilt);
    note = "embedded JPEG thumbnail refreshed";
    return true;
}

} // namespace

std::vector<std::string> layerEffectNames(const std::vector<uint8_t>& data) {
    struct EffectKey { const char* key; const char* name; };
    static constexpr EffectKey keys[] = {
        {"DrSh", "Drop Shadow"}, {"dropShadow", "Drop Shadow"}, {"dsdw", "Drop Shadow"},
        {"IrSh", "Inner Shadow"}, {"innerShadow", "Inner Shadow"}, {"isdw", "Inner Shadow"},
        {"OrGl", "Outer Glow"}, {"outerGlow", "Outer Glow"}, {"oglw", "Outer Glow"},
        {"IrGl", "Inner Glow"}, {"innerGlow", "Inner Glow"}, {"iglw", "Inner Glow"},
        {"ebbl", "Bevel & Emboss"}, {"bevelEmboss", "Bevel & Emboss"}, {"bevl", "Bevel & Emboss"},
        {"FrFX", "Stroke"}, {"frameFX", "Stroke"},
        {"SoFi", "Color Overlay"}, {"solidFill", "Color Overlay"}, {"sofi", "Color Overlay"},
        {"GrFl", "Gradient Overlay"}, {"gradientFill", "Gradient Overlay"},
        {"PtFl", "Pattern Overlay"}, {"patternFill", "Pattern Overlay"},
        {"ChFX", "Satin"}, {"chromeFX", "Satin"}
    };
    std::vector<std::string> out;
    for (const auto& k : keys) {
        if (!findAscii(data, k.key, 0).has_value()) continue;
        if (std::find(out.begin(), out.end(), k.name) == out.end()) out.emplace_back(k.name);
    }
    return out;
}

struct MaskMetadata {
    std::optional<LayerMaskInfo> user, real;
    std::optional<uint8_t> vector_density;
    std::optional<double> vector_feather;
};

MaskMetadata readMaskMetadata(const std::vector<uint8_t>& bytes) {
    MaskMetadata result;
    if (bytes.size() < 4) return result;
    const uint32_t length = be32(bytes, 0);
    if (length < 18 || !rangeWithin(bytes.size(), 4, length)) return result;
    const std::size_t end = std::size_t{4} + length;
    auto maskAt = [&](std::size_t p, bool real) {
        LayerMaskInfo mask;
        const std::size_t r = real ? p + 2 : p;
        mask.bounds = {bei32(bytes, r), bei32(bytes, r + 4), bei32(bytes, r + 8), bei32(bytes, r + 12)};
        mask.default_value = bytes[real ? p + 1 : p + 16];
        mask.flags = bytes[real ? p : p + 17];
        mask.relative_to_layer = (mask.flags & 1u) != 0;
        mask.disabled = (mask.flags & 2u) != 0;
        mask.inverted = (mask.flags & 4u) != 0;
        mask.from_vector = (mask.flags & 8u) != 0;
        return mask;
    };
    result.user = maskAt(4, false);
    std::size_t p = 22;
    if ((result.user->flags & 0x10u) && p < end) {
        const uint8_t flags = bytes[p++];
        if (flags & 1u) { if (p >= end) return result; result.user->density = bytes[p++]; }
        if (flags & 2u) { if (!rangeWithin(end, p, 8)) return result; result.user->feather = beDouble(bytes, p); p += 8; }
        if (flags & 4u) { if (p >= end) return result; result.vector_density = bytes[p++]; }
        if (flags & 8u) { if (!rangeWithin(end, p, 8)) return result; result.vector_feather = beDouble(bytes, p); p += 8; }
    }
    // A 20-byte payload ends with padding. Longer payloads can carry a
    // separate real-user-mask rectangle and flags after the parameters.
    if (length > 20 && rangeWithin(end, p, 18)) result.real = maskAt(p, true);
    return result;
}

VectorMaskInfo readVectorMask(const std::vector<uint8_t>& bytes) {
    VectorMaskInfo out;
    if (bytes.size() < 8) return out;
    out.version = be32(bytes, 0);
    out.flags = be32(bytes, 4);
    out.inverted = (out.flags & 1u) != 0;
    out.linked_to_layer = (out.flags & 2u) == 0;
    out.disabled = (out.flags & 4u) != 0;
    if (out.version != 3) return out;
    const std::size_t padding = (bytes.size() - 8) % 26;
    if (padding > 3 || std::ranges::any_of(
        std::span(bytes).last(padding), [](uint8_t byte) { return byte != 0; })) return out;
    const std::size_t end = bytes.size() - padding;
    for (std::size_t p = 8; p < end;) {
        const uint16_t selector = be16(bytes, p);
        if (selector == 0 || selector == 3) {
            const uint16_t count = be16(bytes, p + 2);
            if (count > (end - p - 26) / 26) return out;
            VectorMaskPath path;
            path.closed = selector == 0;
            for (uint16_t i = 0; i < count; ++i) {
                p += 26;
                const uint16_t knot = be16(bytes, p);
                if ((path.closed && knot != 1 && knot != 2) ||
                    (!path.closed && knot != 4 && knot != 5)) return out;
                VectorMaskKnot point;
                point.selector = knot;
                for (std::size_t k = 0; k < 6; ++k)
                    point.coordinates[k] = static_cast<double>(bei32(bytes, p + 2 + k * 4)) / 16777216.0;
                path.knots.push_back(point);
            }
            out.paths.push_back(std::move(path));
        } else if (selector == 8) {
            out.initial_fill = be16(bytes, p + 2) != 0;
        } else if (selector != 6 && selector != 7) {
            return out;
        }
        p += 26;
    }
    out.valid = true;
    return out;
}

bool isAdjustmentKey(const std::string& key) {
    static const std::unordered_set<std::string> keys = {
        "brit", "levl", "curv", "expA", "vibA", "hue2", "hue ", "blnc", "blwh",
        "phfl", "selc", "mixr", "clrL", "nvrt", "post", "thrs", "grdm", "CgEd"
    };
    return keys.count(key) != 0;
}

bool isFillKey(const std::string& key) {
    return key == "SoCo" || key == "GdFl" || key == "PtFl";
}

bool isSmartObjectKey(const std::string& key) {
    return key == "SoLd" || key == "SoLE" || key == "PlLd" || key == "PlLr" || key == "plLd";
}

LayerSectionType sectionType(const std::vector<LayerAdditionalBlock>& blocks) {
    for (const auto& block : blocks) {
        if ((block.key != "lsct" && block.key != "lsdk") || block.data.size() < 4) continue;
        const uint32_t type = be32(block.data, 0);
        if (type == 1) return LayerSectionType::GroupOpen;
        if (type == 2) return LayerSectionType::GroupClosed;
        if (type == 3) return LayerSectionType::GroupEnd;
    }
    return LayerSectionType::Content;
}

Document Document::load(const std::filesystem::path& path) {
    return parseSerialized(readAll(path));
}

Document Document::parseSerialized(const std::vector<uint8_t>& bytes) {
    Document doc;
    if (bytes.size() < 30 || !asciiAt(bytes, 0, "8BPS")) fail("Not a valid PSD/PSB file.");
    doc.version_ = be16(bytes, 4);
    doc.channels_ = be16(bytes, 12);
    doc.height_ = be32(bytes, 14);
    doc.width_ = be32(bytes, 18);
    doc.depth_ = be16(bytes, 22);
    doc.color_mode_ = be16(bytes, 24);
    if (doc.version_ != 1 && doc.version_ != 2) fail("Unsupported Photoshop file version.");

    std::size_t p = 26;
    uint32_t colorLen = be32(bytes, p); p += 4;
    if (!rangeWithin(bytes.size(), p, colorLen)) fail("Invalid color mode data length.");
    p += colorLen;
    uint32_t resLen = be32(bytes, p); p += 4;
    if (!rangeWithin(bytes.size(), p, resLen)) fail("Invalid image resources length.");
    p += resLen;

    const std::size_t lmLenPos = p;
    const int lmLenBytes = doc.version_ == 2 ? 8 : 4;
    uint64_t lmLen = doc.version_ == 2 ? be64(bytes, p) : be32(bytes, p);
    p += lmLenBytes;
    const std::size_t lmDataStart = p;
    const std::size_t lmEnd = checkedRangeEnd(bytes.size(), lmDataStart, lmLen,
        "Invalid layer/mask section length.");

    doc.file_prefix_before_layer_mask_length_ = slice(bytes, 0, lmLenPos);
    doc.file_suffix_after_layer_mask_ = slice(bytes, lmEnd, bytes.size());

    if (lmLen == 0) return doc;

    const int layerLenBytes = doc.version_ == 2 ? 8 : 4;
    if (!rangeWithin(lmEnd, p, static_cast<std::uint64_t>(layerLenBytes))) fail("Missing layer info length.");
    uint64_t layerInfoLen = doc.version_ == 2 ? be64(bytes, p) : be32(bytes, p);
    p += layerLenBytes;
    const std::size_t layerInfoStart = p;
    if (!rangeWithin(lmEnd, layerInfoStart, layerInfoLen)) fail("Invalid layer info length.");
    const std::size_t layerInfoEnd = checkedRangeEnd(lmEnd, layerInfoStart, layerInfoLen, "Invalid layer info length.");

    const auto parseLayerInfo = [&](std::size_t layerCursor, std::size_t layerLimit) {
        if (!rangeWithin(layerLimit, layerCursor, 2)) fail("Truncated PSD layer count.");
        int16_t countSigned = bei16(bytes, layerCursor); layerCursor += 2;
        doc.negative_layer_count_ = countSigned < 0;
        std::size_t count = static_cast<std::size_t>(countSigned < 0 ? -static_cast<int32_t>(countSigned) : countSigned);
        doc.layers_.reserve(count);

        for (std::size_t li = 0; li < count; ++li) {
            LayerRecord rec;
            const std::size_t recordStart = layerCursor;
            if (!rangeWithin(layerLimit, layerCursor, 18u)) fail("Truncated PSD layer record.");
            layerCursor += 16;
            uint16_t channels = be16(bytes, layerCursor); layerCursor += 2;
            for (uint16_t c = 0; c < channels; ++c) {
                if (!rangeWithin(layerLimit, layerCursor, static_cast<std::uint64_t>(2 + (doc.version_ == 2 ? 8 : 4)))) fail("Truncated PSD channel record.");
                const int16_t channelId = bei16(bytes, layerCursor);
                layerCursor += 2;
                uint64_t len = doc.version_ == 2 ? be64(bytes, layerCursor) : be32(bytes, layerCursor);
                layerCursor += doc.version_ == 2 ? 8 : 4;
                rec.channel_ids.push_back(channelId);
                rec.channel_lengths.push_back(len);
            }
            if (!rangeWithin(layerLimit, layerCursor, 16u)) fail("Truncated PSD layer blend record.");
            if (!asciiAt(bytes, layerCursor, "8BIM")) fail("Invalid PSD layer blend signature.");
            rec.blend_mode.assign(reinterpret_cast<const char*>(&bytes[layerCursor + 4]), 4);
            rec.opacity = bytes[layerCursor + 8];
            rec.clipping = bytes[layerCursor + 9];
            rec.flags = bytes[layerCursor + 10];
            layerCursor += 12;
            const std::size_t extraLenPos = layerCursor;
            uint32_t extraLen = be32(bytes, layerCursor); layerCursor += 4;
            rec.fixed_prefix = slice(bytes, recordStart, extraLenPos);
            const std::size_t extraStart = layerCursor;
            const std::size_t extraEnd = checkedRangeEnd(layerLimit, extraStart, extraLen, "Invalid PSD layer extra data length.");

            // mask data
            if (!rangeWithin(extraEnd, layerCursor, 4u)) fail("Truncated layer mask data length.");
            uint32_t maskLen = be32(bytes, layerCursor); layerCursor += 4;
            if (!rangeWithin(extraEnd, layerCursor, maskLen)) fail("Invalid layer mask data length.");
            layerCursor += maskLen;
            // blending ranges
            if (!rangeWithin(extraEnd, layerCursor, 4u)) fail("Truncated blending range length.");
            uint32_t blendLen = be32(bytes, layerCursor); layerCursor += 4;
            if (!rangeWithin(extraEnd, layerCursor, blendLen)) fail("Invalid blending range length.");
            layerCursor += blendLen;
            // Pascal name padded to 4 bytes
            if (layerCursor >= extraEnd) fail("Missing layer name.");
            std::size_t nameStart = layerCursor;
            rec.pascal_prefix_size = nameStart - extraStart;
            uint8_t nameLen = bytes[layerCursor++];
            if (!rangeWithin(extraEnd, layerCursor, nameLen)) fail("Invalid Pascal layer name length.");
            rec.pascal_name.assign(reinterpret_cast<const char*>(&bytes[layerCursor]), nameLen);
            layerCursor += nameLen;
            std::size_t consumed = 1 + nameLen;
            std::size_t padded = (consumed + 3) & ~std::size_t(3);
            if (nameStart + padded > extraEnd) fail("Invalid Pascal layer name padding.");
            layerCursor = nameStart + padded;
            rec.extra_prefix = slice(bytes, extraStart, layerCursor);

            while (layerCursor + 12 <= extraEnd && (asciiAt(bytes, layerCursor, "8BIM") || asciiAt(bytes, layerCursor, "8B64"))) {
                AdditionalBlock b;
                b.signature.assign(reinterpret_cast<const char*>(&bytes[layerCursor]), 4); layerCursor += 4;
                b.key.assign(reinterpret_cast<const char*>(&bytes[layerCursor]), 4); layerCursor += 4;
                b.length_bytes = (doc.version_ == 2 && psbEightByteLengthKey(b.key)) ? 8 : 4;
                if (layerCursor + b.length_bytes > extraEnd) fail("Truncated additional layer info length.");
                uint64_t n = b.length_bytes == 8 ? be64(bytes, layerCursor) : be32(bytes, layerCursor);
                layerCursor += b.length_bytes;
                if (n > static_cast<uint64_t>(extraEnd - layerCursor)) fail("Invalid additional layer info length.");
                b.data = slice(bytes, layerCursor, layerCursor + static_cast<std::size_t>(n));
                layerCursor += static_cast<std::size_t>(n);
                if (n & 1u) {
                    if (layerCursor >= extraEnd) fail("Missing additional layer info padding.");
                    b.padding.push_back(bytes[layerCursor++]);
                }
                if (b.key == "luni") rec.unicode_name_utf8 = decodeLuni(b.data);
                if (b.key == "TySh") rec.text_block_index = rec.blocks.size();
                if (b.key == "lyid" && b.data.size() >= 4) rec.photoshop_id = be32(b.data, 0);
                if (b.key == "lspf" && b.data.size() >= 4) rec.protection_flags = be32(b.data, 0);
                rec.blocks.push_back(std::move(b));
            }
            if (rec.flags & 0x01u) {
                rec.protection_flags |= 0x01u;
            }
            rec.extra_tail = slice(bytes, layerCursor, extraEnd);
            layerCursor = extraEnd;
            doc.layers_.push_back(std::move(rec));
        }

        std::size_t channelTotal = 0;
        for (const auto& layer : doc.layers_) {
            for (uint64_t n : layer.channel_lengths) {
                if (n > static_cast<uint64_t>(std::numeric_limits<std::size_t>::max() - channelTotal)) fail("PSD channel data too large.");
                channelTotal += static_cast<std::size_t>(n);
            }
        }
        if (!rangeWithin(layerLimit, layerCursor, channelTotal)) fail("PSD channel image data exceeds layer info section.");

        std::size_t cp = layerCursor;
        for (auto& layer : doc.layers_) {
            layer.channel_data.clear();
            layer.channel_data.reserve(layer.channel_lengths.size());
            for (uint64_t n64 : layer.channel_lengths) {
                const std::size_t n = static_cast<std::size_t>(n64);
                if (!rangeWithin(layerLimit, cp, n)) fail("PSD channel image data exceeds layer info section.");
                layer.channel_data.push_back(slice(bytes, cp, cp + n));
                cp += n;
            }
        }
    };
    p = layerInfoEnd;

    // Global layer mask info: 4-byte length + payload.
    if (p + 4 <= lmEnd) {
        uint32_t globalLen = be32(bytes, p);
        if (p + 4ull + globalLen <= lmEnd) {
            doc.global_layer_mask_bytes_ = slice(bytes, p, p + 4 + globalLen);
            p += 4 + globalLen;
        }
    }

    // Document-level additional blocks. Photoshop pads these tagged blocks to
    // 4-byte data boundaries. Older v7/v8 builds treated them as merely even-
    // padded, which could leave 2 orphan zero bytes after a Txt2 block whose
    // payload length was 2 mod 4. On the next save those bytes ended up before
    // the following 8BIM block and Photoshop could reject the file.
    //
    // Recovery: also tolerate up to three orphan zero bytes before a signature
    // so files produced by the old buggy writer can be repaired by opening and
    // saving them once with v9.
    while (p + 12 <= lmEnd) {
        if (!(asciiAt(bytes, p, "8BIM") || asciiAt(bytes, p, "8B64"))) {
            std::size_t recovered = p;
            const std::size_t limit = std::min(lmEnd, p + 3);
            while (recovered < limit && bytes[recovered] == 0) ++recovered;
            if (recovered != p && recovered + 12 <= lmEnd &&
                (asciiAt(bytes, recovered, "8BIM") || asciiAt(bytes, recovered, "8B64"))) {
                p = recovered; // drop orphan padding from old buggy output
            } else {
                break;
            }
        }

        AdditionalBlock b;
        b.signature.assign(reinterpret_cast<const char*>(&bytes[p]), 4); p += 4;
        b.key.assign(reinterpret_cast<const char*>(&bytes[p]), 4); p += 4;
        b.length_bytes = (doc.version_ == 2 && psbEightByteLengthKey(b.key)) ? 8 : 4;
        if (p + b.length_bytes > lmEnd) break;
        uint64_t n = b.length_bytes == 8 ? be64(bytes, p) : be32(bytes, p);
        p += b.length_bytes;
        if (n > static_cast<uint64_t>(lmEnd - p)) break;
        const std::size_t tagDataStart = p;
        const bool layerInfoTag = doc.depth_ == 16 && b.key == "Lr16";
        if (!layerInfoTag) b.data = slice(bytes, p, p + static_cast<std::size_t>(n));
        p += static_cast<std::size_t>(n);

        const std::size_t pad = paddingFor(static_cast<std::size_t>(n), 4);
        if (!rangeWithin(lmEnd, p, pad)) break;
        b.padding = slice(bytes, p, p + pad);
        p += pad;

        // Photoshop stores 16-bit layer records in the document's Lr16 tag.
        // Keep the primary bytes for serialization and choose a single authority.
        if (layerInfoTag) {
            if (doc.layer_info_block_index_) fail("Duplicate PSD Lr16 layer info.");
            doc.layer_info_block_index_ = doc.document_blocks_.size();
            doc.primary_layer_info_ = slice(bytes, layerInfoStart, layerInfoEnd);
            if (n) parseLayerInfo(tagDataStart, tagDataStart + static_cast<std::size_t>(n));
        }

        // Preserve Txt2. v21 synchronizes the selected TextObject instead of
        // invalidating the entire document text cache, avoiding Photoshop's
        // interactive "Update text layers" recovery path.
        doc.document_blocks_.push_back(std::move(b));
    }
    doc.document_extra_tail_ = slice(bytes, p, lmEnd);
    if (!doc.layer_info_block_index_ && layerInfoLen) parseLayerInfo(layerInfoStart, layerInfoEnd);

    // Public text-layer list.
    for (std::size_t i = 0; i < doc.layers_.size(); ++i) {
        auto& layer = doc.layers_[i];
        if (!layer.text_block_index || *layer.text_block_index >= layer.blocks.size()) continue;
        const auto& tysh = layer.blocks[*layer.text_block_index].data;
        std::string text = extractTyShTextUtf8(tysh);
        auto fonts = extractTyShFonts(tysh);
        if (text.empty() && !parseDescriptorText(tysh)) continue;
        TextEditState st;
        st.layer_record_index = i;
        st.info.name_utf8 = !layer.unicode_name_utf8.empty() ? layer.unicode_name_utf8 : latin1ToUtf8(layer.pascal_name);
        st.info.text_utf8 = text;
        st.info.font_postscript_names = std::move(fonts);
        st.info.multiple_fonts = st.info.font_postscript_names.size() > 1;
        st.info.stack_index = i;
        st.info.visible = (layer.flags & 0x02u) == 0;
        st.info.blend_mode = layer.blend_mode;
        st.info.opacity = layer.opacity;
        st.info.clipping = layer.clipping;
        st.info.protection_flags = layer.protection_flags;
        for (int16_t id : layer.channel_ids) {
            if (id == -2 || id == -3) st.info.has_pixel_mask = true;
            if (id != -1 && id != 0 && id != 1 && id != 2) st.info.has_extra_channels = true;
        }
        for (const auto& block : layer.blocks) {
            if (block.key == "lrFX" || block.key == "lfx2") {
                st.info.has_layer_effects = true;
                for (auto& name : layerEffectNames(block.data)) {
                    if (std::find(st.info.layer_effect_names.begin(), st.info.layer_effect_names.end(), name) ==
                        st.info.layer_effect_names.end()) {
                        st.info.layer_effect_names.push_back(std::move(name));
                    }
                }
            }
            if (block.key == "vmsk" || block.key == "vsms") st.info.has_vector_mask = true;
        }
        const auto render = extractRenderSpecFromTySh(tysh);
        st.info.paragraph_text = render.paragraph_text;
        st.info.path_text = render.path_text;
        st.info.vertical_text = !render.horizontal;
        st.info.warped_text = render.warped_text;
        st.info.nontrivial_transform = render.nontrivial_transform;
        st.info.rotated_or_skewed = render.rotated_or_skewed;
        st.info.multiple_style_runs = render.multiple_style_runs;
        st.info.multiple_paragraph_runs = render.multiple_paragraph_runs;
        st.info.advanced_text_style = render.advanced_text_style;
        st.txt2_text_index = parseTyShTextIndex(tysh);
        layer.public_text_index = doc.text_layers_.size();
        doc.text_layers_.push_back(std::move(st));
    }

    // Public image-layer list.  Show pixel-backed layers in the Image tab, but
    // only enable replacement when the layer is a normal raster layer. Smart
    // objects, adjustment/fill/shape layers and group dividers remain visible
    // as diagnostics so they are not mistaken for missing layers.
    for (std::size_t i = 0; i < doc.layers_.size(); ++i) {
        auto& layer = doc.layers_[i];
        if (layer.public_text_index) continue;
        if (layer.fixed_prefix.size() < 16) continue;

        bool hasR = false, hasG = false, hasB = false, hasAlpha = false;
        bool hasPixelMask = false;
        for (int16_t id : layer.channel_ids) {
            if (id == 0) hasR = true;
            else if (id == 1) hasG = true;
            else if (id == 2) hasB = true;
            else if (id == -1) hasAlpha = true;
            else if (id == -2 || id == -3) hasPixelMask = true;
        }
        const bool special = std::any_of(layer.blocks.begin(), layer.blocks.end(), [](const auto& block) {
            return block.key == "TySh" || block.key == "lsct" || block.key == "lsdk" ||
                isSmartObjectKey(block.key) || isAdjustmentKey(block.key) || isFillKey(block.key);
        });
        const bool emptyBounds = bei32(layer.fixed_prefix, 0) == bei32(layer.fixed_prefix, 8) &&
                                 bei32(layer.fixed_prefix, 4) == bei32(layer.fixed_prefix, 12);
        const bool emptyLayer = !special && emptyBounds;
        // Empty ordinary layers remain addressable for rename and import.
        if (!(hasR && hasG && hasB) && !emptyLayer) continue;

        ImageEditState st;
        st.layer_record_index = i;
        st.info.name_utf8 = !layer.unicode_name_utf8.empty()
            ? layer.unicode_name_utf8 : latin1ToUtf8(layer.pascal_name);
        st.info.top = bei32(layer.fixed_prefix, 0);
        st.info.left = bei32(layer.fixed_prefix, 4);
        st.info.bottom = bei32(layer.fixed_prefix, 8);
        st.info.right = bei32(layer.fixed_prefix, 12);
        st.info.has_alpha = hasAlpha;
        st.info.empty_layer = emptyLayer;
        st.info.has_pixel_mask = hasPixelMask;
        st.info.blend_mode = layer.blend_mode;
        st.info.opacity = layer.opacity;
        st.info.clipping = layer.clipping;
        st.info.stack_index = i;
        st.info.visible = (layer.flags & 0x02u) == 0;
        st.info.protection_flags = layer.protection_flags;

        bool groupDivider = false;
        bool hasAdjustmentKey = false;
        bool hasFillKey = false;
        bool hasVectorOrigination = false;
        for (const auto& block : layer.blocks) {
            if (isSmartObjectKey(block.key)) {
                st.info.smart_object = true;
            }
            if (block.key == "SoLd" || block.key == "SoLE") {
                if (st.info.smart_object_id.empty()) {
                    if (auto id = descriptorUnicodeTextAfterMarker(block.data, "IdntTEXT")) {
                        st.info.smart_object_id = *id;
                    }
                }
                if (!st.info.has_smart_object_transform) {
                    if (auto m = findAscii(block.data, "TrnfVlLs")) {
                        std::size_t q = *m + 8;
                        if (q + 4 <= block.data.size() && be32(block.data, q) == 8) {
                            q += 4;
                            std::array<double, 8> tr{};
                            bool ok = true;
                            for (std::size_t ti = 0; ti < tr.size(); ++ti) {
                                if (q + 12 > block.data.size() || !asciiAt(block.data, q, "doub")) {
                                    ok = false;
                                    break;
                                }
                                q += 4;
                                tr[ti] = beDouble(block.data, q);
                                q += 8;
                            }
                            if (ok) {
                                st.info.smart_object_transform = tr;
                                st.info.has_smart_object_transform = true;
                            }
                        }
                    }
                }
                if (st.info.smart_object_source_width == 0) {
                    if (auto w = descriptorDoubleAfterMarker(block.data, "Wdthdoub")) {
                        if (*w > 0.0 && *w <= static_cast<double>(std::numeric_limits<uint32_t>::max())) {
                            st.info.smart_object_source_width =
                                static_cast<uint32_t>(std::max(1.0, std::round(*w)));
                        }
                    }
                }
                if (st.info.smart_object_source_height == 0) {
                    if (auto h = descriptorDoubleAfterMarker(block.data, "Hghtdoub")) {
                        if (*h > 0.0 && *h <= static_cast<double>(std::numeric_limits<uint32_t>::max())) {
                            st.info.smart_object_source_height =
                                static_cast<uint32_t>(std::max(1.0, std::round(*h)));
                        }
                    }
                }
            }
            if (block.key == "PlLd" || block.key == "PlLr" || block.key == "plLd") {
                if (st.info.smart_object_id.empty()) {
                    if (auto id = smartObjectIdFromPlacedLayer(block.data)) {
                        st.info.smart_object_id = *id;
                    }
                }
                if (!st.info.has_smart_object_transform) {
                    if (auto tr = placedLayerTransform(block.data)) {
                        st.info.smart_object_transform = *tr;
                        st.info.has_smart_object_transform = true;
                    }
                }
            }
            if (isAdjustmentKey(block.key)) {
                hasAdjustmentKey = true;
            }
            if (isFillKey(block.key)) {
                hasFillKey = true;
            }
            if (block.key == "curv") {
                st.info.curves_adjustment = parseCurvesAdjustment(block.data, st.info.curves);
            }
            if (block.key == "lsct" || block.key == "lsdk") groupDivider = true;
            if (block.key == "vmsk" || block.key == "vsms") st.info.has_vector_mask = true;
            if (block.key == "vogk") hasVectorOrigination = true;
            if (block.key == "lrFX" || block.key == "lfx2") {
                st.info.has_layer_effects = true;
                for (auto& name : layerEffectNames(block.data)) {
                    if (std::find(st.info.layer_effect_names.begin(), st.info.layer_effect_names.end(), name) ==
                        st.info.layer_effect_names.end()) {
                        st.info.layer_effect_names.push_back(std::move(name));
                    }
                }
            }
        }
        if (hasFillKey && (st.info.has_vector_mask || hasVectorOrigination)) {
            st.info.shape_layer = true;
            st.info.adjustment_or_fill = false;
        } else if (hasAdjustmentKey || hasFillKey) {
            st.info.adjustment_or_fill = true;
        }

        if (st.info.smart_object && !st.info.smart_object_id.empty()) {
            for (const auto& db : doc.document_blocks_) {
                if (db.key != "lnk2" && db.key != "lnk3" && db.key != "lnkE") continue;
                auto linked = findLinkedLayerRecord(db.data, st.info.smart_object_id);
                if (!linked) continue;
                st.info.smart_object_embedded = linked->embedded();
                st.info.smart_object_external = linked->external();
                st.info.smart_object_filename = linked->filename_utf8;
                st.info.smart_object_filetype = linked->filetype;
                break;
            }
        }

        const bool validBounds = st.info.right > st.info.left && st.info.bottom > st.info.top;
        const bool rgbDoc =
            (doc.depth_ == 8 || doc.depth_ == 16) && doc.color_mode_ == 3;
        st.info.import_supported = emptyLayer && rgbDoc;
        const bool ordinaryPixel =
            !st.info.smart_object && !st.info.adjustment_or_fill &&
            !st.info.shape_layer;
        const bool embeddedSmartObject =
            st.info.smart_object && st.info.smart_object_embedded &&
            !st.info.smart_object_id.empty() &&
            st.info.smart_object_source_width > 0 &&
            st.info.smart_object_source_height > 0;

        st.info.replace_supported = validBounds && !groupDivider && rgbDoc &&
            !st.info.shape_layer &&
            (ordinaryPixel || embeddedSmartObject);

        if (!validBounds) st.info.unsupported_reason = "invalid/empty raster bounds";
        else if (groupDivider) st.info.unsupported_reason = "group divider";
        else if (st.info.shape_layer)
            st.info.unsupported_reason = "shape layer requires a vector-preserving capability; pixel replacement is unavailable";
        else if (st.info.adjustment_or_fill) st.info.unsupported_reason = "adjustment/fill/shape layer is not a direct pixel layer";
        else if (!rgbDoc)
            st.info.unsupported_reason = "image replacement currently supports 8/16-bit RGB PSD/PSB";
        else if (st.info.smart_object && st.info.smart_object_external)
            st.info.unsupported_reason = "linked Smart Object source is external; true relink is not implemented";
        else if (st.info.smart_object && !st.info.smart_object_embedded)
            st.info.unsupported_reason = "embedded Smart Object payload was not found";
        else if (st.info.smart_object &&
                 (st.info.smart_object_source_width == 0 || st.info.smart_object_source_height == 0))
            st.info.unsupported_reason = "embedded Smart Object source dimensions were not found";
        else if (embeddedSmartObject)
            st.info.unsupported_reason = "embedded Smart Object source can be truly replaced while preserving its placed transform";

        layer.public_image_index = doc.image_layers_.size();
        doc.image_layers_.push_back(std::move(st));
    }

    doc.buildLayerRelationships();
    return doc;
}

std::size_t Document::textLayerCount() const noexcept { return text_layers_.size(); }

const TextLayerInfo& Document::textLayer(std::size_t index) const { return text_layers_.at(index).info; }

std::size_t Document::imageLayerCount() const noexcept { return image_layers_.size(); }

const ImageLayerInfo& Document::imageLayer(std::size_t index) const { return image_layers_.at(index).info; }

std::size_t Document::layerRecordCount() const noexcept { return layers_.size(); }

void Document::buildLayerRelationships() {
    std::unordered_map<uint32_t, std::size_t> idCounts;
    for (const auto& layer : layers_) if (layer.photoshop_id) ++idCounts[*layer.photoshop_id];
    for (std::size_t i = 0; i < layers_.size(); ++i) {
        auto& layer = layers_[i];
        layer.stable_id = layer.photoshop_id && idCounts[*layer.photoshop_id] == 1
            ? static_cast<uint64_t>(*layer.photoshop_id) + 1u
            : 0x100000001ull + static_cast<uint64_t>(i);
    }

    // Layer records are stored bottom to top. The group opener is encountered
    // first when traversing the visible layer tree from top to bottom.
    std::vector<std::size_t> groups;
    bool malformed = false;
    for (std::size_t i = layers_.size(); i-- > 0;) {
        auto& layer = layers_[i];
        const auto section = sectionType(layer.blocks);
        if (section == LayerSectionType::GroupEnd) {
            if (groups.empty()) malformed = true;
            else groups.pop_back();
            continue;
        }
        if (!groups.empty()) layer.parent_index = groups.back();
        if (section == LayerSectionType::GroupOpen || section == LayerSectionType::GroupClosed)
            groups.push_back(i);
    }
    if (!groups.empty()) malformed = true;

    // Clipping chains stay within their parent group and refer to the nearest
    // lower non-clipped sibling. Group end records are structural only.
    std::unordered_map<std::size_t, std::size_t> lowerSibling;
    constexpr std::size_t root = std::numeric_limits<std::size_t>::max();
    for (std::size_t i = 0; i < layers_.size(); ++i) {
        auto& layer = layers_[i];
        if (sectionType(layer.blocks) == LayerSectionType::GroupEnd) continue;
        const std::size_t parent = layer.parent_index.value_or(root);
        const auto lower = lowerSibling.find(parent);
        if (layer.clipping != 0) {
            if (lower == lowerSibling.end()) layer.relationships_valid = false;
            else {
                const auto& sibling = layers_[lower->second];
                layer.clipping_base_index = sibling.clipping == 0
                    ? std::optional<std::size_t>(lower->second) : sibling.clipping_base_index;
                if (!layer.clipping_base_index) layer.relationships_valid = false;
                else layers_[*layer.clipping_base_index].clipping_children.push_back(i);
            }
        }
        lowerSibling[parent] = i;
    }
    if (malformed) for (auto& layer : layers_) layer.relationships_valid = false;
}

const std::vector<LayerAdditionalBlock>& Document::layerAdditionalBlocks(std::size_t index) const {
    return layers_.at(index).blocks;
}

std::vector<std::size_t> Document::operationTargets(std::size_t index, LayerOperation operation) const {
    if (index >= layers_.size()) return {};
    std::vector<std::size_t> result{index};
    if (operation == LayerOperation::ReplaceSource) {
        const auto imageIndex = layers_[index].public_image_index;
        if (!imageIndex) return result;
        const auto& image = image_layers_[*imageIndex].info;
        if (!image.smart_object_embedded || image.smart_object_id.empty()) return result;
        for (const auto& candidate : image_layers_) {
            if (candidate.layer_record_index != index && candidate.info.smart_object_embedded &&
                candidate.info.smart_object_id == image.smart_object_id)
                result.push_back(candidate.layer_record_index);
        }
    } else if (operation == LayerOperation::MoveLinked) {
        const auto& children = layers_[index].clipping_children;
        result.insert(result.end(), children.begin(), children.end());
    } else if (operation == LayerOperation::MoveGroup) {
        for (std::size_t i = 0; i < layers_.size(); ++i) {
            if (sectionType(layers_[i].blocks) == LayerSectionType::GroupEnd) continue;
            auto parent = layers_[i].parent_index;
            while (parent && *parent != index) parent = layers_[*parent].parent_index;
            if (parent == index && i != index) result.push_back(i);
        }
    }
    return result;
}

bool Document::hasComplexLayerEffects(std::size_t recordIndex) const {
    if (recordIndex >= layers_.size()) return false;
    std::size_t cur = recordIndex;
    for (std::size_t step = 0; step < layers_.size(); ++step) {
        const auto& layer = layers_[cur];
        bool hasFx = false;
        for (const auto& block : layer.blocks) {
            if (block.key == "lrFX" || block.key == "lfx2" ||
                block.key == "lmfx" || block.key == "lfxs") {
                hasFx = true;
                break;
            }
        }
        if (hasFx) {
            bool fxSupported = false;
            (void)previewColorOverlay(cur, fxSupported);
            if (!fxSupported) return true;
        }
        if (!layer.parent_index || *layer.parent_index >= layers_.size()) break;
        cur = *layer.parent_index;
    }
    return false;
}

OperationCapability Document::textSaveCapability(std::size_t recordIndex, bool fontAvailable,
    const std::string& missingFontName) const {
    auto cap = operationCapability(recordIndex, LayerOperation::EditText);
    if (!fontAvailable) {
        cap.canSavePSD = false;
        cap.saveReason = missingFontName.empty()
            ? "Required font is missing; text rasterization PSD save is refused."
            : ("Font '" + missingFontName + "' is missing; text rasterization PSD save is refused.");
    }
    return cap;
}

OperationCapability Document::operationCapability(std::size_t index, LayerOperation operation,
    const std::vector<std::size_t>& affected, bool importedContent) const {
    OperationCapability result;
    const auto reject = [&](const std::string& why) {
        result.previewReason = result.commitReason = result.saveReason = result.exportReason = why;
        return result;
    };
    if (index >= layers_.size()) return reject("Layer record does not exist.");
    const auto info = layerRecordInfo(index);
    if (info.section_type == LayerSectionType::GroupEnd) return reject("Structural group marker cannot be edited.");
    const auto denyEdit = [&](const std::string& why) {
        result.previewReason = result.commitReason = result.saveReason = result.exportReason = why;
        return result;
    };
    const bool isRgbDoc = color_mode_ == 3 && (depth_ == 8 || depth_ == 16);
    if (operation == LayerOperation::Rename) {
        if (info.protection_flags & 0x80000000u) return denyEdit("Layer is fully locked.");
        if (!info.text_index && !info.image_index) return denyEdit("Layer has no writable name entry.");
        result.canPreview = result.canCommitEdit = result.canSavePSD = true;
        result.canExportFlattened = isRgbDoc;
        if (!result.canExportFlattened) {
            result.exportReason = "Flattened export requires 8-bit or 16-bit RGB PSD/PSB.";
        }
        return result;
    }
    if (operation == LayerOperation::TextGeometryScale) {
        if (!info.text_index) return denyEdit("The selected layer is not editable text.");
        if (!info.relationships_valid) return denyEdit("Layer grouping or clipping relationships are malformed.");
        if (color_mode_ != 3) return denyEdit("Non-RGB color mode does not support text geometry writeback.");
        if (depth_ != 8 && depth_ != 16) return denyEdit("Only 8-bit and 16-bit RGB PSD/PSB files support text geometry scaling.");
        if (info.protection_flags & 0x80000000u) return denyEdit("Layer is fully locked.");
        const auto& text = text_layers_[*info.text_index].info;
        if (!text.visible) return denyEdit("Hidden layers cannot be visually edited.");
        if (text.protection_flags & 4u) return denyEdit("Layer position is locked.");
        if (text.protection_flags & 2u) return denyEdit("Layer content is locked.");
        if (text.protection_flags & 1u) return denyEdit("Layer transparency is locked.");
        if (text.path_text || text.vertical_text || text.warped_text || text.advanced_text_style)
            return denyEdit("This text layout requires Photoshop.");
        const auto& target = layers_.at(text_layers_[*info.text_index].layer_record_index);
        if (!target.text_block_index || target.blocks.at(*target.text_block_index).data.size() < 50)
            return denyEdit("Text transform record is missing.");
        const auto& tysh = target.blocks.at(*target.text_block_index).data;
        if (be16(tysh, 0) != 1) return denyEdit("Unsupported TySh version.");
        for (size_t p = 2; p < 50; p += 8) if (!std::isfinite(beDouble(tysh, p))) return denyEdit("TySh transform is invalid.");
        result.canPreview = result.canCommitEdit = result.canExportFlattened = true;
        result.canSavePSD = !(negative_layer_count_ || depth_ == 16 || !supportsCompositeRefresh() ||
            hasComplexLayerEffects(index) || !previewLayerHasDefaultBlending(index));
        if (!result.canSavePSD) result.saveReason = "Native PSD writeback requires 8-bit RGB without complex effects or negative layer count.";
        return result;
    }
    if (!info.relationships_valid) return denyEdit("Layer grouping or clipping relationships are malformed.");
    if (color_mode_ != 3)
        return denyEdit("Non-RGB color mode (CMYK/Lab/Indexed/Grayscale) does not support visual writeback; only unlocked layer rename is permitted.");
    if (depth_ != 8 && depth_ != 16)
        return denyEdit("Only 8-bit and 16-bit RGB PSD/PSB files are supported for visual editing.");
    if (info.protection_flags & 0x80000000u) return denyEdit("Layer is fully locked.");

    const auto evaluateVisualSaveGate = [&](std::size_t targetIndex, std::string& saveBlockedReason) -> bool {
        if (negative_layer_count_) {
            saveBlockedReason = "Negative layer count (merged transparency) PSD supports preview and flattened PNG/JPG export only; native PSD writeback is disabled to avoid distorted merged alpha. Export PNG/JPG or save in Photoshop.";
            return false;
        }
        if (depth_ == 16) {
            saveBlockedReason = "16-bit RGB visual/text editing supports preview and flattened PNG/JPG export only; native PSD merged-composite writeback requires 8-bit RGB. Export PNG/JPG or save in Photoshop.";
            return false;
        }
        if (!supportsCompositeRefresh()) {
            saveBlockedReason = "The merged image cannot be refreshed safely in this format; export flattened PNG/JPG or use Photoshop.";
            return false;
        }
        if (hasComplexLayerEffects(targetIndex)) {
            saveBlockedReason = "Layer contains unmodeled complex effects (fx such as glow/bevel/shadow); supports preview and flattened PNG/JPG export only, native PSD visual writeback is disabled.";
            return false;
        }
        const auto targetInfo = layerRecordInfo(targetIndex);
        const bool verifiedBlend = targetInfo.blend_mode == "norm" || targetInfo.blend_mode == "mul " ||
            targetInfo.blend_mode == "scrn" || targetInfo.blend_mode == "over" ||
            (targetInfo.kind == LayerKind::Group && targetInfo.blend_mode == "pass");
        if (!verifiedBlend || !previewLayerHasDefaultBlending(targetIndex)) {
            saveBlockedReason = "Layer uses an unverified blend mode or advanced blending; supports preview and flattened export only, save in Photoshop.";
            return false;
        }
        saveBlockedReason.clear();
        return true;
    };
    const auto allowVisualEdit = [&](std::size_t targetIndex) {
        result.canPreview = result.canCommitEdit = result.canExportFlattened = true;
        result.canSavePSD = evaluateVisualSaveGate(targetIndex, result.saveReason);
        return result;
    };

    if (operation == LayerOperation::MoveGroup && (info.protection_flags & 4u))
        return denyEdit("Group position is locked.");
    if (operation == LayerOperation::MoveGroup && info.kind != LayerKind::Group)
        return denyEdit("The selected layer is not a group.");
    if (operation == LayerOperation::MoveGroup || operation == LayerOperation::MoveLinked) {
        if (operation == LayerOperation::MoveLinked && (info.protection_flags & 4u))
            return denyEdit("Layer position is locked.");
        const auto targets = operationTargets(index, operation);
        if (targets.size() <= 1) return denyEdit("The layer has no dependent layers to move.");
        if (!affected.empty()) {
            for (const auto target : targets)
                if (std::find(affected.begin(), affected.end(), target) == affected.end())
                    return denyEdit("The captured target set does not cover the layer dependencies.");
        }
        std::string saveBlocked;
        bool allCanSave = evaluateVisualSaveGate(index, saveBlocked);
        for (const auto target : targets) {
            const auto child = layerRecordInfo(target);
            if (operation == LayerOperation::MoveGroup && child.kind == LayerKind::Group) {
                std::string groupReason;
                if (allCanSave && !evaluateVisualSaveGate(target, groupReason)) {
                    allCanSave = false;
                    saveBlocked = std::move(groupReason);
                }
                continue;
            }
            const auto capability = operationCapability(target, LayerOperation::MoveContainer, {}, importedContent);
            if (!capability.canCommitEdit)
                return denyEdit("A dependent layer cannot move. " + capability.commitReason);
            if (allCanSave && !capability.canSavePSD) {
                allCanSave = false;
                saveBlocked = capability.saveReason;
            }
        }
        result.canPreview = result.canCommitEdit = result.canExportFlattened = true;
        result.canSavePSD = allCanSave;
        result.saveReason = std::move(saveBlocked);
        return result;
    }
    if (operation == LayerOperation::ImportContent) {
        if (info.kind != LayerKind::Empty || !info.image_index ||
            !image_layers_[*info.image_index].info.import_supported)
            return denyEdit("This layer cannot accept imported pixels.");
        if (!info.visible || (info.protection_flags & 7u))
            return denyEdit("Import requires a visible, unlocked layer.");
        if (info.clipping || info.has_pixel_mask || info.has_vector_mask || info.has_layer_effects ||
            info.parent_index || info.blend_mode != "norm" || info.fill_opacity != 255)
            return denyEdit("Import requires an unmasked normal layer outside groups.");
        return allowVisualEdit(index);
    }
    if (operation == LayerOperation::EditText) {
        if (!info.text_index) return denyEdit("The selected layer is not editable text.");
        const auto& text = text_layers_[*info.text_index].info;
        if (text.protection_flags & 2u) return denyEdit("Layer content is locked.");
        if (text.protection_flags & 1u) return denyEdit("Layer transparency is locked.");
        if (!text.visible || text.path_text || text.vertical_text ||
            text.warped_text || text.rotated_or_skewed || text.advanced_text_style)
            return denyEdit("This text layout requires Photoshop.");
        const bool nativeEightBitRgb = !(depth_ != 8 || color_mode_ != 3);
        (void)nativeEightBitRgb;
        return allowVisualEdit(index);
    }
    if (operation == LayerOperation::MoveContainer && info.text_index) {
        const auto textIndex = *info.text_index;
        const auto& text = text_layers_[textIndex].info;
        if (!text.visible) return denyEdit("Hidden layers cannot be visually edited.");
        if (info.protection_flags & 4u) return denyEdit("Layer position is locked.");
        const auto bounds = textLayerBounds(textIndex);
        if (!bounds) return denyEdit("Text cannot be moved safely.");
        for (auto v : *bounds) if (v < -1000000 || v > 1000000) return denyEdit("Text cannot be moved safely.");
        const auto& target = layers_.at(text_layers_[textIndex].layer_record_index);
        if (!target.text_block_index || target.blocks.at(*target.text_block_index).data.size() < 50)
            return denyEdit("Text cannot be moved safely.");
        const auto& tysh = target.blocks.at(*target.text_block_index).data;
        if (be16(tysh, 0) != 1) return denyEdit("Text cannot be moved safely.");
        for (size_t p = 2; p < 50; p += 8) if (!std::isfinite(beDouble(tysh, p))) return denyEdit("Text cannot be moved safely.");
        if (std::fabs(beDouble(tysh, 34)) > 1000000 || std::fabs(beDouble(tysh, 42)) > 1000000)
            return denyEdit("Text cannot be moved safely.");
        return allowVisualEdit(index);
    }
    if (!info.image_index) return denyEdit("This operation requires an editable image layer.");
    const auto& image = image_layers_[*info.image_index].info;
    if (!image.visible && !(operation == LayerOperation::ReplaceSource && image.smart_object_embedded))
        return denyEdit("Hidden layers cannot be visually edited.");
    if (image.empty_layer && !importedContent) return denyEdit("Import content before transforming this layer.");
    if (operation == LayerOperation::MoveContainer && (info.protection_flags & 4u))
        return denyEdit("Layer position is locked.");
    if ((operation == LayerOperation::ReplaceSource || operation == LayerOperation::TransformContent) &&
        (info.protection_flags & 2u)) return denyEdit("Layer content is locked.");
    if (operation == LayerOperation::MoveContainer && image.curves_adjustment && image.curves.valid) {
        return allowVisualEdit(index);
    }
    if (image.shape_layer)
        return denyEdit("Vector shape layer (vmsk/vogk) geometry reshaping is not modeled; visual writeback is disabled.");
    if (image.adjustment_or_fill || image.smart_object_external)
        return denyEdit("This layer requires native structure editing.");
    if (image.empty_layer && importedContent) {
        const auto import = operationCapability(index, LayerOperation::ImportContent);
        if (!import.canCommitEdit) return import;
        if (operation == LayerOperation::MoveContainer || operation == LayerOperation::TransformContent ||
            operation == LayerOperation::ReplaceSource) return allowVisualEdit(index);
    }
    if (!image.replace_supported) return denyEdit(image.unsupported_reason.empty()
        ? "The layer cannot be safely rewritten." : image.unsupported_reason);
    if (operation == LayerOperation::ReplaceSource) {
        std::string saveBlocked;
        bool allCanSave = evaluateVisualSaveGate(index, saveBlocked);
        for (const auto target : operationTargets(index, operation)) {
            if (target == index) continue;
            const auto& dependent = image_layers_[*layers_[target].public_image_index].info;
            if (!dependent.replace_supported || (dependent.protection_flags & 0x80000002u))
                return denyEdit("A shared Smart Object instance cannot accept the source update.");
            std::string depReason;
            if (allCanSave && !evaluateVisualSaveGate(target, depReason)) {
                allCanSave = false;
                saveBlocked = std::move(depReason);
            }
        }
        result.canPreview = result.canCommitEdit = result.canExportFlattened = true;
        result.canSavePSD = allCanSave;
        result.saveReason = std::move(saveBlocked);
        return result;
    }
    if (operation == LayerOperation::TransformContent && image.smart_object && !importedContent)
        return denyEdit("Replace the Smart Object source before transforming its content.");
    if (operation != LayerOperation::MoveContainer && operation != LayerOperation::ReplaceSource &&
        operation != LayerOperation::TransformContent) return denyEdit("Unsupported layer operation.");
    return allowVisualEdit(index);
}

bool Document::operationCovers(std::size_t index, LayerOperation operation,
    const std::vector<std::size_t>& affected, const std::vector<std::size_t>& requested,
    std::string& reason, bool stagedContent) const {
    const auto capability = operationCapability(index, operation, affected, stagedContent);
    if (!capability.canCommitEdit) { reason = capability.commitReason; return false; }
    if (!std::is_permutation(affected.begin(), affected.end(), requested.begin(), requested.end())) {
        reason = "The operation moved beyond the target set captured at Begin.";
        return false;
    }
    reason.clear();
    return true;
}

LayerRecordInfo Document::layerRecordInfo(std::size_t index) const {
    const auto& layer = layers_.at(index);
    LayerRecordInfo out;
    out.name_utf8 = !layer.unicode_name_utf8.empty()
        ? layer.unicode_name_utf8 : latin1ToUtf8(layer.pascal_name);
    out.stack_index = index;
    out.visible = (layer.flags & 0x02u) == 0;
    out.text_index = layer.public_text_index;
    out.image_index = layer.public_image_index;
    out.protection_flags = layer.protection_flags;
    out.clipping = layer.clipping;
    out.photoshop_id = layer.photoshop_id;
    out.stable_id = layer.stable_id;
    out.parent_index = layer.parent_index;
    out.clipping_base_index = layer.clipping_base_index;
    out.relationships_valid = layer.relationships_valid;
    out.section_type = sectionType(layer.blocks);
    out.blend_mode = layer.blend_mode;
    out.opacity = layer.opacity;
    if (layer.fixed_prefix.size() >= 16) {
        out.bounds = {bei32(layer.fixed_prefix, 0), bei32(layer.fixed_prefix, 4),
                      bei32(layer.fixed_prefix, 8), bei32(layer.fixed_prefix, 12)};
    }
    bool rgb = false;
    unsigned rgbChannels = 0;
    for (int16_t channelId : layer.channel_ids) {
        if (channelId == -2 || channelId == -3) out.has_pixel_mask = true;
        if (channelId == -1) out.has_alpha = true;
        if (channelId >= 0 && channelId <= 2) rgbChannels |= 1u << channelId;
    }
    rgb = rgbChannels == 7u;
    bool smart = false, adjustment = false, fill = false, vectorOrigin = false;
    for (const auto& block : layer.blocks) {
        if (block.key == "vmsk" || block.key == "vsms") out.has_vector_mask = true;
        if (block.key == "lrFX" || block.key == "lfx2") out.has_layer_effects = true;
        if (block.key == "iOpa" && !block.data.empty()) out.fill_opacity = block.data[0];
        smart = smart || isSmartObjectKey(block.key);
        adjustment = adjustment || isAdjustmentKey(block.key);
        fill = fill || isFillKey(block.key);
        vectorOrigin = vectorOrigin || block.key == "vogk";
        if ((block.key == "lsct" || block.key == "lsdk") && block.data.size() >= 12 &&
            asciiAt(block.data, 4, "8BIM"))
            out.blend_mode.assign(reinterpret_cast<const char*>(block.data.data() + 8), 4);
    }
    out.smart_object = smart;
    out.shape_layer = fill && (out.has_vector_mask || vectorOrigin);
    out.adjustment_or_fill = (adjustment || fill) && !out.shape_layer;
    if (out.section_type != LayerSectionType::Content) out.kind = LayerKind::Group;
    else if (layer.text_block_index) out.kind = LayerKind::Text;
    else if (smart) out.kind = LayerKind::SmartObject;
    else if (out.shape_layer) out.kind = LayerKind::Shape;
    else if (adjustment) out.kind = LayerKind::Adjustment;
    else if (fill) out.kind = LayerKind::Fill;
    else if (rgb && out.bounds.valid()) out.kind = LayerKind::Raster;
    else if (out.image_index && image_layers_[*out.image_index].info.empty_layer) out.kind = LayerKind::Empty;
    if (out.image_index && *out.image_index < image_layers_.size())
        out.image_replace_supported = image_layers_[*out.image_index].info.replace_supported;
    return out;
}

LayerMetadata Document::layerMetadata(std::size_t index) const {
    const auto& layer = layers_.at(index);
    LayerMetadata out;
    const auto masks = readMaskMetadata(layer.extra_prefix);
    out.user_mask = masks.user;
    out.real_mask = masks.real;
    for (const auto& block : layer.blocks) {
        if (block.key == "vmsk" || block.key == "vsms") {
            out.vector_mask = readVectorMask(block.data);
            out.vector_mask->density = masks.vector_density;
            out.vector_mask->feather = masks.vector_feather;
        }
        if (block.key == "curv") (void)parseCurvesAdjustment(block.data, out.curves);
        if (block.key == "lrFX" || block.key == "lfx2") {
            for (auto& name : layerEffectNames(block.data))
                if (std::find(out.effect_names.begin(), out.effect_names.end(), name) == out.effect_names.end())
                    out.effect_names.push_back(std::move(name));
        }
        if (block.key == "TySh" && block.data.size() >= 50) {
            for (std::size_t j = 0; j < 6; ++j) out.transform[j] = beDouble(block.data, 2 + j * 8);
            out.has_transform = true;
        }
    }
    if (layer.public_image_index && *layer.public_image_index < image_layers_.size()) {
        const auto& image = image_layers_[*layer.public_image_index].info;
        out.smart_object_id = image.smart_object_id;
        out.smart_object_filename = image.smart_object_filename;
        out.smart_object_filetype = image.smart_object_filetype;
        out.smart_object_embedded = image.smart_object_embedded;
        out.smart_object_external = image.smart_object_external;
        out.has_smart_object_transform = image.has_smart_object_transform;
        out.smart_object_transform = image.smart_object_transform;
        out.smart_object_source_width = image.smart_object_source_width;
        out.smart_object_source_height = image.smart_object_source_height;
    }
    return out;
}

namespace {

struct EffectDescriptorField {
    std::string_view key;
    std::string_view type;
    std::string_view classId, unit, enumType, enumValue;
    bool boolean = false;
    double number = 0;
    std::vector<EffectDescriptorField> children;
};

// Read only the Action Descriptor grammar used by effect metadata. Retain
// boolean values and structure so a disabled style is proven by its own enab
// field, without matching the same bytes inside an unrelated nested value.
class EffectDescriptorReader {
public:
    explicit EffectDescriptorReader(const std::vector<uint8_t>& bytes) : bytes_(bytes) {}

    std::vector<EffectDescriptorField> Read() {
        if (U32() != 0 || U32() != 16) fail("Unsupported layer effect descriptor version.");
        EffectDescriptorField root;
        ReadObject(root, 0);
        if (bytes_.size() - position_ > 3 ||
            std::ranges::any_of(std::span(bytes_).subspan(position_), [](uint8_t byte) { return byte != 0; }))
            fail("Invalid layer effect descriptor padding.");
        return std::move(root.children);
    }

private:
    std::string_view Take(std::size_t length) {
        if (!rangeWithin(bytes_.size(), position_, length)) fail("Truncated layer effect descriptor.");
        const std::string_view value(reinterpret_cast<const char*>(bytes_.data() + position_), length);
        position_ += length;
        return value;
    }

    uint32_t U32() {
        const auto offset = position_;
        Take(4);
        return be32(bytes_, offset);
    }

    std::string_view ReadId() {
        const uint32_t length = U32();
        return Take(length ? length : 4u);
    }

    void SkipUnicode() {
        const uint32_t length = U32();
        if (length > (bytes_.size() - position_) / 2u) fail("Invalid layer effect descriptor name.");
        Take(static_cast<std::size_t>(length) * 2u);
    }

    void ReadObject(EffectDescriptorField& field, unsigned depth) {
        SkipUnicode();
        field.classId = ReadId();
        ReadFields(field, depth, true);
    }

    void ReadFields(EffectDescriptorField& field, unsigned depth, bool named) {
        if (depth > 16) fail("Layer effect descriptor is nested too deeply.");
        const uint32_t count = U32();
        if (count > remainingFields_) fail("Too many layer effect descriptor fields.");
        remainingFields_ -= count;
        field.children.reserve(count);
        for (uint32_t i = 0; i < count; ++i) {
            auto& child = field.children.emplace_back();
            if (named) child.key = ReadId();
            child.type = Take(4);
            ReadValue(child, depth + 1);
        }
    }

    void ReadValue(EffectDescriptorField& field, unsigned depth) {
        const auto type = field.type;
        if (type == "Objc" || type == "GlbO") ReadObject(field, depth);
        else if (type == "VlLs") ReadFields(field, depth, false);
        else if (type == "bool") {
            const char value = Take(1).front();
            if (value != 0 && value != 1) fail("Invalid layer effect descriptor boolean.");
            field.boolean = value != 0;
        } else if (type == "doub") {
            const auto offset = position_;
            Take(8);
            field.number = beDouble(bytes_, offset);
        } else if (type == "comp") Take(8);
        else if (type == "UntF") {
            field.unit = Take(4);
            const auto offset = position_;
            Take(8);
            field.number = beDouble(bytes_, offset);
        }
        else if (type == "long") Take(4);
        else if (type == "TEXT") SkipUnicode();
        else if (type == "enum") {
            field.enumType = ReadId();
            field.enumValue = ReadId();
        } else if (type == "type" || type == "GlbC") {
            SkipUnicode();
            ReadId();
        } else if (type == "tdta" || type == "alis" || type == "Pth ") Take(U32());
        else fail("Unsupported layer effect descriptor field type.");
    }

    const std::vector<uint8_t>& bytes_;
    std::size_t position_ = 0;
    uint32_t remainingFields_ = 4096;
};

bool IsDisabledEffect(const EffectDescriptorField& effect) {
    if (effect.type != "Objc" && effect.type != "GlbO") return false;
    const auto matchesEnabled = [](const EffectDescriptorField& field) { return field.key == "enab"; };
    const auto enabled = std::ranges::find_if(effect.children, matchesEnabled);
    return enabled != effect.children.end() && enabled->type == "bool" && !enabled->boolean &&
        std::count_if(effect.children.begin(), effect.children.end(), matchesEnabled) == 1;
}

const EffectDescriptorField* UniqueEffectField(const std::vector<EffectDescriptorField>& fields,
    std::string_view key) {
    const auto matches = [key](const auto& field) { return field.key == key; };
    const auto found = std::ranges::find_if(fields, matches);
    if (found == fields.end() || std::count_if(fields.begin(), fields.end(), matches) != 1) return nullptr;
    return &*found;
}

std::optional<LayerColorOverlay> ReadDescriptorColorOverlay(const EffectDescriptorField& effect) {
    if ((effect.type != "Objc" && effect.type != "GlbO") || effect.classId != "SoFi") return std::nullopt;
    const auto& fields = effect.children;
    for (const auto& field : fields) {
        if (field.key != "enab" && field.key != "present" && field.key != "showInDialog" &&
            field.key != "Md  " && field.key != "Clr " && field.key != "Opct") return std::nullopt;
    }
    const auto* enabled = UniqueEffectField(fields, "enab");
    const auto* mode = UniqueEffectField(fields, "Md  ");
    const auto* color = UniqueEffectField(fields, "Clr ");
    const auto* opacity = UniqueEffectField(fields, "Opct");
    if (!enabled || enabled->type != "bool" || !enabled->boolean || !mode || mode->type != "enum" ||
        mode->enumType != "BlnM" || !color || (color->type != "Objc" && color->type != "GlbO") ||
        color->classId != "RGBC" || !opacity || opacity->type != "UntF" || opacity->unit != "#Prc" ||
        !std::isfinite(opacity->number) || opacity->number < 0 || opacity->number > 100) return std::nullopt;
    for (const auto key : {"present", "showInDialog"}) {
        const auto count = std::count_if(fields.begin(), fields.end(), [key](const auto& f) { return f.key == key; });
        const auto* flag = UniqueEffectField(fields, key);
        if (count && (!flag || flag->type != "bool" || (key == std::string_view("present") && !flag->boolean)))
            return std::nullopt;
    }
    LayerColorOverlay result;
    if (mode->enumValue == "Nrml") result.blend_mode = "norm";
    else if (mode->enumValue == "Mltp") result.blend_mode = "mul ";
    else if (mode->enumValue == "Scrn") result.blend_mode = "scrn";
    else if (mode->enumValue == "Ovrl") result.blend_mode = "over";
    else return std::nullopt;
    const std::array<std::string_view, 3> channels{"Rd  ", "Grn ", "Bl  "};
    if (color->children.size() != channels.size()) return std::nullopt;
    for (std::size_t i = 0; i < channels.size(); ++i) {
        const auto* value = UniqueEffectField(color->children, channels[i]);
        if (!value || value->type != "doub" || !std::isfinite(value->number) ||
            value->number < 0 || value->number > 255) return std::nullopt;
        result.rgb[i] = static_cast<float>(value->number / 255.0);
    }
    result.opacity = static_cast<float>(opacity->number / 100.0);
    return result;
}

std::optional<LayerColorOverlay> DescriptorColorOverlay(const std::vector<uint8_t>& data, bool& supported) {
    supported = false;
    try {
        const auto fields = EffectDescriptorReader(data).Read();
        const auto matchesMaster = [](const EffectDescriptorField& field) {
            return field.key == "masterFXSwitch";
        };
        const auto master = std::ranges::find_if(fields, matchesMaster);
        if (master != fields.end()) {
            if (master->type != "bool" || std::count_if(fields.begin(), fields.end(), matchesMaster) != 1)
                return std::nullopt;
            if (!master->boolean) { supported = true; return std::nullopt; }
        }
        std::optional<LayerColorOverlay> overlay;
        bool scaleSeen = false;
        for (const auto& field : fields) {
            if (field.key == "masterFXSwitch") continue;
            if (field.key == "Scl ") {
                if (scaleSeen || field.type != "UntF" || field.unit != "#Prc" ||
                    !std::isfinite(field.number) || field.number <= 0) return std::nullopt;
                scaleSeen = true;
                continue;
            }
            if (IsDisabledEffect(field)) continue;
            if (field.type == "VlLs") {
                if (!std::ranges::all_of(field.children, IsDisabledEffect)) return std::nullopt;
                continue;
            }
            if (overlay || (field.key != "SoFi" && field.key != "solidFill")) return std::nullopt;
            overlay = ReadDescriptorColorOverlay(field);
            if (!overlay) return std::nullopt;
        }
        supported = true;
        return overlay;
    } catch (const std::runtime_error&) {
        return std::nullopt;
    }
}

} // namespace

std::optional<LayerColorOverlay> Document::previewColorOverlay(std::size_t index, bool& supported) const {
    supported = false;
    const auto& blocks = layers_.at(index).blocks;
    const AdditionalBlock* legacy = nullptr;
    const AdditionalBlock* modern = nullptr;
    for (const auto& block : blocks) {
        if (block.key == "lmfx" || block.key == "lfxs") return std::nullopt;
        if (block.key == "lfx2") {
            if (modern) return std::nullopt;
            modern = &block;
        }
        if (block.key == "lrFX") {
            if (legacy) return std::nullopt;
            legacy = &block;
        }
    }
    if (modern) {
        // Photoshop's modern descriptor takes precedence over legacy lrFX.
        return DescriptorColorOverlay(modern->data, supported);
    }
    if (!legacy) {
        supported = true;
        return std::nullopt;
    }
    const auto& bytes = legacy->data;
    if (bytes.size() < 4 || be16(bytes, 0) != 0) return std::nullopt;
    std::optional<LayerColorOverlay> overlay;
    bool commonState = false;
    std::size_t p = 4;
    const auto count = be16(bytes, 2);
    for (uint16_t i = 0; i < count; ++i) {
        if (!rangeWithin(bytes.size(), p, 12) || !asciiAt(bytes, p, "8BIM")) return std::nullopt;
        const std::string_view key(reinterpret_cast<const char*>(bytes.data() + p + 4), 4);
        const uint32_t size = be32(bytes, p + 8);
        p += 12;
        if (!rangeWithin(bytes.size(), p, size)) return std::nullopt;
        if (key == "cmnS") {
            if (commonState || size != 7 || be32(bytes, p) != 0 || bytes[p + 4] != 1) return std::nullopt;
            commonState = true;
        } else if (key == "sofi") {
            if (overlay || size != 34 || be32(bytes, p) != 2 || !asciiAt(bytes, p + 4, "8BIM"))
                return std::nullopt;
            if (bytes[p + 23]) {
                if (be16(bytes, p + 12) != 0 || be16(bytes, p + 24) != 0) return std::nullopt;
                LayerColorOverlay color;
                color.blend_mode.assign(reinterpret_cast<const char*>(bytes.data() + p + 8), 4);
                for (std::size_t channel = 0; channel < color.rgb.size(); ++channel)
                    color.rgb[channel] = be16(bytes, p + 26 + channel * 2) / 65535.0f;
                color.opacity = bytes[p + 22] / 255.0f;
                overlay = std::move(color);
            }
        } else {
            const auto enabledAt = [key, size]() -> std::optional<std::size_t> {
                if ((key == "dsdw" || key == "isdw") && (size == 41 || size == 51)) return 38;
                if (key == "oglw" && (size == 32 || size == 42)) return 30;
                if (key == "iglw" && (size == 32 || size == 33 || size == 43)) return 30;
                if (key == "bevl" && (size == 58 || size == 78)) return 55;
                return std::nullopt;
            }();
            if (!enabledAt || bytes[p + *enabledAt]) return std::nullopt;
        }
        p += size;
    }
    supported = commonState && p == bytes.size();
    return supported ? overlay : std::nullopt;
}

bool Document::previewLayerHasDefaultBlending(std::size_t index) const {
    const auto& layer = layers_.at(index);
    const auto& extra = layer.extra_prefix;
    if (extra.size() < 8) return false;
    const uint64_t offset = 4ull + be32(extra, 0);
    if (!rangeWithin(extra.size(), offset, 4)) return false;
    const auto start = static_cast<std::size_t>(offset) + 4;
    const uint32_t size = be32(extra, start - 4);
    if (size % 8 != 0 || !rangeWithin(extra.size(), start, size)) return false;
    for (std::size_t cursor = start; cursor < start + size; cursor += 4) {
        if (be32(extra, cursor) != 0x0000ffffu) return false;
    }
    for (const auto& block : layer.blocks) {
        if (block.key == "knko" && (block.data.empty() || block.data[0] != 0)) return false;
        if ((block.key == "clbl" || block.key == "tsly") &&
            (block.data.empty() || block.data[0] != 1)) return false;
        if (block.key == "lmfx" || block.key == "lfxs") return false;
    }
    return true;
}

std::optional<ImageRaster> Document::imageLayerRaster(std::size_t index) const {
    return decodeImageLayer(index, true);
}

std::optional<ImageRaster> Document::imageLayerRawRaster(std::size_t index) const {
    return decodeImageLayer(index, false);
}

namespace {

LayerBounds IntersectLayerArea(LayerBounds bounds, LayerBounds area) {
    return {std::max(bounds.top, area.top), std::max(bounds.left, area.left),
        std::min(bounds.bottom, area.bottom), std::min(bounds.right, area.right)};
}

ChannelRegion MakeChannelRegion(LayerBounds bounds, LayerBounds area, uint32_t step) {
    return {static_cast<std::size_t>(static_cast<int64_t>(area.left) - bounds.left),
        static_cast<std::size_t>(static_cast<int64_t>(area.top) - bounds.top),
        static_cast<std::size_t>(static_cast<int64_t>(area.right) - area.left),
        static_cast<std::size_t>(static_cast<int64_t>(area.bottom) - area.top), step};
}

} // namespace

std::optional<PositionedImageRaster> Document::previewImageLayerRaster(std::size_t index,
    const LayerRasterRequest& request, std::size_t maxPixels) const {
    if (depth_ != 8 || !request.step || !request.area.valid()) return std::nullopt;
    const auto& edit = image_layers_.at(index);
    const auto& layer = layers_.at(edit.layer_record_index);
    const LayerBounds bounds{edit.info.top, edit.info.left, edit.info.bottom, edit.info.right};
    if (!bounds.valid()) return std::nullopt;
    const auto area = IntersectLayerArea(bounds, request.area);
    if (!area.valid()) return PositionedImageRaster{};
    const auto region = MakeChannelRegion(bounds, area, request.step);
    const auto width = static_cast<std::size_t>(static_cast<int64_t>(bounds.right) - bounds.left);
    const auto height = static_cast<std::size_t>(static_cast<int64_t>(bounds.bottom) - bounds.top);
    const auto columns = 1 + (region.width - 1) / region.step;
    const auto rows = 1 + (region.height - 1) / region.step;
    if (width > 300000 || height > 300000 || columns > 16384 || rows > 16384 || columns > maxPixels / rows)
        return std::nullopt;
    PositionedImageRaster result{area.top, area.left, area.bottom, area.right,
        {static_cast<uint32_t>(columns), static_cast<uint32_t>(rows), std::vector<uint8_t>(columns * rows * 4, 255)}};
    unsigned seen = 0;
    for (std::size_t i = 0; i < layer.channel_ids.size(); ++i) {
        const int id = layer.channel_ids[i];
        if (id < -1 || id > 2) continue;
        const unsigned component = id == -1 ? 3u : static_cast<unsigned>(id);
        if (seen & (1u << component)) return std::nullopt;
        seen |= 1u << component;
        const auto plane = decode8BitChannel(layer.channel_data[i], width, height, version_ == 2, &region);
        if (plane.size() != columns * rows) return std::nullopt;
        for (std::size_t pixel = 0; pixel < plane.size(); ++pixel)
            result.raster.rgba[4 * pixel + component] = plane[pixel];
    }
    if ((seen & 7u) != 7u) return std::nullopt;
    return result;
}

std::optional<PositionedFloatRaster> Document::previewLayerRaster16(std::size_t recordIndex,
    const LayerRasterRequest* request, std::size_t maxPixels) const {
    if (depth_ != 16 || color_mode_ != 3 || (request && (!request->step || !request->area.valid())))
        return std::nullopt;
    const auto& layer = layers_.at(recordIndex);
    const auto& prefix = layer.fixed_prefix;
    const LayerBounds bounds{bei32(prefix, 0), bei32(prefix, 4), bei32(prefix, 8), bei32(prefix, 12)};
    if (!bounds.valid()) return std::nullopt;
    const auto area = request ? IntersectLayerArea(bounds, request->area) : bounds;
    if (!area.valid()) return PositionedFloatRaster{};
    const auto region = MakeChannelRegion(bounds, area, request ? request->step : 1);
    const auto width = static_cast<std::size_t>(static_cast<int64_t>(bounds.right) - bounds.left);
    const auto height = static_cast<std::size_t>(static_cast<int64_t>(bounds.bottom) - bounds.top);
    const auto columns = 1 + (region.width - 1) / region.step;
    const auto rows = 1 + (region.height - 1) / region.step;
    if (width > 300000 || height > 300000 || columns > 16384 || rows > 16384 || columns > maxPixels / rows)
        return std::nullopt;
    const auto count = columns * rows;
    PositionedFloatRaster result{area, static_cast<uint32_t>(columns), static_cast<uint32_t>(rows),
        std::vector<float>(count * 4u, 1.0f)};
    unsigned seen = 0;
    for (std::size_t i = 0; i < layer.channel_ids.size(); ++i) {
        const int id = layer.channel_ids[i];
        if (id < -1 || id > 2) continue;
        const unsigned component = id == -1 ? 3u : static_cast<unsigned>(id);
        if (seen & (1u << component)) return std::nullopt;
        seen |= 1u << component;
        const auto plane = decodeChannelSamples(layer.channel_data[i], width, height, version_ == 2, &region, 2);
        if (plane.size() != count * 2u) return std::nullopt;
        for (std::size_t pixel = 0; pixel < count; ++pixel)
            result.rgba[4u * pixel + component] = be16(plane, 2u * pixel) / 65535.0f;
    }
    if ((seen & 7u) != 7u) return std::nullopt;
    for (std::size_t pixel = 0; pixel < count; ++pixel) {
        auto* rgba = result.rgba.data() + pixel * 4u;
        rgba[0] *= rgba[3];
        rgba[1] *= rgba[3];
        rgba[2] *= rgba[3];
    }
    return result;
}

std::optional<ImageRaster> Document::decodeImageLayer(std::size_t index, bool applyMask) const {
    const auto& edit = image_layers_.at(index);
    const auto& layer = layers_.at(edit.layer_record_index);
    const int32_t top = edit.info.top;
    const int32_t left = edit.info.left;
    const int32_t bottom = edit.info.bottom;
    const int32_t right = edit.info.right;
    if (right <= left || bottom <= top) return std::nullopt;

    const uint32_t w = static_cast<uint32_t>(static_cast<int64_t>(right) - left);
    const uint32_t h = static_cast<uint32_t>(static_cast<int64_t>(bottom) - top);
    const uint64_t pixels64 = static_cast<uint64_t>(w) * h;
    if (pixels64 > static_cast<uint64_t>(std::numeric_limits<std::size_t>::max() / 4u)) {
        return std::nullopt;
    }
    const std::size_t pixels = static_cast<std::size_t>(pixels64);

    std::vector<uint8_t> r, g, b, a;
    for (std::size_t ci = 0; ci < layer.channel_ids.size(); ++ci) {
        const int16_t id = layer.channel_ids[ci];
        if (id != -1 && id != 0 && id != 1 && id != 2) continue;
        std::vector<uint8_t> decoded =
            depth_ == 16
                ? decode16BitChannelTo8(layer.channel_data[ci], w, h, version_ == 2)
                : decode8BitChannel(layer.channel_data[ci], w, h, version_ == 2);
        if (decoded.size() != pixels) return std::nullopt;
        if (id == -1) a = std::move(decoded);
        else if (id == 0) r = std::move(decoded);
        else if (id == 1) g = std::move(decoded);
        else if (id == 2) b = std::move(decoded);
    }
    if (r.size() != pixels || g.size() != pixels || b.size() != pixels) return std::nullopt;
    if (a.empty()) a.assign(pixels, 255);
    if (a.size() != pixels) return std::nullopt;

    // Legacy callers receive a mask-composited raster. Render Graph consumers
    // request the unmasked source and sample the independent mask once.
    if (applyMask) {
        const auto mask = imageLayerMask(index);
        if (mask) {
            const auto mw = static_cast<std::size_t>(static_cast<int64_t>(mask->right) - mask->left);
            for (uint32_t y = 0; y < h; ++y) {
                const int64_t docY = static_cast<int64_t>(top) + y;
                for (uint32_t x = 0; x < w; ++x) {
                    const int64_t docX = static_cast<int64_t>(left) + x;
                    uint8_t value = mask->default_value;
                    if (docX >= mask->left && docX < mask->right && docY >= mask->top && docY < mask->bottom) {
                        value = mask->alpha[static_cast<std::size_t>(docY - mask->top) * mw +
                                            static_cast<std::size_t>(docX - mask->left)];
                    }
                    const auto k = static_cast<std::size_t>(y) * w + x;
                    a[k] = static_cast<uint8_t>((static_cast<uint32_t>(a[k]) * value + 127u) / 255u);
                }
            }
        }
    }

    ImageRaster out;
    out.width = w;
    out.height = h;
    out.rgba.resize(pixels * 4u);
    for (std::size_t i = 0; i < pixels; ++i) {
        out.rgba[i * 4u + 0u] = r[i];
        out.rgba[i * 4u + 1u] = g[i];
        out.rgba[i * 4u + 2u] = b[i];
        out.rgba[i * 4u + 3u] = a[i];
    }
    return out;
}

std::optional<AlphaMaskRaster> Document::imageLayerMask(std::size_t index) const {
    const auto& edit = image_layers_.at(index);
    return decodeLayerMask(layers_.at(edit.layer_record_index), edit.info.left, edit.info.top,
        134217728, nullptr);
}

std::optional<AlphaMaskRaster> Document::previewLayerMask(
    std::size_t recordIndex, std::size_t maxPixels, bool& supported, const LayerRasterRequest* request) const {
    const auto& layer = layers_.at(recordIndex);
    supported = false;
    if (layer.fixed_prefix.size() < 16) return std::nullopt;
    return decodeLayerMask(layer, bei32(layer.fixed_prefix, 4), bei32(layer.fixed_prefix, 0),
        maxPixels, &supported, request);
}

std::optional<AlphaMaskRaster> Document::decodeLayerMask(const LayerRecord& layer,
    int32_t layerLeft, int32_t layerTop, std::size_t maxPixels, bool* supported,
    const LayerRasterRequest* request) const {
    const std::vector<uint8_t>* user = nullptr;
    const std::vector<uint8_t>* real = nullptr;
    for (std::size_t ci = 0; ci < layer.channel_ids.size(); ++ci) {
        if (layer.channel_ids[ci] == -2) user = &layer.channel_data[ci];
        else if (layer.channel_ids[ci] == -3) real = &layer.channel_data[ci];
    }
    const auto metadata = readMaskMetadata(layer.extra_prefix);
    const auto* channel = user ? user : real;
    const auto& mask = user ? metadata.user : metadata.real;
    if (!channel || (mask && mask->disabled)) {
        if (supported) *supported = true;
        return std::nullopt;
    }
    if (!mask || !mask->bounds.valid() ||
        (supported && mask->feather && *mask->feather != 0)) return std::nullopt;
    const auto& b = mask->bounds;
    const int64_t width = static_cast<int64_t>(b.right) - b.left;
    const int64_t height = static_cast<int64_t>(b.bottom) - b.top;
    if (width <= 0 || height <= 0 || width > 300000 || height > 300000) return std::nullopt;
    const int64_t x = mask->relative_to_layer ? layerLeft : 0;
    const int64_t y = mask->relative_to_layer ? layerTop : 0;
    const auto coord = [](int64_t value) { return value >= INT32_MIN && value <= INT32_MAX; };
    if (!coord(b.left + x) || !coord(b.right + x) || !coord(b.top + y) || !coord(b.bottom + y))
        return std::nullopt;
    AlphaMaskRaster out;
    out.left = static_cast<int32_t>(b.left + x);
    out.right = static_cast<int32_t>(b.right + x);
    out.top = static_cast<int32_t>(b.top + y);
    out.bottom = static_cast<int32_t>(b.bottom + y);
    const auto sample = [&](uint8_t value) {
        if (mask->inverted) value = static_cast<uint8_t>(255u - value);
        if (mask->density) value = static_cast<uint8_t>(255u -
            ((255u - value) * *mask->density + 127u) / 255u);
        return value;
    };
    out.default_value = sample(mask->default_value);
    const auto w = static_cast<uint32_t>(width), h = static_cast<uint32_t>(height);
    std::size_t pixels = static_cast<std::size_t>(width * height);
    if (request) {
        if (depth_ != 8 || !request->step || !request->area.valid()) return std::nullopt;
        const LayerBounds bounds{out.top, out.left, out.bottom, out.right};
        const auto area = IntersectLayerArea(bounds, request->area);
        if (!area.valid()) {
            out.top = out.left = out.bottom = out.right = 0;
            if (supported) *supported = true;
            return out;
        }
        const auto region = MakeChannelRegion(bounds, area, request->step);
        const std::size_t columns = 1 + (region.width - 1) / region.step;
        const std::size_t rows = 1 + (region.height - 1) / region.step;
        if (columns > 16384 || rows > 16384 || columns > maxPixels / rows) return std::nullopt;
        out.top = area.top;
        out.left = area.left;
        out.bottom = area.bottom;
        out.right = area.right;
        out.sample_width = static_cast<uint32_t>(columns);
        out.sample_height = static_cast<uint32_t>(rows);
        pixels = columns * rows;
        out.alpha = decode8BitChannel(*channel, w, h, version_ == 2, &region);
    } else {
        if (pixels > std::min<std::size_t>(134217728, maxPixels)) return std::nullopt;
        out.alpha = depth_ == 16 ? decode16BitChannelTo8(*channel, w, h, version_ == 2)
                                : decode8BitChannel(*channel, w, h, version_ == 2);
    }
    if (out.alpha.size() != pixels) return std::nullopt;
    for (auto& value : out.alpha) value = sample(value);
    if (supported) *supported = true;
    return out;
}

std::optional<PositionedImageRaster> Document::textLayerRaster(std::size_t index, bool originalOnly) const {
    const auto& edit = text_layers_.at(index);
    PositionedImageRaster out;

    if (edit.rasterized && !originalOnly) {
        const auto& rr = *edit.rasterized;
        if (rr.right <= rr.left || rr.bottom <= rr.top) return std::nullopt;
        const uint64_t pixels64 =
            static_cast<uint64_t>(rr.right - rr.left) *
            static_cast<uint64_t>(rr.bottom - rr.top);
        if (pixels64 != rr.alpha.size() ||
            pixels64 > static_cast<uint64_t>(std::numeric_limits<std::size_t>::max() / 4u)) {
            return std::nullopt;
        }
        out.top = rr.top; out.left = rr.left;
        out.bottom = rr.bottom; out.right = rr.right;
        out.raster.width = static_cast<uint32_t>(rr.right - rr.left);
        out.raster.height = static_cast<uint32_t>(rr.bottom - rr.top);
        out.raster.rgba.resize(static_cast<std::size_t>(pixels64) * 4u);
        for (std::size_t px = 0; px < static_cast<std::size_t>(pixels64); ++px) {
            out.raster.rgba[px * 4u + 0u] = rr.red;
            out.raster.rgba[px * 4u + 1u] = rr.green;
            out.raster.rgba[px * 4u + 2u] = rr.blue;
            out.raster.rgba[px * 4u + 3u] = rr.alpha[px];
        }
        return out;
    }

    const auto& layer = layers_.at(edit.layer_record_index);
    if (layer.fixed_prefix.size() < 16) return std::nullopt;
    out.top = bei32(layer.fixed_prefix, 0);
    out.left = bei32(layer.fixed_prefix, 4);
    out.bottom = bei32(layer.fixed_prefix, 8);
    out.right = bei32(layer.fixed_prefix, 12);
    if (out.right <= out.left || out.bottom <= out.top) return std::nullopt;

    const uint32_t w = static_cast<uint32_t>(out.right - out.left);
    const uint32_t h = static_cast<uint32_t>(out.bottom - out.top);
    const uint64_t pixels64 = static_cast<uint64_t>(w) * h;
    if (pixels64 > static_cast<uint64_t>(std::numeric_limits<std::size_t>::max() / 4u)) {
        return std::nullopt;
    }
    const std::size_t pixels = static_cast<std::size_t>(pixels64);
    std::vector<uint8_t> r, g, b, a;
    for (std::size_t ci = 0; ci < layer.channel_ids.size(); ++ci) {
        const int16_t id = layer.channel_ids[ci];
        if (id != -1 && id != 0 && id != 1 && id != 2) continue;
        std::vector<uint8_t> decoded = depth_ == 16
            ? decode16BitChannelTo8(layer.channel_data[ci], w, h, version_ == 2)
            : decode8BitChannel(layer.channel_data[ci], w, h, version_ == 2);
        if (decoded.size() != pixels) return std::nullopt;
        if (id == -1) a = std::move(decoded);
        else if (id == 0) r = std::move(decoded);
        else if (id == 1) g = std::move(decoded);
        else if (id == 2) b = std::move(decoded);
    }
    if (r.size() != pixels || g.size() != pixels || b.size() != pixels) return std::nullopt;
    if (a.empty()) a.assign(pixels, 255);
    if (a.size() != pixels) return std::nullopt;
    out.raster.width = w;
    out.raster.height = h;
    out.raster.rgba.resize(pixels * 4u);
    for (std::size_t px = 0; px < pixels; ++px) {
        out.raster.rgba[px * 4u + 0u] = r[px];
        out.raster.rgba[px * 4u + 1u] = g[px];
        out.raster.rgba[px * 4u + 2u] = b[px];
        out.raster.rgba[px * 4u + 3u] = a[px];
    }
    return out;
}

std::optional<ImageRaster> Document::previewEmbeddedSmartObjectRaster(
    std::size_t index, std::size_t maxPixels) const {
    const auto& image = image_layers_.at(index).info;
    if (depth_ != 8 || color_mode_ != 3 || !image.smart_object_embedded ||
        image.smart_object_id.empty() || !image.has_smart_object_transform ||
        image.smart_object_source_width == 0 || image.smart_object_source_height == 0)
        return std::nullopt;
    const auto width = static_cast<int64_t>(image.right) - image.left;
    const auto height = static_cast<int64_t>(image.bottom) - image.top;
    if (width != image.smart_object_source_width || height != image.smart_object_source_height ||
        static_cast<uint64_t>(width) * height > maxPixels) return std::nullopt;
    const std::array<double, 8> expected{static_cast<double>(image.left), static_cast<double>(image.top),
        static_cast<double>(image.right), static_cast<double>(image.top),
        static_cast<double>(image.right), static_cast<double>(image.bottom),
        static_cast<double>(image.left), static_cast<double>(image.bottom)};
    if (image.smart_object_transform != expected) return std::nullopt;

    // This preview lane has an opaque RGB8 merged decoder. Each instance still
    // needs an exact premultiplied-pixel comparison with its saved layer cache
    // before the caller may substitute the source raster.
    constexpr std::size_t kEmbeddedPreviewBytes = 16u * 1024u * 1024u;
    for (const auto& block : document_blocks_) {
        if (block.key != "lnk2" && block.key != "lnk3" && block.key != "lnkE") continue;
        const auto linked = findLinkedLayerRecord(block.data, image.smart_object_id);
        if (!linked || !linked->embedded()) continue;
        if (linked->data_size < 26 || linked->data_size > kEmbeddedPreviewBytes ||
            !asciiAt(block.data, linked->data_start, "8BPS")) return std::nullopt;
        const auto header = linked->data_start;
        if (be16(block.data, header + 12) != 3 ||
            be32(block.data, header + 14) != image.smart_object_source_height ||
            be32(block.data, header + 18) != image.smart_object_source_width ||
            be16(block.data, header + 22) != 8 || be16(block.data, header + 24) != 3)
            return std::nullopt;
        try {
            const auto source = parseSerialized(slice(block.data, linked->data_start, linked->data_end));
            std::string note;
            auto raster = source.mergedCompositePreview(0, note);
            if (!raster) return std::nullopt;
            ImageRaster rgba{raster->width, raster->height, {}};
            const auto pixels = raster->rgb.size() / 3u;
            rgba.rgba.resize(pixels * 4u);
            for (std::size_t i = 0; i < pixels; ++i) {
                rgba.rgba[i * 4u] = raster->rgb[i * 3u];
                rgba.rgba[i * 4u + 1u] = raster->rgb[i * 3u + 1u];
                rgba.rgba[i * 4u + 2u] = raster->rgb[i * 3u + 2u];
                rgba.rgba[i * 4u + 3u] = 255;
            }
            return rgba;
        } catch (const std::runtime_error&) {
            return std::nullopt;
        }
    }
    return std::nullopt;
}

void Document::replaceEmbeddedSmartObject(
    std::size_t index,
    const std::vector<uint8_t>& sourceBytes,
    const std::string& filenameUtf8,
    const std::string& fileTypeFourCC,
    uint32_t sourceWidth,
    uint32_t sourceHeight) {
    auto& edit = image_layers_.at(index);
    if (!edit.info.smart_object || !edit.info.smart_object_embedded ||
        edit.info.smart_object_id.empty()) {
        fail("Selected layer is not a supported embedded Smart Object.");
    }
    if (sourceBytes.empty()) fail("Embedded Smart Object replacement source is empty.");
    if (sourceWidth == 0 || sourceHeight == 0) {
        fail("Embedded Smart Object replacement source has invalid dimensions.");
    }
    if (fileTypeFourCC.size() != 4) {
        fail("Embedded Smart Object file type must be a four-character code.");
    }

    bool replaced = false;
    for (auto& block : document_blocks_) {
        if (block.key != "lnk2" && block.key != "lnk3") continue;
        if (replaceEmbeddedLinkedLayerRecord(
                block.data,
                edit.info.smart_object_id,
                sourceBytes,
                filenameUtf8,
                fileTypeFourCC)) {
            block.padding.clear();
            replaced = true;
            break;
        }
    }
    if (!replaced) {
        fail("Matching embedded Smart Object payload was not found in lnk2/lnk3.");
    }

    // Replace Contents semantics: preserve the existing PlLd/SoLd placement
    // transform. The caller prepares a new source canvas at the original source
    // dimensions, so only source metadata needs synchronization here.
    auto& layer = layers_.at(edit.layer_record_index);
    for (auto& block : layer.blocks) {
        if (block.key == "SoLd" || block.key == "SoLE") {
            if (auto w = findAscii(block.data, "Wdthdoub")) {
                const std::size_t p = *w + 8u;
                if (p + 8u <= block.data.size()) patchDouble(block.data, p, static_cast<double>(sourceWidth));
            }
            if (auto h = findAscii(block.data, "Hghtdoub")) {
                const std::size_t p = *h + 8u;
                if (p + 8u <= block.data.size()) patchDouble(block.data, p, static_cast<double>(sourceHeight));
            }
        }
    }

    edit.info.smart_object_filename = filenameUtf8;
    edit.info.smart_object_filetype = fileTypeFourCC;
    edit.info.smart_object_source_width = sourceWidth;
    edit.info.smart_object_source_height = sourceHeight;
}

bool Document::canRewriteSmartObjectBounds(std::size_t index, std::string* reason) const {
    const auto reject = [&](const char* msg) {
        if (reason) *reason = msg;
        return false;
    };
    if (index >= image_layers_.size()) return reject("Invalid image layer index.");
    const auto& info = image_layers_[index].info;
    if (!info.smart_object || !info.smart_object_embedded || info.smart_object_id.empty()) {
        return reject("Not an embedded Smart Object.");
    }
    size_t sharedCount = 0;
    for (const auto& other : image_layers_) {
        if (other.info.smart_object_embedded && other.info.smart_object_id == info.smart_object_id) {
            ++sharedCount;
        }
    }
    if (sharedCount > 1) {
        return reject("Multiple Smart Object instances share the same embedded source.");
    }
    if (!info.has_smart_object_transform) {
        return reject("Smart Object transform quad is unavailable.");
    }
    const auto& tr = info.smart_object_transform;
    for (double v : tr) {
        if (!std::isfinite(v)) return reject("Smart Object transform contains non-finite values.");
    }
    // Require axis-aligned non-flipped rectangle: (x0,y0),(x1,y0),(x1,y2),(x0,y2)
    constexpr double kTol = 0.5;
    const bool axisAligned =
        std::fabs(tr[1] - tr[3]) <= kTol &&
        std::fabs(tr[5] - tr[7]) <= kTol &&
        std::fabs(tr[0] - tr[6]) <= kTol &&
        std::fabs(tr[2] - tr[4]) <= kTol &&
        tr[2] > tr[0] + 0.5 &&
        tr[5] > tr[1] + 0.5;
    if (!axisAligned) {
        return reject("Smart Object uses rotation, skew, perspective, or flip.");
    }
    const auto& layer = layers_.at(image_layers_[index].layer_record_index);
    for (const auto& block : layer.blocks) {
        if (block.key == "SoLd" || block.key == "SoLE") {
            if (auto wp = findAscii(block.data, "warpStyle"); wp.has_value()) {
                // Only allow explicit warpNone.
                const std::size_t q = *wp;
                const std::size_t limit = std::min(block.data.size(), q + 64u);
                const std::string_view sliceView(
                    reinterpret_cast<const char*>(block.data.data() + q), limit - q);
                if (sliceView.find("warpNone") == std::string_view::npos) {
                    return reject("Smart Object has an active warp transform.");
                }
            }
        }
    }
    if (reason) reason->clear();
    return true;
}

void Document::setSmartObjectBoundsTransform(
    std::size_t index, int32_t top, int32_t left, int32_t bottom, int32_t right) {
    std::string why;
    if (!canRewriteSmartObjectBounds(index, &why)) {
        fail(why.empty() ? "Cannot rewrite Smart Object bounds transform." : why);
    }
    if (right <= left || bottom <= top) {
        fail("Smart Object target bounds must have positive width and height.");
    }
    const std::array<double, 8> quad{
        static_cast<double>(left),  static_cast<double>(top),
        static_cast<double>(right), static_cast<double>(top),
        static_cast<double>(right), static_cast<double>(bottom),
        static_cast<double>(left),  static_cast<double>(bottom),
    };
    auto& edit = image_layers_.at(index);
    auto& layer = layers_.at(edit.layer_record_index);
    bool patchedAny = false;
    for (auto& block : layer.blocks) {
        if (block.key == "SoLd" || block.key == "SoLE") {
            if (auto m = findAscii(block.data, "TrnfVlLs")) {
                std::size_t q = *m + 8u;
                if (q + 4u <= block.data.size() && be32(block.data, q) == 8u) {
                    q += 4u;
                    bool ok = true;
                    std::array<std::size_t, 8> offsets{};
                    for (std::size_t ti = 0; ti < 8u; ++ti) {
                        if (q + 12u > block.data.size() || !asciiAt(block.data, q, "doub")) {
                            ok = false;
                            break;
                        }
                        q += 4u;
                        offsets[ti] = q;
                        q += 8u;
                    }
                    if (ok) {
                        for (std::size_t ti = 0; ti < 8u; ++ti) {
                            patchDouble(block.data, offsets[ti], quad[ti]);
                        }
                        patchedAny = true;
                    }
                }
            }
            if (auto nt = findAscii(block.data, "nonAffineTransformVlLs")) {
                std::size_t q = *nt + 22u;
                if (q + 4u <= block.data.size() && be32(block.data, q) == 8u) {
                    q += 4u;
                    bool ok = true;
                    std::array<std::size_t, 8> offsets{};
                    for (std::size_t ti = 0; ti < 8u; ++ti) {
                        if (q + 12u > block.data.size() || !asciiAt(block.data, q, "doub")) {
                            ok = false;
                            break;
                        }
                        q += 4u;
                        offsets[ti] = q;
                        q += 8u;
                    }
                    if (ok) {
                        for (std::size_t ti = 0; ti < 8u; ++ti) {
                            patchDouble(block.data, offsets[ti], quad[ti]);
                        }
                    }
                }
            }
        }
        if (block.key == "PlLd" || block.key == "PlLr" || block.key == "plLd") {
            if (block.data.size() >= 9u && asciiAt(block.data, 0, "plcL") && be32(block.data, 4) == 3u) {
                const std::size_t uuidBytes = block.data[8];
                const std::size_t transformPos = 9u + uuidBytes + 16u;
                if (transformPos + 64u <= block.data.size()) {
                    for (std::size_t ti = 0; ti < 8u; ++ti) {
                        patchDouble(block.data, transformPos + ti * 8u, quad[ti]);
                    }
                    patchedAny = true;
                }
            }
        }
    }
    if (!patchedAny) {
        fail("Smart Object SoLd/PlLd transform list could not be updated.");
    }
    edit.info.smart_object_transform = quad;
    edit.info.has_smart_object_transform = true;
}

void Document::setText(std::size_t index, const std::string& utf8) {
    std::u16string check;
    if (!decodeUtf8(utf8, check)) fail("Text is not valid UTF-8.");
    text_layers_.at(index).new_text_utf8 = utf8;
}

void Document::setFont(std::size_t index, const std::string& postscriptName) {
    if (postscriptName.empty()) fail("Font PostScript name is empty.");
    std::u16string check;
    if (!decodeUtf8(postscriptName, check)) fail("Font PostScript name is not valid UTF-8.");
    text_layers_.at(index).new_font_postscript = postscriptName;
}

void Document::setFontSize(std::size_t index, double size) {
    if (!(size > 0.0) || !std::isfinite(size) || size > 10000.0) {
        fail("Font size must be a finite value between 0 and 10000.");
    }
    text_layers_.at(index).new_font_size = size;
}

void Document::setTextColor(std::size_t index, double r, double g, double b) {
    if (!std::isfinite(r) || !std::isfinite(g) || !std::isfinite(b)) fail("Text color must be finite.");
    text_layers_.at(index).new_fill_rgb = std::array<double,3>{
        std::clamp(r,0.0,1.0), std::clamp(g,0.0,1.0), std::clamp(b,0.0,1.0)};
}

std::optional<std::array<int32_t, 4>> Document::textLayerBounds(std::size_t index) const {
    const auto& layer = layers_.at(text_layers_.at(index).layer_record_index);
    if (layer.fixed_prefix.size() < 16) return std::nullopt;
    std::array<int32_t, 4> bounds = {bei32(layer.fixed_prefix, 0), bei32(layer.fixed_prefix, 4),
        bei32(layer.fixed_prefix, 8), bei32(layer.fixed_prefix, 12)};
    if (bounds[2] <= bounds[0] || bounds[3] <= bounds[1]) return std::nullopt;
    return bounds;
}

bool Document::supportsTextTranslation(std::size_t index) const {
    if (index >= text_layers_.size() || !supportsCompositeRefresh()) return false;
    const auto& edit = text_layers_[index];
    const auto& info = edit.info;
    if (!info.visible || (info.protection_flags & 0x80000004u)) return false;
    const auto bounds = textLayerBounds(index);
    if (!bounds) return false;
    for (auto v : *bounds) if (v < -1000000 || v > 1000000) return false;
    const auto& target = layers_.at(edit.layer_record_index);
    if (!target.text_block_index || target.blocks.at(*target.text_block_index).data.size() < 50) return false;
    const auto& tysh = target.blocks.at(*target.text_block_index).data;
    if (be16(tysh, 0) != 1) return false;
    for (size_t p = 2; p < 50; p += 8) if (!std::isfinite(beDouble(tysh, p))) return false;
    if (std::fabs(beDouble(tysh,34)) > 1000000 || std::fabs(beDouble(tysh,42)) > 1000000) return false;
    return true;
}

void Document::setTextTranslation(std::size_t index, int32_t dx, int32_t dy) {
    if (dx == 0 && dy == 0) { text_layers_.at(index).translation = {0, 0}; return; }
    if (!supportsTextTranslation(index)) fail("Text translation is not supported for this PSD structure.");
    if (dx < -1000000 || dx > 1000000 || dy < -1000000 || dy > 1000000)
        fail("Text translation exceeds the coordinate safety budget.");
    text_layers_.at(index).translation = {dx, dy};
}

static RgbRaster compositeTranslatedGlyph(
    RgbRaster canvas, const PositionedImageRaster& glyph, int32_t dx, int32_t dy) {
    for (uint32_t y = 0; y < glyph.raster.height; ++y) for (uint32_t x = 0; x < glyph.raster.width; ++x) {
        const int64_t px = static_cast<int64_t>(glyph.left) + dx + x;
        const int64_t py = static_cast<int64_t>(glyph.top) + dy + y;
        if (px < 0 || py < 0 || px >= canvas.width || py >= canvas.height) continue;
        const size_t src = (static_cast<size_t>(y) * glyph.raster.width + x) * 4u;
        const size_t dst = (static_cast<size_t>(py) * canvas.width + static_cast<size_t>(px)) * 3u;
        const unsigned a = glyph.raster.rgba[src + 3u];
        for (size_t c = 0; c < 3; ++c) canvas.rgb[dst+c] = static_cast<uint8_t>(
            (glyph.raster.rgba[src+c] * a + canvas.rgb[dst+c] * (255u-a) + 127u) / 255u);
    }
    return canvas;
}

static void reduceTranslationPixels(std::vector<uint8_t>& pixels, uint32_t& width,
                                    uint32_t& height, size_t stride, uint32_t maxEdge) {
    if (!maxEdge || std::max(width, height) <= maxEdge) return;
    const double scale = static_cast<double>(maxEdge) / std::max(width, height);
    const uint32_t w = std::max(1u, static_cast<uint32_t>(std::lround(width * scale)));
    const uint32_t h = std::max(1u, static_cast<uint32_t>(std::lround(height * scale)));
    std::vector<uint8_t> reduced(static_cast<size_t>(w) * h * stride);
    for (uint32_t y=0; y<h; ++y) for (uint32_t x=0; x<w; ++x) {
        const auto sx = static_cast<uint32_t>(static_cast<uint64_t>(x) * width / w);
        const auto sy = static_cast<uint32_t>(static_cast<uint64_t>(y) * height / h);
        std::copy_n(pixels.data() + (static_cast<size_t>(sy) * width + sx) * stride,
                    stride, reduced.data() + (static_cast<size_t>(y) * w + x) * stride);
    }
    pixels = std::move(reduced); width = w; height = h;
}

static void inpaintGlyphRegionOnRgb(
    RgbRaster& out,
    uint32_t docW, uint32_t docH,
    int32_t snapLeft, int32_t snapTop, int32_t snapRight, int32_t snapBottom,
    const uint8_t* snapAlpha, std::size_t snapStride, std::size_t snapAlphaOffset,
    int dilateRadius) {
    if (!out.width || !out.height || !docW || !docH || snapRight <= snapLeft || snapBottom <= snapTop) return;
    const double scaleX = static_cast<double>(out.width) / docW;
    const double scaleY = static_cast<double>(out.height) / docH;
    const int tx0 = std::max<int>(0, static_cast<int>(std::floor(snapLeft * scaleX)) - 4);
    const int ty0 = std::max<int>(0, static_cast<int>(std::floor(snapTop * scaleY)) - 4);
    const int tx1 = std::min<int>(static_cast<int>(out.width), static_cast<int>(std::ceil(snapRight * scaleX)) + 4);
    const int ty1 = std::min<int>(static_cast<int>(out.height), static_cast<int>(std::ceil(snapBottom * scaleY)) + 4);
    if (tx1 <= tx0 || ty1 <= ty0) return;
    const int bw = tx1 - tx0;
    const int bh = ty1 - ty0;
    const std::size_t sw = static_cast<std::size_t>(snapRight - snapLeft);
    const std::size_t sh = static_cast<std::size_t>(snapBottom - snapTop);
    const std::size_t area = static_cast<std::size_t>(bw) * static_cast<std::size_t>(bh);
    std::vector<uint8_t> mask(area, 0);
    for (int y = 0; y < bh; ++y) {
        const double docY = (static_cast<double>(ty0 + y) + 0.5) / scaleY;
        if (docY < snapTop || docY >= snapBottom) continue;
        const int sy = std::clamp(static_cast<int>(std::floor(docY - snapTop)), 0, static_cast<int>(sh) - 1);
        for (int x = 0; x < bw; ++x) {
            const double docX = (static_cast<double>(tx0 + x) + 0.5) / scaleX;
            if (docX < snapLeft || docX >= snapRight) continue;
            const int sx = std::clamp(static_cast<int>(std::floor(docX - snapLeft)), 0, static_cast<int>(sw) - 1);
            const uint8_t a = snapAlpha[(static_cast<std::size_t>(sy) * sw + static_cast<std::size_t>(sx)) * snapStride + snapAlphaOffset];
            if (a > 2) mask[static_cast<std::size_t>(y) * bw + x] = 1;
        }
    }
    for (int pass = 0; pass < dilateRadius; ++pass) {
        std::vector<uint8_t> next = mask;
        for (int y = 0; y < bh; ++y) for (int x = 0; x < bw; ++x) {
            const std::size_t k = static_cast<std::size_t>(y) * bw + x;
            if (!mask[k]) continue;
            if (x > 0) next[k - 1] = 1;
            if (x + 1 < bw) next[k + 1] = 1;
            if (y > 0) next[k - bw] = 1;
            if (y + 1 < bh) next[k + bw] = 1;
        }
        mask.swap(next);
    }
    if (std::none_of(mask.begin(), mask.end(), [](uint8_t v) { return v != 0; })) return;
    std::vector<std::array<float, 3>> local(area);
    for (int y = 0; y < bh; ++y) for (int x = 0; x < bw; ++x) {
        const std::size_t k = static_cast<std::size_t>(y) * bw + x;
        const std::size_t dp = (static_cast<std::size_t>(ty0 + y) * out.width + static_cast<std::size_t>(tx0 + x)) * 3u;
        local[k] = {static_cast<float>(out.rgb[dp + 0]), static_cast<float>(out.rgb[dp + 1]), static_cast<float>(out.rgb[dp + 2])};
    }
    for (int y = 0; y < bh; ++y) for (int x = 0; x < bw; ++x) {
        const std::size_t k = static_cast<std::size_t>(y) * bw + x;
        if (!mask[k]) continue;
        std::array<float, 3> sum{0.0f, 0.0f, 0.0f}; float weight = 0.0f;
        auto acc = [&](int sx, int sy, int dist) {
            const std::size_t sk = static_cast<std::size_t>(sy) * bw + sx;
            const float w = 1.0f / static_cast<float>(dist);
            for (int c = 0; c < 3; ++c) sum[c] += local[sk][c] * w;
            weight += w;
        };
        for (int sx = x - 1, d = 1; sx >= 0; --sx, ++d) if (!mask[static_cast<std::size_t>(y) * bw + sx]) { acc(sx, y, d); break; }
        for (int sx = x + 1, d = 1; sx < bw; ++sx, ++d) if (!mask[static_cast<std::size_t>(y) * bw + sx]) { acc(sx, y, d); break; }
        for (int sy = y - 1, d = 1; sy >= 0; --sy, ++d) if (!mask[static_cast<std::size_t>(sy) * bw + x]) { acc(x, sy, d); break; }
        for (int sy = y + 1, d = 1; sy < bh; ++sy, ++d) if (!mask[static_cast<std::size_t>(sy) * bw + x]) { acc(x, sy, d); break; }
        if (weight > 0.0f) for (int c = 0; c < 3; ++c) local[k][c] = sum[c] / weight;
    }
    for (int iter = 0; iter < 24; ++iter) for (int y = 0; y < bh; ++y) for (int x = 0; x < bw; ++x) {
        const std::size_t k = static_cast<std::size_t>(y) * bw + x;
        if (!mask[k]) continue;
        std::array<float, 3> sum{0.0f, 0.0f, 0.0f}; float count = 0.0f;
        auto add = [&](int nx, int ny) {
            if (nx < 0 || nx >= bw || ny < 0 || ny >= bh) return;
            const auto& v = local[static_cast<std::size_t>(ny) * bw + nx];
            for (int c = 0; c < 3; ++c) sum[c] += v[c];
            count += 1.0f;
        };
        add(x - 1, y); add(x + 1, y); add(x, y - 1); add(x, y + 1);
        if (count > 0.0f) for (int c = 0; c < 3; ++c) local[k][c] = sum[c] / count;
    }
    for (int y = 0; y < bh; ++y) for (int x = 0; x < bw; ++x) {
        const std::size_t k = static_cast<std::size_t>(y) * bw + x;
        if (!mask[k]) continue;
        const std::size_t dp = (static_cast<std::size_t>(ty0 + y) * out.width + static_cast<std::size_t>(tx0 + x)) * 3u;
        for (int c = 0; c < 3; ++c)
            out.rgb[dp + c] = static_cast<uint8_t>(std::clamp<int>(static_cast<int>(std::lround(local[k][c])), 0, 255));
    }
}

std::optional<TextTranslationProxy> Document::verifiedTextTranslationSource(
    std::size_t index, std::string& note) const {
    auto reject = [&](const char* why) -> std::optional<TextTranslationProxy> {
        note = why; return std::nullopt;
    };
    if (!supportsTextTranslation(index)) return reject("Unsupported text translation structure.");
    if (static_cast<uint64_t>(width_) * height_ > 16000000ull) return reject("Canvas exceeds exact two-layer proof budget.");
    for (const auto& block : document_blocks_) if (block.key == "Txt2") return reject("Txt2 document uses general preview path.");
    const auto& edit = text_layers_.at(index);
    const auto& info = edit.info;
    if (info.path_text || info.vertical_text || info.warped_text || info.rotated_or_skewed ||
        info.has_pixel_mask || info.has_vector_mask || info.has_extra_channels || info.has_layer_effects)
        return reject("Complex text layer uses general preview path.");
    size_t visibleCount = 0;
    for (size_t i = 0; i < layers_.size(); ++i) {
        const auto& layer = layers_[i];
        if (layerRecordInfo(i).section_type != LayerSectionType::Content) return reject("Grouped PSD uses general preview path.");
        if (layer.flags & 2u) continue;
        ++visibleCount;
        if (layer.blend_mode != "norm" || layer.opacity != 255 || layer.clipping != 0) return reject("Non-normal blend uses general preview path.");
    }
    if (visibleCount != 2) return reject("Multi-layer PSD uses general preview path.");
    for (size_t i = 0; i < text_layers_.size(); ++i) {
        const auto& other = text_layers_[i];
        if (other.new_text_utf8 || other.new_font_postscript || other.new_font_size || other.new_fill_rgb ||
            other.new_justification || other.rasterized || (i != index && other.translation != std::array<int32_t, 2>{0, 0}))
            return reject("Text translation must be saved separately from other visual edits.");
    }
    for (const auto& image : image_layers_) if (image.raster_replaced)
        return reject("Text translation cannot be combined with image changes.");
    std::optional<ImageRaster> background;
    // Layer records follow paint order, with the lower backdrop first.
    for (size_t i = 0; i < edit.layer_record_index; ++i) {
        const auto& layer = layers_[i];
        if (!(layer.flags & 2u) && layer.public_image_index) background = imageLayerRaster(*layer.public_image_index);
    }
    auto glyph = textLayerRaster(index);
    if (!background || !glyph || background->width != width_ || background->height != height_ ||
        background->rgba.size() != static_cast<size_t>(width_) * height_ * 4u ||
        !glyph->raster.width || !glyph->raster.height ||
        glyph->raster.rgba.size() != static_cast<size_t>(glyph->raster.width) * glyph->raster.height * 4u)
        return reject("Cannot decode original text or background pixels.");
    const size_t count = static_cast<size_t>(width_) * height_;
    RgbRaster base; base.width = width_; base.height = height_; base.rgb.resize(count * 3);
    for (size_t i = 0; i < count; ++i) {
        if (background->rgba[i*4+3] != 255) return reject("Text translation requires an opaque background.");
        std::copy_n(background->rgba.data()+i*4, 3, base.rgb.data()+i*3);
    }
    // A proxy and the exact compositor share the same native proof. A mismatch
    // means unmodelled PSD semantics: do not admit a gesture or visual save.
    const auto original = mergedCompositePreview(0, note);
    if (!original || compositeTranslatedGlyph(base, *glyph, 0, 0).rgb != original->rgb)
        return reject("Original layer composite mismatch; safe text translation unavailable.");
    note = "Original glyph channels and opaque background verified.";
    return TextTranslationProxy{std::move(base), std::move(*glyph)};
}

std::optional<TextTranslationProxy> Document::prepareTextTranslationProxy(
    std::size_t index, uint32_t maxEdge, std::string& note) const {
    auto source = verifiedTextTranslationSource(index, note);
    if (source) {
        maxEdge = std::clamp(maxEdge, 1u, 1024u);
        reduceTranslationPixels(source->background.rgb, source->background.width,
                                source->background.height, 3u, maxEdge);
        auto& raster = source->glyph.raster;
        reduceTranslationPixels(raster.rgba, raster.width, raster.height, 4u, maxEdge);
        return source;
    }
    if (!supportsTextTranslation(index)) return std::nullopt;
    maxEdge = std::clamp(maxEdge, 1u, 1024u);
    auto base = mergedCompositePreview(maxEdge, note);
    auto glyph = textLayerRaster(index);
    if (!base || !glyph || !glyph->raster.width || !glyph->raster.height ||
        glyph->raster.rgba.size() != static_cast<size_t>(glyph->raster.width) * glyph->raster.height * 4u)
        return std::nullopt;
    // Preserve the rendered interior appearance of the layer (gradient fills,
    // clipped gloss/texture layers and layer effects already baked into
    // Photoshop's merged composite) instead of flattening the move to the
    // raw glyph-channel fill colour.
    const auto& proxyInfo = text_layers_.at(index).info;
    if (proxyInfo.opacity == 255u && proxyInfo.blend_mode == "norm") {
        for (uint32_t gy = 0; gy < glyph->raster.height; ++gy) {
            for (uint32_t gx = 0; gx < glyph->raster.width; ++gx) {
                const size_t p = (static_cast<size_t>(gy) * glyph->raster.width + gx) * 4u;
                if (glyph->raster.rgba[p + 3u] < 240u) continue;
                const double docX = static_cast<double>(glyph->left) + gx + 0.5;
                const double docY = static_cast<double>(glyph->top) + gy + 0.5;
                const int bx = std::clamp(static_cast<int>(std::floor(docX * base->width / width_)), 0, static_cast<int>(base->width) - 1);
                const int by = std::clamp(static_cast<int>(std::floor(docY * base->height / height_)), 0, static_cast<int>(base->height) - 1);
                const size_t bp = (static_cast<size_t>(by) * base->width + bx) * 3u;
                glyph->raster.rgba[p + 0u] = base->rgb[bp + 0u];
                glyph->raster.rgba[p + 1u] = base->rgb[bp + 1u];
                glyph->raster.rgba[p + 2u] = base->rgb[bp + 2u];
            }
        }
    }
    const int dilate = text_layers_.at(index).info.has_layer_effects ? 3 : 1;
    inpaintGlyphRegionOnRgb(*base, width_, height_, glyph->left, glyph->top, glyph->right, glyph->bottom,
                            glyph->raster.rgba.data(), 4u, 3u, dilate);
    reduceTranslationPixels(glyph->raster.rgba, glyph->raster.width, glyph->raster.height, 4u, maxEdge);
    note = "Bounded text translation proxy from merged composite.";
    return TextTranslationProxy{std::move(*base), std::move(*glyph)};
}

std::optional<RgbRaster> Document::translatedTextComposite(
    std::size_t index, uint32_t maxEdge, std::string& note) const {
    auto source = verifiedTextTranslationSource(index, note);
    if (!source) return std::nullopt;
    const auto& edit = text_layers_[index];
    auto moved = compositeTranslatedGlyph(std::move(source->background), source->glyph,
                                          edit.translation[0], edit.translation[1]);
    reduceTranslationPixels(moved.rgb, moved.width, moved.height, 3u, maxEdge);
    note = "Text translation from original glyph pixels and verified background.";
    return moved;
}

void Document::setTextJustification(std::size_t index, int justification) {
    if (justification < 0 || justification > 6) fail("Text justification must be between 0 and 6.");
    text_layers_.at(index).new_justification = justification;
}

void Document::setTextBoxBounds(std::size_t index, double left, double top, double right, double bottom) {
    if (!std::isfinite(left) || !std::isfinite(top) || !std::isfinite(right) || !std::isfinite(bottom) ||
        !(right > left + 1.0 && bottom > top + 1.0)) {
        fail("Paragraph text box bounds must be finite and have positive width/height.");
    }
    auto& edit = text_layers_.at(index);
    if (!edit.info.paragraph_text) fail("Only paragraph text layers have editable /BoxBounds.");
    edit.new_text_box = std::array<double, 4>{left, top, right, bottom};
}

void Document::setTextTransform(std::size_t index, double scaleX, double scaleY,
                                double rotationDegrees, double anchorShiftX, double anchorShiftY) {
    if (!std::isfinite(scaleX) || !std::isfinite(scaleY) || !std::isfinite(rotationDegrees) ||
        !std::isfinite(anchorShiftX) || !std::isfinite(anchorShiftY)) {
        fail("Text transform parameters must be finite.");
    }
    auto& edit = text_layers_.at(index);
    const double clampedSx = std::clamp(scaleX, 0.05, 20.0);
    const double clampedSy = std::clamp(scaleY, 0.05, 20.0);
    const bool identity = std::fabs(clampedSx - 1.0) <= 1e-6 &&
                          std::fabs(clampedSy - 1.0) <= 1e-6 &&
                          std::fabs(rotationDegrees) <= 1e-6;
    edit.has_geometry_transform = !identity;
    edit.user_scale_x = clampedSx;
    edit.user_scale_y = clampedSy;
    edit.user_rotation_degrees = rotationDegrees;
    edit.anchor_shift_x = anchorShiftX;
    edit.anchor_shift_y = anchorShiftY;
}

std::optional<std::array<double, 6>> Document::textTransformMatrix(std::size_t index) const {
    if (index >= text_layers_.size()) return std::nullopt;
    const auto& layer = layers_.at(text_layers_[index].layer_record_index);
    if (!layer.text_block_index || layer.blocks.at(*layer.text_block_index).data.size() < 50)
        return std::nullopt;
    const auto& tysh = layer.blocks.at(*layer.text_block_index).data;
    if (be16(tysh, 0) != 1) return std::nullopt;
    return std::array<double, 6>{
        beDouble(tysh, 2), beDouble(tysh, 10),
        beDouble(tysh, 18), beDouble(tysh, 26),
        beDouble(tysh, 34), beDouble(tysh, 42)
    };
}

void Document::setLayerName(std::size_t index, const std::string& utf8) {
    std::u16string check;
    if (!decodeUtf8(utf8, check)) fail("Layer name is not valid UTF-8.");
    text_layers_.at(index).new_name_utf8 = utf8;
}

void Document::setLayerVisible(std::size_t recordIndex, bool visible) {
    if (recordIndex >= layers_.size()) fail("Layer record does not exist for visibility update.");
    auto& layer = layers_[recordIndex];
    if (layer.fixed_prefix.size() < 30u ||
        std::memcmp(layer.fixed_prefix.data() + layer.fixed_prefix.size() - 12u, "8BIM", 4u) != 0) {
        fail("PSD layer record is too short for visibility update.");
    }
    const bool current = (layer.flags & 0x02u) == 0;
    if (current == visible) return;
    if (visible) layer.flags = static_cast<uint8_t>(layer.flags & ~0x02u);
    else layer.flags = static_cast<uint8_t>(layer.flags | 0x02u);
    layer.fixed_prefix[layer.fixed_prefix.size() - 2u] = layer.flags;
    layer.visibility_changed = true;
    if (layer.public_text_index && *layer.public_text_index < text_layers_.size()) {
        text_layers_[*layer.public_text_index].info.visible = visible;
    }
    if (layer.public_image_index && *layer.public_image_index < image_layers_.size()) {
        image_layers_[*layer.public_image_index].info.visible = visible;
    }
}

void Document::setImageLayerName(std::size_t index, const std::string& utf8) {
    std::u16string check;
    if (!decodeUtf8(utf8, check)) fail("Layer name is not valid UTF-8.");
    image_layers_.at(index).new_name_utf8 = utf8;
}

void Document::setImageLayerBounds(
    std::size_t index, int32_t top, int32_t left, int32_t bottom, int32_t right) {
    auto& edit = image_layers_.at(index);
    if (!edit.info.replace_supported && !(edit.info.empty_layer && edit.info.import_supported)) {
        fail("Selected image layer cannot be safely resized: " + edit.info.unsupported_reason);
    }
    if (right <= left || bottom <= top) fail("Image layer bounds must have positive dimensions.");
    if (edit.info.empty_layer && !operationCapability(edit.layer_record_index, LayerOperation::ImportContent).canCommitEdit)
        fail("Empty layer does not support safe import.");
    const uint64_t width = static_cast<uint64_t>(static_cast<int64_t>(right) - left);
    const uint64_t height = static_cast<uint64_t>(static_cast<int64_t>(bottom) - top);
    if (width > 32768u || height > 32768u || width * height > 134217728ull) {
        fail("Image layer bounds exceed the PSD editor safety budget.");
    }
    auto& layer = layers_.at(edit.layer_record_index);
    if (layer.fixed_prefix.size() < 16u) fail("PSD layer record is too short for bounds update.");
    if (edit.info.top != top || edit.info.left != left || edit.info.bottom != bottom || edit.info.right != right)
        edit.bounds_replaced = true;
    patch32(layer.fixed_prefix, 0, static_cast<uint32_t>(top));
    patch32(layer.fixed_prefix, 4, static_cast<uint32_t>(left));
    patch32(layer.fixed_prefix, 8, static_cast<uint32_t>(bottom));
    patch32(layer.fixed_prefix, 12, static_cast<uint32_t>(right));
    edit.info.top = top;
    edit.info.left = left;
    edit.info.bottom = bottom;
    edit.info.right = right;
}

void Document::setLayerPixelMaskBounds(
    std::size_t recordIndex, int32_t docTop, int32_t docLeft, int32_t docBottom, int32_t docRight) {
    if (recordIndex >= layers_.size()) fail("Layer record does not exist for mask update.");
    if (docRight <= docLeft || docBottom <= docTop) fail("Pixel mask bounds must have positive dimensions.");
    const uint64_t newW64 = static_cast<uint64_t>(static_cast<int64_t>(docRight) - docLeft);
    const uint64_t newH64 = static_cast<uint64_t>(static_cast<int64_t>(docBottom) - docTop);
    if (newW64 > 32768u || newH64 > 32768u || newW64 * newH64 > 134217728ull) {
        fail("Pixel mask bounds exceed the PSD editor safety budget.");
    }
    auto& layer = layers_[recordIndex];
    if (layer.fixed_prefix.size() < 18u) fail("PSD layer record is too short for mask update.");
    auto& extra = layer.extra_prefix;
    if (extra.size() < 22u) fail("PSD layer record has no writable pixel mask metadata.");
    const uint32_t maskLen = be32(extra, 0);
    if (maskLen < 18u || !rangeWithin(extra.size(), 4u, maskLen)) {
        fail("PSD layer mask metadata length is invalid.");
    }
    const std::size_t maskEnd = std::size_t{4u} + maskLen;
    const int32_t layerTop = bei32(layer.fixed_prefix, 0);
    const int32_t layerLeft = bei32(layer.fixed_prefix, 4);

    struct MaskSlot {
        int16_t channelId = 0;
        std::size_t rectOffset = 0;
        std::size_t flagsOffset = 0;
    };
    std::vector<MaskSlot> slots;
    slots.push_back(MaskSlot{-2, 4u, 21u});
    std::size_t paramCursor = 22u;
    const uint8_t userFlags = extra[21u];
    if ((userFlags & 0x10u) && paramCursor < maskEnd) {
        const uint8_t pFlags = extra[paramCursor++];
        if (pFlags & 1u) { if (paramCursor < maskEnd) ++paramCursor; }
        if (pFlags & 2u) { if (rangeWithin(maskEnd, paramCursor, 8u)) paramCursor += 8u; }
        if (pFlags & 4u) { if (paramCursor < maskEnd) ++paramCursor; }
        if (pFlags & 8u) { if (rangeWithin(maskEnd, paramCursor, 8u)) paramCursor += 8u; }
    }
    if (maskLen > 20u && rangeWithin(maskEnd, paramCursor, 18u)) {
        slots.push_back(MaskSlot{-3, paramCursor + 2u, paramCursor});
    }

    auto patchChannelLengthTable = [&]() {
        const int lenBytes = version_ == 2 ? 8 : 4;
        std::size_t q = 18u;
        const uint16_t recordedChannelCount = be16(layer.fixed_prefix, 16u);
        if (recordedChannelCount != layer.channel_lengths.size()) {
            fail("Layer channel count does not match its serialized record during mask update.");
        }
        for (std::size_t ci = 0; ci < layer.channel_lengths.size(); ++ci) {
            if (q + 2u + static_cast<std::size_t>(lenBytes) > layer.fixed_prefix.size()) {
                fail("Layer channel record is truncated during mask update.");
            }
            q += 2u;
            if (lenBytes == 8) {
                patch64(layer.fixed_prefix, q, layer.channel_lengths[ci]);
            } else {
                if (layer.channel_lengths[ci] > 0xffffffffull) fail("PSD mask channel exceeds uint32 length.");
                patch32(layer.fixed_prefix, q, static_cast<uint32_t>(layer.channel_lengths[ci]));
            }
            q += static_cast<std::size_t>(lenBytes);
        }
    };

    bool updated = false;
    for (const auto& slot : slots) {
        std::optional<std::size_t> channelIndex;
        for (std::size_t ci = 0; ci < layer.channel_ids.size(); ++ci) {
            if (layer.channel_ids[ci] == slot.channelId) {
                channelIndex = ci;
                break;
            }
        }
        if (!channelIndex) continue;
        const bool relative = (extra[slot.flagsOffset] & 1u) != 0;
        const int64_t ox = relative ? layerLeft : 0;
        const int64_t oy = relative ? layerTop : 0;
        const int64_t tTop = static_cast<int64_t>(docTop) - oy;
        const int64_t tLeft = static_cast<int64_t>(docLeft) - ox;
        const int64_t tBottom = static_cast<int64_t>(docBottom) - oy;
        const int64_t tRight = static_cast<int64_t>(docRight) - ox;
        if (tTop < INT32_MIN || tTop > INT32_MAX || tLeft < INT32_MIN || tLeft > INT32_MAX ||
            tBottom < INT32_MIN || tBottom > INT32_MAX || tRight < INT32_MIN || tRight > INT32_MAX) {
            fail("Updated pixel mask coordinates exceed 32-bit range.");
        }
        const int32_t oldTop = bei32(extra, slot.rectOffset);
        const int32_t oldLeft = bei32(extra, slot.rectOffset + 4u);
        const int32_t oldBottom = bei32(extra, slot.rectOffset + 8u);
        const int32_t oldRight = bei32(extra, slot.rectOffset + 12u);
        if (oldTop == tTop && oldLeft == tLeft && oldBottom == tBottom && oldRight == tRight) continue;
        if (oldRight <= oldLeft || oldBottom <= oldTop) {
            fail("Existing pixel mask rectangle is empty and cannot be resampled.");
        }
        const uint64_t oldW64 = static_cast<uint64_t>(static_cast<int64_t>(oldRight) - oldLeft);
        const uint64_t oldH64 = static_cast<uint64_t>(static_cast<int64_t>(oldBottom) - oldTop);
        if (oldW64 > 32768u || oldH64 > 32768u || oldW64 * oldH64 > 134217728ull) {
            fail("Existing pixel mask dimensions exceed the PSD editor safety budget.");
        }
        const std::size_t oldW = static_cast<std::size_t>(oldW64);
        const std::size_t oldH = static_cast<std::size_t>(oldH64);
        const std::size_t newW = static_cast<std::size_t>(newW64);
        const std::size_t newH = static_cast<std::size_t>(newH64);
        if (newW != oldW || newH != oldH) {
            const auto& rawChan = layer.channel_data[*channelIndex];
            const std::vector<uint8_t> oldAlpha = depth_ == 16
                ? decode16BitChannelTo8(rawChan, oldW, oldH, version_ == 2)
                : decode8BitChannel(rawChan, oldW, oldH, version_ == 2);
            if (oldAlpha.size() != oldW * oldH) {
                fail("Failed to decode existing pixel mask channel for resampling.");
            }
            std::vector<uint8_t> newAlpha(newW * newH);
            for (std::size_t y = 0; y < newH; ++y) {
                const double sy = oldH == 1 ? 0.0 : ((static_cast<double>(y) + 0.5) * oldH / newH - 0.5);
                const double cy = std::clamp(sy, 0.0, static_cast<double>(oldH - 1));
                const std::size_t y0 = static_cast<std::size_t>(std::floor(cy));
                const std::size_t y1 = std::min(oldH - 1, y0 + 1);
                const double fy = cy - static_cast<double>(y0);
                for (std::size_t x = 0; x < newW; ++x) {
                    const double sx = oldW == 1 ? 0.0 : ((static_cast<double>(x) + 0.5) * oldW / newW - 0.5);
                    const double cx = std::clamp(sx, 0.0, static_cast<double>(oldW - 1));
                    const std::size_t x0 = static_cast<std::size_t>(std::floor(cx));
                    const std::size_t x1 = std::min(oldW - 1, x0 + 1);
                    const double fx = cx - static_cast<double>(x0);
                    const double v00 = oldAlpha[y0 * oldW + x0];
                    const double v10 = oldAlpha[y0 * oldW + x1];
                    const double v01 = oldAlpha[y1 * oldW + x0];
                    const double v11 = oldAlpha[y1 * oldW + x1];
                    const double topVal = v00 + (v10 - v00) * fx;
                    const double botVal = v01 + (v11 - v01) * fx;
                    const double blended = topVal + (botVal - topVal) * fy;
                    newAlpha[y * newW + x] = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(blended)), 0, 255));
                }
            }
            layer.channel_data[*channelIndex] = depth_ == 16
                ? encodeRleChannel16From8(newAlpha, newW, newH, version_ == 2)
                : encodeRleChannel(newAlpha, newW, newH, version_ == 2);
            layer.channel_lengths[*channelIndex] = layer.channel_data[*channelIndex].size();
            patchChannelLengthTable();
        }
        patch32(extra, slot.rectOffset, static_cast<uint32_t>(static_cast<int32_t>(tTop)));
        patch32(extra, slot.rectOffset + 4u, static_cast<uint32_t>(static_cast<int32_t>(tLeft)));
        patch32(extra, slot.rectOffset + 8u, static_cast<uint32_t>(static_cast<int32_t>(tBottom)));
        patch32(extra, slot.rectOffset + 12u, static_cast<uint32_t>(static_cast<int32_t>(tRight)));
        updated = true;
    }
    if (updated && layer.public_image_index && *layer.public_image_index < image_layers_.size()) {
        image_layers_[*layer.public_image_index].mask_bounds_replaced = true;
    }
}

void Document::setImageRaster(std::size_t index, const ImageRaster& raster) {
    auto& edit = image_layers_.at(index);
    if (!edit.info.replace_supported && !(edit.info.empty_layer && edit.info.import_supported)) {
        fail("Selected image layer cannot be safely replaced: " + edit.info.unsupported_reason);
    }
    const uint32_t expectedW = static_cast<uint32_t>(static_cast<int64_t>(edit.info.right) - edit.info.left);
    const uint32_t expectedH = static_cast<uint32_t>(static_cast<int64_t>(edit.info.bottom) - edit.info.top);
    if (raster.width != expectedW || raster.height != expectedH) {
        fail("Prepared replacement raster must exactly match the original layer bounds.");
    }
    const uint64_t pixels = static_cast<uint64_t>(raster.width) * raster.height;
    if (pixels > static_cast<uint64_t>(std::numeric_limits<std::size_t>::max() / 4u) ||
        raster.rgba.size() != static_cast<std::size_t>(pixels) * 4u) {
        fail("Replacement RGBA buffer size does not match its dimensions.");
    }

    auto& layer = layers_.at(edit.layer_record_index);
    if (layer.channel_ids.size() != layer.channel_data.size() ||
        layer.channel_ids.size() != layer.channel_lengths.size()) {
        fail("PSD image layer channel table is inconsistent.");
    }

    auto rebuildChannelTableWithAlpha = [&]() {
        const std::size_t lengthBytes = version_ == 2 ? 8u : 4u;
        const std::size_t tail = 18u + layer.channel_ids.size() * (2u + lengthBytes);
        if (tail > layer.fixed_prefix.size()) fail("Layer channel record is truncated.");
        std::vector<int16_t> ids{0, 1, 2, -1};
        std::vector<uint64_t> lengths(4, 0);
        std::vector<std::vector<uint8_t>> data(4);
        for (std::size_t ci = 0; ci < layer.channel_ids.size(); ++ci) {
            const int16_t id = layer.channel_ids[ci];
            if (id >= 0 && id <= 2) {
                lengths[static_cast<std::size_t>(id)] = layer.channel_lengths[ci];
                data[static_cast<std::size_t>(id)] = std::move(layer.channel_data[ci]);
                continue;
            }
            if (id == -1) {
                lengths[3] = layer.channel_lengths[ci];
                data[3] = std::move(layer.channel_data[ci]);
                continue;
            }
            ids.push_back(id);
            lengths.push_back(layer.channel_lengths[ci]);
            data.push_back(std::move(layer.channel_data[ci]));
        }
        if (ids.size() > UINT16_MAX) fail("Too many layer channels.");
        std::vector<uint8_t> prefix(layer.fixed_prefix.begin(), layer.fixed_prefix.begin() + 16);
        append16(prefix, static_cast<uint16_t>(ids.size()));
        for (std::size_t ci = 0; ci < ids.size(); ++ci) {
            append16(prefix, static_cast<uint16_t>(ids[ci]));
            if (version_ == 2) append64(prefix, lengths[ci]);
            else {
                if (lengths[ci] > UINT32_MAX) fail("PSD channel exceeds uint32 length.");
                append32(prefix, static_cast<uint32_t>(lengths[ci]));
            }
        }
        prefix.insert(prefix.end(), layer.fixed_prefix.begin() + static_cast<std::ptrdiff_t>(tail), layer.fixed_prefix.end());
        layer.fixed_prefix = std::move(prefix);
        layer.channel_ids = std::move(ids);
        layer.channel_lengths = std::move(lengths);
        layer.channel_data = std::move(data);
    };

    if (edit.info.empty_layer) {
        if (!edit.bounds_replaced || !edit.info.import_supported)
            fail("Empty layer import requires valid new bounds.");
        rebuildChannelTableWithAlpha();
    }

    bool hasR = false, hasG = false, hasB = false, hasAlpha = false;
    for (int16_t id : layer.channel_ids) {
        if (id == 0) hasR = true;
        else if (id == 1) hasG = true;
        else if (id == 2) hasB = true;
        else if (id == -1) hasAlpha = true;
    }
    if (!(hasR && hasG && hasB)) fail("Image layer does not contain RGB pixel channels.");

    bool replacementHasTransparency = false;
    for (std::size_t px = 0; px < static_cast<std::size_t>(pixels); ++px) {
        if (raster.rgba[px * 4u + 3u] != 255) { replacementHasTransparency = true; break; }
    }
    if (replacementHasTransparency && !hasAlpha) {
        if (edit.info.protection_flags & 1u) {
            fail("Replacement image contains transparency but the target layer has transparency locked (e.g. Background layer).");
        }
        rebuildChannelTableWithAlpha();
        hasAlpha = true;
        edit.info.has_alpha = true;
    }

    std::vector<uint8_t> plane(static_cast<std::size_t>(pixels));
    for (std::size_t ci = 0; ci < layer.channel_ids.size(); ++ci) {
        const int16_t id = layer.channel_ids[ci];
        int component = -1;
        if (id == 0) component = 0;
        else if (id == 1) component = 1;
        else if (id == 2) component = 2;
        else if (id == -1) component = 3;
        else continue; // preserve masks/auxiliary channels byte-for-byte

        for (std::size_t px = 0; px < static_cast<std::size_t>(pixels); ++px) {
            plane[px] = raster.rgba[px * 4u + static_cast<std::size_t>(component)];
        }
        layer.channel_data[ci] = depth_ == 16
            ? encodeRleChannel16From8(plane, raster.width, raster.height, version_ == 2)
            : encodeRleChannel(plane, raster.width, raster.height, version_ == 2);
        layer.channel_lengths[ci] = layer.channel_data[ci].size();
    }

    // CRITICAL: the channel byte lengths are stored twice in a PSD:
    //  1) in our parsed channel_lengths model, and
    //  2) inside the serialized Layer Record itself.
    // v21 updated only (1). If PackBits produced a different byte count, Photoshop
    // used the stale lengths from (2), lost channel boundaries, and reported
    // "problem reading layer data" before falling back to the composite.
    const int lenBytes = version_ == 2 ? 8 : 4;
    std::size_t q = 18; // rect[16] + channelCount[2]
    if (layer.fixed_prefix.size() < q) fail("Image layer record is truncated while updating channel lengths.");
    const uint16_t recordedChannelCount = be16(layer.fixed_prefix, 16);
    if (recordedChannelCount != layer.channel_lengths.size()) {
        fail("Image layer channel count does not match its serialized layer record.");
    }
    for (std::size_t ci = 0; ci < layer.channel_lengths.size(); ++ci) {
        if (q + 2 + static_cast<std::size_t>(lenBytes) > layer.fixed_prefix.size()) {
            fail("Image layer channel record is truncated while updating lengths.");
        }
        q += 2; // channel id
        if (lenBytes == 8) {
            patch64(layer.fixed_prefix, q, layer.channel_lengths[ci]);
        } else {
            if (layer.channel_lengths[ci] > 0xffffffffull) fail("PSD channel exceeds uint32 length.");
            patch32(layer.fixed_prefix, q, static_cast<uint32_t>(layer.channel_lengths[ci]));
        }
        q += static_cast<std::size_t>(lenBytes);
    }

    edit.raster_replaced = true;
    if (edit.info.empty_layer) {
        edit.info.empty_layer = false;
        edit.info.has_alpha = true;
        edit.info.replace_supported = true;
    }
}


TextRenderSpec Document::renderSpec(std::size_t index) const {
    const auto& edit = text_layers_.at(index);
    const auto& layer = layers_.at(edit.layer_record_index);
    if (!layer.text_block_index || *layer.text_block_index >= layer.blocks.size()) {
        fail("Selected layer has no TySh data.");
    }
    TextRenderSpec spec = extractRenderSpecFromTySh(layer.blocks[*layer.text_block_index].data);

    // The layer record plus its saved alpha channel is the most reliable
    // visual reference for how large Photoshop actually rasterized this text.
    // TySh FontSize lives in Photoshop's text coordinate system and can differ
    // substantially from DirectWrite DIPs depending on document/text transform.
    if ((depth_ == 8 || depth_ == 16) && color_mode_ == 3 && layer.fixed_prefix.size() >= 16 &&
        layer.channel_ids.size() == layer.channel_data.size()) {
        const int32_t top = static_cast<int32_t>(be32(layer.fixed_prefix, 0));
        const int32_t left = static_cast<int32_t>(be32(layer.fixed_prefix, 4));
        const int32_t bottom = static_cast<int32_t>(be32(layer.fixed_prefix, 8));
        const int32_t right = static_cast<int32_t>(be32(layer.fixed_prefix, 12));
        if (right > left && bottom > top) {
            const std::size_t width = static_cast<std::size_t>(static_cast<int64_t>(right) - left);
            const std::size_t height = static_cast<std::size_t>(static_cast<int64_t>(bottom) - top);
            for (std::size_t ci = 0; ci < layer.channel_ids.size(); ++ci) {
                if (layer.channel_ids[ci] != -1) continue;
                auto alpha = depth_ == 16
                    ? decode16BitChannelTo8(layer.channel_data[ci], width, height, version_ == 2)
                    : decode8BitChannel(layer.channel_data[ci], width, height, version_ == 2);
                if (alpha.size() != width * height) break;
                std::size_t x0 = width, y0 = height, x1 = 0, y1 = 0;
                bool any = false;
                for (std::size_t y = 0; y < height; ++y) {
                    for (std::size_t x = 0; x < width; ++x) {
                        if (alpha[y * width + x] == 0) continue;
                        any = true;
                        x0 = std::min(x0, x); y0 = std::min(y0, y);
                        x1 = std::max(x1, x + 1); y1 = std::max(y1, y + 1);
                    }
                }
                if (any && x1 > x0 && y1 > y0) {
                    spec.has_reference_raster_ink = true;
                    spec.reference_ink_left = static_cast<double>(left) + static_cast<double>(x0);
                    spec.reference_ink_top = static_cast<double>(top) + static_cast<double>(y0);
                    spec.reference_ink_right = static_cast<double>(left) + static_cast<double>(x1);
                    spec.reference_ink_bottom = static_cast<double>(top) + static_cast<double>(y1);
                }
                break;
            }
        }
    }

    if (edit.new_text_utf8) spec.text_utf8 = *edit.new_text_utf8;
    if (edit.new_font_postscript) spec.font_postscript_name = *edit.new_font_postscript;
    if (edit.new_font_size) spec.font_size = *edit.new_font_size;
    if (edit.new_fill_rgb) { spec.fill_r = (*edit.new_fill_rgb)[0]; spec.fill_g = (*edit.new_fill_rgb)[1]; spec.fill_b = (*edit.new_fill_rgb)[2]; }
    if (edit.new_justification) spec.justification = *edit.new_justification;
    if (edit.new_text_box) {
        spec.has_text_box = true;
        spec.text_box_left = (*edit.new_text_box)[0];
        spec.text_box_top = (*edit.new_text_box)[1];
        spec.text_box_right = (*edit.new_text_box)[2];
        spec.text_box_bottom = (*edit.new_text_box)[3];
    }
    if (edit.has_geometry_transform) {
        spec.has_geometry_transform = true;
        spec.user_scale_x = edit.user_scale_x;
        spec.user_scale_y = edit.user_scale_y;
        spec.user_rotation_degrees = edit.user_rotation_degrees;
    }
    return spec;
}

void Document::setRasterizedText(std::size_t index, RasterizedText raster) {
    if ((depth_ != 8 && depth_ != 16) || color_mode_ != 3) {
        fail("Automatic text raster refresh currently supports only 8-bit/16-bit RGB PSD/PSB.");
    }
    if (raster.right <= raster.left || raster.bottom <= raster.top) {
        fail("Rasterized text has invalid bounds.");
    }
    const uint64_t width = static_cast<uint64_t>(raster.right - raster.left);
    const uint64_t height = static_cast<uint64_t>(raster.bottom - raster.top);
    if (width > static_cast<uint64_t>(std::numeric_limits<std::size_t>::max()) ||
        height > static_cast<uint64_t>(std::numeric_limits<std::size_t>::max()) ||
        width * height != raster.alpha.size()) {
        fail("Rasterized text alpha size does not match its bounds.");
    }

    auto& edit = text_layers_.at(index);
    auto& layer = layers_.at(edit.layer_record_index);
    if (layer.channel_ids.size() != layer.channel_data.size() ||
        layer.channel_ids.size() != layer.channel_lengths.size()) {
        fail("PSD text layer channel table is inconsistent.");
    }
    bool hasAlpha = false, hasR = false, hasG = false, hasB = false;
    for (int16_t id : layer.channel_ids) {
        if (id == -1) hasAlpha = true;
        else if (id == 0) hasR = true;
        else if (id == 1) hasG = true;
        else if (id == 2) hasB = true;
        // Pixel/user-mask and other auxiliary channels have independent mask
        // rectangles/semantics. v21 preserves them byte-for-byte instead of
        // rejecting otherwise editable text layers.
    }
    if (!(hasAlpha && hasR && hasG && hasB)) {
        fail("Text layer does not contain the expected Alpha/R/G/B channels.");
    }

    if (!edit.original_raster) {
        if (layer.fixed_prefix.size() < 16) fail("Text layer record is truncated.");
        TextRasterSnapshot snap;
        snap.top = bei32(layer.fixed_prefix, 0);
        snap.left = bei32(layer.fixed_prefix, 4);
        snap.bottom = bei32(layer.fixed_prefix, 8);
        snap.right = bei32(layer.fixed_prefix, 12);
        if (snap.right <= snap.left || snap.bottom <= snap.top) {
            fail("Original text layer has invalid raster bounds.");
        }
        const std::size_t sw = static_cast<std::size_t>(snap.right - snap.left);
        const std::size_t sh = static_cast<std::size_t>(snap.bottom - snap.top);

        for (std::size_t ci = 0; ci < layer.channel_ids.size(); ++ci) {
            const int16_t id = layer.channel_ids[ci];
            if (id != -1 && id != 0 && id != 1 && id != 2) continue;
            auto decoded = depth_ == 16
                ? decode16BitChannelTo8(layer.channel_data[ci], sw, sh, version_ == 2)
                : decode8BitChannel(layer.channel_data[ci], sw, sh, version_ == 2);
            if (decoded.size() != sw * sh) {
                fail("Unable to decode original text layer raster for thumbnail refresh.");
            }
            switch (id) {
                case -1: snap.alpha = std::move(decoded); break;
                case 0: snap.red = std::move(decoded); break;
                case 1: snap.green = std::move(decoded); break;
                case 2: snap.blue = std::move(decoded); break;
            }
        }
        edit.original_raster = std::move(snap);
    }

    edit.rasterized = std::move(raster);
}

std::optional<RgbRaster> Document::mergedCompositePreview(
    uint32_t maxEdge,
    std::string& note) const {
    if ((depth_ != 8 && depth_ != 16) || color_mode_ != 3 || width_ == 0 || height_ == 0 || channels_ < 3) {
        note = "preview supports only 8/16-bit RGB merged composite data";
        return std::nullopt;
    }
    if (file_suffix_after_layer_mask_.size() < 2) {
        note = "missing merged composite image";
        return std::nullopt;
    }

    const uint16_t compression = be16(file_suffix_after_layer_mask_, 0);
    if (compression != 0 && compression != 1) {
        note = "merged composite uses ZIP compression; preview unavailable";
        return std::nullopt;
    }

    double scale = 1.0;
    if (maxEdge > 0) {
        scale = std::min(1.0,
            static_cast<double>(maxEdge) /
            static_cast<double>(std::max(width_, height_)));
    }

    RgbRaster out;
    out.width = std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(width_ * scale)));
    out.height = std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(height_ * scale)));
    out.rgb.resize(static_cast<std::size_t>(out.width) * out.height * 3u);

    const std::size_t planePixels =
        static_cast<std::size_t>(width_) * static_cast<std::size_t>(height_);
    const std::size_t sampleBytes = depth_ == 16 ? 2u : 1u;
    const std::size_t planeBytes = planePixels * sampleBytes;
    const bool boundedPreview = maxEdge > 0 && scale < 0.999999;

    // For a bounded editor preview, never hydrate full RGB planes only to throw
    // most of those pixels away afterwards. Raw composite data can be sampled
    // directly from its channel planes; RLE can decode only the source rows that
    // contribute to the target preview. This changes initial-preview memory from
    // O(document pixels * 3) to O(preview pixels + one source row).
    if (boundedPreview && compression == 0) {
        const std::size_t dataStart = 2;
        const uint64_t allBytes =
            static_cast<uint64_t>(channels_) * static_cast<uint64_t>(planeBytes);
        if (!rangeWithin(file_suffix_after_layer_mask_.size(), dataStart, allBytes)) {
            note = "truncated raw merged composite";
            return std::nullopt;
        }
        for (uint32_t ty = 0; ty < out.height; ++ty) {
            const uint32_t sy = std::min<uint32_t>(height_ - 1,
                static_cast<uint32_t>((static_cast<uint64_t>(ty) * height_) / out.height));
            for (uint32_t tx = 0; tx < out.width; ++tx) {
                const uint32_t sx = std::min<uint32_t>(width_ - 1,
                    static_cast<uint32_t>((static_cast<uint64_t>(tx) * width_) / out.width));
                const std::size_t sample =
                    (static_cast<std::size_t>(sy) * width_ + sx) * sampleBytes;
                const std::size_t dp = (static_cast<std::size_t>(ty) * out.width + tx) * 3u;
                for (std::size_t c = 0; c < 3; ++c) {
                    out.rgb[dp + c] = file_suffix_after_layer_mask_[
                        dataStart + c * planeBytes + sample];
                }
            }
        }
        note = "merged composite decoded with bounded direct sampling";
        return out;
    }

    if (boundedPreview && compression == 1) {
        const std::size_t rowCount =
            static_cast<std::size_t>(channels_) * static_cast<std::size_t>(height_);
        const std::size_t lenBytes = version_ == 2 ? 4u : 2u;
        std::size_t p = 2;
        if (rowCount > (file_suffix_after_layer_mask_.size() - p) / lenBytes) {
            note = "truncated merged-composite RLE table";
            return std::nullopt;
        }
        std::vector<uint32_t> rowLengths(rowCount);
        for (std::size_t i = 0; i < rowCount; ++i) {
            rowLengths[i] = version_ == 2
                ? be32(file_suffix_after_layer_mask_, p + i * 4u)
                : be16(file_suffix_after_layer_mask_, p + i * 2u);
        }
        p += rowCount * lenBytes;

        std::vector<std::size_t> rowOffsets(rowCount);
        std::size_t cursor = p;
        for (std::size_t i = 0; i < rowCount; ++i) {
            rowOffsets[i] = cursor;
            if (!rangeWithin(file_suffix_after_layer_mask_.size(), cursor, rowLengths[i])) {
                note = "truncated merged-composite RLE row";
                return std::nullopt;
            }
            cursor += static_cast<std::size_t>(rowLengths[i]);
        }

        const std::size_t rowBytes = static_cast<std::size_t>(width_) * sampleBytes;
        std::vector<uint8_t> decodedRow;
        decodedRow.reserve(rowBytes);
        auto decodeRow = [&](std::size_t rowIndex) -> bool {
            decodedRow.clear();
            if (rowIndex >= rowLengths.size()) return false;
            std::size_t rp = rowOffsets[rowIndex];
            const std::size_t end = rp + static_cast<std::size_t>(rowLengths[rowIndex]);
            while (rp < end && decodedRow.size() < rowBytes) {
                const int8_t n = static_cast<int8_t>(file_suffix_after_layer_mask_[rp++]);
                if (n >= 0) {
                    const std::size_t count = static_cast<std::size_t>(n) + 1u;
                    if (!rangeWithin(end, rp, count) || decodedRow.size() + count > rowBytes) return false;
                    decodedRow.insert(decodedRow.end(),
                        file_suffix_after_layer_mask_.begin() + static_cast<std::ptrdiff_t>(rp),
                        file_suffix_after_layer_mask_.begin() + static_cast<std::ptrdiff_t>(rp + count));
                    rp += count;
                } else if (n >= -127) {
                    const std::size_t count = static_cast<std::size_t>(1 - n);
                    if (rp >= end || decodedRow.size() + count > rowBytes) return false;
                    decodedRow.insert(decodedRow.end(), count, file_suffix_after_layer_mask_[rp++]);
                }
            }
            return decodedRow.size() == rowBytes;
        };

        for (std::size_t c = 0; c < 3; ++c) {
            uint32_t cachedSy = std::numeric_limits<uint32_t>::max();
            for (uint32_t ty = 0; ty < out.height; ++ty) {
                const uint32_t sy = std::min<uint32_t>(height_ - 1,
                    static_cast<uint32_t>((static_cast<uint64_t>(ty) * height_) / out.height));
                if (sy != cachedSy) {
                    const std::size_t rowIndex = c * static_cast<std::size_t>(height_) + sy;
                    if (!decodeRow(rowIndex)) {
                        note = "cannot decode merged-composite RLE row";
                        return std::nullopt;
                    }
                    cachedSy = sy;
                }
                for (uint32_t tx = 0; tx < out.width; ++tx) {
                    const uint32_t sx = std::min<uint32_t>(width_ - 1,
                        static_cast<uint32_t>((static_cast<uint64_t>(tx) * width_) / out.width));
                    const std::size_t dp = (static_cast<std::size_t>(ty) * out.width + tx) * 3u;
                    out.rgb[dp + c] = decodedRow[static_cast<std::size_t>(sx) * sampleBytes];
                }
            }
        }
        note = "merged composite decoded with bounded RLE row sampling";
        return out;
    }

    // Full-resolution truth is still required for exact settled editing. Keep the
    // original complete-plane path for maxEdge == 0 or already-small documents.
    std::array<std::vector<uint8_t>, 3> planes;
    std::size_t p = 2;

    if (compression == 0) {
        const uint64_t allBytes =
            static_cast<uint64_t>(channels_) * static_cast<uint64_t>(planeBytes);
        if (allBytes > file_suffix_after_layer_mask_.size() - p) {
            note = "truncated raw merged composite";
            return std::nullopt;
        }
        for (uint16_t c = 0; c < channels_; ++c) {
            if (c < 3) planes[c] = slice(file_suffix_after_layer_mask_, p, p + planeBytes);
            p += planeBytes;
        }
    } else {
        const std::size_t rowCount =
            static_cast<std::size_t>(channels_) * static_cast<std::size_t>(height_);
        const std::size_t lenBytes = version_ == 2 ? 4u : 2u;
        if (rowCount > (file_suffix_after_layer_mask_.size() - p) / lenBytes) {
            note = "truncated merged-composite RLE table";
            return std::nullopt;
        }
        std::vector<uint32_t> rowLengths(rowCount);
        for (std::size_t i = 0; i < rowCount; ++i) {
            rowLengths[i] = version_ == 2
                ? be32(file_suffix_after_layer_mask_, p + i * 4u)
                : be16(file_suffix_after_layer_mask_, p + i * 2u);
        }
        p += rowCount * lenBytes;

        auto decodePackBitsRow = [&](std::size_t byteCount, std::vector<uint8_t>& dst) -> bool {
            if (!rangeWithin(file_suffix_after_layer_mask_.size(), p, byteCount)) return false;
            const std::size_t dstStart = dst.size();
            const std::size_t target = dstStart + static_cast<std::size_t>(width_) * sampleBytes;
            const std::size_t end = p + byteCount;
            while (p < end && dst.size() < target) {
                const int8_t n = static_cast<int8_t>(file_suffix_after_layer_mask_[p++]);
                if (n >= 0) {
                    const std::size_t count = static_cast<std::size_t>(n) + 1u;
                    if (!rangeWithin(end, p, count) || count > target - std::min(target, dst.size())) return false;
                    dst.insert(dst.end(),
                               file_suffix_after_layer_mask_.begin() + static_cast<std::ptrdiff_t>(p),
                               file_suffix_after_layer_mask_.begin() + static_cast<std::ptrdiff_t>(p + count));
                    p += count;
                } else if (n >= -127) {
                    const std::size_t count = static_cast<std::size_t>(1 - n);
                    if (p >= end || dst.size() + count > target) return false;
                    dst.insert(dst.end(), count, file_suffix_after_layer_mask_[p++]);
                }
            }
            p = end;
            return dst.size() == target;
        };

        for (uint16_t c = 0; c < channels_; ++c) {
            if (c < 3) planes[c].reserve(planeBytes);
            for (uint32_t y = 0; y < height_; ++y) {
                const std::size_t ri = static_cast<std::size_t>(c) * height_ + y;
                if (c < 3) {
                    if (!decodePackBitsRow(rowLengths[ri], planes[c])) {
                        note = "cannot decode merged-composite RLE row";
                        return std::nullopt;
                    }
                } else {
                    if (p + rowLengths[ri] > file_suffix_after_layer_mask_.size()) {
                        note = "truncated merged-composite extra channel";
                        return std::nullopt;
                    }
                    p += rowLengths[ri];
                }
            }
        }
    }

    for (int c = 0; c < 3; ++c) {
        if (planes[c].size() != planeBytes) {
            note = "merged composite did not yield RGB planes";
            return std::nullopt;
        }
    }

    for (uint32_t ty = 0; ty < out.height; ++ty) {
        const uint32_t sy = std::min<uint32_t>(height_ - 1,
            static_cast<uint32_t>((static_cast<uint64_t>(ty) * height_) / out.height));
        for (uint32_t tx = 0; tx < out.width; ++tx) {
            const uint32_t sx = std::min<uint32_t>(width_ - 1,
                static_cast<uint32_t>((static_cast<uint64_t>(tx) * width_) / out.width));
            const std::size_t sp = static_cast<std::size_t>(sy) * width_ + sx;
            const std::size_t dp = (static_cast<std::size_t>(ty) * out.width + tx) * 3u;
            const std::size_t sample = sp * sampleBytes;
            out.rgb[dp + 0] = planes[0][sample];
            out.rgb[dp + 1] = planes[1][sample];
            out.rgb[dp + 2] = planes[2][sample];
        }
    }
    note = "merged composite decoded";
    return out;
}

namespace {

using qiewer::psdedit::ViewportBlend;
using qiewer::psdedit::ViewportLayer;

struct CompositePixel {
    std::array<float, 3> rgb{};
    float alpha = 0;
};

enum class CompositeOperation { Over, Clip, Adjust };

float evaluateBlend(float base, float source, ViewportBlend blend) {
    switch (blend) {
    case ViewportBlend::Multiply: return base * source;
    case ViewportBlend::Screen: return base + source - base * source;
    case ViewportBlend::Overlay:
        return base < 0.5f ? 2 * base * source : 1 - 2 * (1 - base) * (1 - source);
    default: return source;
    }
}

float toTextGamma(float srgb) {
    const float linear = srgb < 0.04045f ? srgb / 12.92f : std::pow((srgb + 0.055f) / 1.055f, 2.4f);
    return std::pow(linear, 1.0f / 1.45f);
}

float fromTextGamma(float value) {
    const float linear = std::pow(std::clamp(value, 0.0f, 1.0f), 1.45f);
    return linear < 0.0031308f ? linear * 12.92f : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
}

CompositePixel blendPixel(CompositePixel dst, CompositePixel src, ViewportBlend mode,
    float amount, CompositeOperation operation = CompositeOperation::Over, bool textGamma = false) {
    const float effective = src.alpha * amount;
    const bool over = operation == CompositeOperation::Over;
    if (operation == CompositeOperation::Adjust ? amount == 0 : effective == 0) return dst;
    if (over && dst.alpha == 0) {
        for (auto& value : src.rgb) value *= amount;
        src.alpha = effective;
        return src;
    }
    if (dst.alpha == 0) return dst;
    const bool gamma = over && textGamma && effective < 1;
    CompositePixel out;
    out.alpha = over ? effective + dst.alpha * (1 - effective) : dst.alpha;
    for (size_t i = 0; i < dst.rgb.size(); ++i) {
        float base = std::clamp(dst.rgb[i] / dst.alpha, 0.0f, 1.0f);
        float source = src.alpha > 0 ? std::clamp(src.rgb[i] / src.alpha, 0.0f, 1.0f) : 0;
        if (gamma) {
            base = toTextGamma(base);
            source = toTextGamma(source);
        }
        const float mixed = evaluateBlend(base, source, mode);
        if (!over) {
            out.rgb[i] = std::lerp(dst.rgb[i], mixed * dst.alpha,
                operation == CompositeOperation::Adjust ? amount : effective);
        } else {
            const float premultiplied = (1 - effective) * dst.alpha * base +
                (1 - dst.alpha) * effective * source + effective * dst.alpha * mixed;
            out.rgb[i] = gamma ? fromTextGamma(premultiplied / out.alpha) * out.alpha : premultiplied;
        }
    }
    return out;
}

bool containsPixel(const LayerBounds& bounds, int32_t x, int32_t y) {
    return x >= bounds.left && x < bounds.right && y >= bounds.top && y < bounds.bottom;
}

float maskAt(const ViewportLayer& layer, int32_t x, int32_t y) {
    if (!layer.mask) return 1;
    const auto& mask = *layer.mask;
    if (!containsPixel({mask.top, mask.left, mask.bottom, mask.right}, x, y))
        return mask.default_value / 255.0f;
    const auto width = static_cast<size_t>(static_cast<int64_t>(mask.right) - mask.left);
    return mask.alpha[static_cast<size_t>(y - mask.top) * width + static_cast<size_t>(x - mask.left)] / 255.0f;
}

CompositePixel compositeStackAt(const std::vector<ViewportLayer>& layers, CompositePixel result,
    int32_t x, int32_t y);

CompositePixel layerSourceAt(const ViewportLayer& layer, int32_t x, int32_t y) {
    if (layer.kind == ViewportLayer::Kind::IsolatedGroup) return compositeStackAt(layer.children, {}, x, y);
    if (!layer.pixels || !containsPixel(layer.bounds, x, y)) return {};
    const auto& pixels = *layer.pixels;
    const size_t p = (static_cast<size_t>(y - layer.bounds.top) * pixels.width +
        static_cast<size_t>(x - layer.bounds.left)) * 4u;
    CompositePixel src{{pixels.bgra[p + 2] / 255.0f, pixels.bgra[p + 1] / 255.0f,
        pixels.bgra[p] / 255.0f}, pixels.bgra[p + 3] / 255.0f};
    if (layer.overlay) {
        const auto& overlay = *layer.overlay;
        const auto mode = overlay.blend_mode == "mul " ? ViewportBlend::Multiply
            : overlay.blend_mode == "scrn" ? ViewportBlend::Screen
            : overlay.blend_mode == "over" ? ViewportBlend::Overlay : ViewportBlend::Normal;
        src = blendPixel(src, {overlay.rgb, 1}, mode,
            overlay.opacity * maskAt(layer, x, y), CompositeOperation::Adjust);
    }
    return src;
}

CompositePixel applyCurvesAt(const ViewportLayer& layer, CompositePixel pixel, int32_t x, int32_t y) {
    if (pixel.alpha == 0) return pixel;
    const auto& curves = *layer.curves;
    auto adjusted = pixel;
    for (size_t i = 0; i < pixel.rgb.size(); ++i) {
        const float index = std::clamp(pixel.rgb[i] / pixel.alpha, 0.0f, 1.0f) * 255;
        const auto lo = static_cast<size_t>(index);
        const auto lookup = [&](size_t entry) {
            const size_t value = curves.has_lut[i + 1] ? curves.lut[i + 1][entry] : entry;
            return (curves.has_lut[0] ? curves.lut[0][value] : value) / 255.0f;
        };
        adjusted.rgb[i] = std::lerp(lookup(lo), lookup(std::min<size_t>(lo + 1, 255)),
            index - static_cast<float>(lo)) * pixel.alpha;
    }
    return blendPixel(pixel, adjusted, layer.blend, layer.opacity * layer.fillOpacity * maskAt(layer, x, y),
        CompositeOperation::Adjust);
}

CompositePixel compositeStackAt(const std::vector<ViewportLayer>& layers, CompositePixel result,
    int32_t x, int32_t y) {
    for (size_t i = 0; i < layers.size(); ++i) {
        const auto& layer = layers[i];
        if (layer.kind == ViewportLayer::Kind::PassThroughGroup) {
            result = compositeStackAt(layer.children, result, x, y);
        } else if (layer.kind == ViewportLayer::Kind::Curves) {
            result = applyCurvesAt(layer, result, x, y);
        } else {
            auto src = layerSourceAt(layer, x, y);
            const float coverage = layer.fillOpacity * maskAt(layer, x, y);
            if (i + 1 < layers.size() && layers[i + 1].clipped) {
                src = blendPixel({}, src, ViewportBlend::Normal, coverage);
                while (i + 1 < layers.size() && layers[i + 1].clipped) {
                    const auto& child = layers[++i];
                    if (child.kind == ViewportLayer::Kind::Curves) {
                        src = applyCurvesAt(child, src, x, y);
                    } else {
                        src = blendPixel(src, layerSourceAt(child, x, y), child.blend,
                            child.opacity * child.fillOpacity * maskAt(child, x, y), CompositeOperation::Clip);
                    }
                }
                result = blendPixel(result, src, layer.blend, layer.opacity,
                    CompositeOperation::Over, layer.textGamma);
            } else {
                result = blendPixel(result, src, layer.blend, layer.opacity * coverage,
                    CompositeOperation::Over, layer.textGamma);
            }
        }
    }
    return result;
}

RgbRaster shrinkComposite(RgbRaster full, uint32_t maxEdge) {
    const uint32_t edge = std::max(full.width, full.height);
    if (!maxEdge || edge <= maxEdge) return full;
    const double scale = static_cast<double>(maxEdge) / edge;
    RgbRaster out;
    out.width = std::max(1u, static_cast<uint32_t>(std::lround(full.width * scale)));
    out.height = std::max(1u, static_cast<uint32_t>(std::lround(full.height * scale)));
    out.rgb.resize(static_cast<size_t>(out.width) * out.height * 3u);
    for (uint32_t y = 0; y < out.height; ++y) {
        const auto sy = (static_cast<uint64_t>(y) * full.height) / out.height;
        for (uint32_t x = 0; x < out.width; ++x) {
            const auto sx = (static_cast<uint64_t>(x) * full.width) / out.width;
            std::memcpy(out.rgb.data() + (static_cast<size_t>(y) * out.width + x) * 3u,
                full.rgb.data() + (sy * full.width + sx) * 3u, 3);
        }
    }
    return out;
}

} // namespace

std::optional<RgbRaster> Document::editedTextCompositePreview(
    uint32_t maxEdge, std::string& note, TextCompositeFidelity* fidelity,
    const std::function<bool()>& canceled) const {
    if (fidelity) *fidelity = TextCompositeFidelity::Provisional;
    size_t translatedCount = 0;
    size_t translatedIndex = 0;
    std::vector<size_t> changedText;
    std::vector<qiewer::psdedit::ViewportTranslation> translations;
    std::unordered_set<size_t> changedRecords;
    for (size_t i = 0; i < text_layers_.size(); ++i) {
        const auto& edit = text_layers_[i];
        if (edit.translation != std::array<int32_t, 2>{0, 0}) {
            ++translatedCount;
            translatedIndex = i;
            translations.push_back({edit.layer_record_index, edit.translation[0], edit.translation[1]});
            changedRecords.insert(edit.layer_record_index);
        }
        if (edit.rasterized && edit.original_raster) {
            changedText.push_back(i);
            changedRecords.insert(edit.layer_record_index);
        }
    }
    if (translatedCount == 1 && changedText.empty() && supportsCompositeRefresh()) {
        std::string exactNote;
        if (auto exact = translatedTextComposite(translatedIndex, maxEdge, exactNote)) {
            if (fidelity) *fidelity = TextCompositeFidelity::Reconstructed;
            note = std::move(exactNote);
            return exact;
        }
    }
    if (changedRecords.empty()) {
        if (fidelity) *fidelity = TextCompositeFidelity::Native;
        return mergedCompositePreview(maxEdge, note);
    }

    const auto reconstruct = [&]() -> std::optional<RgbRaster> {
        // Both scenes and their cache are local to this synchronous operation.
        // Borrow the document without copying its immutable layer channel data.
        if (!supportsCompositeRefresh()) {
            note = "native merged transparency, depth or compression is unsupported";
            return std::nullopt;
        }
        auto owner = std::shared_ptr<const Document>(this, [](const Document*) {});
        qiewer::psdedit::ViewportResources resources;
        const auto original = resources.Prepare(owner, {}, {}, {}, canceled, note, std::nullopt, false);
        if (!original) return std::nullopt;
        const auto changed = resources.Prepare(owner, changedText, translations,
            [&](size_t index) { return textLayerRaster(index); }, canceled, note, std::nullopt, false);
        if (!changed) return std::nullopt;
        // Union the old and new extents so the proof includes newly covered
        // pixels, vacated pixels, masks, clipping and ordered adjustments.
        LayerBounds damage{static_cast<int32_t>(height_), static_cast<int32_t>(width_), 0, 0};
        const auto collect = [&](auto&& walk, const std::vector<ViewportLayer>& stack) -> void {
            for (const auto& layer : stack) {
                if (layer.bounds.valid() && changedRecords.contains(layer.recordIndex)) {
                    damage.top = std::min(damage.top, std::max(0, layer.bounds.top));
                    damage.left = std::min(damage.left, std::max(0, layer.bounds.left));
                    damage.bottom = std::max(damage.bottom, std::min(static_cast<int32_t>(height_), layer.bounds.bottom));
                    damage.right = std::max(damage.right, std::min(static_cast<int32_t>(width_), layer.bounds.right));
                }
                walk(walk, layer.children);
            }
        };
        collect(collect, original->layers);
        collect(collect, changed->layers);
        constexpr uint64_t kCompositePixelBudget = 32ull * 1024 * 1024;
        constexpr uint64_t kDamagePixelBudget = 16ull * 1024 * 1024;
        if (static_cast<uint64_t>(width_) * height_ > kCompositePixelBudget ||
            (damage.valid() && static_cast<uint64_t>(damage.right - damage.left) *
                (damage.bottom - damage.top) > kDamagePixelBudget)) {
            note = "native text reconstruction exceeds its CPU budget";
            return std::nullopt;
        }
        if (!damage.valid()) return mergedCompositePreview(maxEdge, note);
        auto merged = mergedCompositePreview(0, note);
        if (!merged) return std::nullopt;
        for (int32_t y = damage.top; y < damage.bottom; ++y) {
            if (canceled && canceled()) return std::nullopt;
            for (int32_t x = damage.left; x < damage.right; ++x) {
                const auto before = compositeStackAt(original->layers, {}, x, y);
                const auto after = compositeStackAt(changed->layers, {}, x, y);
                if (before.alpha < 1.0f - 0.5f / 255 || after.alpha < 1.0f - 0.5f / 255) {
                    note = "native text reconstruction cannot preserve merged transparency";
                    return std::nullopt;
                }
                const auto byte = [](float premultiplied, float alpha) {
                    return static_cast<uint8_t>(std::lround(std::clamp(premultiplied / alpha, 0.0f, 1.0f) * 255));
                };
                const size_t p = (static_cast<size_t>(y) * width_ + static_cast<size_t>(x)) * 3u;
                for (size_t c = 0; c < before.rgb.size(); ++c) {
                    const auto expected = byte(before.rgb[c], before.alpha);
                    // Photoshop's RGB8 blend and raster rounding allow two
                    // channel levels. Preserve unchanged saved pixels exactly.
                    if (std::abs(static_cast<int>(expected) - merged->rgb[p + c]) > 2) {
                        note = "native layer reconstruction differs from the saved Photoshop merge at (" +
                            std::to_string(x) + ", " + std::to_string(y) + ")";
                        return std::nullopt;
                    }
                    const auto edited = byte(after.rgb[c], after.alpha);
                    if (edited != expected) merged->rgb[p + c] = edited;
                }
            }
        }
        return shrinkComposite(std::move(*merged), maxEdge);
    };
    if (auto exact = reconstruct()) {
        if (fidelity) *fidelity = TextCompositeFidelity::Reconstructed;
        note = "verified native text composite";
        return exact;
    }

    if (canceled && canceled()) return std::nullopt;
    const std::string exactReason = note;
    auto rendered = renderSimpleThumbnail(maxEdge, note);
    note = "provisional text preview: " + (exactReason.empty() ? note : exactReason);
    if (!rendered) return std::nullopt;

    RgbRaster out;
    out.width = rendered->width;
    out.height = rendered->height;
    out.rgb = std::move(rendered->rgb);
    return out;
}

std::optional<Document::ThumbnailRgb> Document::renderSimpleThumbnail(
    uint32_t maxEdge,
    std::string& note) const {
    if (depth_ != 8 || color_mode_ != 3 || width_ == 0 || height_ == 0 || channels_ < 3) {
        note = "thumbnail refresh supports only 8-bit RGB composite data";
        return std::nullopt;
    }

    bool hasVisualEdit = false;
    bool approximateLayerEffects = false;
    for (const auto& edit : text_layers_) {
        const bool translated = edit.translation != std::array<int32_t, 2>{0, 0};
        if ((edit.rasterized && edit.original_raster) || translated) {
            hasVisualEdit = true;
            const auto& layer = layers_.at(edit.layer_record_index);
            if (layer.blend_mode != "norm" || layer.clipping != 0 || layer.opacity != 255) {
                approximateLayerEffects = true;
            }
            for (const auto& b : layer.blocks) {
                if (b.key == "lrFX" || b.key == "lfx2" || b.key == "vmsk" || b.key == "vsms") {
                    approximateLayerEffects = true;
                }
            }
        }
    }
    if (!hasVisualEdit) {
        note = "no visual text edit; existing thumbnail is still valid";
        return std::nullopt;
    }

    if (file_suffix_after_layer_mask_.size() < 2) {
        note = "missing merged composite image";
        return std::nullopt;
    }

    const uint16_t compression = be16(file_suffix_after_layer_mask_, 0);
    if (compression != 0 && compression != 1) {
        note = "merged composite uses ZIP compression; kept original thumbnail";
        return std::nullopt;
    }

    const std::size_t planePixels =
        static_cast<std::size_t>(width_) * static_cast<std::size_t>(height_);
    std::array<std::vector<uint8_t>, 3> planes;
    std::size_t p = 2;

    if (compression == 0) {
        const uint64_t allBytes =
            static_cast<uint64_t>(channels_) * static_cast<uint64_t>(planePixels);
        if (allBytes > file_suffix_after_layer_mask_.size() - p) {
            note = "truncated raw merged composite";
            return std::nullopt;
        }
        for (uint16_t c = 0; c < channels_; ++c) {
            if (c < 3) {
                planes[c] = slice(
                    file_suffix_after_layer_mask_,
                    p,
                    p + planePixels);
            }
            p += planePixels;
        }
    } else {
        const std::size_t rowCount =
            static_cast<std::size_t>(channels_) * static_cast<std::size_t>(height_);
        const std::size_t lenBytes = version_ == 2 ? 4u : 2u;
        if (rowCount > (file_suffix_after_layer_mask_.size() - p) / lenBytes) {
            note = "truncated merged-composite RLE table";
            return std::nullopt;
        }
        std::vector<uint32_t> rowLengths(rowCount);
        for (std::size_t i = 0; i < rowCount; ++i) {
            rowLengths[i] = version_ == 2
                ? be32(file_suffix_after_layer_mask_, p + i * 4u)
                : be16(file_suffix_after_layer_mask_, p + i * 2u);
        }
        p += rowCount * lenBytes;

        auto decodePackBitsRow = [&](std::size_t byteCount, std::vector<uint8_t>& dst) -> bool {
            if (!rangeWithin(file_suffix_after_layer_mask_.size(), p, byteCount)) return false;
            const std::size_t dstStart = dst.size();
            const std::size_t target = dstStart + width_;
            const std::size_t end = p + byteCount;
            while (p < end && dst.size() < target) {
                const int8_t n = static_cast<int8_t>(file_suffix_after_layer_mask_[p++]);
                if (n >= 0) {
                    const std::size_t count = static_cast<std::size_t>(n) + 1u;
                    if (!rangeWithin(end, p, count) || count > target - std::min(target, dst.size())) return false;
                    dst.insert(
                        dst.end(),
                        file_suffix_after_layer_mask_.begin() + static_cast<std::ptrdiff_t>(p),
                        file_suffix_after_layer_mask_.begin() + static_cast<std::ptrdiff_t>(p + count));
                    p += count;
                } else if (n >= -127) {
                    const std::size_t count = static_cast<std::size_t>(1 - n);
                    if (p >= end || dst.size() + count > target) return false;
                    dst.insert(dst.end(), count, file_suffix_after_layer_mask_[p++]);
                }
            }
            p = end;
            return dst.size() == target;
        };

        for (uint16_t c = 0; c < channels_; ++c) {
            if (c < 3) planes[c].reserve(planePixels);
            for (uint32_t y = 0; y < height_; ++y) {
                const std::size_t ri =
                    static_cast<std::size_t>(c) * height_ + y;
                if (c < 3) {
                    if (!decodePackBitsRow(rowLengths[ri], planes[c])) {
                        note = "cannot decode merged-composite RLE row";
                        return std::nullopt;
                    }
                } else {
                    if (p + rowLengths[ri] > file_suffix_after_layer_mask_.size()) {
                        note = "truncated merged-composite extra channel";
                        return std::nullopt;
                    }
                    p += rowLengths[ri];
                }
            }
        }
    }

    for (int c = 0; c < 3; ++c) {
        if (planes[c].size() != planePixels) {
            note = "merged composite did not yield RGB planes";
            return std::nullopt;
        }
    }

    uint32_t effectiveMaxEdge = maxEdge;
    if (effectiveMaxEdge == 0) {
        effectiveMaxEdge = std::max(width_, height_);
    } else if (effectiveMaxEdge < 32) {
        effectiveMaxEdge = 32;
    }
    const double scale = std::min(
        1.0,
        static_cast<double>(effectiveMaxEdge) /
            static_cast<double>(std::max(width_, height_)));

    ThumbnailRgb out;
    out.width = std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(width_ * scale)));
    out.height = std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(height_ * scale)));
    out.rgb.resize(static_cast<std::size_t>(out.width) * out.height * 3u);

    const double scaleX = static_cast<double>(out.width) / width_;
    const double scaleY = static_cast<double>(out.height) / height_;

    // Start from Photoshop's already-correct merged composite. This avoids
    // implementing blend modes, smart objects, adjustment layers and groups.
    for (uint32_t ty = 0; ty < out.height; ++ty) {
        const uint32_t sy = std::min<uint32_t>(
            height_ - 1,
            static_cast<uint32_t>((static_cast<uint64_t>(ty) * height_) / out.height));
        for (uint32_t tx = 0; tx < out.width; ++tx) {
            const uint32_t sx = std::min<uint32_t>(
                width_ - 1,
                static_cast<uint32_t>((static_cast<uint64_t>(tx) * width_) / out.width));
            const std::size_t sp = static_cast<std::size_t>(sy) * width_ + sx;
            const std::size_t dp = (static_cast<std::size_t>(ty) * out.width + tx) * 3u;
            out.rgb[dp + 0] = planes[0][sp];
            out.rgb[dp + 1] = planes[1][sp];
            out.rgb[dp + 2] = planes[2][sp];
        }
    }

    auto sampleSnapshot = [&](const TextRasterSnapshot& snap, int tx, int ty,
                              uint8_t& a, uint8_t& r, uint8_t& g, uint8_t& b) -> bool {
        const double docX = (static_cast<double>(tx) + 0.5) / scaleX;
        const double docY = (static_cast<double>(ty) + 0.5) / scaleY;
        if (docX < snap.left || docX >= snap.right ||
            docY < snap.top || docY >= snap.bottom) return false;
        const std::size_t sw = static_cast<std::size_t>(snap.right - snap.left);
        const std::size_t sh = static_cast<std::size_t>(snap.bottom - snap.top);
        int sx = static_cast<int>(std::floor(docX - snap.left));
        int sy = static_cast<int>(std::floor(docY - snap.top));
        sx = std::clamp(sx, 0, static_cast<int>(sw) - 1);
        sy = std::clamp(sy, 0, static_cast<int>(sh) - 1);
        const std::size_t sp = static_cast<std::size_t>(sy) * sw + static_cast<std::size_t>(sx);
        a = snap.alpha[sp]; r = snap.red[sp]; g = snap.green[sp]; b = snap.blue[sp];
        return true;
    };

    // v35: remove the entire old text footprint before drawing the new text.
    //
    // A fully opaque old glyph cannot be algebraically "uncomposited" from a
    // flattened Photoshop merged composite because the background underneath
    // was destroyed by alpha=255. Earlier versions tried to invert only
    // antialiased pixels and nearest-fill the opaque core. That can leave a
    // recognizable ghost of the old word, especially around subpixel/AA edges.
    //
    // Instead, every pixel touched by the old text alpha is treated as a clean
    // inpaint region (with a small AA safety dilation). The surrounding merged
    // composite remains the truth; the masked glyph footprint is reconstructed
    // by 2-D boundary interpolation + harmonic relaxation. Then the new glyph is
    // composited on top. This deliberately favors "no old text residue" over
    // preserving unrecoverable pixels hidden under fully opaque old glyphs.
    std::vector<std::optional<PositionedImageRaster>> renderedTranslatedGlyphs(text_layers_.size());
    for (std::size_t ti = 0; ti < text_layers_.size(); ++ti) {
        const auto& edit = text_layers_[ti];
        if (edit.rasterized || edit.translation == std::array<int32_t, 2>{0, 0}) continue;
        auto glyph = textLayerRaster(ti);
        if (!glyph || !glyph->raster.width || !glyph->raster.height ||
            glyph->raster.rgba.size() != static_cast<size_t>(glyph->raster.width) * glyph->raster.height * 4u)
            continue;
        const auto& layer = layers_.at(edit.layer_record_index);
        if (layer.opacity == 255u && layer.blend_mode == "norm") {
            for (uint32_t gy = 0; gy < glyph->raster.height; ++gy) {
                for (uint32_t gx = 0; gx < glyph->raster.width; ++gx) {
                    const size_t gp = (static_cast<size_t>(gy) * glyph->raster.width + gx) * 4u;
                    if (glyph->raster.rgba[gp + 3u] < 240u) continue;
                    const int tx = std::clamp(static_cast<int>(std::floor((static_cast<double>(glyph->left) + gx + 0.5) * scaleX)), 0, static_cast<int>(out.width) - 1);
                    const int ty = std::clamp(static_cast<int>(std::floor((static_cast<double>(glyph->top) + gy + 0.5) * scaleY)), 0, static_cast<int>(out.height) - 1);
                    const size_t gd = (static_cast<size_t>(ty) * out.width + tx) * 3u;
                    glyph->raster.rgba[gp + 0u] = out.rgb[gd + 0u];
                    glyph->raster.rgba[gp + 1u] = out.rgb[gd + 1u];
                    glyph->raster.rgba[gp + 2u] = out.rgb[gd + 2u];
                }
            }
        }
        renderedTranslatedGlyphs[ti] = std::move(glyph);
    }
    for (std::size_t ti = 0; ti < text_layers_.size(); ++ti) {
        const auto& edit = text_layers_[ti];
        const bool translated = edit.translation != std::array<int32_t, 2>{0, 0};
        if (!edit.rasterized && translated) {
            if (const auto& glyph = renderedTranslatedGlyphs[ti]; glyph && glyph->raster.width && glyph->raster.height &&
                glyph->raster.rgba.size() == static_cast<size_t>(glyph->raster.width) * glyph->raster.height * 4u) {
                RgbRaster tmp{out.width, out.height, std::move(out.rgb), {}};
                inpaintGlyphRegionOnRgb(tmp, width_, height_, glyph->left, glyph->top, glyph->right, glyph->bottom,
                                        glyph->raster.rgba.data(), 4u, 3u, edit.info.has_layer_effects ? 3 : 1);
                out.rgb = std::move(tmp.rgb);
            }
            continue;
        }
        if (!edit.rasterized || !edit.original_raster) continue;
        const auto& snap = *edit.original_raster;
        if (snap.alpha.empty()) continue;

        const int tx0 = std::max<int>(0, static_cast<int>(std::floor(snap.left * scaleX)) - 4);
        const int ty0 = std::max<int>(0, static_cast<int>(std::floor(snap.top * scaleY)) - 4);
        const int tx1 = std::min<int>(static_cast<int>(out.width),
            static_cast<int>(std::ceil(snap.right * scaleX)) + 4);
        const int ty1 = std::min<int>(static_cast<int>(out.height),
            static_cast<int>(std::ceil(snap.bottom * scaleY)) + 4);
        if (tx1 <= tx0 || ty1 <= ty0) continue;

        const int bw = tx1 - tx0;
        const int bh = ty1 - ty0;
        const std::size_t area = static_cast<std::size_t>(bw) * static_cast<std::size_t>(bh);
        std::vector<uint8_t> mask(area, 0);

        // Mark every output pixel touched by the original Photoshop text alpha.
        // Threshold 2 catches grayscale-AA tails but ignores accidental channel
        // noise. For text with layer effects, use a slightly wider safety zone
        // because the merged composite can contain glow/shadow beyond glyph alpha.
        for (int y = 0; y < bh; ++y) {
            const int ty = ty0 + y;
            for (int x = 0; x < bw; ++x) {
                const int tx = tx0 + x;
                uint8_t a = 0, sr = 0, sg = 0, sb = 0;
                (void)sr; (void)sg; (void)sb;
                if (!sampleSnapshot(snap, tx, ty, a, sr, sg, sb)) continue;
                if (a > 2) mask[static_cast<std::size_t>(y) * bw + x] = 1;
            }
        }

        int dilateRadius = 1;
        if (edit.info.has_layer_effects) dilateRadius = 3;
        for (int pass = 0; pass < dilateRadius; ++pass) {
            std::vector<uint8_t> next = mask;
            for (int y = 0; y < bh; ++y) {
                for (int x = 0; x < bw; ++x) {
                    const std::size_t k = static_cast<std::size_t>(y) * bw + x;
                    if (!mask[k]) continue;
                    if (x > 0) next[k - 1] = 1;
                    if (x + 1 < bw) next[k + 1] = 1;
                    if (y > 0) next[k - bw] = 1;
                    if (y + 1 < bh) next[k + bw] = 1;
                }
            }
            mask.swap(next);
        }

        bool anyMasked = false;
        for (uint8_t v : mask) {
            if (v) { anyMasked = true; break; }
        }
        if (!anyMasked) continue;

        // Snapshot the local Photoshop composite before modifying it. Only clean
        // pixels outside the old-glyph mask are allowed to seed reconstruction.
        std::vector<std::array<float, 3>> local(area);
        for (int y = 0; y < bh; ++y) {
            for (int x = 0; x < bw; ++x) {
                const std::size_t k = static_cast<std::size_t>(y) * bw + x;
                const std::size_t dp =
                    (static_cast<std::size_t>(ty0 + y) * out.width +
                     static_cast<std::size_t>(tx0 + x)) * 3u;
                local[k][0] = static_cast<float>(out.rgb[dp + 0]);
                local[k][1] = static_cast<float>(out.rgb[dp + 1]);
                local[k][2] = static_cast<float>(out.rgb[dp + 2]);
            }
        }

        // Initial value: interpolate from the nearest unmasked samples in the
        // four cardinal directions. This preserves gradients much better than
        // copying one nearest neighbour.
        for (int y = 0; y < bh; ++y) {
            for (int x = 0; x < bw; ++x) {
                const std::size_t k = static_cast<std::size_t>(y) * bw + x;
                if (!mask[k]) continue;

                std::array<float, 3> sum{0.0f, 0.0f, 0.0f};
                float weight = 0.0f;

                auto accumulate = [&](int sx, int sy, int dist) {
                    if (sx < 0 || sx >= bw || sy < 0 || sy >= bh || dist <= 0) return;
                    const std::size_t sk = static_cast<std::size_t>(sy) * bw + sx;
                    if (mask[sk]) return;
                    const float w = 1.0f / static_cast<float>(dist);
                    sum[0] += local[sk][0] * w;
                    sum[1] += local[sk][1] * w;
                    sum[2] += local[sk][2] * w;
                    weight += w;
                };

                for (int sx = x - 1, d = 1; sx >= 0; --sx, ++d) {
                    const std::size_t sk = static_cast<std::size_t>(y) * bw + sx;
                    if (!mask[sk]) { accumulate(sx, y, d); break; }
                }
                for (int sx = x + 1, d = 1; sx < bw; ++sx, ++d) {
                    const std::size_t sk = static_cast<std::size_t>(y) * bw + sx;
                    if (!mask[sk]) { accumulate(sx, y, d); break; }
                }
                for (int sy = y - 1, d = 1; sy >= 0; --sy, ++d) {
                    const std::size_t sk = static_cast<std::size_t>(sy) * bw + x;
                    if (!mask[sk]) { accumulate(x, sy, d); break; }
                }
                for (int sy = y + 1, d = 1; sy < bh; ++sy, ++d) {
                    const std::size_t sk = static_cast<std::size_t>(sy) * bw + x;
                    if (!mask[sk]) { accumulate(x, sy, d); break; }
                }

                if (weight > 0.0f) {
                    local[k][0] = sum[0] / weight;
                    local[k][1] = sum[1] / weight;
                    local[k][2] = sum[2] / weight;
                }
            }
        }

        // Harmonic relaxation smooths interpolation across each glyph interior
        // while keeping every clean boundary pixel fixed. The local text boxes
        // are small, so 36 Gauss-Seidel passes are inexpensive even at export
        // resolution and remove the characteristic old-letter imprint.
        for (int iter = 0; iter < 36; ++iter) {
            for (int y = 0; y < bh; ++y) {
                for (int x = 0; x < bw; ++x) {
                    const std::size_t k = static_cast<std::size_t>(y) * bw + x;
                    if (!mask[k]) continue;

                    std::array<float, 3> sum{0.0f, 0.0f, 0.0f};
                    float count = 0.0f;
                    auto add = [&](int nx, int ny) {
                        if (nx < 0 || nx >= bw || ny < 0 || ny >= bh) return;
                        const auto& v = local[static_cast<std::size_t>(ny) * bw + nx];
                        sum[0] += v[0]; sum[1] += v[1]; sum[2] += v[2];
                        count += 1.0f;
                    };
                    add(x - 1, y); add(x + 1, y); add(x, y - 1); add(x, y + 1);
                    if (count > 0.0f) {
                        local[k][0] = sum[0] / count;
                        local[k][1] = sum[1] / count;
                        local[k][2] = sum[2] / count;
                    }
                }
            }
        }

        for (int y = 0; y < bh; ++y) {
            for (int x = 0; x < bw; ++x) {
                const std::size_t k = static_cast<std::size_t>(y) * bw + x;
                if (!mask[k]) continue;
                const std::size_t dp =
                    (static_cast<std::size_t>(ty0 + y) * out.width +
                     static_cast<std::size_t>(tx0 + x)) * 3u;
                out.rgb[dp + 0] = static_cast<uint8_t>(
                    std::clamp<int>(static_cast<int>(std::lround(local[k][0])), 0, 255));
                out.rgb[dp + 1] = static_cast<uint8_t>(
                    std::clamp<int>(static_cast<int>(std::lround(local[k][1])), 0, 255));
                out.rgb[dp + 2] = static_cast<uint8_t>(
                    std::clamp<int>(static_cast<int>(std::lround(local[k][2])), 0, 255));
            }
        }
    }

    // PSD layer records are stored top-to-bottom. Overlay edited text from
    // bottom-to-top so an upper text layer still covers a lower edited layer.
    for (auto it = layers_.rbegin(); it != layers_.rend(); ++it) {
        const auto& layer = *it;
        if (!layer.public_text_index) continue;
        const std::size_t ti = *layer.public_text_index;
        const auto& edit = text_layers_.at(ti);
        const int32_t dx = edit.translation[0];
        const int32_t dy = edit.translation[1];
        const uint32_t layerOpacity = layer.opacity;
        if (edit.rasterized) {
            const auto& r = *edit.rasterized;
            const std::size_t rw = static_cast<std::size_t>(r.right - r.left);
            const std::size_t rh = static_cast<std::size_t>(r.bottom - r.top);
            const int32_t rLeft = r.left + dx;
            const int32_t rTop = r.top + dy;
            const int32_t rRight = r.right + dx;
            const int32_t rBottom = r.bottom + dy;
            const int tx0 = std::max<int>(0, static_cast<int>(std::floor(rLeft * scaleX)));
            const int ty0 = std::max<int>(0, static_cast<int>(std::floor(rTop * scaleY)));
            const int tx1 = std::min<int>(static_cast<int>(out.width), static_cast<int>(std::ceil(rRight * scaleX)));
            const int ty1 = std::min<int>(static_cast<int>(out.height), static_cast<int>(std::ceil(rBottom * scaleY)));
            for (int ty = ty0; ty < ty1; ++ty) {
                const double docY = (static_cast<double>(ty) + 0.5) / scaleY;
                const int sy = std::clamp(static_cast<int>(std::floor(docY - rTop)), 0, static_cast<int>(rh) - 1);
                for (int tx = tx0; tx < tx1; ++tx) {
                    const double docX = (static_cast<double>(tx) + 0.5) / scaleX;
                    const int sx = std::clamp(static_cast<int>(std::floor(docX - rLeft)), 0, static_cast<int>(rw) - 1);
                    const std::size_t sp = static_cast<std::size_t>(sy) * rw + static_cast<std::size_t>(sx);
                    const uint32_t a = (static_cast<uint32_t>(r.alpha[sp]) * layerOpacity + 127u) / 255u;
                    if (a == 0) continue;
                    const uint32_t inv = 255u - a;
                    const std::size_t dp = (static_cast<std::size_t>(ty) * out.width + static_cast<std::size_t>(tx)) * 3u;
                    out.rgb[dp + 0] = static_cast<uint8_t>((r.red * a + out.rgb[dp + 0] * inv + 127u) / 255u);
                    out.rgb[dp + 1] = static_cast<uint8_t>((r.green * a + out.rgb[dp + 1] * inv + 127u) / 255u);
                    out.rgb[dp + 2] = static_cast<uint8_t>((r.blue * a + out.rgb[dp + 2] * inv + 127u) / 255u);
                }
            }
        } else if (dx != 0 || dy != 0) {
            const auto& translatedGlyph = renderedTranslatedGlyphs[ti];
            auto glyph = translatedGlyph ? std::optional<PositionedImageRaster>(*translatedGlyph) : textLayerRaster(ti);
            if (!glyph || !glyph->raster.width || !glyph->raster.height) continue;
            const int32_t gLeft = glyph->left + dx;
            const int32_t gTop = glyph->top + dy;
            const int32_t gRight = glyph->right + dx;
            const int32_t gBottom = glyph->bottom + dy;
            const int tx0 = std::max<int>(0, static_cast<int>(std::floor(gLeft * scaleX)));
            const int ty0 = std::max<int>(0, static_cast<int>(std::floor(gTop * scaleY)));
            const int tx1 = std::min<int>(static_cast<int>(out.width), static_cast<int>(std::ceil(gRight * scaleX)));
            const int ty1 = std::min<int>(static_cast<int>(out.height), static_cast<int>(std::ceil(gBottom * scaleY)));
            for (int ty = ty0; ty < ty1; ++ty) {
                const double docY = (static_cast<double>(ty) + 0.5) / scaleY;
                const int sy = std::clamp(static_cast<int>(std::floor(docY - gTop)), 0, static_cast<int>(glyph->raster.height) - 1);
                for (int tx = tx0; tx < tx1; ++tx) {
                    const double docX = (static_cast<double>(tx) + 0.5) / scaleX;
                    const int sx = std::clamp(static_cast<int>(std::floor(docX - gLeft)), 0, static_cast<int>(glyph->raster.width) - 1);
                    const std::size_t sp = (static_cast<std::size_t>(sy) * glyph->raster.width + static_cast<std::size_t>(sx)) * 4u;
                    const uint32_t a = (static_cast<uint32_t>(glyph->raster.rgba[sp + 3u]) * layerOpacity + 127u) / 255u;
                    if (a == 0) continue;
                    const uint32_t inv = 255u - a;
                    const std::size_t dp = (static_cast<std::size_t>(ty) * out.width + static_cast<std::size_t>(tx)) * 3u;
                    out.rgb[dp + 0] = static_cast<uint8_t>((glyph->raster.rgba[sp + 0u] * a + out.rgb[dp + 0] * inv + 127u) / 255u);
                    out.rgb[dp + 1] = static_cast<uint8_t>((glyph->raster.rgba[sp + 1u] * a + out.rgb[dp + 1] * inv + 127u) / 255u);
                    out.rgb[dp + 2] = static_cast<uint8_t>((glyph->raster.rgba[sp + 2u] * a + out.rgb[dp + 2] * inv + 127u) / 255u);
                }
            }
        }
    }

    note = approximateLayerEffects
        ? "merged composite patched with edited text (clean old-glyph inpaint); Photoshop text layer effects were preserved in PSD but not re-rendered"
        : "merged composite patched with edited text (clean old-glyph inpaint)";
    return out;
}


std::vector<uint8_t> Document::buildFile() {
    // Work on one document-level Txt2 copy so multiple edited layers can be
    // synchronized atomically before serialization.
    std::optional<std::size_t> txt2BlockIndex;
    for (std::size_t i = 0; i < document_blocks_.size(); ++i) {
        if (document_blocks_[i].key == "Txt2") {
            txt2BlockIndex = i;
            break;
        }
    }
    std::vector<uint8_t> txt2Working;
    if (txt2BlockIndex) txt2Working = document_blocks_[*txt2BlockIndex].data;

    auto applyLayerRename = [&](LayerRecord& layer, const std::string& utf8) {
        const std::string pascalName = pascalFallbackFromUtf8(utf8);
        if (layer.pascal_prefix_size > layer.extra_prefix.size()) {
            fail("Layer-name prefix metadata is inconsistent.");
        }

        std::vector<uint8_t> rebuiltPrefix(
            layer.extra_prefix.begin(),
            layer.extra_prefix.begin() + static_cast<std::ptrdiff_t>(layer.pascal_prefix_size));
        rebuiltPrefix.push_back(static_cast<uint8_t>(pascalName.size()));
        rebuiltPrefix.insert(rebuiltPrefix.end(), pascalName.begin(), pascalName.end());
        while (rebuiltPrefix.size() % 4u) rebuiltPrefix.push_back(0);
        layer.extra_prefix = std::move(rebuiltPrefix);
        layer.pascal_name = pascalName;

        bool foundLuni = false;
        for (auto& block : layer.blocks) {
            if (block.key != "luni") continue;
            block.data = encodeLuni(utf8);
            block.padding.clear();
            foundLuni = true;
            break;
        }
        if (!foundLuni) {
            AdditionalBlock block;
            block.signature = "8BIM";
            block.key = "luni";
            block.length_bytes = 4;
            block.data = encodeLuni(utf8);
            auto pos = layer.text_block_index
                ? layer.blocks.begin() + static_cast<std::ptrdiff_t>(*layer.text_block_index)
                : layer.blocks.end();
            layer.blocks.insert(pos, std::move(block));
            if (layer.text_block_index) ++(*layer.text_block_index);
        }
        layer.unicode_name_utf8 = utf8;
    };

    // Apply edits to TySh and the matching Txt2/TextObject.  A Photoshop PSD
    // that already contains Txt2 must remain internally consistent; if we
    // cannot map a TySh to its TextObject, abort rather than deliberately
    // producing a file that asks the user to update text layers.
    for (auto& edit : text_layers_) {
        if (edit.translation != std::array<int32_t, 2>{0, 0}) {
            auto& layer = layers_.at(edit.layer_record_index);
            auto& tysh = layer.blocks.at(*layer.text_block_index).data;
            patchDouble(tysh, 34, beDouble(tysh, 34) + edit.translation[0]);
            patchDouble(tysh, 42, beDouble(tysh, 42) + edit.translation[1]);
            for (size_t p = 0; p < 16; p += 4) {
                const int32_t delta = edit.translation[(p == 0 || p == 8) ? 1 : 0];
                patch32(layer.fixed_prefix, p, static_cast<uint32_t>(bei32(layer.fixed_prefix, p) + delta));
            }
            // The local TySh bounds and original encoded channel bytes remain unchanged.
        }
        if (!edit.new_text_utf8 && !edit.new_font_postscript && !edit.new_font_size && !edit.new_fill_rgb &&
            !edit.new_justification && !edit.new_text_box && !edit.has_geometry_transform &&
            !edit.new_name_utf8 && !edit.rasterized) continue;

        auto& layer = layers_.at(edit.layer_record_index);

        if (edit.new_name_utf8) {
            applyLayerRename(layer, *edit.new_name_utf8);
            edit.info.name_utf8 = *edit.new_name_utf8;
        }

        if (!edit.new_text_utf8 && !edit.new_font_postscript && !edit.new_font_size && !edit.new_fill_rgb &&
            !edit.new_justification && !edit.new_text_box && !edit.has_geometry_transform && !edit.rasterized) continue;
        if (!layer.text_block_index) continue;
        auto& tysh = layer.blocks.at(*layer.text_block_index).data;
        std::vector<uint8_t> tyshWorking = tysh;
        const std::string oldText = edit.info.text_utf8;

        if (edit.has_geometry_transform && tyshWorking.size() >= 50) {
            const double origXX = beDouble(tyshWorking, 2);
            const double origXY = beDouble(tyshWorking, 10);
            const double origYX = beDouble(tyshWorking, 18);
            const double origYY = beDouble(tyshWorking, 26);
            const double sx = edit.user_scale_x;
            const double sy = edit.user_scale_y;
            const double rad = edit.user_rotation_degrees * 3.14159265358979323846 / 180.0;
            const double c = std::cos(rad);
            const double s = std::sin(rad);
            // Row-vector composition: L_new = L_orig * diag(sx, sy) * R(theta)
            const double sxx = origXX * sx, sxy = origXY * sx;
            const double syx = origYX * sy, syy = origYY * sy;
            const double nxx = sxx * c - sxy * s;
            const double nxy = sxx * s + sxy * c;
            const double nyx = syx * c - syy * s;
            const double nyy = syx * s + syy * c;
            patchDouble(tyshWorking, 2, nxx);
            patchDouble(tyshWorking, 10, nxy);
            patchDouble(tyshWorking, 18, nyx);
            patchDouble(tyshWorking, 26, nyy);
            patchDouble(tyshWorking, 34, beDouble(tyshWorking, 34) + edit.anchor_shift_x);
            patchDouble(tyshWorking, 42, beDouble(tyshWorking, 42) + edit.anchor_shift_y);
        }

        if (edit.new_text_utf8) {
            if (!mutateTyShText(tyshWorking, *edit.new_text_utf8)) {
                fail("Unable to update TySh text data for layer: " + edit.info.name_utf8);
            }
        }
        if (edit.new_font_postscript) {
            if (!mutateTyShFont(tyshWorking, *edit.new_font_postscript)) {
                fail("Unable to update TySh font data for layer: " + edit.info.name_utf8);
            }
        }
        if (edit.new_font_size) {
            if (!mutateTyShFontSize(tyshWorking, *edit.new_font_size)) {
                fail("Unable to update TySh font size for layer: " + edit.info.name_utf8);
            }
        }
        if (edit.new_fill_rgb) {
            const auto& c = *edit.new_fill_rgb;
            if (!mutateTyShTextColor(tyshWorking, c[0], c[1], c[2])) {
                fail("Unable to update TySh text color for layer: " + edit.info.name_utf8);
            }
        }
        if (edit.new_justification) {
            if (!mutateTyShTextJustification(tyshWorking, *edit.new_justification)) {
                fail("Unable to update TySh paragraph alignment for layer: " + edit.info.name_utf8);
            }
        }
        if (edit.new_text_box) {
            const auto& b = *edit.new_text_box;
            if (!mutateTyShBoxBounds(tyshWorking, b[0], b[1], b[2], b[3])) {
                fail("Unable to update TySh paragraph BoxBounds for layer: " + edit.info.name_utf8);
            }
        }

        if (txt2BlockIndex) {
            if (!edit.txt2_text_index || *edit.txt2_text_index < 0) {
                fail("PSD has Txt2 text-engine data but this text layer has no usable TextIndex: " + edit.info.name_utf8);
            }
            const int32_t textIndex = *edit.txt2_text_index;
            if (edit.new_text_utf8) {
                if (!mutateTxt2Text(txt2Working, textIndex, oldText, *edit.new_text_utf8)) {
                    fail("Unable to synchronize Txt2 text data for layer: " + edit.info.name_utf8);
                }
            }
            if (edit.new_font_postscript) {
                if (!mutateTxt2Font(txt2Working, textIndex, *edit.new_font_postscript)) {
                    fail("Unable to synchronize Txt2 font data for layer: " + edit.info.name_utf8);
                }
            }
            if (edit.new_font_size) {
                if (!mutateTxt2FontSize(txt2Working, textIndex, *edit.new_font_size)) {
                    fail("Unable to synchronize Txt2 font size for layer: " + edit.info.name_utf8);
                }
            }
            if (edit.new_text_box) {
                const auto& b = *edit.new_text_box;
                (void)mutateTxt2BoxBounds(txt2Working, textIndex, b[0], b[1], b[2], b[3]);
            }
        }

        if (edit.rasterized) {
            const auto& raster = *edit.rasterized;
            // RasterizedText carries the pre-translation baseline frame. TySh
            // and the layer record already include the integer text
            // translation; apply it exactly once here so the later raster
            // bounds cannot overwrite it with untranslated coordinates.
            const int64_t translatedTop64 =
                static_cast<int64_t>(raster.top) + edit.translation[1];
            const int64_t translatedLeft64 =
                static_cast<int64_t>(raster.left) + edit.translation[0];
            const int64_t translatedBottom64 =
                static_cast<int64_t>(raster.bottom) + edit.translation[1];
            const int64_t translatedRight64 =
                static_cast<int64_t>(raster.right) + edit.translation[0];
            if (translatedTop64 < INT32_MIN || translatedTop64 > INT32_MAX ||
                translatedLeft64 < INT32_MIN || translatedLeft64 > INT32_MAX ||
                translatedBottom64 < INT32_MIN || translatedBottom64 > INT32_MAX ||
                translatedRight64 < INT32_MIN || translatedRight64 > INT32_MAX) {
                fail("Translated text raster bounds exceed 32-bit layer coordinates.");
            }
            const int32_t translatedTop = static_cast<int32_t>(translatedTop64);
            const int32_t translatedLeft = static_cast<int32_t>(translatedLeft64);
            const int32_t translatedBottom = static_cast<int32_t>(translatedBottom64);
            const int32_t translatedRight = static_cast<int32_t>(translatedRight64);
            // Most Photoshop TySh blocks expose a descriptor boundingBox. Keep
            // it synchronized when present, but do not reject older/minimal
            // text descriptors that omit this optional cached rectangle.
            (void)patchTyShBoundingBox(
                tyshWorking,
                raster.local_ink_left,
                raster.local_ink_top,
                raster.local_ink_right,
                raster.local_ink_bottom);

            if (txt2BlockIndex && edit.txt2_text_index && *edit.txt2_text_index >= 0) {
                std::u16string visible;
                const std::string& effectiveText = edit.new_text_utf8 ? *edit.new_text_utf8 : oldText;
                if (decodeUtf8(effectiveText, visible)) {
                    // DirectWrite has already performed paragraph wrapping. Keep
                    // Txt2 View/RenderedData line count in sync with the actual
                    // cached pixels instead of counting only explicit CR/LF.
                    (void)patchTxt2RenderedData(
                        txt2Working, *edit.txt2_text_index, visible.size(),
                        std::max<std::size_t>(1u, raster.line_count));
                }
            }

            if (layer.fixed_prefix.size() < 18) {
                fail("Text layer fixed record is too small for raster update.");
            }
            patch32(layer.fixed_prefix, 0, static_cast<uint32_t>(translatedTop));
            patch32(layer.fixed_prefix, 4, static_cast<uint32_t>(translatedLeft));
            patch32(layer.fixed_prefix, 8, static_cast<uint32_t>(translatedBottom));
            patch32(layer.fixed_prefix, 12, static_cast<uint32_t>(translatedRight));

            const std::size_t width = static_cast<std::size_t>(raster.right - raster.left);
            const std::size_t height = static_cast<std::size_t>(raster.bottom - raster.top);
            const std::size_t pixelCount = width * height;
            std::vector<uint8_t> red(pixelCount, 0);
            std::vector<uint8_t> green(pixelCount, 0);
            std::vector<uint8_t> blue(pixelCount, 0);
            for (std::size_t px = 0; px < pixelCount; ++px) {
                if (raster.alpha[px] == 0) continue;
                red[px] = raster.red;
                green[px] = raster.green;
                blue[px] = raster.blue;
            }

            for (std::size_t ci = 0; ci < layer.channel_ids.size(); ++ci) {
                const int16_t id = layer.channel_ids[ci];
                const std::vector<uint8_t>* pixels = nullptr;
                if (id == -1) pixels = &raster.alpha;
                else if (id == 0) pixels = &red;
                else if (id == 1) pixels = &green;
                else if (id == 2) pixels = &blue;
                else {
                    // Keep mask/auxiliary channels and their lengths untouched.
                    // Their dimensions are defined by their own mask records, not
                    // by the main text-layer rectangle.
                    continue;
                }
                layer.channel_data[ci] = depth_ == 16
                    ? encodeRleChannel16From8(*pixels, width, height, version_ == 2)
                    : encodeRleChannel(*pixels, width, height, version_ == 2);
                layer.channel_lengths[ci] = layer.channel_data[ci].size();
            }

            const int lenBytes = version_ == 2 ? 8 : 4;
            std::size_t q = 18; // rect[16] + channelCount[2]
            for (std::size_t ci = 0; ci < layer.channel_lengths.size(); ++ci) {
                if (q + 2 + static_cast<std::size_t>(lenBytes) > layer.fixed_prefix.size()) {
                    fail("Text layer channel record is truncated while updating lengths.");
                }
                q += 2; // channel id
                if (lenBytes == 8) patch64(layer.fixed_prefix, q, layer.channel_lengths[ci]);
                else {
                    if (layer.channel_lengths[ci] > 0xffffffffull) fail("PSD channel exceeds uint32 length.");
                    patch32(layer.fixed_prefix, q, static_cast<uint32_t>(layer.channel_lengths[ci]));
                }
                q += static_cast<std::size_t>(lenBytes);
            }
        }

        // Commit only after all metadata and raster representations succeeded.
        tysh = std::move(tyshWorking);
        if (edit.new_text_utf8) {
            edit.info.text_utf8 = *edit.new_text_utf8;
        }
        if (edit.new_font_postscript) {
            edit.info.font_postscript_names = {*edit.new_font_postscript};
        }
    }

    for (auto& edit : image_layers_) {
        if (!edit.new_name_utf8) continue;
        auto& layer = layers_.at(edit.layer_record_index);
        applyLayerRename(layer, *edit.new_name_utf8);
        edit.info.name_utf8 = *edit.new_name_utf8;
    }

    if (txt2BlockIndex) {
        document_blocks_[*txt2BlockIndex].data = std::move(txt2Working);
        // Padding is regenerated from the new payload size by appendBlock().
        document_blocks_[*txt2BlockIndex].padding.clear();
    }

    std::vector<uint8_t> layerInfo;
    int16_t count = static_cast<int16_t>(layers_.size());
    if (negative_layer_count_) count = static_cast<int16_t>(-count);
    append16(layerInfo, static_cast<uint16_t>(count));

    auto appendBlock = [&](std::vector<uint8_t>& out, const AdditionalBlock& b, std::size_t alignment) {
        out.insert(out.end(), b.signature.begin(), b.signature.end());
        out.insert(out.end(), b.key.begin(), b.key.end());
        if (b.length_bytes == 8) append64(out, b.data.size()); else append32(out, static_cast<uint32_t>(b.data.size()));
        out.insert(out.end(), b.data.begin(), b.data.end());
        const std::size_t pad = paddingFor(b.data.size(), alignment);
        for (std::size_t i = 0; i < pad; ++i) {
            out.push_back(i < b.padding.size() ? b.padding[i] : 0);
        }
    };

    // Permanent corruption guard: every Layer Record must advertise exactly
    // the channel byte lengths that will be written after all layer records.
    // This catches stale-length bugs before a malformed PSD can be emitted.
    {
        const int lenBytes = version_ == 2 ? 8 : 4;
        for (const auto& layer : layers_) {
            if (layer.fixed_prefix.size() < 18) fail("Layer record is truncated before serialization.");
            const uint16_t recordedCount = be16(layer.fixed_prefix, 16);
            if (recordedCount != layer.channel_lengths.size() ||
                layer.channel_lengths.size() != layer.channel_data.size()) {
                fail("Layer channel table/count mismatch before serialization.");
            }
            std::size_t q = 18;
            for (std::size_t ci = 0; ci < layer.channel_lengths.size(); ++ci) {
                if (q + 2 + static_cast<std::size_t>(lenBytes) > layer.fixed_prefix.size()) {
                    fail("Layer channel record is truncated before serialization.");
                }
                q += 2;
                const uint64_t recordedLength =
                    lenBytes == 8 ? be64(layer.fixed_prefix, q) : be32(layer.fixed_prefix, q);
                if (recordedLength != layer.channel_lengths[ci] ||
                    recordedLength != layer.channel_data[ci].size()) {
                    fail("Refusing to write PSD: serialized layer-channel length is stale.");
                }
                q += static_cast<std::size_t>(lenBytes);
            }
        }
    }

    for (const auto& layer : layers_) {
        layerInfo.insert(layerInfo.end(), layer.fixed_prefix.begin(), layer.fixed_prefix.end());
        std::vector<uint8_t> extra = layer.extra_prefix;
        for (const auto& b : layer.blocks) appendBlock(extra, b, 2);
        extra.insert(extra.end(), layer.extra_tail.begin(), layer.extra_tail.end());
        append32(layerInfo, static_cast<uint32_t>(extra.size()));
        layerInfo.insert(layerInfo.end(), extra.begin(), extra.end());
    }
    for (const auto& layer : layers_) {
        if (layer.channel_data.size() != layer.channel_lengths.size()) {
            fail("PSD layer channel data/count mismatch during serialization.");
        }
        for (std::size_t ci = 0; ci < layer.channel_data.size(); ++ci) {
            if (layer.channel_data[ci].size() != layer.channel_lengths[ci]) {
                fail("PSD layer channel byte length changed without updating its record.");
            }
            layerInfo.insert(layerInfo.end(), layer.channel_data[ci].begin(), layer.channel_data[ci].end());
        }
    }
    if (layerInfo.size() & 1u) layerInfo.push_back(0);

    if (layer_info_block_index_) {
        document_blocks_.at(*layer_info_block_index_).data = std::move(layerInfo);
        layerInfo = primary_layer_info_;
    }

    std::vector<uint8_t> documentTail;
    documentTail.insert(documentTail.end(), global_layer_mask_bytes_.begin(), global_layer_mask_bytes_.end());
    for (const auto& b : document_blocks_) appendBlock(documentTail, b, 4);
    documentTail.insert(documentTail.end(), document_extra_tail_.begin(), document_extra_tail_.end());

    const std::uint64_t layerInfoLengthFieldBytes = version_ == 2 ? 8u : 4u;
    const std::uint64_t layerMaskSize = layerInfoLengthFieldBytes +
        static_cast<std::uint64_t>(layerInfo.size()) + static_cast<std::uint64_t>(documentTail.size());
    if (version_ == 1 && layerMaskSize > std::numeric_limits<std::uint32_t>::max())
        fail("PSD layer/mask section exceeds the PSD 32-bit size limit; save as PSB instead.");

    std::vector<uint8_t> out;
    const std::uint64_t reserveBytes = static_cast<std::uint64_t>(file_prefix_before_layer_mask_length_.size()) +
        (version_ == 2 ? 8u : 4u) + layerMaskSize + static_cast<std::uint64_t>(file_suffix_after_layer_mask_.size());
    if (reserveBytes > std::numeric_limits<std::size_t>::max()) fail("Serialized PSD/PSB exceeds addressable memory.");
    out.reserve(static_cast<std::size_t>(reserveBytes));
    out.insert(out.end(), file_prefix_before_layer_mask_length_.begin(), file_prefix_before_layer_mask_length_.end());
    if (version_ == 2) append64(out, layerMaskSize); else append32(out, static_cast<uint32_t>(layerMaskSize));
    if (version_ == 2) append64(out, layerInfo.size()); else append32(out, static_cast<uint32_t>(layerInfo.size()));
    out.insert(out.end(), layerInfo.begin(), layerInfo.end());
    out.insert(out.end(), documentTail.begin(), documentTail.end());
    out.insert(out.end(), file_suffix_after_layer_mask_.begin(), file_suffix_after_layer_mask_.end());
    return out;
}

bool Document::supportsCompositeRefresh() const noexcept {
    if (depth_ != 8 || color_mode_ != 3 || channels_ < 3 || negative_layer_count_ ||
        width_ == 0 || height_ == 0 || file_suffix_after_layer_mask_.size() < 2) return false;
    // A negative layer count identifies a merged transparency channel. The
    // current preview decoder does not reconstruct that channel losslessly.
    const auto compression = be16(file_suffix_after_layer_mask_, 0);
    return compression == 0 || compression == 1;
}

std::vector<uint8_t> Document::encodeRefreshedComposite(const RgbRaster& raster) const {
    if (!supportsCompositeRefresh()) fail("PSD merged composite format is not supported for safe refresh.");
    const uint64_t pixelCount = static_cast<uint64_t>(width_) * height_;
    if (pixelCount > std::numeric_limits<std::size_t>::max() / 3u ||
        raster.width != width_ || raster.height != height_ || raster.rgb.size() != pixelCount * 3u)
        fail("Refusing to save a non-native or incomplete merged composite.");
    if (!raster.alpha.empty() && (raster.alpha.size() != pixelCount ||
        std::any_of(raster.alpha.begin(), raster.alpha.end(), [](uint8_t a) { return a != 255; })))
        fail("Refusing to save merged transparency that cannot be represented safely.");
    const auto& original = file_suffix_after_layer_mask_;
    const auto pixels = static_cast<std::size_t>(pixelCount);
    std::vector<uint8_t> result;
    const auto compression = be16(original, 0);
    append16(result, compression);
    if (compression == 0) {
        if (pixelCount > (original.size() - 2u) / channels_ ||
            original.size() - 2u != pixelCount * channels_)
            fail("Invalid raw merged composite channel lengths.");
        result.reserve(original.size());
        for (std::size_t c = 0; c < 3; ++c)
            for (std::size_t i = 0; i < pixels; ++i) result.push_back(raster.rgb[i * 3u + c]);
        // Positive layer count: preserve all auxiliary channels verbatim.
        result.insert(result.end(), original.begin() + 2 + pixels * 3u, original.end());
        return result;
    }
    const std::size_t lenBytes = version_ == 2 ? 4u : 2u;
    const uint64_t rows64 = static_cast<uint64_t>(channels_) * height_;
    if (rows64 > (original.size() - 2u) / lenBytes) fail("Invalid merged RLE table.");
    const auto rows = static_cast<std::size_t>(rows64);
    const auto rgbRows = static_cast<std::size_t>(height_) * 3u;
    const auto dataStart = 2u + rows * lenBytes;
    std::size_t cursor = dataStart, extraStart = dataStart;
    for (std::size_t i = 0; i < rows; ++i) {
        if (i == rgbRows) extraStart = cursor;
        const auto len = version_ == 2 ? be32(original, 2 + i * lenBytes) : be16(original, 2 + i * lenBytes);
        if (len > original.size() - cursor) fail("Truncated merged RLE channel.");
        cursor += len;
    }
    if (cursor != original.size()) fail("Unexpected trailing merged RLE data.");
    if (rgbRows == rows) extraStart = cursor;
    std::vector<uint8_t> encoded;
    std::vector<uint8_t> row(width_);
    for (std::size_t c = 0; c < 3; ++c) {
        for (uint32_t y = 0; y < height_; ++y) {
            for (uint32_t x = 0; x < width_; ++x)
                row[x] = raster.rgb[(static_cast<std::size_t>(y) * width_ + x) * 3u + c];
            auto packed = packBitsRow(row.data(), row.size());
            if ((version_ != 2 && packed.size() > 0xffffu) || packed.size() > 0xffffffffull)
                fail("Merged RLE row exceeds PSD/PSB length field.");
            if (version_ == 2) append32(result, static_cast<uint32_t>(packed.size()));
            else append16(result, static_cast<uint16_t>(packed.size()));
            encoded.insert(encoded.end(), packed.begin(), packed.end());
        }
    }
    // Retain the original auxiliary row table and compressed bytes exactly.
    result.insert(result.end(), original.begin() + 2 + rgbRows * lenBytes, original.begin() + dataStart);
    result.insert(result.end(), encoded.begin(), encoded.end());
    result.insert(result.end(), original.begin() + extraStart, original.end());
    return result;
}

void Document::validateTextCompositeForSave(
    const RgbRaster& refreshedComposite, std::string& note) const {
    std::string expectedNote;
    TextCompositeFidelity fidelity{};
    const auto expected = editedTextCompositePreview(0, expectedNote, &fidelity);
    if (!expected || fidelity == TextCompositeFidelity::Provisional) {
        fail("Cannot recompute the text-edited composite for save verification: " + expectedNote);
    }
    if (expected->width != refreshedComposite.width ||
        expected->height != refreshedComposite.height ||
        expected->rgb != refreshedComposite.rgb || expected->alpha != refreshedComposite.alpha) {
        fail("Refreshed composite does not match the full text-edited composite: " + expectedNote);
    }
    note = expectedNote;
}

bool CompositeImportedTopLayer(RgbRaster& canvas, const ImageRaster& raster, const LayerBounds& bounds,
                               uint8_t opacity, double scaleX, double scaleY,
                               const std::function<bool()>& cancelled) {
    if (!bounds.valid() || !(scaleX > 0) || !(scaleY > 0) || raster.width == 0 || raster.height == 0 ||
        canvas.rgb.size() / 3u != static_cast<uint64_t>(canvas.width) * canvas.height ||
        raster.rgba.size() / 4u != static_cast<uint64_t>(raster.width) * raster.height) return false;
    const auto clip = [](double edge, uint32_t limit) {
        return static_cast<uint32_t>(std::clamp(edge, 0.0, static_cast<double>(limit)));
    };
    const uint32_t x0 = clip(bounds.left * scaleX, canvas.width);
    const uint32_t y0 = clip(bounds.top * scaleY, canvas.height);
    const uint32_t x1 = clip(std::ceil(bounds.right * scaleX), canvas.width);
    const uint32_t y1 = clip(std::ceil(bounds.bottom * scaleY), canvas.height);
    const double width = static_cast<double>(bounds.right) - bounds.left;
    const double height = static_cast<double>(bounds.bottom) - bounds.top;
    for (uint32_t y = y0; y < y1; ++y) {
        if (cancelled && cancelled()) return false;
        const double v = ((y + 0.5) / scaleY - bounds.top) / height;
        if (v < 0 || v >= 1) continue;
        const auto row = static_cast<std::size_t>(v * raster.height) * raster.width;
        for (uint32_t x = x0; x < x1; ++x) {
            const double u = ((x + 0.5) / scaleX - bounds.left) / width;
            if (u < 0 || u >= 1) continue;
            const auto src = (row + static_cast<std::size_t>(u * raster.width)) * 4u;
            const auto dst = (static_cast<std::size_t>(y) * canvas.width + x) * 3u;
            const unsigned alpha = (raster.rgba[src + 3u] * opacity + 127u) / 255u;
            for (std::size_t c = 0; c < 3u; ++c) {
                canvas.rgb[dst + c] = static_cast<uint8_t>((raster.rgba[src + c] * alpha +
                    canvas.rgb[dst + c] * (255u - alpha) + 127u) / 255u);
            }
        }
    }
    return true;
}

SaveReport Document::saveAs(
    const std::filesystem::path& path,
    const JpegEncoder& jpegEncoder,
    bool createNew,
    const RgbRaster* refreshedComposite,
    const RgbRaster* prevalidatedTextComposite,
    bool unifiedCompositorVerified) {
    // Prepare the native merged bytes before any file creation. A failed
    // refresh must not leave a seemingly successful stale visual save.
    //
    // Verification follows edit ownership:
    // - text-only visual edits must exactly match the full recomputed
    //   editedTextCompositePreview (one translation keeps its exact proof;
    //   multiple text edits use the same complete text renderer that produced
    //   the caller's baseline);
    // - image edits are composed by the UI owner after that text baseline is
    //   validated. Save requires an explicit prevalidated text baseline for
    //   this mixed case and never substitutes a single-layer translation for
    //   the final multi-edit image. The caller must pass the text composite
    //   validated through validateTextCompositeForSave before mutating images.
    bool translationRequested = false;
    bool hasTextCompositeEdit = false;
    for (const auto& edit : text_layers_) {
        if (edit.translation != std::array<int32_t, 2>{0, 0}) translationRequested = true;
        if (edit.translation != std::array<int32_t, 2>{0, 0} ||
            (edit.rasterized && edit.original_raster)) hasTextCompositeEdit = true;
    }
    bool hasImageCompositeEdit = false;
    for (const auto& image : image_layers_) {
        if (image.raster_replaced || image.bounds_replaced || image.mask_bounds_replaced) {
            hasImageCompositeEdit = true;
            break;
        }
    }
    if (!refreshedComposite && std::any_of(image_layers_.begin(), image_layers_.end(), [](const auto& image) {
            return image.info.import_supported && (image.bounds_replaced || image.raster_replaced);
        })) fail("Empty layer import requires a refreshed merged composite.");
    if (!refreshedComposite && std::any_of(image_layers_.begin(), image_layers_.end(), [](const auto& image) {
            return image.mask_bounds_replaced;
        })) fail("Pixel mask update requires a refreshed merged composite.");
    if (!refreshedComposite && std::any_of(layers_.begin(), layers_.end(), [](const auto& layer) {
            return layer.visibility_changed;
        })) fail("Layer visibility update requires a refreshed merged composite.");
    if (translationRequested && !refreshedComposite)
        fail("Text translation requires a refreshed merged composite.");
    if (refreshedComposite && hasTextCompositeEdit && !unifiedCompositorVerified) {
        if (!hasImageCompositeEdit) {
            std::string textNote;
            validateTextCompositeForSave(*refreshedComposite, textNote);
        } else {
            if (!prevalidatedTextComposite)
                fail("Mixed image and text save requires a prevalidated text composite baseline.");
            if (prevalidatedTextComposite->width != refreshedComposite->width ||
                prevalidatedTextComposite->height != refreshedComposite->height ||
                prevalidatedTextComposite->rgb.size() !=
                    static_cast<size_t>(prevalidatedTextComposite->width) *
                    prevalidatedTextComposite->height * 3u) {
                fail("Mixed image and text save has an invalid prevalidated text composite baseline.");
            }
        }
    }
    std::vector<uint8_t> refreshedBytes;
    if (refreshedComposite) refreshedBytes = encodeRefreshedComposite(*refreshedComposite);
    const auto serializeContext = PsdCoreMetricsContext(
        width_, height_, layers_.size(), 0);
    std::vector<uint8_t> out;
    // buildFile mutates layer records (including TySh translation). Keep those
    // mutations on a private serialization copy until encoding and write succeed.
    std::optional<Document> staging;
    try {
        fasticc::ScopedPerformanceStage timing(
            fasticc::PerformanceStage::PsdSaveSerialize, serializeContext);
        staging.emplace(*this);
        out = staging->buildFile();
    } catch (...) {
        fasticc::PerformanceMetrics::Global().EmitEvent(
            fasticc::PerformanceStage::PsdSaveSerialize,
            serializeContext,
            L"failed");
        throw;
    }
    fasticc::PerformanceMetrics::Global().EmitEvent(
        fasticc::PerformanceStage::PsdSaveSerialize,
        PsdCoreMetricsContext(width_, height_, layers_.size(), out.size()),
        L"serialized");

    SaveReport report;
    bool hasImageReplacement = false;
    for (const auto& e : image_layers_) if (e.raster_replaced) { hasImageReplacement = true; break; }
    if (refreshedComposite) {
        if (!jpegEncoder) fail("Visual PSD save requires a thumbnail encoder.");
        // The serialized suffix is exactly the original merged image. Replace
        // it before rebuilding image resources; keep layer/mask bytes unchanged.
        out.resize(out.size() - file_suffix_after_layer_mask_.size());
        out.insert(out.end(), refreshedBytes.begin(), refreshedBytes.end());
        const auto& full = *refreshedComposite;
        const double scale = std::min(1.0, 512.0 / std::max(full.width, full.height));
        const uint32_t w = std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(full.width * scale)));
        const uint32_t h = std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(full.height * scale)));
        std::vector<uint8_t> rgb(static_cast<std::size_t>(w) * h * 3u);
        for (uint32_t y = 0; y < h; ++y) {
            for (uint32_t x = 0; x < w; ++x) {
                const auto sy = static_cast<uint64_t>(y) * full.height / h;
                const auto sx = static_cast<uint64_t>(x) * full.width / w;
                const auto src = (sy * full.width + sx) * 3u;
                const auto dst = (static_cast<std::size_t>(y) * w + x) * 3u;
                std::copy_n(full.rgb.data() + src, 3, rgb.data() + dst);
            }
        }
        const auto jpeg = jpegEncoder(rgb, w, h);
        if (jpeg.empty()) fail("Visual PSD save thumbnail encoder returned no data.");
        report.thumbnail_refreshed = replaceEmbeddedThumbnail(out, jpeg, w, h, report.thumbnail_note);
        if (!report.thumbnail_refreshed) fail("Visual PSD save thumbnail refresh failed: " + report.thumbnail_note);
        report.merged_composite_refreshed = true;
    } else if (hasImageReplacement) {
        // Full merged-composite reconstruction would require Photoshop blend,
        // adjustment, smart-object and effect rendering. Keep the old embedded
        // thumbnail rather than publishing a misleading preview.
        report.thumbnail_note = "image layer replaced; embedded thumbnail kept because full PSD compositing is intentionally not implemented";
    } else if (jpegEncoder) {
        std::string renderNote;
        auto thumb = staging->renderSimpleThumbnail(512, renderNote);
        if (thumb) {
            try {
                auto jpeg = jpegEncoder(thumb->rgb, thumb->width, thumb->height);
                if (!jpeg.empty()) {
                    std::string patchNote;
                    report.thumbnail_refreshed =
                        replaceEmbeddedThumbnail(out, jpeg, thumb->width, thumb->height, patchNote);
                    report.thumbnail_note =
                        report.thumbnail_refreshed ? patchNote : patchNote;
                } else {
                    report.thumbnail_note = "JPEG encoder returned no data";
                }
            } catch (const std::exception& e) {
                report.thumbnail_note = std::string("thumbnail JPEG encode failed: ") + e.what();
            }
        } else {
            report.thumbnail_note = renderNote;
        }
    } else {
        report.thumbnail_note = "thumbnail encoder not supplied";
    }

    // Reparse the exact bytes to refresh all in-memory baseline metadata,
    // merged planes, resources and original glyph channels. Do this before
    // writing so parse/allocation failure never reports a partial success.
    staging.reset();
    auto committed = parseSerialized(out);
    if (committed.width() != width_ || committed.height() != height_ ||
        committed.depth() != depth_ || committed.colorMode() != color_mode_ ||
        committed.layerRecordCount() != layers_.size() ||
        committed.textLayerCount() != text_layers_.size() ||
        committed.imageLayerCount() != image_layers_.size()) {
        fail("Saved PSD structure verification failed before commit.");
    }
    if (refreshedComposite) {
        std::string verifyNote;
        const auto reopenedMerged = committed.mergedCompositePreview(0, verifyNote);
        if (!reopenedMerged ||
            reopenedMerged->width != refreshedComposite->width ||
            reopenedMerged->height != refreshedComposite->height ||
            reopenedMerged->rgb != refreshedComposite->rgb) {
            fail("Saved PSD merged composite pixel verification failed.");
        }
    }
    report.stagedIdentity = writeAll(path, out, createNew);
    *this = std::move(committed);
    return report;
}

} // namespace psdtext
