#include "tencent_ocr_client.h"

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cwctype>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <limits>
#include <new>
#include <string_view>
#include <utility>

#ifndef QIEWER_VERSION_WIDE
#define QIEWER_VERSION_WIDE L"unknown"
#endif

namespace fasticc::ocr {

struct TencentOcrClient::RequestState {
    std::uint64_t id = 0u;
    std::atomic<bool> cancelled{false};
    std::atomic<bool> finished{false};
    std::atomic<HINTERNET> activeRequest{nullptr};
};

namespace {

constexpr char kHost[] = "ocr.tencentcloudapi.com";
constexpr char kAction[] = "GeneralBasicOCR";
constexpr char kVersion[] = "2018-11-19";
constexpr char kService[] = "ocr";
constexpr std::size_t kMaximumBase64Bytes = 10u * 1024u * 1024u;
constexpr std::size_t kMaximumResponseBytes = 4u * 1024u * 1024u;

std::wstring Lower(std::wstring value) {
    for (wchar_t& character : value) character = static_cast<wchar_t>(std::towlower(character));
    return value;
}

std::wstring WideFromUtf8(std::string_view value) {
    if (value.empty()) return {};
    if (value.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) return {};
    const int sourceLength = static_cast<int>(value.size());
    const int required = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), sourceLength, nullptr, 0);
    if (required <= 0) return {};
    std::wstring result(static_cast<std::size_t>(required), L'\0');
    if (MultiByteToWideChar(
            CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), sourceLength,
            result.data(), required) != required) {
        return {};
    }
    return result;
}

std::wstring WideFromAscii(std::string_view value) {
    return std::wstring(value.begin(), value.end());
}

bool ReadFileBytes(
    const std::wstring& path,
    std::vector<unsigned char>& bytes,
    std::size_t maximumBytes,
    const std::shared_ptr<TencentOcrClient::RequestState>& state);

std::string Base64Encode(const std::vector<unsigned char>& bytes) {
    static constexpr char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const std::size_t outputSize = ((bytes.size() + 2u) / 3u) * 4u;
    std::string result;
    result.reserve(outputSize);
    for (std::size_t index = 0; index < bytes.size(); index += 3u) {
        const std::size_t remaining = bytes.size() - index;
        const unsigned int first = bytes[index];
        const unsigned int second = remaining > 1u ? bytes[index + 1u] : 0u;
        const unsigned int third = remaining > 2u ? bytes[index + 2u] : 0u;
        result.push_back(alphabet[first >> 2u]);
        result.push_back(alphabet[((first & 0x03u) << 4u) | (second >> 4u)]);
        result.push_back(remaining > 1u ? alphabet[((second & 0x0Fu) << 2u) | (third >> 6u)] : '=');
        result.push_back(remaining > 2u ? alphabet[third & 0x3Fu] : '=');
    }
    return result;
}

void AppendJsonEscaped(std::string_view value, std::string& output) {
    output.reserve(output.size() + value.size() + 2u);
    output.push_back('"');
    for (const char character : value) {
        if (character == '\\') output += "\\\\";
        else if (character == '"') output += "\\\"";
        else output.push_back(character);
    }
    output.push_back('"');
}

std::string BuildRequestBody(const std::string& imageBase64, bool isPdf) {
    std::string body;
    body.reserve(imageBase64.size() + 48u);
    body += "{\"ImageBase64\":";
    AppendJsonEscaped(imageBase64, body);
    if (isPdf) body += ",\"IsPdf\":true,\"PdfPageNumber\":1";
    body += '}';
    return body;
}

bool IsHex(char character) {
    return (character >= '0' && character <= '9') ||
        (character >= 'a' && character <= 'f') ||
        (character >= 'A' && character <= 'F');
}

unsigned int HexValue(char character) {
    if (character >= '0' && character <= '9') return static_cast<unsigned int>(character - '0');
    if (character >= 'a' && character <= 'f') return static_cast<unsigned int>(character - 'a' + 10);
    return static_cast<unsigned int>(character - 'A' + 10);
}

