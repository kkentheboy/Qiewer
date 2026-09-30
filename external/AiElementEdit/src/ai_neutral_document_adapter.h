#pragma once

#include "ai_neutral_model.h"

#include "../../../src/qiewer_document.h"

namespace qiewer::aiedit {

bool BuildQiewerDocumentShadow(const AiNeutralDocument& source,
                               std::uint32_t pageIndex,
                               fasticc::QiewerDocument& out);

} // namespace qiewer::aiedit
