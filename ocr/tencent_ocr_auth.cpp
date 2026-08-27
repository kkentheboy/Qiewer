#include "tencent_ocr_auth.h"

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <array>
#include <ctime>
#include <limits>
#include <vector>

namespace fasticc::ocr {
namespace {

using Byte = unsigned char;
using Digest = std::array<Byte, 32>;

bool WideEnvironmentValue(const wchar_t* name, std::wstring& value) {
    value.clear();
    const DWORD required = GetEnvironmentVariableW(name, nullptr, 0);
    if (required == 0) return false;
    std::vector<wchar_t> buffer(static_cast<std::size_t>(required));
    const DWORD written = GetEnvironmentVariableW(name, buffer.data(), required);
    if (written == 0 || written >= required) return false;
    value.assign(buffer.data(), written);
    return !value.empty();
}

bool WideToUtf8(std::wstring_view value, std::string& output) {
    output.clear();
    if (value.empty()) return true;
    if (value.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) return false;
    const int sourceLength = static_cast<int>(value.size());
    const int required = WideCharToMultiByte(
        CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), sourceLength,
        nullptr, 0, nullptr, nullptr);
    if (required <= 0) return false;
    output.resize(static_cast<std::size_t>(required));
    return WideCharToMultiByte(
        CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), sourceLength,
        output.data(), required, nullptr, nullptr) == required;
}

bool BCryptHash(
    std::string_view input,
    const Byte* key,
    std::size_t keySize,
    bool hmac,
    Digest& digest) {
    digest.fill(0);
    if (input.size() > static_cast<std::size_t>(ULONG_MAX) ||
        keySize > static_cast<std::size_t>(ULONG_MAX)) {
        return false;
    }

    BCRYPT_ALG_HANDLE algorithm = nullptr;
    const ULONG flags = hmac ? BCRYPT_ALG_HANDLE_HMAC_FLAG : 0u;
    NTSTATUS status = BCryptOpenAlgorithmProvider(
        &algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, flags);
    if (status < 0) return false;

    ULONG objectSize = 0;
    ULONG propertySize = 0;
    status = BCryptGetProperty(
        algorithm, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objectSize),
        sizeof(objectSize), &propertySize, 0);
    if (status >= 0) {
        ULONG hashLength = 0;
        status = BCryptGetProperty(
            algorithm, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&hashLength),
            sizeof(hashLength), &propertySize, 0);
        if (status >= 0 && hashLength != digest.size()) {
            BCryptCloseAlgorithmProvider(algorithm, 0);
            return false;
        }
    }
    if (status < 0 || objectSize == 0) {
        BCryptCloseAlgorithmProvider(algorithm, 0);
        return false;
    }

    std::vector<Byte> object(objectSize);
    BCRYPT_HASH_HANDLE hash = nullptr;
    status = BCryptCreateHash(
        algorithm, &hash, object.data(), objectSize,
        const_cast<PUCHAR>(key), static_cast<ULONG>(keySize), 0);
    if (status >= 0 && !input.empty()) {
        status = BCryptHashData(
            hash, reinterpret_cast<PUCHAR>(const_cast<char*>(input.data())),
            static_cast<ULONG>(input.size()), 0);
    }
    if (status >= 0) {
        status = BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0);
    }
    if (hash) BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(algorithm, 0);
    SecureZeroMemory(object.data(), object.size());
    return status >= 0;
}

bool Sha256Hex(std::string_view input, std::string& output) {
    Digest digest{};
    if (!BCryptHash(input, nullptr, 0, false, digest)) return false;
    static constexpr char digits[] = "0123456789abcdef";
    output.clear();
    output.reserve(digest.size() * 2u);
    for (Byte byte : digest) {
        output.push_back(digits[(byte >> 4u) & 0x0Fu]);
        output.push_back(digits[byte & 0x0Fu]);
    }
    return true;
}

bool HmacSha256(std::string_view key, std::string_view input, Digest& output) {
    return BCryptHash(
        input, reinterpret_cast<const Byte*>(key.data()), key.size(), true, output);
}

std::string Hex(const Digest& digest) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(digest.size() * 2u);
    for (Byte byte : digest) {
        result.push_back(digits[(byte >> 4u) & 0x0Fu]);
        result.push_back(digits[byte & 0x0Fu]);
    }
    return result;
}