void AppendUtf8(unsigned int codePoint, std::string& value) {
    if (codePoint <= 0x7Fu) {
        value.push_back(static_cast<char>(codePoint));
    } else if (codePoint <= 0x7FFu) {
        value.push_back(static_cast<char>(0xC0u | (codePoint >> 6u)));
        value.push_back(static_cast<char>(0x80u | (codePoint & 0x3Fu)));
    } else if (codePoint <= 0xFFFFu) {
        value.push_back(static_cast<char>(0xE0u | (codePoint >> 12u)));
        value.push_back(static_cast<char>(0x80u | ((codePoint >> 6u) & 0x3Fu)));
        value.push_back(static_cast<char>(0x80u | (codePoint & 0x3Fu)));
    } else if (codePoint <= 0x10FFFFu) {
        value.push_back(static_cast<char>(0xF0u | (codePoint >> 18u)));
        value.push_back(static_cast<char>(0x80u | ((codePoint >> 12u) & 0x3Fu)));
        value.push_back(static_cast<char>(0x80u | ((codePoint >> 6u) & 0x3Fu)));
        value.push_back(static_cast<char>(0x80u | (codePoint & 0x3Fu)));
    }
}

bool ParseJsonStringAt(std::string_view json, std::size_t quote, std::string& value, std::size_t& end) {
    if (quote >= json.size() || json[quote] != '"') return false;
    value.clear();
    for (std::size_t index = quote + 1u; index < json.size(); ++index) {
        const char character = json[index];
        if (character == '"') {
            end = index + 1u;
            return true;
        }
        if (character != '\\') {
            if (static_cast<unsigned char>(character) < 0x20u) return false;
            value.push_back(character);
            continue;
        }
        if (++index >= json.size()) return false;
        switch (json[index]) {
            case '"': value.push_back('"'); break;
            case '\\': value.push_back('\\'); break;
            case '/': value.push_back('/'); break;
            case 'b': value.push_back('\b'); break;
            case 'f': value.push_back('\f'); break;
            case 'n': value.push_back('\n'); break;
            case 'r': value.push_back('\r'); break;
            case 't': value.push_back('\t'); break;
            case 'u': {
                if (index + 4u >= json.size() ||
                    !IsHex(json[index + 1u]) || !IsHex(json[index + 2u]) ||
                    !IsHex(json[index + 3u]) || !IsHex(json[index + 4u])) {
                    return false;
                }
                unsigned int codePoint = 0u;
                for (std::size_t offset = 1u; offset <= 4u; ++offset) {
                    codePoint = (codePoint << 4u) | HexValue(json[index + offset]);
                }
                index += 4u;
                if (codePoint >= 0xD800u && codePoint <= 0xDBFFu &&
                    index + 6u < json.size() && json[index + 1u] == '\\' &&
                    json[index + 2u] == 'u' && IsHex(json[index + 3u]) &&
                    IsHex(json[index + 4u]) && IsHex(json[index + 5u]) &&
                    IsHex(json[index + 6u])) {
                    unsigned int low = 0u;
                    for (std::size_t offset = 3u; offset <= 6u; ++offset) {
                        low = (low << 4u) | HexValue(json[index + offset]);
                    }
                    if (low >= 0xDC00u && low <= 0xDFFFu) {
                        codePoint = 0x10000u + ((codePoint - 0xD800u) << 10u) + (low - 0xDC00u);
                        index += 6u;
                    }
                }
                AppendUtf8(codePoint, value);
                break;
            }
            default: return false;
        }
    }
    return false;
}

struct JsonValue {
    enum class Type : std::uint8_t { Null, Boolean, Number, String, Object, Array };
    Type type = Type::Null;
    bool boolean = false;
    std::string string;
    std::vector<std::pair<std::string, JsonValue>> object;
    std::vector<JsonValue> array;
};

void SkipJsonWhitespace(std::string_view json, std::size_t& cursor) noexcept {
    while (cursor < json.size() && std::isspace(static_cast<unsigned char>(json[cursor]))) ++cursor;
}

bool ParseJsonValue(std::string_view json, std::size_t& cursor, JsonValue& value, unsigned depth);

bool ParseJsonArray(std::string_view json, std::size_t& cursor, JsonValue& value, unsigned depth) {
    if (depth > 64u || cursor >= json.size() || json[cursor] != '[') return false;
    ++cursor;
    value.type = JsonValue::Type::Array;
    value.array.clear();
    SkipJsonWhitespace(json, cursor);
    if (cursor < json.size() && json[cursor] == ']') {
        ++cursor;
        return true;
    }
    for (;;) {
        JsonValue item;
        if (!ParseJsonValue(json, cursor, item, depth + 1u)) return false;
        value.array.push_back(std::move(item));
        SkipJsonWhitespace(json, cursor);
        if (cursor >= json.size()) return false;
        if (json[cursor] == ']') {
            ++cursor;
            return true;
        }
        if (json[cursor] != ',') return false;
        ++cursor;
        SkipJsonWhitespace(json, cursor);
    }
}

