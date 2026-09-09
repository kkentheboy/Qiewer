#pragma once

#include "auto_optimize.h"
#include "image_types.h"

#include <cstddef>
#include <cstdint>
#include <memory>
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
    std::shared_ptr<DecodedImage> luminance;
    std::shared_ptr<DecodedImage> color;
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
    RestoreArtifactRef Store(
        const RestoreArtifactKey& key,
        std::shared_ptr<DecodedImage> luminance,
        std::shared_ptr<DecodedImage> color);
    void Clear() noexcept;
    void Trim(std::size_t maximumEntries = 8u) noexcept;
    std::size_t Size() const noexcept { return entries_.size(); }

private:
    struct KeyHash {
        std::size_t operator()(const RestoreArtifactKey& key) const noexcept;
    };
    struct Entry {
        RestoreArtifact artifact;
        std::uint64_t lastUse = 0u;
    };

    std::unordered_map<RestoreArtifactKey, Entry, KeyHash> entries_;
    std::uint64_t nextArtifactId_ = 1u;
    std::uint64_t useCounter_ = 0u;
};

} // namespace fasticc