bool UtcDate(std::int64_t timestamp, std::string& date) {
    const std::time_t raw = static_cast<std::time_t>(timestamp);
    std::tm utc{};
    const errno_t gmtimeStatus = gmtime_s(&utc, &raw);
    if (gmtimeStatus != 0) return false;
    char buffer[11]{};
    const std::size_t length = std::strftime(buffer, sizeof(buffer), "%Y-%m-%d", &utc);
    if (length != 10) return false;
    date.assign(buffer, 10);
    return true;
}

}  // namespace

bool EnvironmentTencentOcrCredentialStore::load(TencentOcrCredentials& credentials) const {
    TencentOcrCredentials loaded;
    if (!WideEnvironmentValue(L"QIEWER_TENCENT_SECRET_ID", loaded.secretId) ||
        !WideEnvironmentValue(L"QIEWER_TENCENT_SECRET_KEY", loaded.secretKey)) {
        return false;
    }
    credentials = std::move(loaded);
    return true;
}

bool BuildTencentOcrAuthorization(
    const TencentOcrCredentials& credentials,
    std::string_view host,
    std::string_view action,
    std::string_view version,
    std::string_view service,
    std::int64_t timestamp,
    std::string_view payload,
    std::string& authorization) {
    authorization.clear();
    if (!credentials.complete() || host.empty() || action.empty() ||
        version.empty() || service.empty() || timestamp <= 0) {
        return false;
    }

    std::string secretId;
    std::string secretKey;
    if (!WideToUtf8(credentials.secretId, secretId) ||
        !WideToUtf8(credentials.secretKey, secretKey) ||
        secretId.empty() || secretKey.empty()) {
        return false;
    }
    std::string date;
    if (!UtcDate(timestamp, date)) return false;

    std::string payloadHash;
    if (!Sha256Hex(payload, payloadHash)) return false;
    const std::string canonicalHeaders =
        "content-type:application/json\n" +
        std::string("host:") + std::string(host) + "\n";
    constexpr std::string_view signedHeaders = "content-type;host";
    const std::string canonicalRequest =
        "POST\n/\n\n" + canonicalHeaders + "\n" +
        std::string(signedHeaders) + "\n" + payloadHash;

    std::string canonicalRequestHash;
    if (!Sha256Hex(canonicalRequest, canonicalRequestHash)) return false;
    const std::string credentialScope =
        date + "/" + std::string(service) + "/tc3_request";
    const std::string stringToSign =
        "TC3-HMAC-SHA256\n" + std::to_string(timestamp) + "\n" +
        credentialScope + "\n" + canonicalRequestHash;

    Digest secretDate{};
    Digest secretService{};
    Digest secretSigning{};
    Digest signature{};
    if (!HmacSha256("TC3" + secretKey, date, secretDate) ||
        !HmacSha256(std::string_view(reinterpret_cast<const char*>(secretDate.data()), secretDate.size()),
            service, secretService) ||
        !HmacSha256(std::string_view(reinterpret_cast<const char*>(secretService.data()), secretService.size()),
            "tc3_request", secretSigning) ||
        !HmacSha256(std::string_view(reinterpret_cast<const char*>(secretSigning.data()), secretSigning.size()),
            stringToSign, signature)) {
        SecureZeroMemory(secretDate.data(), secretDate.size());
        SecureZeroMemory(secretService.data(), secretService.size());
        SecureZeroMemory(secretSigning.data(), secretSigning.size());
        SecureZeroMemory(signature.data(), signature.size());
        SecureZeroMemory(secretKey.data(), secretKey.size());
        return false;
    }

    authorization =
        "TC3-HMAC-SHA256 Credential=" + secretId + "/" + credentialScope +
        ", SignedHeaders=" + std::string(signedHeaders) +
        ", Signature=" + Hex(signature);
    SecureZeroMemory(secretDate.data(), secretDate.size());
    SecureZeroMemory(secretService.data(), secretService.size());
    SecureZeroMemory(secretSigning.data(), secretSigning.size());
    SecureZeroMemory(signature.data(), signature.size());
    SecureZeroMemory(secretKey.data(), secretKey.size());
    return true;
}

}  // namespace fasticc::ocr