bool ParseJsonObject(std::string_view json, std::size_t& cursor, JsonValue& value, unsigned depth) {
    if (depth > 64u || cursor >= json.size() || json[cursor] != '{') return false;
    ++cursor;
    value.type = JsonValue::Type::Object;
    value.object.clear();
    SkipJsonWhitespace(json, cursor);
    if (cursor < json.size() && json[cursor] == '}') {
        ++cursor;
        return true;
    }
    for (;;) {
        std::string key;
        std::size_t end = 0u;
        if (cursor >= json.size() || !ParseJsonStringAt(json, cursor, key, end)) return false;
        cursor = end;
        SkipJsonWhitespace(json, cursor);
        if (cursor >= json.size() || json[cursor] != ':') return false;
        ++cursor;
        SkipJsonWhitespace(json, cursor);
        JsonValue member;
        if (!ParseJsonValue(json, cursor, member, depth + 1u)) return false;
        value.object.emplace_back(std::move(key), std::move(member));
        SkipJsonWhitespace(json, cursor);
        if (cursor >= json.size()) return false;
        if (json[cursor] == '}') {
            ++cursor;
            return true;
        }
        if (json[cursor] != ',') return false;
        ++cursor;
        SkipJsonWhitespace(json, cursor);
    }
}

bool ParseJsonNumber(std::string_view json, std::size_t& cursor) noexcept {
    const std::size_t start = cursor;
    if (cursor < json.size() && json[cursor] == '-') ++cursor;
    if (cursor >= json.size()) return false;
    if (json[cursor] == '0') {
        ++cursor;
    } else {
        if (json[cursor] < '1' || json[cursor] > '9') return false;
        while (cursor < json.size() && json[cursor] >= '0' && json[cursor] <= '9') ++cursor;
    }
    if (cursor < json.size() && json[cursor] == '.') {
        ++cursor;
        const std::size_t fraction = cursor;
        while (cursor < json.size() && json[cursor] >= '0' && json[cursor] <= '9') ++cursor;
        if (cursor == fraction) return false;
    }
    if (cursor < json.size() && (json[cursor] == 'e' || json[cursor] == 'E')) {
        ++cursor;
        if (cursor < json.size() && (json[cursor] == '+' || json[cursor] == '-')) ++cursor;
        const std::size_t exponent = cursor;
        while (cursor < json.size() && json[cursor] >= '0' && json[cursor] <= '9') ++cursor;
        if (cursor == exponent) return false;
    }
    return cursor > start;
}

bool ParseJsonValue(std::string_view json, std::size_t& cursor, JsonValue& value, unsigned depth) {
    SkipJsonWhitespace(json, cursor);
    if (cursor >= json.size()) return false;
    if (json[cursor] == '{') return ParseJsonObject(json, cursor, value, depth);
    if (json[cursor] == '[') return ParseJsonArray(json, cursor, value, depth);
    if (json[cursor] == '"') {
        std::size_t end = 0u;
        if (!ParseJsonStringAt(json, cursor, value.string, end)) return false;
        value.type = JsonValue::Type::String;
        cursor = end;
        return true;
    }
    if (json.substr(cursor, 4u) == "true") {
        value.type = JsonValue::Type::Boolean;
        value.boolean = true;
        cursor += 4u;
        return true;
    }
    if (json.substr(cursor, 5u) == "false") {
        value.type = JsonValue::Type::Boolean;
        value.boolean = false;
        cursor += 5u;
        return true;
    }
    if (json.substr(cursor, 4u) == "null") {
        value.type = JsonValue::Type::Null;
        cursor += 4u;
        return true;
    }
    const std::size_t before = cursor;
    if (!ParseJsonNumber(json, cursor)) return false;
    value.type = JsonValue::Type::Number;
    return cursor > before;
}

bool ParseJsonDocument(std::string_view json, JsonValue& value) {
    std::size_t cursor = 0u;
    if (!ParseJsonValue(json, cursor, value, 0u)) return false;
    SkipJsonWhitespace(json, cursor);
    return cursor == json.size();
}

const JsonValue* FindJsonMember(const JsonValue& object, std::string_view key) noexcept {
    if (object.type != JsonValue::Type::Object) return nullptr;
    for (const auto& member : object.object) {
        if (member.first == key) return &member.second;
    }
    return nullptr;
}

