#pragma once

#include <qiewer_preview/optimize/model_optimize_types.h>

#include <string>

namespace qiewer::preview::optimize {

// Execution-only 3D mesh optimization pipeline. Owns no UI, session, cache, or
// generation state. Automatically skips UV unwrapping and texture transfer when
// the input model carries no textures.
bool RunModelOptimizePipeline(
    const ModelData& source,
    const ModelOptimizeOptions& options,
    OptimizedModelResult& outResult,
    std::wstring& error,
    const OptimizeCancelFn& cancelled = {},
    const OptimizeProgressFn& progress = {});

} // namespace qiewer::preview::optimize
