#include "image_load_runtime.h"
#include <cassert>
int main() {
    fasticc::ImageLoadRuntime runtime;
    assert(runtime.CurrentGeneration() == 0u);
    assert(runtime.CurrentUpgradeEpoch() == 1u);

    const auto generation = runtime.AdvanceGeneration();
    assert(generation == 1u && runtime.IsCurrentGeneration(generation));
    runtime.SetForegroundActive(true);
    assert(runtime.IsForegroundActive());

    constexpr std::uint64_t contentRevision = 17u;
    fasticc::DecodeRequest foreground;
    foreground.generation = generation;
    foreground.contentRevision = contentRevision;
    foreground.path = L"a.jpg";
    runtime.QueueLatestForeground(std::move(foreground));
    fasticc::DecodeRequest taken;
    assert(runtime.WaitTakeForeground(taken, [](const fasticc::DecodeRequest&) { return true; }));
    assert(taken.path == L"a.jpg" && taken.contentRevision == contentRevision);

    runtime.SchedulePendingFullUpgrade(L"a.jpg", generation, 2048u, contentRevision);
    assert(runtime.HasPendingFullUpgrade());
    const auto pendingUpgrade = runtime.TakePendingFullUpgrade();
    assert(pendingUpgrade.path == L"a.jpg" && pendingUpgrade.generation == generation &&
        pendingUpgrade.maximumEdge == 2048u && pendingUpgrade.contentRevision == contentRevision &&
        !runtime.HasPendingFullUpgrade());

    runtime.SetRawActualSizeUpgrade(L"a.jpg", generation);
    assert(runtime.RawActualSizeUpgradePath() == L"a.jpg");
    assert(runtime.RawActualSizeUpgradeGeneration() == generation);
    runtime.ClearRawActualSizeUpgrade();
    assert(runtime.RawActualSizeUpgradePath().empty());

    const auto upgradeEpoch = runtime.AdvanceUpgradeEpoch();
    assert(upgradeEpoch == 2u);
    runtime.PrepareUpgradeWorker();
    fasticc::DecodeRequest upgrade;
    upgrade.generation = generation;
    upgrade.path = L"a.jpg";
    upgrade.upgradeEpoch = upgradeEpoch;
    upgrade.contentRevision = contentRevision;
    runtime.QueueLatestUpgrade(std::move(upgrade));
    fasticc::DecodeRequest takenUpgrade;
    assert(runtime.WaitTakeLatestUpgrade(takenUpgrade));
    assert(takenUpgrade.upgradeEpoch == upgradeEpoch &&
        takenUpgrade.contentRevision == contentRevision);

    runtime.CancelForegroundForCurrentGeneration();
    assert(!runtime.IsForegroundActive());
}