OcrErrorKind ApiErrorKind(std::string_view code, std::string_view message) {
    const std::string combined = std::string(code) + " " + std::string(message);
    std::string lower = combined;
    for (char& character : lower) character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
    if (lower.find("signature") != std::string::npos || lower.find("secretid") != std::string::npos ||
        lower.find("authfailure") != std::string::npos) return OcrErrorKind::Signature;
    if (lower.find("toolarge") != std::string::npos || lower.find("largefile") != std::string::npos) {
        return OcrErrorKind::ImageTooLarge;
    }
    if (lower.find("arrears") != std::string::npos || lower.find("quota") != std::string::npos ||
        lower.find("chargestatus") != std::string::npos || lower.find("resourceunavailable") != std::string::npos) {
        return OcrErrorKind::QuotaExceeded;
    }
    if (lower.find("timeout") != std::string::npos) return OcrErrorKind::Timeout;
    if (lower.find("decode") != std::string::npos || lower.find("format") != std::string::npos ||
        lower.find("unsupported") != std::string::npos) return OcrErrorKind::UnsupportedFormat;
    return OcrErrorKind::Api;
}

OcrResult MakeError(OcrErrorKind kind, std::wstring code, std::wstring message) {
    OcrResult result;
    result.errorKind = kind;
    result.errorCode = std::move(code);
    result.errorMessage = std::move(message);
    return result;
}

bool IsCancelled(const std::shared_ptr<TencentOcrClient::RequestState>& state) {
    return state && state->cancelled.load(std::memory_order_acquire);
}

bool ReadFileBytes(
    const std::wstring& path,
    std::vector<unsigned char>& bytes,
    std::size_t maximumBytes,
    const std::shared_ptr<TencentOcrClient::RequestState>& state) {
    std::error_code error;
    const std::uintmax_t fileSize = std::filesystem::file_size(path, error);
    if (error || fileSize > maximumBytes || fileSize > static_cast<std::uintmax_t>(SIZE_MAX)) return false;
    if (IsCancelled(state)) return false;
    bytes.resize(static_cast<std::size_t>(fileSize));
    std::ifstream input(std::filesystem::path(path), std::ios::binary);
    if (!input) return false;
    constexpr std::size_t kChunk = 256u * 1024u;
    std::size_t offset = 0u;
    while (offset < bytes.size()) {
        if (IsCancelled(state)) return false;
        const std::size_t count = std::min(kChunk, bytes.size() - offset);
        input.read(reinterpret_cast<char*>(bytes.data() + offset), static_cast<std::streamsize>(count));
        if (!input || input.gcount() != static_cast<std::streamsize>(count)) return false;
        offset += count;
    }
    return true;
}

bool ReadHttpResponse(
    HINTERNET request,
    std::string& body,
    const std::shared_ptr<TencentOcrClient::RequestState>& state,
    DWORD& statusCode,
    DWORD& networkError) {
    statusCode = 0u;
    networkError = ERROR_SUCCESS;
    DWORD statusSize = sizeof(statusCode);
    if (!WinHttpQueryHeaders(
            request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX)) {
        networkError = GetLastError();
        return false;
    }
    body.clear();
    for (;;) {
        if (IsCancelled(state)) {
            networkError = ERROR_WINHTTP_OPERATION_CANCELLED;
            return false;
        }
        DWORD available = 0u;
        if (!WinHttpQueryDataAvailable(request, &available)) {
            networkError = GetLastError();
            return false;
        }
        if (available == 0u) return true;
        if (body.size() + available > kMaximumResponseBytes) {
            networkError = ERROR_NOT_ENOUGH_MEMORY;
            return false;
        }
        const std::size_t oldSize = body.size();
        body.resize(oldSize + available);
        DWORD read = 0u;
        if (!WinHttpReadData(request, body.data() + oldSize, available, &read)) {
            networkError = GetLastError();
            body.resize(oldSize);
            return false;
        }
        body.resize(oldSize + read);
        if (read == 0u) return true;
    }
}

