from pathlib import Path
import sys

from viewer_app_source import read_viewer_app_main_body
root=Path(__file__).resolve().parents[1]
main=read_viewer_app_main_body(root)
runtime=(root/'src/image_load_runtime.h').read_text(encoding='utf-8')
fail=[]
def need(ok,msg):
    if not ok: fail.append(msg)
need('#include "image_load_runtime.h"' in main,'main does not use ImageLoadRuntime')
need('fasticc::ImageLoadRuntime imageLoad_;' in main,'ViewerApp does not own a single ImageLoadRuntime')
for old in ('loadGeneration_','foregroundLoadActive_','loadQueue_','loadMutex_','loadCondition_','loadThreads_',
            'stopLoadWorkers_','upgradeQueue_','upgradeMutex_','upgradeCondition_','upgradeThread_',
            'stopUpgradeWorker_','viewportUpgradeEpoch_','pendingFullUpgradePath_','pendingFullUpgradeGeneration_',
            'pendingFullUpgradeEdge_','rawActualSizeUpgradePath_','rawActualSizeUpgradeGeneration_',
            'pendingRawNavigationPath_','pendingRawNavigationGeneration_','pendingRawNavigationShowOverlay_'):
    need(old not in main,f'legacy ViewerApp load state remains: {old}')
for owned in ('generation_','foregroundQueue_','foregroundThreads_','upgradeQueue_','upgradeThread_',
              'pendingFullUpgradePath_','rawActualSizeUpgradePath_'):
    need(owned in runtime,f'ImageLoadRuntime missing owned state: {owned}')
for retired in ('pendingRawNavigationPath_','pendingRawNavigationGeneration_','pendingRawNavigationShowOverlay_'):
    need(retired not in runtime,f'obsolete RAW-only navigation state remains in ImageLoadRuntime: {retired}')
need('struct DecodeRequest' in runtime and 'struct DecodeRequest' not in main,
     'decode queue protocol still belongs to main.cpp')
if fail:
    print('IMAGE LOAD OWNERSHIP CONTRACT FAILED')
    for x in fail: print('-',x)
    sys.exit(1)
print('IMAGE LOAD OWNERSHIP CONTRACT PASS')
