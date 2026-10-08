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

namespace {

class Fnv1a64 final {
public:
    void AddByte(std::uint8_t value) noexcept {
        value_ ^= value;
        value_ *= 1099511628211ull;
    }

    void AddU64(std::uint64_t value) noexcept {
        for (unsigned int shift = 0u; shift < 64u; shift += 8u) {
            AddByte(static_cast<std::uint8_t>(value >> shift));
        }
    }

    void AddBytes(const std::vector<BYTE>& bytes) noexcept {
        AddU64(static_cast<std::uint64_t>(bytes.size()));
        for (const BYTE value : bytes) AddByte(value);
    }

    std::uint64_t Finish() const noexcept { return value_; }

private:
    std::uint64_t value_ = 1469598103934665603ull;
};

bool HasAnimationPayload(const DecodedImage& image) noexcept {
    return !image.animationSrgbFrames.empty() || !image.animationDisplayFrames.empty() ||
        !image.animationDelaysMs.empty();
}

std::uint64_t DecodedImageFingerprint(
    const std::shared_ptr<const DecodedImage>& image) noexcept {
    if (!image) return 0u;
    Fnv1a64 fingerprint;
    fingerprint.AddU64(image->width);
    fingerprint.AddU64(image->height);
    fingerprint.AddU64(image->sourceWidth);
    fingerprint.AddU64(image->sourceHeight);
    fingerprint.AddBytes(image->srgbPixels);
    fingerprint.AddBytes(image->displayPixels);
    return fingerprint.Finish();
}

std::shared_ptr<const DecodedImage> FreezeDecodedImage(
    const std::shared_ptr<const DecodedImage>& source) {
    return source ? std::make_shared<const DecodedImage>(*source) : nullptr;
}

std::size_t DecodedImageByteSize(
    const std::shared_ptr<const DecodedImage>& image) noexcept {
    if (!image) return 0u;
    return image->srgbPixels.size() + image->displayPixels.size();
}

std::size_t RestoreArtifactByteSize(
    const std::shared_ptr<const DecodedImage>& luminance,
    const std::shared_ptr<const DecodedImage>& color) noexcept {
    const std::size_t luminanceBytes = DecodedImageByteSize(luminance);
    if (luminance.get() == color.get()) return luminanceBytes;
    return luminanceBytes + DecodedImageByteSize(color);
}

} // namespace

std::shared_ptr<const RestoreArtifact> RestoreArtifactCache::Find(
    const RestoreArtifactKey& key) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto keyIt = idByKey_.find(key);
    if (keyIt == idByKey_.end()) return {};
    const auto it = artifactsById_.find(keyIt->second);
    if (it == artifactsById_.end() || !it->second.artifact.luminance || !it->second.artifact.color) return {};
    it->second.lastUse = ++useCounter_;
    return std::make_shared<RestoreArtifact>(it->second.artifact);
}

std::shared_ptr<const RestoreArtifact> RestoreArtifactCache::Find(
    const RestoreArtifactRef& ref) const {
    if (!ref.Valid()) return {};
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = artifactsById_.find(ref.artifactId);
    if (it == artifactsById_.end() || !it->second.artifact.luminance || !it->second.artifact.color ||
        !RestoreArtifactSemanticEqual(it->second.artifact.ref, ref)) return {};
    it->second.lastUse = ++useCounter_;
    return std::make_shared<RestoreArtifact>(it->second.artifact);
}