OcrResult ParseResponse(
    DWORD httpStatus,
    std::string_view body) {
    try {
        JsonValue root;
        if (!ParseJsonDocument(body, root) ||
            root.type != JsonValue::Type::Object) {
            return MakeError(OcrErrorKind::InvalidResponse, L"InvalidResponse",
                L"腾讯云 OCR 响应不是有效的 JSON 响应。");
        }
        std::wstring requestId;
        if (const JsonValue* request = FindJsonMember(root, "RequestId")) {
            if (request->type != JsonValue::Type::String) {
                return MakeError(OcrErrorKind::InvalidResponse, L"InvalidResponse",
                    L"腾讯云 OCR 响应的 RequestId 格式错误。");
            }
            requestId = WideFromUtf8(request->string);
        }
        const JsonValue* response = FindJsonMember(root, "Response");
        if (!response || response->type != JsonValue::Type::Object) {
            return MakeError(OcrErrorKind::InvalidResponse, L"InvalidResponse",
                L"腾讯云 OCR 响应缺少有效的 Response 对象。");
        }
        if (const JsonValue* error = FindJsonMember(*response, "Error")) {
            if (error->type != JsonValue::Type::Object) {
                return MakeError(OcrErrorKind::InvalidResponse, L"InvalidResponse",
                    L"腾讯云 OCR 的 Response.Error 结构错误。");
            }
            const JsonValue* code = FindJsonMember(*error, "Code");
            const JsonValue* message = FindJsonMember(*error, "Message");
            if (!code || !message || code->type != JsonValue::Type::String ||
                message->type != JsonValue::Type::String) {
                return MakeError(OcrErrorKind::InvalidResponse, L"InvalidResponse",
                    L"腾讯云 OCR 错误响应缺少 Code 或 Message。");
            }
            OcrResult result = MakeError(ApiErrorKind(code->string, message->string),
                WideFromUtf8(code->string), WideFromUtf8(message->string));
            result.requestId = std::move(requestId);
            return result;
        }
        if (httpStatus < 200u || httpStatus >= 300u) {
            OcrResult result = MakeError(
                OcrErrorKind::Http, L"HTTP_" + std::to_wstring(httpStatus),
                L"腾讯云 OCR 返回 HTTP 错误。");
            result.requestId = std::move(requestId);
            return result;
        }
        const JsonValue* detections = FindJsonMember(*response, "TextDetections");
        if (!detections || detections->type != JsonValue::Type::Array) {
            return MakeError(OcrErrorKind::InvalidResponse, L"InvalidResponse",
                L"腾讯云 OCR 响应缺少 TextDetections 数组。");
        }
        OcrResult result;
        result.success = true;
        result.errorKind = OcrErrorKind::None;
        result.requestId = std::move(requestId);
        for (const JsonValue& detection : detections->array) {
            if (detection.type != JsonValue::Type::Object) {
                return MakeError(OcrErrorKind::InvalidResponse, L"InvalidResponse",
                    L"腾讯云 OCR 的 TextDetections 项结构错误。");
            }
            const JsonValue* detectedText = FindJsonMember(detection, "DetectedText");
            if (!detectedText || detectedText->type != JsonValue::Type::String) {
                return MakeError(OcrErrorKind::InvalidResponse, L"InvalidResponse",
                    L"腾讯云 OCR 的 DetectedText 字段缺失。");
            }
            const std::wstring line = WideFromUtf8(detectedText->string);
            if (line.empty() && !detectedText->string.empty()) {
                return MakeError(OcrErrorKind::InvalidResponse, L"InvalidResponse",
                    L"腾讯云 OCR 的 DetectedText 不是有效 UTF-8。");
            }
            result.lines.push_back(line);
        }
        for (std::size_t index = 0u; index < result.lines.size(); ++index) {
            if (index != 0u) result.text += L"\r\n";
            result.text += result.lines[index];
        }
        return result;
    } catch (...) {
        return MakeError(OcrErrorKind::InvalidResponse, L"InvalidResponse",
            L"腾讯云 OCR 响应解析失败。");
    }
}

}  // namespace

std::wstring NormalizeOcrLineBreaks(const std::wstring& text) {
    std::wstring normalized;
    normalized.reserve(text.size() + text.size() / 16u);
    for (std::size_t index = 0u; index < text.size(); ++index) {
        const wchar_t character = text[index];
        if (character == L'\r') {
            normalized += L"\r\n";
            if (index + 1u < text.size() && text[index + 1u] == L'\n') ++index;
        } else if (character == L'\n') {
            normalized += L"\r\n";
        } else {
            normalized.push_back(character);
        }
    }
    return normalized;
}

OcrResult ParseTencentOcrResponseForTesting(
    std::uint32_t httpStatus,
    std::string_view body) {
    return ParseResponse(static_cast<DWORD>(httpStatus), body);
}

