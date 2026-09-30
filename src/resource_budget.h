#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace fasticc {

using ResourceBudgetOwnerId = std::uint64_t;

struct ResourcePressure {
    std::size_t usageBytes = 0u;
    std::size_t softQuotaBytes = 0u;
    std::size_t overageBytes = 0u;
};

struct ResourceBudgetOwnerRegistration {
    std::string name;
    std::size_t softQuotaBytes = 0u;
    std::function<std::size_t()> usageBytes;
    std::function<void(const ResourcePressure&)> reclaim;
};

struct ResourceBudgetSnapshot {
    ResourceBudgetOwnerId ownerId = 0u;
    std::string name;
    std::size_t usageBytes = 0u;
    std::size_t softQuotaBytes = 0u;

    bool OverSoftQuota() const noexcept {
        return softQuotaBytes != 0u && usageBytes > softQuotaBytes;
    }
};

class ResourceBudgetCoordinator final {
public:
    ResourceBudgetOwnerId RegisterOwner(ResourceBudgetOwnerRegistration registration) {
        std::lock_guard<std::mutex> lock(mutex_);
        const ResourceBudgetOwnerId id = nextOwnerId_++;
        owners_.emplace(id, OwnerState{std::move(registration), 0u});
        return id;
    }

    bool UnregisterOwner(ResourceBudgetOwnerId ownerId) {
        std::lock_guard<std::mutex> lock(mutex_);
        return owners_.erase(ownerId) != 0u;
    }

    bool UpdateSoftQuota(ResourceBudgetOwnerId ownerId, std::size_t softQuotaBytes) {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto found = owners_.find(ownerId);
        if (found == owners_.end()) return false;
        found->second.registration.softQuotaBytes = softQuotaBytes;
        return true;
    }

    bool ReportUsage(ResourceBudgetOwnerId ownerId, std::size_t usageBytes) {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto found = owners_.find(ownerId);
        if (found == owners_.end()) return false;
        found->second.observedUsageBytes = usageBytes;
        return true;
    }

    std::vector<ResourceBudgetSnapshot> RefreshUsage() {
        struct Sample {
            ResourceBudgetOwnerId ownerId = 0u;
            std::function<std::size_t()> usageBytes;
        };
        std::vector<Sample> samples;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            samples.reserve(owners_.size());
            for (const auto& item : owners_) {
                samples.push_back({item.first, item.second.registration.usageBytes});
            }
        }
        for (const auto& sample : samples) {
            if (!sample.usageBytes) continue;
            const std::size_t usage = sample.usageBytes();
            (void)ReportUsage(sample.ownerId, usage);
        }
        return Snapshot();
    }

    std::vector<ResourceBudgetSnapshot> Snapshot() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<ResourceBudgetSnapshot> snapshots;
        snapshots.reserve(owners_.size());
        for (const auto& item : owners_) {
            snapshots.push_back({
                item.first,
                item.second.registration.name,
                item.second.observedUsageBytes,
                item.second.registration.softQuotaBytes});
        }
        std::sort(snapshots.begin(), snapshots.end(), [](const auto& left, const auto& right) {
            return left.ownerId < right.ownerId;
        });
        return snapshots;
    }

    std::size_t RequestSoftReclaim() {
        // Owners are sampled first. Reclaim callbacks are copied while locked and
        // always invoked after unlocking so a callback may safely query/report/
        // unregister without deadlocking the coordinator. The coordinator never
        // deletes business objects or changes an owner's eviction policy itself.
        const auto snapshots = RefreshUsage();
        struct PendingReclaim {
            ResourcePressure pressure{};
            std::function<void(const ResourcePressure&)> callback;
        };
        std::vector<PendingReclaim> pending;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            for (const auto& snapshot : snapshots) {
                if (!snapshot.OverSoftQuota()) continue;
                const auto found = owners_.find(snapshot.ownerId);
                if (found == owners_.end() || !found->second.registration.reclaim) continue;
                pending.push_back({
                    {snapshot.usageBytes, snapshot.softQuotaBytes,
                     snapshot.usageBytes - snapshot.softQuotaBytes},
                    found->second.registration.reclaim});
            }
        }
        std::size_t invoked = 0u;
        for (auto& request : pending) {
            request.callback(request.pressure);
            ++invoked;
        }
        return invoked;
    }

private:
    struct OwnerState {
        ResourceBudgetOwnerRegistration registration;
        std::size_t observedUsageBytes = 0u;
    };

    mutable std::mutex mutex_;
    std::unordered_map<ResourceBudgetOwnerId, OwnerState> owners_;
    ResourceBudgetOwnerId nextOwnerId_ = 1u;
};

}  // namespace fasticc
