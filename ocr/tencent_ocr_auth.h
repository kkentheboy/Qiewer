#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace fasticc::ocr {

struct TencentOcrCredentials {
    std::wstring secretId;
    std::wstring secretKey;

    bool complete() const noexcept {
        return !secretId.empty() && !secretKey.empty();
    }
};

// The client does not own a particular configuration format. Applications can
// provide INI, registry, DPAPI, or enterprise-managed storage independently.
class ITencentOcrCredentialStore {
public:
    virtual ~ITencentOcrCredentialStore() = default;
    virtual bool load(TencentOcrCredentials& credentials) const = 0;
};

// Small opt-in store for development and deployment scripts. It reads the
// credentials only when OCR is requested, never during Qiewer startup.
class EnvironmentTencentOcrCredentialStore final : public ITencentOcrCredentialStore {
public:
    bool load(TencentOcrCredentials& credentials) const override;
};

// Builds the API 3.0 TC3-HMAC-SHA256 Authorization header for a JSON POST.
// The service-specific caller supplies the exact payload and timestamp used by
// the request, so the signed bytes cannot drift from the transmitted body.
bool BuildTencentOcrAuthorization(
    const TencentOcrCredentials& credentials,
    std::string_view host,
    std::string_view action,
    std::string_view version,
    std::string_view service,
    std::int64_t timestamp,
    std::string_view payload,
    std::string& authorization);

}  // namespace fasticc::ocr