TencentOcrClient::TencentOcrClient() = default;

TencentOcrClient::~TencentOcrClient() {
    cancelAllAndJoin();
}

void TencentOcrClient::setCredentials(TencentOcrCredentials credentials) {
    std::lock_guard<std::mutex> lock(mutex_);
    credentials_ = std::move(credentials);
}

void TencentOcrClient::setTimeout(std::uint32_t timeoutMs) {
    std::lock_guard<std::mutex> lock(mutex_);
    timeoutMs_ = std::clamp<std::uint32_t>(timeoutMs, 1000u, 120000u);
}

std::uint64_t TencentOcrClient::recognizeGeneral(
    const std::wstring& imagePath,
    Completion completion) {
    reapFinished();
    auto state = std::make_shared<RequestState>();
    TencentOcrCredentials credentials;
    std::uint32_t timeoutMs = 8000u;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        state->id = nextRequestId_++;
        credentials = credentials_;
        timeoutMs = timeoutMs_;
    }
    const std::uint64_t requestId = state->id;
    std::thread worker([state, requestId, imagePath, credentials = std::move(credentials), timeoutMs,
        completion = std::move(completion)]() mutable {
        OcrResult result;
        try {
            result = TencentOcrClient::recognizeGeneralSync(imagePath, credentials, timeoutMs, state);
            // A WinHTTP request can become stuck without producing a useful
            // response.  Retry exactly once after the eight-second attempt
            // timeout, using a newly generated timestamp/signature.  Keep the
            // same RequestState so cancellation still aborts both attempts and
            // the UI receives one terminal completion callback.
            const bool transientTransportFailure =
                result.errorKind == OcrErrorKind::Timeout ||
                (result.errorKind == OcrErrorKind::Network &&
                 result.errorCode.rfind(L"WinHttp", 0u) == 0u);
            if (transientTransportFailure && !IsCancelled(state)) {
                // WinHTTP can report a cold DNS/TLS connection failure before
                // the system resolver/session is warm. A short worker-thread
                // backoff plus one fresh signed request removes the need for the
                // user to press OCR a second time without hiding persistent errors.
                Sleep(120u);
                result = TencentOcrClient::recognizeGeneralSync(imagePath, credentials, timeoutMs, state);
            }
        } catch (const std::bad_alloc&) {
            result = MakeError(OcrErrorKind::Internal, L"OutOfMemory", L"OCR 请求内存不足。");
        } catch (...) {
            result = MakeError(OcrErrorKind::Internal, L"InternalError", L"OCR 请求发生未处理错误。");
        }
        if (state->cancelled.load(std::memory_order_acquire)) {
            result = MakeError(OcrErrorKind::Cancelled, L"Cancelled", L"OCR 请求已取消。");
        }
        state->finished.store(true, std::memory_order_release);
        if (completion) completion(requestId, std::move(result));
    });
    PendingRequest pending{state, std::move(worker)};
    try {
        std::lock_guard<std::mutex> lock(mutex_);
        pending_.push_back(std::move(pending));
    } catch (...) {
        state->cancelled.store(true, std::memory_order_release);
        if (HINTERNET active = state->activeRequest.exchange(nullptr, std::memory_order_acq_rel)) {
            WinHttpCloseHandle(active);
        }
        if (pending.worker.joinable()) {
            CancelSynchronousIo(pending.worker.native_handle());
            pending.worker.join();
        }
        throw;
    }
    return requestId;
}

void TencentOcrClient::cancel(std::uint64_t requestId) {
    std::shared_ptr<RequestState> state;
    HANDLE thread = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& request : pending_) {
            if (request.state && request.state->id == requestId) {
                state = request.state;
                if (request.worker.joinable()) thread = request.worker.native_handle();
                break;
            }
        }
    }
    if (!state) return;
    state->cancelled.store(true, std::memory_order_release);
    if (HINTERNET request = state->activeRequest.exchange(nullptr, std::memory_order_acq_rel)) {
        WinHttpCloseHandle(request);
    }
    if (thread) CancelSynchronousIo(thread);
}

void TencentOcrClient::cancelAll() {
    std::vector<std::pair<std::shared_ptr<RequestState>, HANDLE>> requests;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        requests.reserve(pending_.size());
        for (auto& request : pending_) {
            requests.emplace_back(
                request.state,
                request.worker.joinable() ? request.worker.native_handle() : nullptr);
        }
    }
    for (auto& request : requests) {
        if (!request.first) continue;
        request.first->cancelled.store(true, std::memory_order_release);
        if (HINTERNET active = request.first->activeRequest.exchange(nullptr, std::memory_order_acq_rel)) {
            WinHttpCloseHandle(active);
        }
        if (request.second) CancelSynchronousIo(request.second);
    }
}


