#include "restore_artifact_cache.h"

#include <algorithm>
#include <cmath>

namespace fasticc {

bool RestoreArtifactKey::operator==(const RestoreArtifactKey& other) const noexcept {
    return sourceIdentity == other.sourceIdentity && sourceRevision == other.sourceRevision &&
        engineVersion == other.engineVersion && correctionStrengthQ == other.correctionStrengthQ &&
        saturationStrengthQ == other.saturationStrengthQ && denoiseStrengthQ == other.denoiseStrengthQ &&
        inputColorContractVersion == other.inputColorContractVersion;
}

RestoreArtifactKey RestoreArtifactCache::MakeKey(
    std::uint64_t sourceIdentity,
    std::uint64_t sourceRevision,
    std::uint32_t engineVersion,
    float correctionStrength,
    float saturationStrength,
    float denoiseStrength,
    std::uint32_t inputColorContractVersion) noexcept {
    return RestoreArtifactKey{
        sourceIdentity,
        sourceRevision,
        engineVersion,
        QuantizeStrength(correctionStrength),
        QuantizeStrength(saturationStrength),
        QuantizeStrength(denoiseStrength),
        inputColorContractVersion};
}

std::size_t RestoreArtifactCache::KeyHash::operator()(
    const RestoreArtifactKey& key) const noexcept {
    std::uint64_t hash = 1469598103934665603ull;
    const auto add = [&hash](const auto value) {
        const auto* bytes = reinterpret_cast<const std::uint8_t*>(&value);
        for (std::size_t i = 0u; i < sizeof(value); ++i) {
            hash ^= bytes[i];
            hash *= 1099511628211ull;
        }
    };
    add(key.sourceIdentity);
    add(key.sourceRevision);
    add(key.engineVersion);
    add(key.correctionStrengthQ);
    add(key.saturationStrengthQ);
    add(key.denoiseStrengthQ);
    add(key.inputColorContractVersion);
    return static_cast<std::size_t>(hash);
}

std::shared_ptr<const RestoreArtifact> RestoreArtifactCache::Find(
    const RestoreArtifactKey& key) const {
    const auto it = entries_.find(key);
    if (it == entries_.end() || !it->second.artifact.luminance || !it->second.artifact.color) return {};
    return std::make_shared<RestoreArtifact>(it->second.artifact);
}

RestoreArtifactRef RestoreArtifactCache::Store(
    const RestoreArtifactKey& key,
    std::shared_ptr<DecodedImage> luminance,
    std::shared_ptr<DecodedImage> color) {
    if (!luminance || !color) return {};
    Entry& entry = entries_[key];
    if (!entry.artifact.ref.Valid()) entry.artifact.ref.artifactId = nextArtifactId_++;
    entry.artifact.ref.sourceRevision = key.sourceRevision;
    entry.artifact.ref.engineVersion = key.engineVersion;
    entry.artifact.ref.renderSignature =
        (static_cast<std::uint64_t>(key.correctionStrengthQ) << 32u) ^
        (static_cast<std::uint64_t>(key.saturationStrengthQ) << 16u) ^
        static_cast<std::uint64_t>(key.denoiseStrengthQ);
    entry.artifact.luminance = std::move(luminance);
    entry.artifact.color = std::move(color);
    entry.lastUse = ++useCounter_;
    return entry.artifact.ref;
}

void RestoreArtifactCache::Clear() noexcept { entries_.clear(); }

void RestoreArtifactCache::Trim(std::size_t maximumEntries) noexcept {
    while (entries_.size() > maximumEntries) {
        auto victim = entries_.begin();
        for (auto it = entries_.begin(); it != entries_.end(); ++it) {
            if (it->second.lastUse < victim->second.lastUse) victim = it;
        }
        entries_.erase(victim);
    }
}

} // namespace fasticc
