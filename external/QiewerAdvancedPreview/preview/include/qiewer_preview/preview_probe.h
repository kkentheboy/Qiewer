#pragma once

#include <qiewer_preview/preview_api.h>
#include <vector>

namespace qiewer::preview {

// No file I/O. Safe to run while enumerating very large directories.
ExtensionProbeResult ProbeExtensionOnly(const std::wstring& path);

// Header/name-only probing. This never decodes model geometry or image pixels.
// It may read an EXR/HDR/TGA/DDS header. PBR filename discovery is backed by a
// directory index: Qiewer primes it during the existing folder scan, and direct
// opens fall back to at most one cached directory enumeration until the directory
// timestamp changes.
PreviewProbeResult ProbeFileLightweight(const std::wstring& path);

// Prime PBR filename metadata from an already-enumerated folder. This performs no
// filesystem enumeration and exists specifically so fast left/right navigation is
// O(1) after Qiewer's normal background folder scan.
void PrimePbrDirectoryIndex(const std::vector<std::wstring>& paths);

PreviewButtonState BuildPreviewButtonState(const PreviewProbeResult& probe,
                                           AdvancedPreviewMode activeMode);
PreviewToolbarProfile ToolbarProfileForMode(AdvancedPreviewMode mode) noexcept;
const std::vector<PreviewToolbarAction>& ToolbarActions(PreviewToolbarProfile profile);

bool IsModelExtension(const std::wstring& path);
bool IsPreviewOwned2DExtension(const std::wstring& path);
bool IsPbrCandidateExtension(const std::wstring& path);

} // namespace qiewer::preview
