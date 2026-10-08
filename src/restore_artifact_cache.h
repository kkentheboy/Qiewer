#pragma once

#include "auto_optimize.h"
#include "image_types.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace fasticc {

struct RestoreArtifactKey {
    std::uint64_t sourceIdentity = 0u;
    std::uint64_t sourceRevision = 0u;
    std::uint32_t engineVersion = 0u;
    std::uint32_t correctionStrengthQ = 0u;
    std::uint32_t saturationStrengthQ = 0u;
    std::uint32_t denoiseStrengthQ = 0u;
    std::uint32_t inputColorContractVersion = 1u;

    bool operator==(const RestoreArtifactKey& other) const noexcept;
};

struct RestoreArtifact {
    RestoreArtifactRef ref{};
    std::shared_ptr<const DecodedImage> luminance;
    std::shared_ptr<const DecodedImage> color;
};

class RestoreArtifactCache final {
public:
    RestoreArtifactCache() = default;
    RestoreArtifactCache(const RestoreArtifactCache&) = delete;
    RestoreArtifactCache& operator=(const RestoreArtifactCache&) = delete;

    static RestoreArtifactKey MakeKey(
        std::uint64_t sourceIdentity,
        std::uint64_t sourceRevision,
        std::uint32_t engineVersion,
        float correctionStrength,
        float saturationStrength,
        float denoiseStrength,
        std::uint32_t inputColorContractVersion = 1u) noexcept;

    std::shared_ptr<const RestoreArtifact> Find(const RestoreArtifactKey& key) const;
    std::shared_ptr<const RestoreArtifact> Find(const RestoreArtifactRef& ref) const;
    RestoreArtifactRef Store(
        const RestoreArtifactKey& key,
        std::shared_ptr<const DecodedImage> luminance,
        std::shared_ptr<const DecodedImage> color,
        bool* determinismMismatch = nullptr);
    void Clear() noexcept;
    void Trim(std::size_t maximumEntries = 8u) noexcept;
    std::size_t TrimToBytes(std::size_t maximumBytes) noexcept;
    std::size_t UsageBytes() const noexcept;
    std::size_t BudgetBytes() const noexcept;
    void SetBudgetBytes(std::size_t budgetBytes) noexcept;
    std::size_t Size() const noexcept;

private:
    struct KeyHash {
        std::size_t operator()(const RestoreArtifactKey& key) const noexcept;
    };
    struct Entry {
        RestoreArtifact artifact;
        std::size_t byteSize = 0u;
        std::uint64_t lastUse = 0u;
        std::uint64_t luminanceFingerprint = 0u;
        std::uint64_t colorFingerprint = 0u;
    };

    std::size_t TrimToBytesLocked(std::size_t maximumBytes) noexcept;

    mutable std::mutex mutex_;
    mutable std::unordered_map<std::uint64_t, Entry> artifactsById_;
    std::unordered_map<RestoreArtifactKey, std::uint64_t, KeyHash> idByKey_;
    std::size_t usageBytes_ = 0u;
    std::size_t budgetBytes_ = 128u * 1024u * 1024u;
    std::uint64_t nextArtifactId_ = 1u;
    mutable std::uint64_t useCounter_ = 0u;
};

} // namespace fasticc
