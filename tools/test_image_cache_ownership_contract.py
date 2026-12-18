from pathlib import Path
import re, sys

from viewer_app_source import read_viewer_app_main_body
root=Path(__file__).resolve().parents[1]
main=read_viewer_app_main_body(root)
runtime=(root/'src/image_cache_runtime.h').read_text(encoding='utf-8')
fail=[]
def need(ok,msg):
    if not ok: fail.append(msg)
need('#include "image_cache_runtime.h"' in main,'main does not include ImageCacheRuntime')
need('fasticc::ImageCacheRuntime imageCache_;' in main,'ViewerApp does not own one ImageCacheRuntime')
legacy=('cache_','cacheIdentity_','cacheLastUse_','cacheUseCounter_','cacheBytes_',
        'prefetchInFlight_','prefetchFailedEpoch_','prefetchFailureAttempts_','prefetchRetryAfterTick_',
        'sequenceFailedPaths_','sequenceFailedCount_','protectedCachePaths_','prefetchQueue_',
        'prefetchEpoch_','prefetchBatchTicket_','prefetchNotificationPending_',
        'prefetchFailureNotificationPending_','prefetchUiServiceRetryNeeded_','currentCachePath_',
        'cacheMutex_','prefetchCondition_','prefetchThreads_','stopPrefetch_',
        'viewportInteractionPrefetchPaused_','gpuFrameCache_','gpuCacheBytes_','gpuUseCounter_',
        'maximumCacheBytes_','sequenceCacheBudgetMode_')
for old in legacy:
    need(re.search(r'\b'+re.escape(old)+r'\b', main) is None,f'legacy ViewerApp cache/prefetch member remains: {old}')
for owned in ('cpuCache_','cacheIdentity_','prefetchQueue_','prefetchThreads_','prefetchEpoch_',
              'gpuFrames_','maximumCacheBytes_','viewportPrefetchPaused_'):
    need(owned in runtime,f'ImageCacheRuntime missing owned state: {owned}')
for t in ('struct PrefetchRequest','struct PrefetchInFlightState','struct GpuFrameEntry'):
    need(t in runtime and t not in main,f'{t} protocol still belongs to main.cpp')
if fail:
    print('IMAGE CACHE OWNERSHIP CONTRACT FAILED')
    for x in fail: print('-',x)
    sys.exit(1)
print('IMAGE CACHE OWNERSHIP CONTRACT PASS')
