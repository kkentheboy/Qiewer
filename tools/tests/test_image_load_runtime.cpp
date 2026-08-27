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

    fasticc::DecodeRequest foreground;
    foreground.generation = generation;
    foreground.path = L"a.jpg";
    runtime.QueueLatestForeground(std::move(foreground));
    fasticc::DecodeRequest taken;
    assert(runtime.WaitTakeForeground(taken, [](const fasticc::DecodeRequest&) { return true; }));
    assert(taken.path == L"a.jpg");

    runtime.SchedulePendingFullUpgrade(L"a.jpg", generation, 2048u);
    assert(runtime.HasPendingFullUpgrade());
    const auto pendingUpgrade = runtime.TakePendingFullUpgrade();
    assert(pendingUpgrade.path == L"a.jpg" && pendingUpgrade.generation == generation &&
        pendingUpgrade.maximumEdge == 2048u && !runtime.HasPendingFullUpgrade());

    runtime.SetRawActualSizeUpgrade(L"a.jpg", generation);
    assert(runtime.RawActualSizeUpgradePath() == L"a.jpg");
    assert(runtime.RawActualSizeUpgradeGeneration() == generation);
    runtime.ClearRawActualSizeUpgrade();
    assert(runtime.RawActualSizeUpgradePath().empty());

    runtime.SetPendingRawNavigation(L"b.raw", generation, true);
    assert(runtime.HasPendingRawNavigation());
    const auto pendingRaw = runtime.TakePendingRawNavigation();
    assert(pendingRaw.path == L"b.raw" && pendingRaw.generation == generation && pendingRaw.showOverlay);
    assert(!runtime.HasPendingRawNavigation());

    const auto upgradeEpoch = runtime.AdvanceUpgradeEpoch();
    assert(upgradeEpoch == 2u);
    runtime.PrepareUpgradeWorker();
    fasticc::DecodeRequest upgrade;
    upgrade.generation = generation;
    upgrade.path = L"a.jpg";
    upgrade.upgradeEpoch = upgradeEpoch;
    runtime.QueueLatestUpgrade(std::move(upgrade));
    fasticc::DecodeRequest takenUpgrade;
    assert(runtime.WaitTakeLatestUpgrade(takenUpgrade));
    assert(takenUpgrade.upgradeEpoch == upgradeEpoch);

    runtime.CancelForegroundForCurrentGeneration();
    assert(!runtime.IsForegroundActive());
}