void TencentOcrClient::cancelAllAndJoin() {
    cancelAll();
    std::vector<PendingRequest> pending;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        pending.swap(pending_);
    }
    for (auto& request : pending) {
        if (request.worker.joinable()) request.worker.join();
    }
}

void TencentOcrClient::reapFinished() {
    std::vector<std::thread> finished;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto iterator = pending_.begin(); iterator != pending_.end();) {
            if (iterator->state && iterator->state->finished.load(std::memory_order_acquire)) {
                finished.emplace_back(std::move(iterator->worker));
                iterator = pending_.erase(iterator);
            } else {
                ++iterator;
            }
        }
    }
    for (auto& worker : finished) {
        if (worker.joinable()) worker.join();
    }
}

bool TencentOcrClient::isSupportedImagePath(const std::wstring& imagePath) noexcept {
    const std::wstring extension = Lower(std::filesystem::path(imagePath).extension().wstring());
    return extension == L".jpg" || extension == L".jpeg" || extension == L".jpe" ||
        extension == L".jfif" || extension == L".png" || extension == L".bmp" ||
        extension == L".dib" || extension == L".pdf";
}

OcrResult TencentOcrClient::recognizeGeneralSync(
    const std::wstring& imagePath,
    const TencentOcrCredentials& credentials,
    std::uint32_t timeoutMs,
    const std::shared_ptr<RequestState>& state) {
    if (IsCancelled(state)) return MakeError(OcrErrorKind::Cancelled, L"Cancelled", L"OCR 请求已取消。");
    if (imagePath.empty()) return MakeError(OcrErrorKind::UnsupportedFormat, L"EmptyPath", L"当前没有可识别的图片。");
    if (!isSupportedImagePath(imagePath)) {
        return MakeError(OcrErrorKind::UnsupportedFormat, L"UnsupportedFormat",
            L"腾讯云通用 OCR 仅接受 PNG、JPG、JPEG、BMP 或单页 PDF；当前文件格式不支持。");
    }
    if (!credentials.complete()) {
        return MakeError(OcrErrorKind::CredentialsMissing, L"CredentialsMissing",
            L"未配置腾讯云 SecretId / SecretKey。请先完成 OCR 配置。");
    }

    std::vector<unsigned char> bytes;
    const std::size_t maximumRawBytes = (kMaximumBase64Bytes / 4u) * 3u;
    if (!ReadFileBytes(imagePath, bytes, maximumRawBytes, state)) {
        if (IsCancelled(state)) return MakeError(OcrErrorKind::Cancelled, L"Cancelled", L"OCR 请求已取消。");
        std::error_code error;
        const std::uintmax_t fileSize = std::filesystem::file_size(imagePath, error);
        if (!error && fileSize > maximumRawBytes) {
            return MakeError(OcrErrorKind::ImageTooLarge, L"ImageTooLarge",
                L"图片经 Base64 编码后超过腾讯云 OCR 的 10 MB 限制。");
        }
        return MakeError(OcrErrorKind::Network, L"FileReadFailed", L"无法读取当前图片文件。");
    }
    if (IsCancelled(state)) return MakeError(OcrErrorKind::Cancelled, L"Cancelled", L"OCR 请求已取消。");
    if (bytes.empty()) {
        return MakeError(OcrErrorKind::UnsupportedFormat, L"EmptyImage", L"当前图片文件为空，无法识别。");
    }
    const std::string base64 = Base64Encode(bytes);
    if (base64.empty()) {
        return MakeError(OcrErrorKind::Internal, L"Base64EncodeFailed", L"OCR 图片编码失败。");
    }
    if (base64.size() > kMaximumBase64Bytes) {
        return MakeError(OcrErrorKind::ImageTooLarge, L"ImageTooLarge",
            L"图片经 Base64 编码后超过腾讯云 OCR 的 10 MB 限制。");
    }
    if (IsCancelled(state)) return MakeError(OcrErrorKind::Cancelled, L"Cancelled", L"OCR 请求已取消。");
    const bool isPdf = Lower(std::filesystem::path(imagePath).extension().wstring()) == L".pdf";
    const std::string body = BuildRequestBody(base64, isPdf);
    const std::int64_t timestamp = static_cast<std::int64_t>(std::time(nullptr));
    std::string authorization;
    if (!BuildTencentOcrAuthorization(
            credentials, kHost, kAction, kVersion, kService, timestamp, body, authorization)) {
        return MakeError(OcrErrorKind::Internal, L"SignatureBuildFailed", L"无法生成腾讯云 OCR 请求签名。");
    }

    HINTERNET session = WinHttpOpen(
        L"Qiewer/" QIEWER_VERSION_WIDE, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) {
        const DWORD error = GetLastError();
        return MakeError(error == ERROR_WINHTTP_TIMEOUT ? OcrErrorKind::Timeout : OcrErrorKind::Network,
            L"WinHttpOpen", L"无法初始化 Windows 网络请求。");
    }
    const int timeout = static_cast<int>(std::clamp<std::uint32_t>(timeoutMs, 1000u, 120000u));
    WinHttpSetTimeouts(session, timeout, timeout, timeout, timeout);
    HINTERNET connect = WinHttpConnect(session, L"ocr.tencentcloudapi.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!connect) {
        const DWORD error = GetLastError();
        WinHttpCloseHandle(session);
        return MakeError(
            error == ERROR_WINHTTP_TIMEOUT ? OcrErrorKind::Timeout : OcrErrorKind::Network,
            L"WinHttpConnect", L"无法连接腾讯云 OCR 服务。");
    }
    HINTERNET request = WinHttpOpenRequest(
        connect, L"POST", L"/", nullptr, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!request) {
        WinHttpCloseHandle(connect);
        WinHttpCloseHandle(session);
        return MakeError(OcrErrorKind::Network, L"WinHttpOpenRequest", L"无法创建腾讯云 OCR 请求。");
    }
    state->activeRequest.store(request, std::memory_order_release);
    if (IsCancelled(state)) {
        if (state->activeRequest.exchange(nullptr, std::memory_order_acq_rel)) WinHttpCloseHandle(request);
        WinHttpCloseHandle(connect);
        WinHttpCloseHandle(session);
        return MakeError(OcrErrorKind::Cancelled, L"Cancelled", L"OCR 请求已取消。");
    }

    const std::wstring headers =
        L"Content-Type: application/json\r\n"
        L"X-TC-Action: " + WideFromAscii(kAction) + L"\r\n"
        L"X-TC-Version: " + WideFromAscii(kVersion) + L"\r\n"
        L"X-TC-Timestamp: " + std::to_wstring(timestamp) + L"\r\n"
        L"Authorization: " + WideFromAscii(authorization) + L"\r\n";
    DWORD networkError = ERROR_SUCCESS;
    BOOL sent = WinHttpSendRequest(
        request, headers.c_str(), static_cast<DWORD>(-1L),
        const_cast<char*>(body.data()), static_cast<DWORD>(body.size()),
        static_cast<DWORD>(body.size()), 0);
    if (!sent) {
        networkError = GetLastError();
    } else {
        sent = WinHttpReceiveResponse(request, nullptr);
        if (!sent) networkError = GetLastError();
    }
    std::string responseBody;
    DWORD statusCode = 0u;
    const bool received = sent && ReadHttpResponse(request, responseBody, state, statusCode, networkError);
    if (HINTERNET active = state->activeRequest.exchange(nullptr, std::memory_order_acq_rel)) {
        WinHttpCloseHandle(active);
    }
    WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);
    if (!received) {
        if (IsCancelled(state) || networkError == ERROR_WINHTTP_OPERATION_CANCELLED ||
            networkError == ERROR_OPERATION_ABORTED) {
            return MakeError(OcrErrorKind::Cancelled, L"Cancelled", L"OCR 请求已取消。");
        }
        if (networkError == ERROR_WINHTTP_TIMEOUT) {
            return MakeError(OcrErrorKind::Timeout, L"Timeout", L"腾讯云 OCR 请求超时。");
        }
        if (networkError == ERROR_NOT_ENOUGH_MEMORY) {
            return MakeError(OcrErrorKind::Internal, L"ResponseTooLarge", L"腾讯云 OCR 响应过大。");
        }
        return MakeError(OcrErrorKind::Network, L"WinHttpError", L"腾讯云 OCR 网络请求失败。");
    }
    return ParseResponse(statusCode, responseBody);
}

}  // namespace fasticc::ocr
