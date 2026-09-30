#pragma once

#include "psd_backend.h"
#include "qiewer_document.h"

namespace qiewer::psdbackend {

// Converts a normalized backend snapshot into persistent QiewerDocument content.
// The result is read-only/shadow data in this PR; it does not own selection,
// Undo/Redo, dirty state, save authority, worker lifetime or UI state.
fasticc::QiewerDocument ToQiewerDocument(
    const DocumentSnapshot& snapshot,
    fasticc::DocumentId documentId);

}  // namespace qiewer::psdbackend