RestoreArtifactRef RestoreArtifactCache::Store(
    const RestoreArtifactKey& key,
    std::shared_ptr<const DecodedImage> luminance,
    std::shared_ptr<const DecodedImage> color,
    bool* determinismMismatch) {
    if (determinismMismatch) *determinismMismatch = false;
    // Restore artifacts are static-image payloads. Animation frames belong to
    // the sequence owner and cannot be silently omitted from this cache.
    if (!luminance || !color || HasAnimationPayload(*luminance) || HasAnimationPayload(*color)) return {};

    const std::uint64_t luminanceFingerprint = DecodedImageFingerprint(luminance);
    const std::uint64_t colorFingerprint = DecodedImageFingerprint(color);
    const auto findExisting = [&]() -> RestoreArtifactRef {
        const auto existingKey = idByKey_.find(key);
        if (existingKey == idByKey_.end()) return {};
        const auto existing = artifactsById_.find(existingKey->second);
        if (existing == artifactsById_.end()) {
            idByKey_.erase(existingKey);
            return {};
        }
        if (determinismMismatch &&
            (existing->second.luminanceFingerprint != luminanceFingerprint ||
             existing->second.colorFingerprint != colorFingerprint)) {
            *determinismMismatch = true;
        }
        // A semantic key is canonical. Never replace pixels behind a live id.
        existing->second.lastUse = ++useCounter_;
        return existing->second.artifact.ref;
    };

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (const auto existing = findExisting(); existing.Valid()) return existing;
    }

    // Copy outside the cache lock: a large artifact must not block Find/Trim.
    const auto frozenLuminance = FreezeDecodedImage(luminance);
    const auto frozenColor = luminance.get() == color.get()
        ? frozenLuminance : FreezeDecodedImage(color);
    if (!frozenLuminance || !frozenColor) return {};

    std::lock_guard<std::mutex> lock(mutex_);
    if (const auto existing = findExisting(); existing.Valid()) return existing;

    Entry entry;
    entry.artifact.ref = RestoreArtifactRef{
        nextArtifactId_++,
        key.sourceIdentity,
        key.sourceRevision,
        key.engineVersion,
        key.inputColorContractVersion,
        0u};
    entry.artifact.ref.renderSignature =
        (static_cast<std::uint64_t>(key.correctionStrengthQ) << 32u) ^
        (static_cast<std::uint64_t>(key.saturationStrengthQ) << 16u) ^
        static_cast<std::uint64_t>(key.denoiseStrengthQ);
    entry.artifact.luminance = frozenLuminance;
    entry.artifact.color = frozenColor;
    entry.byteSize = RestoreArtifactByteSize(entry.artifact.luminance, entry.artifact.color);
    entry.lastUse = ++useCounter_;
    entry.luminanceFingerprint = luminanceFingerprint;
    entry.colorFingerprint = colorFingerprint;
    const auto artifactId = entry.artifact.ref.artifactId;
    usageBytes_ += entry.byteSize;
    idByKey_.emplace(key, artifactId);
    artifactsById_.emplace(artifactId, std::move(entry));
    TrimToBytesLocked(budgetBytes_);
    const auto stored = artifactsById_.find(artifactId);
    return stored == artifactsById_.end() ? RestoreArtifactRef{} : stored->second.artifact.ref;
}

void RestoreArtifactCache::Clear() noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    artifactsById_.clear();
    idByKey_.clear();
    usageBytes_ = 0u;
}

void RestoreArtifactCache::Trim(std::size_t maximumEntries) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    while (artifactsById_.size() > maximumEntries) {
        auto victim = artifactsById_.begin();
        for (auto it = artifactsById_.begin(); it != artifactsById_.end(); ++it) {
            if (it->second.lastUse < victim->second.lastUse) victim = it;
        }
        usageBytes_ = usageBytes_ >= victim->second.byteSize
            ? usageBytes_ - victim->second.byteSize : 0u;
        for (auto keyIt = idByKey_.begin(); keyIt != idByKey_.end();) {
            if (keyIt->second == victim->first) keyIt = idByKey_.erase(keyIt);
            else ++keyIt;
        }
        artifactsById_.erase(victim);
    }
}

std::size_t RestoreArtifactCache::TrimToBytesLocked(std::size_t maximumBytes) noexcept {
    while (usageBytes_ > maximumBytes && artifactsById_.size() > 1u) {
        auto victim = artifactsById_.begin();
        for (auto it = artifactsById_.begin(); it != artifactsById_.end(); ++it) {
            if (it->second.lastUse < victim->second.lastUse) victim = it;
        }
        usageBytes_ = usageBytes_ >= victim->second.byteSize
            ? usageBytes_ - victim->second.byteSize : 0u;
        for (auto keyIt = idByKey_.begin(); keyIt != idByKey_.end();) {
            if (keyIt->second == victim->first) keyIt = idByKey_.erase(keyIt);
            else ++keyIt;
        }
        artifactsById_.erase(victim);
    }
    return usageBytes_;
}

std::size_t RestoreArtifactCache::TrimToBytes(std::size_t maximumBytes) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return TrimToBytesLocked(maximumBytes);
}

std::size_t RestoreArtifactCache::UsageBytes() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return usageBytes_;
}

std::size_t RestoreArtifactCache::BudgetBytes() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return budgetBytes_;
}

void RestoreArtifactCache::SetBudgetBytes(std::size_t budgetBytes) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    budgetBytes_ = budgetBytes;
    TrimToBytesLocked(budgetBytes_);
}

std::size_t RestoreArtifactCache::Size() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return artifactsById_.size();
}

} // namespace fasticc
