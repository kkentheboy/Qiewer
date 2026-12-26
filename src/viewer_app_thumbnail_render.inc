
    struct CompareEmptyPickerLayout {
        D2D1_RECT_F content{};
        float cell = 0.0f;          // card width
        float cellHeight = 0.0f;    // 3:4 card height
        float gap = 0.0f;
        int columns = 1;
        int visibleRows = 1;
        int totalRows = 1;
        std::size_t firstItem = 0u;
        std::size_t visibleCapacity = 1u;
    };

    struct ThumbnailGridStyle {
        float horizontalPadding = 0.0f;
        float topPadding = 0.0f;
        float bottomPadding = 0.0f;
        float gap = 0.0f;
        float preferredDivisor = 5.0f;
        float preferredMin = 72.0f;
        float preferredMax = 128.0f;
        float minimumCell = 60.0f;
    };

    struct ThumbnailBrowserState {
        bool visible = false;
        bool closing = false;
        // Empty panes show the picker automatically until the user explicitly
        // dismisses it. A later F/canvas click can always reopen the picker.
        bool suppressAutomaticEmptyPicker = false;
        ULONGLONG transitionStartedAt = 0u;
        bool transitionUsesCommittedBitmap = false;
        // Keep the selected proxy alive even when OpenPath clears thumbnail caches.
        ID2D1Bitmap* frozenTransitionBitmap = nullptr;
        std::uint64_t transitionInitialPathGeneration = 0u;
        D2D1_RECT_F sourceRect{};
        std::wstring selectedPath;
        std::optional<std::size_t> hoverItem;
        int scrollRow = 0;
        int scrollWheelRemainder = 0;
        bool prefetchPending = true;

        void Reset(bool keepPrefetchPending = true) {
            visible = false;
            closing = false;
            suppressAutomaticEmptyPicker = false;
            transitionStartedAt = 0u;
            transitionUsesCommittedBitmap = false;
            SafeRelease(frozenTransitionBitmap);
            transitionInitialPathGeneration = 0u;
            sourceRect = D2D1_RECT_F{};
            selectedPath.clear();
            hoverItem.reset();
            scrollRow = 0;
            scrollWheelRemainder = 0;
            prefetchPending = keepPrefetchPending;
        }
    };

    CompareEmptyPickerLayout BuildThumbnailGridLayout(
        const D2D1_RECT_F& side, std::size_t candidateCount, int& scrollRow,
        const ThumbnailGridStyle& style) const {
        CompareEmptyPickerLayout layout;
        layout.content = D2D1::RectF(
            side.left + style.horizontalPadding, side.top + style.topPadding,
            side.right - style.horizontalPadding, side.bottom - style.bottomPadding);
        const float availableW = std::max(UiF(1.0f), layout.content.right - layout.content.left);
        const float availableH = std::max(UiF(1.0f), layout.content.bottom - layout.content.top);
        layout.gap = style.gap;
        const float preferred = std::clamp(availableW / std::max(1.0f, style.preferredDivisor),
            style.preferredMin, style.preferredMax);
        const float targetWidth = std::max(preferred, style.minimumCell);
        layout.columns = std::max(1, static_cast<int>(std::floor(
            (availableW + layout.gap) / (targetWidth + layout.gap))));
        const float fittedWidth =
            (availableW - layout.gap * std::max(0, layout.columns - 1)) /
            static_cast<float>(layout.columns);
        layout.cell = std::min(availableW, std::max(style.minimumCell, fittedWidth));

        // Height overflow guard: in short windows or 4-up Compare panes, keep at
        // least one complete row visible and refit columns across the full width.
        const float bandAtCell = ThumbnailCardFilenameBandHeight(layout.cell);
        if (layout.cell + bandAtCell > availableH) {
            const float maxCellByH = std::max(style.minimumCell, availableH - bandAtCell);
            if (maxCellByH < layout.cell) {
                layout.columns = std::max(1, static_cast<int>(std::floor(
                    (availableW + layout.gap) / (maxCellByH + layout.gap))));
                const float refittedW =
                    (availableW - layout.gap * std::max(0, layout.columns - 1)) /
                    static_cast<float>(layout.columns);
                layout.cell = std::min(availableW,
                    std::max(UiF(48.0f), std::min(refittedW, std::max(UiF(1.0f), availableH - UiF(26.0f)))));
            }
        }

        const float filenameBand = ThumbnailCardFilenameBandHeight(layout.cell);
        layout.cellHeight = std::min(availableH, layout.cell + filenameBand);
        layout.visibleRows = std::max(1, static_cast<int>(std::floor(
            (availableH + layout.gap) / (layout.cellHeight + layout.gap))));
        const std::size_t totalItems = candidateCount;
        layout.totalRows = std::max(1, static_cast<int>(
            (totalItems + static_cast<std::size_t>(layout.columns) - 1u) /
            static_cast<std::size_t>(layout.columns)));
        const int maxScroll = std::max(0, layout.totalRows - layout.visibleRows);
        scrollRow = std::clamp(scrollRow, 0, maxScroll);
        layout.firstItem = static_cast<std::size_t>(scrollRow * layout.columns);
        const float fullRowsHeight = layout.visibleRows * layout.cellHeight +
            std::max(0, layout.visibleRows - 1) * layout.gap;
        const bool hasVisiblePartialRow = layout.totalRows > scrollRow + layout.visibleRows &&
            availableH - fullRowsHeight > UiF(2.0f);
        const int drawRows = layout.visibleRows + (hasVisiblePartialRow ? 1 : 0);
        layout.visibleCapacity = static_cast<std::size_t>(drawRows * layout.columns);
        return layout;
    }

    enum class ThumbnailSizePreset : int { Small = 0, Medium = 1, Large = 2 };

    static int ClassifyThumbnailSizePresetFromDip(int dip) noexcept {
        if (dip < 140) return static_cast<int>(ThumbnailSizePreset::Small);
        if (dip >= 250) return static_cast<int>(ThumbnailSizePreset::Large);
        return static_cast<int>(ThumbnailSizePreset::Medium);
    }

    ThumbnailGridStyle BuildAdaptiveThumbnailGridStyle(float availableW, bool compareCompact) const noexcept {
        ThumbnailGridStyle style{};
        style.horizontalPadding = UiF(compareCompact ? 12.0f : 18.0f);
        style.topPadding        = UiF(compareCompact ? 14.0f : 18.0f);
        style.bottomPadding     = UiF(compareCompact ? 12.0f : 18.0f);
        style.gap               = UiF(compareCompact ? 8.0f  : 10.0f);
        style.minimumCell       = UiF(compareCompact ? 72.0f : 84.0f);

        if (settings_.thumbnailCustomCellDip > 0) {
            const float compactScale = compareCompact ? 0.80f : 1.0f;
            const float customDip = static_cast<float>(std::clamp(settings_.thumbnailCustomCellDip, 84, 520)) * compactScale;
            const float target = std::max(style.minimumCell, UiF(customDip));
            style.preferredDivisor = std::max(1.0f, availableW / std::max(1.0f, target));
            style.preferredMin = target;
            style.preferredMax = target;
            return style;
        }

        switch (std::clamp(settings_.thumbnailSizeMode, 0, 2)) {
            case 0: // Small
                style.preferredDivisor = compareCompact ? 6.2f : 9.0f;
                style.preferredMin = UiF(compareCompact ? 68.0f : 84.0f);
                style.preferredMax = UiF(compareCompact ? 96.0f : 128.0f);
                break;
            case 2: // Large (inspection-grade thumbnail)
                style.preferredDivisor = compareCompact ? 2.4f : 2.8f;
                style.preferredMin = UiF(compareCompact ? 132.0f : 180.0f);
                style.preferredMax = UiF(compareCompact ? 260.0f : 440.0f);
                break;
            case 1: // Medium
            default:
                style.preferredDivisor = compareCompact ? 4.4f : 5.2f;
                style.preferredMin = UiF(compareCompact ? 74.0f : 96.0f);
                style.preferredMax = UiF(compareCompact ? 128.0f : 190.0f);
                break;
        }
        return style;
    }

    float ThumbnailCardFilenameBandHeight(float cardWidth) const noexcept {
        return cardWidth < UiF(108.0f) ? UiF(30.0f) : UiF(42.0f);
    }

    D2D1_RECT_F ThumbnailCardImageRect(const D2D1_RECT_F& card) const noexcept {
        const float cardW = std::max(1.0f, card.right - card.left);
        const float cardH = std::max(1.0f, card.bottom - card.top);
        const float inset = cardW < UiF(108.0f) ? UiF(4.5f) : UiF(6.0f);
        const float filenameBand = ThumbnailCardFilenameBandHeight(cardW);
        const float side = std::max(1.0f, std::min(
            cardW - inset * 2.0f,
            cardH - inset * 2.0f - filenameBand));
        const float left = card.left + (cardW - side) * 0.5f;
        return D2D1::RectF(left, card.top + inset, left + side, card.top + inset + side);
    }

    D2D1_RECT_F ThumbnailCardLabelRect(const D2D1_RECT_F& card) const noexcept {
        const D2D1_RECT_F image = ThumbnailCardImageRect(card);
        return D2D1::RectF(
            card.left + UiF(4.0f), image.bottom + UiF(2.0f),
            card.right - UiF(4.0f), card.bottom - UiF(4.0f));
    }

    std::wstring ThumbnailFilename(const std::wstring& path) const {
        try {
            const std::wstring name = std::filesystem::path(path).filename().wstring();
            return name.empty() ? path : name;
        } catch (...) {
            return path;
        }
    }

    float MeasureThumbnailLabelWidth(const std::wstring& text, float fontSize) const {
        if (!dwriteFactory_ || !timelineTextFormat_ || text.empty()) return 0.0f;
        IDWriteTextLayout* measure = nullptr;
        if (FAILED(dwriteFactory_->CreateTextLayout(
                text.c_str(), static_cast<UINT32>(text.size()), timelineTextFormat_,
                32768.0f, std::max(UiF(24.0f), fontSize * 2.0f), &measure)) || !measure) {
            SafeRelease(measure);
            return static_cast<float>(text.size()) * fontSize * 0.58f;
        }
        measure->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        const DWRITE_TEXT_RANGE all{0u, static_cast<UINT32>(text.size())};
        measure->SetFontSize(fontSize, all);
        DWRITE_TEXT_METRICS metrics{};
        const HRESULT hr = measure->GetMetrics(&metrics);
        SafeRelease(measure);
        return SUCCEEDED(hr) ? metrics.widthIncludingTrailingWhitespace
                             : static_cast<float>(text.size()) * fontSize * 0.58f;
    }

    UINT32 MeasureThumbnailLabelLineCount(
        const std::wstring& text, float width, float fontSize) const {
        if (!dwriteFactory_ || !timelineTextFormat_ || text.empty()) return 1u;
        IDWriteTextLayout* measure = nullptr;
        if (FAILED(dwriteFactory_->CreateTextLayout(
                text.c_str(), static_cast<UINT32>(text.size()), timelineTextFormat_,
                std::max(1.0f, width), UiF(512.0f), &measure)) || !measure) {
            SafeRelease(measure);
            return MeasureThumbnailLabelWidth(text, fontSize) <= width ? 1u : 3u;
        }
        measure->SetWordWrapping(DWRITE_WORD_WRAPPING_CHARACTER);
        const DWRITE_TEXT_RANGE all{0u, static_cast<UINT32>(text.size())};
        measure->SetFontSize(fontSize, all);
        DWRITE_TEXT_METRICS metrics{};
        const HRESULT hr = measure->GetMetrics(&metrics);
        SafeRelease(measure);
        return SUCCEEDED(hr) ? std::max<UINT32>(1u, metrics.lineCount) : 3u;
    }

    std::size_t ThumbnailSuffixLengthThatFits(
        const std::wstring& text, std::size_t minimumStart,
        float width, float fontSize) const {
        if (text.empty() || minimumStart >= text.size()) return 0u;
        const std::size_t maximum = text.size() - minimumStart;
        std::size_t low = 0u, high = maximum;
        while (low < high) {
            const std::size_t mid = low + (high - low + 1u) / 2u;
            const std::wstring probe = text.substr(text.size() - mid);
            if (MeasureThumbnailLabelWidth(probe, fontSize) <= width) low = mid;
            else high = mid - 1u;
        }
        return low;
    }

    std::wstring BuildThreeLineThumbnailLabel(
        const std::wstring& label, float width, float fontSize) const {
        if (!dwriteFactory_ || !timelineTextFormat_ || label.empty()) return label;

        IDWriteTextLayout* wrapped = nullptr;
        if (FAILED(dwriteFactory_->CreateTextLayout(
                label.c_str(), static_cast<UINT32>(label.size()), timelineTextFormat_,
                width, UiF(512.0f), &wrapped)) || !wrapped) {
            SafeRelease(wrapped);
            return label;
        }
        wrapped->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        wrapped->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        wrapped->SetWordWrapping(DWRITE_WORD_WRAPPING_CHARACTER);
        const DWRITE_TEXT_RANGE all{0u, static_cast<UINT32>(label.size())};
        wrapped->SetFontSize(fontSize, all);

        DWRITE_TEXT_METRICS metrics{};
        if (FAILED(wrapped->GetMetrics(&metrics)) || metrics.lineCount <= 3u) {
            SafeRelease(wrapped);
            return label;
        }
        std::vector<DWRITE_LINE_METRICS> lines(metrics.lineCount);
        UINT32 actual = 0u;
        if (FAILED(wrapped->GetLineMetrics(lines.data(), static_cast<UINT32>(lines.size()), &actual)) ||
            actual == 0u) {
            SafeRelease(wrapped);
            return label;
        }
        SafeRelease(wrapped);

        // Line one always starts at the real filename head. Line three keeps the
        // tail/extension. Only the middle of line two may be compacted.
        const std::size_t firstLength = std::min<std::size_t>(lines[0].length, label.size());
        const std::wstring line1 = label.substr(0u, firstLength);
        const std::size_t suffixLength = ThumbnailSuffixLengthThatFits(label, firstLength, width, fontSize);
        const std::size_t thirdStart = std::max(firstLength, label.size() - suffixLength);
        const std::wstring line3 = label.substr(thirdStart);
        const std::wstring middle = label.substr(firstLength, thirdStart - firstLength);

        std::wstring line2 = middle;
        if (MeasureThumbnailLabelWidth(line2, fontSize) > width) {
            constexpr wchar_t kMiddleDots[] = L"......";
            const std::wstring dots{kMiddleDots};
            std::size_t low = 0u, high = middle.size();
            while (low < high) {
                const std::size_t keep = low + (high - low + 1u) / 2u;
                const std::size_t leftKeep = (keep + 1u) / 2u;
                const std::size_t rightKeep = keep / 2u;
                std::wstring probe = middle.substr(0u, leftKeep);
                probe += dots;
                if (rightKeep > 0u) probe += middle.substr(middle.size() - rightKeep);
                if (MeasureThumbnailLabelWidth(probe, fontSize) <= width) low = keep;
                else high = keep - 1u;
            }
            const std::size_t leftKeep = (low + 1u) / 2u;
            const std::size_t rightKeep = low / 2u;
            line2 = middle.substr(0u, leftKeep);
            line2 += dots;
            if (rightKeep > 0u) line2 += middle.substr(middle.size() - rightKeep);
        }
        return line1 + L"\n" + line2 + L"\n" + line3;
    }

    std::wstring CachedThreeLineThumbnailLabel(
        const std::wstring& label, float width, float fontSize) {
        if (label.empty()) return label;
        const int widthQuarterDip = std::max(1, static_cast<int>(std::lround(width * 4.0f)));
        const int fontQuarterDip = std::max(1, static_cast<int>(std::lround(fontSize * 4.0f)));
        std::wstring key;
        key.reserve(label.size() + 48u);
        key += std::to_wstring(currentDpi_);
        key.push_back(L'|');
        key += std::to_wstring(widthQuarterDip);
        key.push_back(L'|');
        key += std::to_wstring(fontQuarterDip);
        key.push_back(L'|');
        key += label;
        const auto found = thumbnailDisplayLabelCache_.find(key);
        if (found != thumbnailDisplayLabelCache_.end()) return found->second;

        std::wstring display = BuildThreeLineThumbnailLabel(label, width, fontSize);
        constexpr std::size_t kThumbnailDisplayLabelCacheLimit = 1536u;
        if (thumbnailDisplayLabelCache_.size() >= kThumbnailDisplayLabelCacheLimit) {
            // UI-only cache: clearing is cheaper and safer than carrying stale
            // geometry across a long session with many folders/DPI layouts.
            thumbnailDisplayLabelCache_.clear();
        }
        thumbnailDisplayLabelCache_.emplace(std::move(key), display);
        return display;
    }

    std::wstring EnsureThumbnailSearchMatchVisible(
        const std::wstring& label, std::wstring display, float width, float fontSize) const {
        const std::wstring query = ToLower(folderBrowse_.ThumbnailFilter().filenameQuery);
        if (query.empty() || label.empty() || display.empty()) return display;
        const std::wstring lowerLabel = ToLower(label);
        const std::size_t match = lowerLabel.find(query);
        if (match == std::wstring::npos || ToLower(display).find(query) != std::wstring::npos) return display;

        // Three-line compaction normally protects the filename head and extension.
        // When that compaction would hide the actual search hit, keep the same
        // first/last lines but replace the middle line with a bounded context
        // window that always contains the matched original filename text.
        const std::size_t firstBreak = display.find(L'\n');
        const std::size_t lastBreak = display.rfind(L'\n');
        if (firstBreak == std::wstring::npos || lastBreak == std::wstring::npos || firstBreak == lastBreak) {
            return label;
        }
        const std::wstring line1 = display.substr(0u, firstBreak);
        const std::wstring line3 = display.substr(lastBreak + 1u);
        std::size_t left = match;
        std::size_t right = std::min(label.size(), match + query.size());
        auto contextLine = [&](std::size_t begin, std::size_t end) {
            std::wstring line;
            if (begin > 0u) line += L"...";
            line += label.substr(begin, end - begin);
            if (end < label.size()) line += L"...";
            return line;
        };
        while (left > 0u || right < label.size()) {
            bool expanded = false;
            if (left > 0u) {
                const std::wstring candidate = contextLine(left - 1u, right);
                if (MeasureThumbnailLabelWidth(candidate, fontSize) <= width) { --left; expanded = true; }
            }
            if (right < label.size()) {
                const std::wstring candidate = contextLine(left, right + 1u);
                if (MeasureThumbnailLabelWidth(candidate, fontSize) <= width) { ++right; expanded = true; }
            }
            if (!expanded) break;
        }
        return line1 + L"\n" + contextLine(left, right) + L"\n" + line3;
    }

    void DrawThumbnailCardLabel(
        const D2D1_RECT_F& card, const std::wstring& label,
        ID2D1SolidColorBrush* brush) {
        if (!renderTarget_ || !timelineTextFormat_ || !brush || label.empty()) return;
        const D2D1_RECT_F labelRect = ThumbnailCardLabelRect(card);
        const float width = std::max(1.0f, labelRect.right - labelRect.left);
        const float height = std::max(1.0f, labelRect.bottom - labelRect.top);
        const float dpiScale = static_cast<float>(currentDpi_ == 0 ? 96u : currentDpi_) / 96.0f;
        const float oneLineFontSize = 12.0f * dpiScale;
        const float twoLineFontSize = 10.5f * dpiScale;
        const float threeLineFontSize = 9.0f * dpiScale;
        float fontSize = threeLineFontSize;
        std::wstring displayLabel = label;
        if (MeasureThumbnailLabelWidth(label, oneLineFontSize) <= width) {
            fontSize = oneLineFontSize;
        } else if (MeasureThumbnailLabelLineCount(label, width, twoLineFontSize) <= 2u) {
            fontSize = twoLineFontSize;
        } else {
            displayLabel = CachedThreeLineThumbnailLabel(label, width, threeLineFontSize);
            displayLabel = EnsureThumbnailSearchMatchVisible(
                label, std::move(displayLabel), width, threeLineFontSize);
        }
        IDWriteTextLayout* layout = nullptr;
        if (dwriteFactory_ && SUCCEEDED(dwriteFactory_->CreateTextLayout(
                displayLabel.c_str(), static_cast<UINT32>(displayLabel.size()), timelineTextFormat_,
                width, height, &layout)) && layout) {
            layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            layout->SetWordWrapping(DWRITE_WORD_WRAPPING_CHARACTER);
            const DWRITE_TEXT_RANGE all{0u, static_cast<UINT32>(displayLabel.size())};
            layout->SetFontSize(fontSize, all);
            ID2D1SolidColorBrush* searchHighlight = nullptr;
            const std::wstring appliedQuery = ToLower(folderBrowse_.ThumbnailFilter().filenameQuery);
            if (!appliedQuery.empty()) {
                const std::wstring lowerDisplay = ToLower(displayLabel);
                std::size_t at = 0u;
                searchHighlight = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kBrandLightBorder, 0.96f));
                while (searchHighlight && (at = lowerDisplay.find(appliedQuery, at)) != std::wstring::npos) {
                    UINT32 metricCount = 0u;
                    const UINT32 start = static_cast<UINT32>(at);
                    const UINT32 length = static_cast<UINT32>(appliedQuery.size());
                    layout->HitTestTextRange(start, length, labelRect.left, labelRect.top, nullptr, 0u, &metricCount);
                    if (metricCount > 0u) {
                        std::vector<DWRITE_HIT_TEST_METRICS> metrics(metricCount);
                        if (SUCCEEDED(layout->HitTestTextRange(start, length, labelRect.left, labelRect.top,
                                metrics.data(), metricCount, &metricCount))) {
                            for (UINT32 metricIndex = 0u; metricIndex < metricCount; ++metricIndex) {
                                const auto& metric = metrics[metricIndex];
                                const D2D1_RECT_F mark = D2D1::RectF(
                                    metric.left - UiF(1.0f), metric.top,
                                    metric.left + metric.width + UiF(1.0f), metric.top + metric.height);
                                renderTarget_->FillRoundedRectangle(
                                    D2D1::RoundedRect(mark, UiF(2.0f), UiF(2.0f)), searchHighlight);
                            }
                        }
                    }
                    at += std::max<std::size_t>(1u, appliedQuery.size());
                }
            }
            renderTarget_->DrawTextLayout(
                D2D1::Point2F(labelRect.left, labelRect.top), layout, brush,
                D2D1_DRAW_TEXT_OPTIONS_CLIP);
            SafeRelease(searchHighlight);
            SafeRelease(layout);
            return;
        }
        SafeRelease(layout);
        const DWRITE_TEXT_ALIGNMENT oldAlignment = timelineTextFormat_->GetTextAlignment();
        const DWRITE_PARAGRAPH_ALIGNMENT oldParagraph = timelineTextFormat_->GetParagraphAlignment();
        timelineTextFormat_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        timelineTextFormat_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        renderTarget_->DrawTextW(
            displayLabel.c_str(), static_cast<UINT32>(displayLabel.size()), timelineTextFormat_,
            labelRect, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
        timelineTextFormat_->SetParagraphAlignment(oldParagraph);
        timelineTextFormat_->SetTextAlignment(oldAlignment);
    }

    void UpdateCompareHudFilenameHover(int x, int y) {
        int nextPane = -1;
        std::size_t nextIndex = 0u;
        if (workspaceMode_ == WorkspaceMode::Compare) {
            for (int pane = 0; pane < ComparePaneCount(); ++pane) {
                const std::size_t index = CompareStorageIndexForPane(pane);
                const auto& rect = compareHudFilenameRects_[index];
                if (!compareHudFilenameFullNames_[index].empty() &&
                    IsPointInsideRect(rect, static_cast<float>(x), static_cast<float>(y))) {
                    nextPane = pane;
                    nextIndex = index;
                    break;
                }
            }
        }
        if (nextPane == compareHudFilenameHoveredPane_) return;
        ClearThumbnailFilenameTooltip();
        if (nextPane >= 0) {
            SetThumbnailFilenameTooltip(
                compareHudFilenameFullNames_[nextIndex], compareHudFilenameRects_[nextIndex]);
        }
        compareHudFilenameHoveredPane_ = nextPane;
    }

    void ClearThumbnailFilenameTooltip() {
        // Tracked thumbnail/window tips use their own hover debounce because
        // TTF_TRACK bypasses the tooltip control's TTDT_INITIAL delay. Always
        // cancel the pending activation first so a mode switch cannot resurrect
        // a tooltip after the thumbnail surface has already closed.
        if (hwnd_) KillTimer(hwnd_, kTrackedTooltipHoverTimerId);
        thumbnailFilenameTooltipPendingText_.clear();
        compareHudFilenameHoveredPane_ = -1;
        if (tooltipWindow_ && thumbnailFilenameTooltipToolAdded_) {
            TOOLINFOW tool{};
            tool.cbSize = sizeof(tool);
            tool.uFlags = TTF_TRACK | TTF_ABSOLUTE;
            tool.hwnd = hwnd_;
            tool.uId = kThumbnailFilenameTooltipId;
            SendMessageW(tooltipWindow_, TTM_TRACKACTIVATE, FALSE, reinterpret_cast<LPARAM>(&tool));
            SendMessageW(tooltipWindow_, TTM_POP, 0, 0);
            SendMessageW(tooltipWindow_, TTM_DELTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
        }
        thumbnailFilenameTooltipToolAdded_ = false;
        thumbnailFilenameTooltipText_.clear();
    }

    void PositionThumbnailFilenameTooltipAtCursor() {
        if (!tooltipWindow_ || !thumbnailFilenameTooltipToolAdded_) return;
        POINT cursor{};
        if (!GetCursorPos(&cursor)) return;
        // Tracking tooltips are explicitly repositioned for every newly hovered
        // list item. A normal rect/subclass tooltip can reuse the previous popup
        // window and only replace its text, which is why the tip appeared at the
        // previous item's old screen position.
        int x = cursor.x + Ui(18);
        int y = cursor.y + Ui(16);
        TOOLINFOW tool{};
        tool.cbSize = sizeof(tool);
        tool.hwnd = hwnd_;
        tool.uId = kThumbnailFilenameTooltipId;
        const LRESULT size = SendMessageW(tooltipWindow_, TTM_GETBUBBLESIZE, 0,
            reinterpret_cast<LPARAM>(&tool));
        MONITORINFO monitor{sizeof(MONITORINFO)};
        if (size && GetMonitorInfoW(MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST), &monitor)) {
            const int width = LOWORD(size), height = HIWORD(size);
            const RECT& work = monitor.rcWork;
            x = std::clamp(x, static_cast<int>(work.left), std::max(static_cast<int>(work.left), static_cast<int>(work.right) - width));
            if (y + height > work.bottom) y = cursor.y - height - Ui(8);
            y = std::clamp(y, static_cast<int>(work.top), std::max(static_cast<int>(work.top), static_cast<int>(work.bottom) - height));
        }
        SendMessageW(tooltipWindow_, TTM_TRACKPOSITION, 0, MAKELPARAM(x, y));
    }

    void ArmTrackedTooltip(const std::wstring& text) {
        ClearThumbnailFilenameTooltip();
        if (!tooltipWindow_ || !hwnd_ || text.empty() || modeGuidancePopupOpen_ || modeGuidancePopupAnimating_) return;
        thumbnailFilenameTooltipPendingText_ = text;
        // Never fall back to immediate activation: the product rule is that a
        // tooltip requires at least 500 ms of stable hover. If SetTimer fails,
        // suppress the tip rather than violate that timing contract.
        if (SetTimer(hwnd_, kTrackedTooltipHoverTimerId, kTooltipHoverDelayMs, nullptr) == 0u)
            thumbnailFilenameTooltipPendingText_.clear();
    }

    void ActivatePendingTrackedTooltip() {
        KillTimer(hwnd_, kTrackedTooltipHoverTimerId);
        if (thumbnailFilenameTooltipPendingText_.empty() || !tooltipWindow_ || !hwnd_) return;
        if (modeGuidancePopupOpen_ || modeGuidancePopupAnimating_) {
            thumbnailFilenameTooltipPendingText_.clear();
            return;
        }
        // A tracked tooltip is allowed to appear only while one of its owning
        // hover surfaces is still live. This extra guard prevents a delayed tip
        // from leaking from thumbnail mode into the single-image viewport.
        bool hoverStillOwned = RunningImagePanelEligible() && runningImagePanelWindows_.size() >= 2u &&
            (runningImagePanelHoverIndex_.has_value() || runningImagePanelHoverAction_ != 0);
        if (!hoverStillOwned && compareHudFilenameHoveredPane_ >= 0) {
            hoverStillOwned = workspaceMode_ == WorkspaceMode::Compare;
        }
        if (!hoverStillOwned && TemporaryGroupWorkspaceVisible() && temporaryGroupRuntime_.State().open) {
            hoverStillOwned = temporaryGroupHoverIndex_.has_value() ||
                temporaryGroupHoverControl_ != TemporaryGroupControl::None;
        }
        if (!hoverStillOwned && ViewportThumbnailBrowserActive() &&
            !normalThumbnailBrowserState_.closing) {
            hoverStillOwned = normalThumbnailBrowserState_.hoverItem.has_value();
            if (!hoverStillOwned) {
                for (const auto& state : compareThumbnailBrowserStates_) {
                    if (!state.closing && state.hoverItem) { hoverStillOwned = true; break; }
                }
            }
        }
        if (!hoverStillOwned) {
            thumbnailFilenameTooltipPendingText_.clear();
            return;
        }
        thumbnailFilenameTooltipText_ = std::move(thumbnailFilenameTooltipPendingText_);
        thumbnailFilenameTooltipPendingText_.clear();
        TOOLINFOW tool{};
        tool.cbSize = sizeof(tool);
        tool.uFlags = TTF_TRACK | TTF_ABSOLUTE;
        tool.hwnd = hwnd_;
        tool.uId = kThumbnailFilenameTooltipId;
        tool.lpszText = const_cast<LPWSTR>(thumbnailFilenameTooltipText_.c_str());
        thumbnailFilenameTooltipToolAdded_ = SendMessageW(
            tooltipWindow_, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool)) != FALSE;
        if (thumbnailFilenameTooltipToolAdded_) {
            PositionThumbnailFilenameTooltipAtCursor();
            SendMessageW(tooltipWindow_, TTM_TRACKACTIVATE, TRUE, reinterpret_cast<LPARAM>(&tool));
        }
    }

    void SetThumbnailFilenameTooltip(const std::wstring& path, const D2D1_RECT_F& cell) {
        if (!tooltipWindow_ || !hwnd_ || path.empty() ||
            cell.right <= cell.left || cell.bottom <= cell.top) {
        ClearThumbnailFilenameTooltip();
            return;
        }
        const std::wstring text = ThumbnailFilename(path);
        if (text.empty()) {
        ClearThumbnailFilenameTooltip();
            return;
        }
        ArmTrackedTooltip(text);
    }

    void SetRunningImagePanelTooltip(const std::wstring& path, const D2D1_RECT_F& cell) {
        if (!tooltipWindow_ || !hwnd_ || path.empty() ||
            cell.right <= cell.left || cell.bottom <= cell.top) {
        ClearThumbnailFilenameTooltip();
            return;
        }
        ArmTrackedTooltip(path);
    }

    bool ThumbnailGridScrollbarHitTest(
        const D2D1_RECT_F& side,
        const CompareEmptyPickerLayout& layout,
        int x,
        int y) const noexcept {
        if (layout.totalRows <= layout.visibleRows) return false;
        const float width = UiF(6.0f);
        const float hitWidth = UiF(18.0f);
        const float rightInset = UiF(5.0f);
        const float verticalInset = UiF(8.0f);
        const float top = std::max(side.top + verticalInset, layout.content.top);
        const float bottom = std::min(side.bottom - verticalInset, layout.content.bottom);
        const float trackHeight = std::max(UiF(24.0f), bottom - top);
        const float x2 = side.right - rightInset;
        const float hitLeft = x2 - std::max(width, hitWidth);
        return static_cast<float>(x) >= hitLeft && static_cast<float>(x) <= x2 &&
            static_cast<float>(y) >= top && static_cast<float>(y) <= top + trackHeight;
    }

    bool SetThumbnailGridScrollFromPoint(
        const D2D1_RECT_F& side,
        const CompareEmptyPickerLayout& layout,
        int x,
        int y,
        int& scrollRow,
        bool requireHit = true) {
        if (layout.totalRows <= layout.visibleRows) return false;
        const int maxScroll = std::max(1, layout.totalRows - layout.visibleRows);
        const float width = UiF(6.0f);
        const float hitWidth = UiF(18.0f);
        const float rightInset = UiF(5.0f);
        const float verticalInset = UiF(8.0f);
        const float top = std::max(side.top + verticalInset, layout.content.top);
        const float bottom = std::min(side.bottom - verticalInset, layout.content.bottom);
        const float trackHeight = std::max(UiF(24.0f), bottom - top);
        const float thumbHeight = std::clamp(
            trackHeight * static_cast<float>(layout.visibleRows) /
                static_cast<float>(layout.totalRows),
            UiF(22.0f), trackHeight);
        const float travel = std::max(0.0f, trackHeight - thumbHeight);
        const float x2 = side.right - rightInset;
        const float hitLeft = x2 - std::max(width, hitWidth);
        if (requireHit && (static_cast<float>(x) < hitLeft || static_cast<float>(x) > x2 ||
            static_cast<float>(y) < top || static_cast<float>(y) > top + trackHeight)) {
            return false;
        }
        const float centered = static_cast<float>(y) - top - thumbHeight * 0.5f;
        const float ratio = travel > 0.0f ? std::clamp(centered / travel, 0.0f, 1.0f) : 0.0f;
        scrollRow = std::clamp(
            static_cast<int>(std::lround(ratio * static_cast<float>(maxScroll))),
            0, maxScroll);
        return true;
    }

    void DrawThumbnailGridScrollbar(
        const D2D1_RECT_F& side,
        const CompareEmptyPickerLayout& layout,
        int scrollRow,
        float opacity = 1.0f,
        bool activeOrHovered = false) {
        if (!renderTarget_ || layout.totalRows <= layout.visibleRows) return;
        const int maxScroll = std::max(1, layout.totalRows - layout.visibleRows);
        const float width = UiF(activeOrHovered ? 6.0f : 4.0f);
        const float rightInset = UiF(5.0f);
        const float verticalInset = UiF(8.0f);
        const float top = std::max(side.top + verticalInset, layout.content.top);
        const float bottom = std::min(side.bottom - verticalInset, layout.content.bottom);
        const float trackHeight = std::max(UiF(24.0f), bottom - top);
        const float thumbHeight = std::clamp(
            trackHeight * static_cast<float>(layout.visibleRows) /
                static_cast<float>(layout.totalRows),
            UiF(22.0f), trackHeight);
        const float travel = std::max(0.0f, trackHeight - thumbHeight);
        const float ratio = std::clamp(
            static_cast<float>(scrollRow) / static_cast<float>(maxScroll), 0.0f, 1.0f);
        const float x2 = side.right - rightInset;
        const D2D1_RECT_F track = D2D1::RectF(x2 - width, top, x2, top + trackHeight);
        const D2D1_RECT_F thumb = D2D1::RectF(
            track.left, top + travel * ratio, track.right, top + travel * ratio + thumbHeight);
        ID2D1SolidColorBrush* trackBrush = GetCachedSolidColorBrush(
            D2D1::ColorF(0.50f, 0.50f, 0.50f, (activeOrHovered ? 0.28f : 0.18f) * opacity));
        ID2D1SolidColorBrush* thumbBrush = GetCachedSolidColorBrush(
            D2D1::ColorF(0.32f, 0.32f, 0.32f, (activeOrHovered ? 0.80f : 0.58f) * opacity));
        if (trackBrush) renderTarget_->FillRoundedRectangle(
            D2D1::RoundedRect(track, width * 0.5f, width * 0.5f), trackBrush);
        if (thumbBrush) renderTarget_->FillRoundedRectangle(
            D2D1::RoundedRect(thumb, width * 0.5f, width * 0.5f), thumbBrush);
        SafeRelease(thumbBrush);
        SafeRelease(trackBrush);
    }


    bool ViewportThumbnailBrowserActive() const noexcept {
        if (workspaceMode_ == WorkspaceMode::Normal) return normalThumbnailBrowserState_.visible;
        if (workspaceMode_ == WorkspaceMode::Compare) {
            for (int pane = 0; pane < ComparePaneCount(); ++pane) {
                if (ComparePaneShowsThumbnailBrowser(pane)) return true;
            }
        }
        return false;
    }

    bool ComparePaneExplicitThumbnailBrowser(int pane) const noexcept {
        if (workspaceMode_ != WorkspaceMode::Compare || pane < 0 || pane >= ComparePaneCount()) return false;
        const std::size_t roleIndex = CompareRoleIndex(CompareRoleAtPane(pane));
        return compareThumbnailBrowserStates_[roleIndex].visible;
    }

    bool CompareFamilyLookupPendingForPane(int pane) const noexcept {
        if (!compareSession_.PendingPrefixAfterFolderScan() || workspaceMode_ != WorkspaceMode::Compare ||
            pane < 0 || pane >= ComparePaneCount()) return false;
        return CompareRoleAtPane(pane) == CompareRole::Compare1 && ComparePaneIsEmptyReplaceable(pane);
    }

    bool ComparePaneShowsThumbnailBrowser(int pane) const noexcept {
        if (ComparePaneExplicitThumbnailBrowser(pane)) return true;
        if (pane < 0 || pane >= ComparePaneCount()) return false;
        const auto& state = compareThumbnailBrowserStates_[CompareRoleIndex(CompareRoleAtPane(pane))];
        return !state.suppressAutomaticEmptyPicker &&
            !CompareFamilyLookupPendingForPane(pane) && ComparePaneIsEmptyReplaceable(pane);
    }

    int OtherComparePaneForDisplayedPath(int comparePane, const std::wstring& path) const noexcept {
        if (workspaceMode_ != WorkspaceMode::Compare || comparePane < 0 || path.empty()) return -1;
        const int paneCount = ComparePaneCount();
        for (int otherPane = 0; otherPane < paneCount; ++otherPane) {
            if (otherPane == comparePane) continue;
            if (ComparePaneShowsThumbnailBrowser(otherPane)) continue;
            const std::size_t otherStorage = CompareStorageIndexForPane(otherPane);
            if (compareSession_.PaneSourceKind()[otherStorage] != ImageLoadSourceKind::File) continue;
            const std::wstring& otherPath = compareSession_.PanePath()[otherStorage];
            if (otherPath.empty()) continue;
            if (!compareSession_.PaneImage()[otherStorage] && !compareSession_.PaneBitmap()[otherStorage]) continue;
            if (SamePath(otherPath, path)) return otherPane;
        }
        return -1;
    }

    void InvalidateSiblingCompareThumbnailBrowsers(int changedPane) {
        if (workspaceMode_ != WorkspaceMode::Compare) return;
        const int paneCount = ComparePaneCount();
        for (int otherPane = 0; otherPane < paneCount; ++otherPane) {
            if (otherPane == changedPane) continue;
            if (ComparePaneShowsThumbnailBrowser(otherPane)) InvalidateComparePane(otherPane);
        }
    }

    bool CompareThumbnailBrowserTransitionAnimating(int pane = -1) const noexcept {
        if (pane >= 0 && pane < ComparePaneCount()) {
            const std::size_t roleIndex = CompareRoleIndex(CompareRoleAtPane(pane));
            const ULONGLONG started = compareThumbnailBrowserStates_[roleIndex].transitionStartedAt;
            return started != 0u && UiMotionNowMs() - started < kThumbnailBrowserTransitionDurationMs;
        }
        for (const auto& state : compareThumbnailBrowserStates_) {
            if (state.transitionStartedAt != 0u &&
                UiMotionNowMs() - state.transitionStartedAt < kThumbnailBrowserTransitionDurationMs) return true;
        }
        return false;
    }

    float CompareThumbnailBrowserTransitionProgress(int pane) const noexcept {
        if (pane < 0 || pane >= ComparePaneCount()) return 1.0f;
        const std::size_t roleIndex = CompareRoleIndex(CompareRoleAtPane(pane));
        const ULONGLONG started = compareThumbnailBrowserStates_[roleIndex].transitionStartedAt;
        if (started == 0u) return 1.0f;
        return fasticc::UiMotionRuntime::Progress(
            started, kThumbnailBrowserTransitionDurationMs);
    }

    bool CompareThumbnailBrowserSelectedContentReady(int pane) const {
        if (pane < 0 || pane >= ComparePaneCount()) return true;
        const std::size_t roleIndex = CompareRoleIndex(CompareRoleAtPane(pane));
        const ThumbnailBrowserState& state = compareThumbnailBrowserStates_[roleIndex];
        if (!state.closing || state.selectedPath.empty()) return true;
        if (compareSession_.PaneImage()[roleIndex] && compareSession_.PaneBitmap()[roleIndex] &&
            !compareSession_.PanePath()[roleIndex].empty() && SamePath(state.selectedPath, compareSession_.PanePath()[roleIndex])) {
            const auto& image = compareSession_.PaneImage()[roleIndex];
            if (image && (image->displayProxy || image->fromRawPreview)) {
                const auto upgradeState = compareSession_.UpgradeState()[roleIndex];
                // Compare loads are also proxy-first. Keep the selected thumbnail
                // covering the pane while this role has a Native upgrade in flight
                // or decoded Native pixels waiting for the atomic pane swap.
                if (upgradeState == fasticc::CompareUpgradeState::Queued ||
                    upgradeState == fasticc::CompareUpgradeState::Decoding ||
                    compareSession_.ReadyNativeImage()[roleIndex]) {
                    return false;
                }
            }
            return true;
        }
        // If there is no longer a replacement request, the load failed/cancelled;
        // allow the pane to return to its existing committed state instead of
        // leaving the thumbnail browser stuck forever.
        return !compareSession_.PendingSourceByRole()[roleIndex].has_value();
    }

    bool FinalizeCompareThumbnailBrowserCloseIfReady(int pane, bool invalidate = true) {
        if (pane < 0 || pane >= ComparePaneCount()) return false;
        const std::size_t roleIndex = CompareRoleIndex(CompareRoleAtPane(pane));
        ThumbnailBrowserState& state = compareThumbnailBrowserStates_[roleIndex];
        if (!state.visible || !state.closing || CompareThumbnailBrowserTransitionAnimating(pane) ||
            !CompareThumbnailBrowserSelectedContentReady(pane)) {
            return false;
        }
        state.visible = false;
        state.closing = false;
        state.transitionStartedAt = 0u;
        state.transitionUsesCommittedBitmap = false;
        state.hoverItem.reset();
        state.selectedPath.clear();
        state.prefetchPending = false;
        if (thumbnailChromeActiveComparePane_ == pane && !ComparePaneShowsThumbnailBrowser(pane)) {
            thumbnailChromeActiveComparePane_ = -1;
            for (int candidatePane = 0; candidatePane < ComparePaneCount(); ++candidatePane) {
                if (candidatePane != pane && ComparePaneShowsThumbnailBrowser(candidatePane)) {
                    thumbnailChromeActiveComparePane_ = candidatePane;
                    break;
                }
            }
            if (thumbnailChromeActiveComparePane_ < 0) {
                CloseThumbnailPopupPanels(false);
            }
        }
        LayoutThumbnailSearchEdit();
        if (invalidate) {
            UpdateToolbarState();
            InvalidateComparePane(pane);
            InvalidateSiblingCompareThumbnailBrowsers(pane);
        }
        RefreshUiFeedbackTicker();
        return true;
    }

    void BeginCompareThumbnailBrowserTransition(int pane, bool closing) {
        if (pane < 0 || pane >= ComparePaneCount()) return;
        const std::size_t roleIndex = CompareRoleIndex(CompareRoleAtPane(pane));
        if (closing) ClearThumbnailFilenameTooltip();
        if (!settings_.uiAnimations) {
            ThumbnailBrowserState& state = compareThumbnailBrowserStates_[roleIndex];
            state.visible = true;
            state.closing = closing;
            if (closing) {
                const std::size_t storageIndex = CompareStorageIndexForPane(pane);
                state.transitionUsesCommittedBitmap =
                    !state.selectedPath.empty() && storageIndex < compareSession_.PaneBitmap().size() &&
                    compareSession_.PaneBitmap()[storageIndex] &&
                    storageIndex < compareSession_.PanePath().size() &&
                    SamePath(state.selectedPath, compareSession_.PanePath()[storageIndex]);
            } else {
                state.transitionUsesCommittedBitmap = false;
            }
            state.transitionStartedAt = 0u;
            state.hoverItem.reset();
            if (closing) {
                state.prefetchPending = false;
                // Match normal F: disabling animation must not expose the old pane
                // while the selected replacement is still decoding/uploading.
                FinalizeCompareThumbnailBrowserCloseIfReady(pane, false);
            }
            InvalidateComparePane(pane);
            InvalidateSiblingCompareThumbnailBrowsers(pane);
            UpdateToolbarState();
            return;
        }
        compareThumbnailBrowserStates_[roleIndex].visible = true;
        compareThumbnailBrowserStates_[roleIndex].closing = closing;
        if (closing) {
            const std::size_t storageIndex = CompareStorageIndexForPane(pane);
            const std::wstring& selectedPath = compareThumbnailBrowserStates_[roleIndex].selectedPath;
            compareThumbnailBrowserStates_[roleIndex].transitionUsesCommittedBitmap =
                !selectedPath.empty() && storageIndex < compareSession_.PaneBitmap().size() &&
                compareSession_.PaneBitmap()[storageIndex] &&
                storageIndex < compareSession_.PanePath().size() &&
                SamePath(selectedPath, compareSession_.PanePath()[storageIndex]);
        } else {
            compareThumbnailBrowserStates_[roleIndex].transitionUsesCommittedBitmap = false;
        }
        compareThumbnailBrowserStates_[roleIndex].transitionStartedAt = UiMotionNowMs();
        if (closing) compareThumbnailBrowserStates_[roleIndex].hoverItem.reset();
        compareThumbnailBrowserStates_[roleIndex].prefetchPending = !closing;
        if (!closing) QueueCompareEmptyPickerPrefetch(pane);
        RefreshUiFeedbackTicker();
        InvalidateComparePane(pane);
        InvalidateSiblingCompareThumbnailBrowsers(pane);
        UpdateToolbarState();
    }

    void ToggleCompareThumbnailBrowser(int pane) {
        if (workspaceMode_ != WorkspaceMode::Compare || pane < 0 || pane >= ComparePaneCount()) return;
        thumbnailChromeActiveComparePane_ = pane;
        const std::size_t roleIndex = CompareRoleIndex(CompareRoleAtPane(pane));
        const std::size_t storageIndex = CompareStorageIndexForPane(pane);
        if (compareThumbnailBrowserStates_[roleIndex].visible) {
            if (compareThumbnailBrowserStates_[roleIndex].closing) {
                // Reverse from closing to opening immediately
                compareThumbnailBrowserStates_[roleIndex].suppressAutomaticEmptyPicker = false;
                SetThumbnailSidebarExpanded(true);
                compareThumbnailBrowserStates_[roleIndex].closing = false;
                compareThumbnailBrowserStates_[roleIndex].transitionUsesCommittedBitmap = false;
                compareThumbnailBrowserStates_[roleIndex].transitionStartedAt = UiMotionNowMs();
                RefreshUiFeedbackTicker();
                UpdateToolbarState();
                InvalidateComparePane(pane);
                InvalidateSiblingCompareThumbnailBrowsers(pane);
                return;
            }
            if (ComparePaneIsEmptyReplaceable(pane))
                compareThumbnailBrowserStates_[roleIndex].suppressAutomaticEmptyPicker = true;
            const auto& folders = ThumbnailBrowserChildFolders();
            const auto& sourceFiles = NormalThumbnailBrowserSourceFiles();
            const auto candidates = CompareEmptyPickerCandidateIndices(pane);
            const D2D1_RECT_F side = CompareThumbnailBrowserGridRect(pane);
            const CompareEmptyPickerLayout layout = BuildCompareEmptyPickerLayout(
                pane, side, folders.size() + candidates.size());
            std::size_t foundOrdinal = static_cast<std::size_t>(-1);
            for (std::size_t i = 0u; i < candidates.size(); ++i) {
                if (candidates[i] < sourceFiles.size() && !compareSession_.PanePath()[storageIndex].empty() &&
                    SamePath(sourceFiles[candidates[i]], compareSession_.PanePath()[storageIndex])) {
                    foundOrdinal = i;
                    break;
                }
            }
            if (foundOrdinal != static_cast<std::size_t>(-1)) {
                const std::size_t item = folders.size() + foundOrdinal;
                if (item >= layout.firstItem && item < layout.firstItem + layout.visibleCapacity) {
                    compareThumbnailBrowserStates_[roleIndex].sourceRect = ThumbnailCardImageRect(CompareEmptyPickerCellRect(layout, item - layout.firstItem));
                } else {
                    compareThumbnailBrowserStates_[roleIndex].sourceRect = D2D1_RECT_F();
                }
            } else {
                compareThumbnailBrowserStates_[roleIndex].sourceRect = D2D1_RECT_F();
            }
            compareThumbnailBrowserStates_[roleIndex].selectedPath = compareSession_.PanePath()[storageIndex];
            compareThumbnailBrowserStates_[roleIndex].visible = true;
            compareThumbnailBrowserStates_[roleIndex].closing = true;
            compareThumbnailBrowserStates_[roleIndex].transitionUsesCommittedBitmap =
                compareSession_.PaneBitmap()[storageIndex] != nullptr;
            compareThumbnailBrowserStates_[roleIndex].transitionStartedAt = UiMotionNowMs();
            compareThumbnailBrowserStates_[roleIndex].hoverItem.reset();
            if (thumbnailChromeActiveComparePane_ == pane) CloseThumbnailPopupPanels(false);
            LayoutThumbnailSearchEdit();
            RefreshUiFeedbackTicker();
            UpdateToolbarState();
            suppressViewportDoubleClickUntil_ = GetTickCount64() +
                static_cast<ULONGLONG>(GetDoubleClickTime()) + 80u;
            InvalidateComparePane(pane);
            InvalidateSiblingCompareThumbnailBrowsers(pane);
        } else {
            compareThumbnailBrowserStates_[roleIndex].suppressAutomaticEmptyPicker = false;
            SetThumbnailSidebarExpanded(true);
            ResetThumbnailPrefetchFailuresForNewBrowserSession();
            compareThumbnailBrowserStates_[roleIndex].scrollRow = 0;
            compareThumbnailBrowserStates_[roleIndex].selectedPath.clear();
            compareThumbnailBrowserStates_[roleIndex].hoverItem.reset();
            const auto& panePath = compareSession_.PanePath()[storageIndex];
            PrepareThumbnailBrowserForSource(panePath.empty()
                ? compareSession_.PanePath()[CompareRoleIndex(CompareRole::Original)] : panePath);
            const auto rects = ComparePaneRects();
            const D2D1_RECT_F paneSide = rects[static_cast<std::size_t>(pane)];
            compareThumbnailBrowserStates_[roleIndex].sourceRect = compareSession_.PaneBitmap()[storageIndex]
                ? ComparePaneTargetDestinationRect(pane, compareSession_.PaneBitmap()[storageIndex], paneSide)
                : D2D1::RectF((paneSide.left + paneSide.right) * 0.5f - UiF(24.0f), (paneSide.top + paneSide.bottom) * 0.5f - UiF(24.0f),
                    (paneSide.left + paneSide.right) * 0.5f + UiF(24.0f), (paneSide.top + paneSide.bottom) * 0.5f + UiF(24.0f));
            BeginCompareThumbnailBrowserTransition(pane, false);
            EnsureThumbnailSearchEdit();
            LayoutThumbnailSearchEdit();
            QueueCompareEmptyPickerPrefetch(pane);
        }
    }

    void BeginCompareThumbnailBrowserSelection(int pane, const std::wstring& selectedPath) {
        if (pane < 0 || pane >= ComparePaneCount() || selectedPath.empty()) return;
        const std::size_t roleIndex = CompareRoleIndex(CompareRoleAtPane(pane));
        ThumbnailBrowserState& state = compareThumbnailBrowserStates_[roleIndex];
        if (!state.visible) return;

        const auto& folders = ThumbnailBrowserChildFolders();
        const auto& sourceFiles = NormalThumbnailBrowserSourceFiles();
        const auto candidates = CompareEmptyPickerCandidateIndices(pane);
        const D2D1_RECT_F side = CompareThumbnailBrowserGridRect(pane);
        const CompareEmptyPickerLayout layout = BuildCompareEmptyPickerLayout(pane, side, folders.size() + candidates.size());
        state.sourceRect = D2D1_RECT_F();
        for (std::size_t ordinal = 0u; ordinal < candidates.size(); ++ordinal) {
            if (candidates[ordinal] >= sourceFiles.size() ||
                !SamePath(sourceFiles[candidates[ordinal]], selectedPath)) continue;
            const std::size_t item = folders.size() + ordinal;
            if (item >= layout.firstItem && item < layout.firstItem + layout.visibleCapacity) {
                state.sourceRect = ThumbnailCardImageRect(CompareEmptyPickerCellRect(layout, item - layout.firstItem));
            }
            break;
        }
        state.selectedPath = selectedPath;
        BeginCompareThumbnailBrowserTransition(pane, true);
    }

    void CloseCompareThumbnailBrowser(int pane, bool immediate = false) {
        if (pane < 0 || pane >= ComparePaneCount()) return;
        const std::size_t roleIndex = CompareRoleIndex(CompareRoleAtPane(pane));
        ThumbnailBrowserState& state = compareThumbnailBrowserStates_[roleIndex];
        if (!state.visible) {
            // Empty panes are shown as automatic pickers. Dismissing one must
            // produce a real empty pane rather than immediately reopening it.
            if (!ComparePaneShowsThumbnailBrowser(pane) || !ComparePaneIsEmptyReplaceable(pane) ||
                CompareFamilyLookupPendingForPane(pane)) return;
            // The picker filename tooltip belongs to the picker hover surface.
            // Revoke it as soon as that surface starts closing, even if the
            // pointer remains stationary.
            ClearThumbnailFilenameTooltip();
            state.suppressAutomaticEmptyPicker = true;
            if (!immediate && settings_.uiAnimations) {
                state.selectedPath.clear();
                state.sourceRect = D2D1_RECT_F();
                if (thumbnailChromeActiveComparePane_ == pane) CloseThumbnailPopupPanels(false);
                BeginCompareThumbnailBrowserTransition(pane, true);
                LayoutThumbnailSearchEdit();
                return;
            }
            state.visible = false;
            state.closing = false;
            state.transitionStartedAt = 0u;
            state.selectedPath.clear();
            state.hoverItem.reset();
            state.prefetchPending = false;
            if (thumbnailChromeActiveComparePane_ == pane) {
                thumbnailChromeActiveComparePane_ = -1;
                for (int candidatePane = 0; candidatePane < ComparePaneCount(); ++candidatePane) {
                    if (candidatePane != pane && ComparePaneShowsThumbnailBrowser(candidatePane)) {
                        thumbnailChromeActiveComparePane_ = candidatePane;
                        break;
                    }
                }
                if (thumbnailChromeActiveComparePane_ < 0) CloseThumbnailPopupPanels(false);
            }
            LayoutThumbnailSearchEdit();
            UpdateToolbarState();
            InvalidateComparePane(pane);
            InvalidateSiblingCompareThumbnailBrowsers(pane);
            return;
        }
        if (ComparePaneIsEmptyReplaceable(pane)) state.suppressAutomaticEmptyPicker = true;
        if (!immediate) {
            ClearThumbnailFilenameTooltip();
            const std::size_t storageIndex = CompareStorageIndexForPane(pane);
            const auto& folders = ThumbnailBrowserChildFolders();
            const auto& sourceFiles = NormalThumbnailBrowserSourceFiles();
            const auto candidates = CompareEmptyPickerCandidateIndices(pane);
            const D2D1_RECT_F side = CompareThumbnailBrowserGridRect(pane);
            const CompareEmptyPickerLayout layout = BuildCompareEmptyPickerLayout(
                pane, side, folders.size() + candidates.size());
            std::size_t foundOrdinal = static_cast<std::size_t>(-1);
            for (std::size_t i = 0u; i < candidates.size(); ++i) {
                if (candidates[i] < sourceFiles.size() && !compareSession_.PanePath()[storageIndex].empty() &&
                    SamePath(sourceFiles[candidates[i]], compareSession_.PanePath()[storageIndex])) {
                    foundOrdinal = i;
                    break;
                }
            }
            if (foundOrdinal != static_cast<std::size_t>(-1)) {
                const std::size_t item = folders.size() + foundOrdinal;
                if (item >= layout.firstItem && item < layout.firstItem + layout.visibleCapacity) {
                    compareThumbnailBrowserStates_[roleIndex].sourceRect = ThumbnailCardImageRect(CompareEmptyPickerCellRect(layout, item - layout.firstItem));
                } else {
                    compareThumbnailBrowserStates_[roleIndex].sourceRect = D2D1_RECT_F();
                }
            } else {
                compareThumbnailBrowserStates_[roleIndex].sourceRect = D2D1_RECT_F();
            }
            compareThumbnailBrowserStates_[roleIndex].selectedPath = compareSession_.PanePath()[storageIndex];
            BeginCompareThumbnailBrowserTransition(pane, true);
            return;
        }
        if (settings_.uiAnimations && compareThumbnailBrowserStates_[roleIndex].closing &&
            compareThumbnailBrowserStates_[roleIndex].transitionStartedAt != 0u) {
            return;
        }
        ClearThumbnailFilenameTooltip();
        // Thumbnail selection is a navigation commit, not a cosmetic toggle.
        // Retire the browser synchronously before starting the replacement load so
        // the selected pane immediately returns to the large-image canvas even if
        // the UI animation ticker is paused by focus/DPI/window transitions.
        compareThumbnailBrowserStates_[roleIndex].visible = false;
        compareThumbnailBrowserStates_[roleIndex].closing = false;
        compareThumbnailBrowserStates_[roleIndex].transitionStartedAt = 0u;
        compareThumbnailBrowserStates_[roleIndex].transitionUsesCommittedBitmap = false;
        compareThumbnailBrowserStates_[roleIndex].hoverItem.reset();
        compareThumbnailBrowserStates_[roleIndex].selectedPath.clear();
        compareThumbnailBrowserStates_[roleIndex].prefetchPending = true;
        if (thumbnailChromeActiveComparePane_ == pane) {
            thumbnailChromeActiveComparePane_ = -1;
            for (int candidatePane = 0; candidatePane < ComparePaneCount(); ++candidatePane) {
                if (candidatePane != pane && ComparePaneShowsThumbnailBrowser(candidatePane)) {
                    thumbnailChromeActiveComparePane_ = candidatePane;
                    break;
                }
            }
            if (thumbnailChromeActiveComparePane_ < 0) {
                CloseThumbnailPopupPanels(false);
                HideThumbnailSearchEdit();
            }
        }
        RefreshUiFeedbackTicker();
        UpdateToolbarState();
        InvalidateComparePane(pane);
        InvalidateSiblingCompareThumbnailBrowsers(pane);
    }

    bool NormalThumbnailBrowserTransitionAnimating() const noexcept {
        return normalThumbnailBrowserState_.transitionStartedAt != 0u &&
            UiMotionNowMs() - normalThumbnailBrowserState_.transitionStartedAt <
                kThumbnailBrowserTransitionDurationMs;
    }

    float NormalThumbnailBrowserTransitionProgress() const noexcept {
        if (normalThumbnailBrowserState_.transitionStartedAt == 0u) return 1.0f;
        return fasticc::UiMotionRuntime::Progress(
            normalThumbnailBrowserState_.transitionStartedAt, kThumbnailBrowserTransitionDurationMs);
    }

    bool CurrentImageActuallyDisplays(const std::wstring& path) const {
        const auto key = LogicalCacheKey(path);
        if (key.empty() || !currentImage_ || !bitmap_ || key != LogicalCacheKey(CurrentSourcePath())) {
            return false;
        }
        if (currentImageMatchesSource_) return true;
        if (!displayedSourceIdentity_.valid || key != LogicalCacheKey(displayedSourceIdentityPath_)) {
            return false;
        }
        // A committed progressive draft belongs to the selected source. The
        // close still waits for outstanding viewport/detail work when present.
        if (currentImage_->progressiveDraft) return true;
        if (editWorkspaceRuntime_.Session().Active()) {
            return currentImage_->editPreview &&
                key == LogicalCacheKey(editWorkspaceRuntime_.SourcePath()) &&
                SameFileIdentity(displayedSourceIdentity_, editWorkspaceRuntime_.SourceIdentity());
        }
        // Ordinary history can restore an in-memory edit after a disk Undo,
        // and leaving the editor can retain a rendered preview. Both belong to
        // the displayed source only once foreground navigation has settled.
        return !imageLoad_.IsForegroundActive() && !navigationAwaitingNewFrame_ &&
            (dirty_ || currentImage_->editPreview);
    }

    bool NormalThumbnailBrowserHasSelectedPresentation() const {
        return CurrentImageActuallyDisplays(normalThumbnailBrowserState_.selectedPath);
    }

    bool NormalThumbnailBrowserSelectedContentReady() const {
        if (!normalThumbnailBrowserState_.closing || normalThumbnailBrowserState_.selectedPath.empty()) return true;
        // A thumbnail selection can be superseded or rejected while its close
        // animation is already running (for example when a save/discard prompt is
        // cancelled, or another navigation wins).  Once the current source no
        // longer matches the selected path, no foreground completion can ever make
        // this stale close request ready.  Retire it instead of leaving the browser
        // visible forever and permanently disabling the normal toolbar controls.
        if (LogicalCacheKey(normalThumbnailBrowserState_.selectedPath) != LogicalCacheKey(CurrentSourcePath())) {
            // The selected B path is resolved asynchronously, so A remains the
            // current logical source for a short interval. Keep B's final proxy
            // frame covering A until that exact resolver request commits/fails;
            // otherwise the close sequence visibly becomes B -> A -> B.
            const std::uint64_t requestGeneration =
                normalThumbnailBrowserState_.transitionInitialPathGeneration;
            if (requestGeneration != 0u &&
                requestGeneration == folderBrowse_.CurrentInitialPathGeneration() &&
                folderBrowse_.InitialPathResolvePending()) {
                return false;
            }
            return true;
        }
        const auto& path = normalThumbnailBrowserState_.selectedPath;
        if (qiewer::integration::DecideBrowseRoute(path, false).route ==
            qiewer::integration::BrowseRoute::DeferredPreview2D) {
            return !advancedPreviewBrowsePending_ && !imageLoad_.IsForegroundActive();
        }
        if (BrowseContentKindForPath(path) != BrowseContentKind::Image2D) {
            return !imageLoad_.IsForegroundActive();
        }
        if (NormalThumbnailBrowserHasSelectedPresentation()) {
            // Keep the selected thumbnail/proxy covering the old full-size view
            // until the selected source has actually settled.  Exposing the first
            // committed preview while a native/detail upgrade is still in flight
            // produces the visible zoom -> flash -> final-image sequence.
            // An accepted prefetch handoff releases its scheduling fence after
            // the raster paint. The browser has to uncover that paint first.
            const bool foregroundStillPreparing =
                imageLoad_.HasForegroundDecodeOwner() || imageLoad_.HasForegroundPresentationOwner() ||
                (imageLoad_.SchedulingFenceActive() && !postPaintReleaseHandoffFencePending_);
            if (foregroundStillPreparing || imageLoad_.UpgradeInFlightCount() > 0u ||
                imageLoad_.PendingUpgradeQueueCount() > 0u || imageLoad_.HasPendingFullUpgrade() ||
                HasPendingStableFullResolutionCommit()) {
                return false;
            }
            return true;
        }
        // A failed foreground load has already committed its error/empty state. Do
        // not leave the browser permanently pinned at the transition endpoint.
        return !imageLoad_.IsForegroundActive() && (!currentImage_ || !bitmap_);
    }

    bool FinalizeNormalThumbnailBrowserCloseIfReady(bool invalidate = true) {
        if (!normalThumbnailBrowserState_.visible || !normalThumbnailBrowserState_.closing ||
            NormalThumbnailBrowserTransitionAnimating() || !NormalThumbnailBrowserSelectedContentReady()) {
            return false;
        }
        normalThumbnailBrowserState_.visible = false;
        normalThumbnailBrowserState_.closing = false;
        normalThumbnailBrowserState_.transitionStartedAt = 0u;
        normalThumbnailBrowserState_.transitionUsesCommittedBitmap = false;
        SafeRelease(normalThumbnailBrowserState_.frozenTransitionBitmap);
        normalThumbnailBrowserState_.transitionInitialPathGeneration = 0u;
        normalThumbnailBrowserState_.hoverItem.reset();
        ClearThumbnailFilenameTooltip();
        normalThumbnailFocusedItem_.reset();
        normalThumbnailBrowserState_.selectedPath.clear();
        normalThumbnailBrowserState_.prefetchPending = false;
        CloseThumbnailPopupPanels(false);
        HideThumbnailSearchEdit();
        if (advancedPreviewHost_.AdvancedActive()) {
            advancedPreviewHost_.RefreshSurfaceVisibility();
            RevealToolbarForAdvancedPreview(CurrentBrowseContentIsModel());
        }
        // The close animation can finish from the UI ticker with invalidate
        // false. Native edit controls were disabled for thumbnail mode and
        // must be restored at the same state transition, even on that path.
        UpdateToolbarState();
        if (invalidate) InvalidateImageViewport();
        RefreshUiFeedbackTicker();
        return true;
    }

    void RetireNormalThumbnailBrowserCloseForFailedTarget(const std::wstring& path) {
        if (!normalThumbnailBrowserState_.visible || !normalThumbnailBrowserState_.closing ||
            !SamePath(path, normalThumbnailBrowserState_.selectedPath) ||
            !SamePath(path, CurrentSourcePath()) || imageLoad_.IsForegroundActive()) return;
        // The selected request is terminal. A retained canvas can belong to the
        // previous file and must never be promoted as the selected presentation.
        if (!NormalThumbnailBrowserHasSelectedPresentation()) {
            normalThumbnailBrowserState_.selectedPath.clear();
            normalThumbnailBrowserState_.transitionStartedAt = 0u;
        }
        FinalizeNormalThumbnailBrowserCloseIfReady(false);
    }

    void BeginNormalThumbnailBrowserTransition(bool closing) {
        const bool collapseAdvancedToolbar = !closing && advancedPreviewHost_.AdvancedActive();
        if (!settings_.uiAnimations) {
            normalThumbnailBrowserState_.visible = true;
            normalThumbnailBrowserState_.closing = closing;
            if (!closing) normalThumbnailBrowserState_.transitionInitialPathGeneration = 0u;
            if (closing) {
                normalThumbnailBrowserState_.transitionUsesCommittedBitmap =
                    NormalThumbnailBrowserHasSelectedPresentation();
            } else {
                normalThumbnailBrowserState_.transitionUsesCommittedBitmap = false;
                SafeRelease(normalThumbnailBrowserState_.frozenTransitionBitmap);
            }
            normalThumbnailBrowserState_.transitionStartedAt = 0u;
            if (collapseAdvancedToolbar) SetToolbarAutoHideStateImmediate(true, false);
            if (closing) {
                normalThumbnailBrowserState_.hoverItem.reset();
                normalThumbnailBrowserState_.prefetchPending = false;
                // No-motion mode skips geometry only. Keep the final thumbnail
                // covering the old image until the requested bitmap is committed.
                FinalizeNormalThumbnailBrowserCloseIfReady(false);
            }
            UpdateToolbarState();
            InvalidateImageViewport();
            return;
        }
        normalThumbnailBrowserState_.visible = true;
        normalThumbnailBrowserState_.closing = closing;
        if (!closing) normalThumbnailBrowserState_.transitionInitialPathGeneration = 0u;
        if (closing) {
            normalThumbnailBrowserState_.transitionUsesCommittedBitmap =
                NormalThumbnailBrowserHasSelectedPresentation();
        } else {
            normalThumbnailBrowserState_.transitionUsesCommittedBitmap = false;
            SafeRelease(normalThumbnailBrowserState_.frozenTransitionBitmap);
        }
        normalThumbnailBrowserState_.transitionStartedAt = UiMotionNowMs();
        if (collapseAdvancedToolbar) {
            // The surface is ThumbnailBrowser now, so snapshot animation is safe:
            // there are no 3D toolbar controls that need to stay interactive while
            // the thumbnail wall owns input.
            SetToolbarAutoHideTarget(true, true);
        }
        if (closing) normalThumbnailBrowserState_.hoverItem.reset();
        RefreshUiFeedbackTicker();
        UpdateToolbarState();
        InvalidateImageViewport();
    }

    D2D1_RECT_F TargetImageDestinationRect(D2D1_SIZE_U size, const D2D1_RECT_F& fallbackBounds) const {
        if (NormalThumbnailBrowserHasSelectedPresentation() &&
            currentImage_->width > 0 && currentImage_->height > 0) {
            return DestinationRect();
        }
        if (size.width > 0 && size.height > 0) {
            const RECT viewport = fitMode_ ? ImageFitViewportRect() : ImageCanvasRect();
            const float vw = static_cast<float>(viewport.right - viewport.left);
            const float vh = static_cast<float>(viewport.bottom - viewport.top);
            const float scale = std::min(vw / static_cast<float>(size.width), vh / static_cast<float>(size.height));
            const float w = static_cast<float>(size.width) * scale;
            const float h = static_cast<float>(size.height) * scale;
            const float cx = static_cast<float>(viewport.left) + vw * 0.5f;
            const float cy = static_cast<float>(viewport.top) + vh * 0.5f;
            return D2D1::RectF(cx - w * 0.5f, cy - h * 0.5f, cx + w * 0.5f, cy + h * 0.5f);
        }
        return fallbackBounds;
    }

    void DrawNormalThumbnailBrowserTransitionOverlay(const D2D1_RECT_F& viewport, bool holdFinalFrame = false) {
        if (!renderTarget_ || (!holdFinalFrame && !NormalThumbnailBrowserTransitionAnimating())) return;
        const float progress = holdFinalFrame
            ? 1.0f
            : std::clamp(NormalThumbnailBrowserTransitionProgress(), 0.0f, 1.0f);
        if (normalThumbnailBrowserState_.closing && !holdFinalFrame) {
            ID2D1SolidColorBrush* fadeBackdrop = GetCachedSolidColorBrush(
                D2D1::ColorF(0.91f, 0.91f, 0.91f, 0.96f * (1.0f - progress)));
            if (fadeBackdrop) renderTarget_->FillRectangle(viewport, fadeBackdrop);
            SafeRelease(fadeBackdrop);
        }
        const bool committedSelected = normalThumbnailBrowserState_.transitionUsesCommittedBitmap &&
            normalThumbnailBrowserState_.closing && NormalThumbnailBrowserHasSelectedPresentation();
        const bool selectedMatchesCurrent = normalThumbnailBrowserState_.selectedPath.empty() ||
            SamePath(normalThumbnailBrowserState_.selectedPath, CurrentSourcePath());
        ID2D1Bitmap* transitionBitmap = committedSelected
            ? bitmap_
            : (normalThumbnailBrowserState_.frozenTransitionBitmap
                ? normalThumbnailBrowserState_.frozenTransitionBitmap
                : (normalThumbnailBrowserState_.closing && !normalThumbnailBrowserState_.selectedPath.empty()
                    ? CleanThumbnailTransitionProxyForPath(normalThumbnailBrowserState_.selectedPath) : bitmap_));
        // A Shell tile can contain an irreversible baked format label. It is
        // valid in the grid, but cannot become a magnified full-canvas frame.
        // Never animate an unrelated prior image out of a newly clicked card's rect.
        if (!transitionBitmap && (!normalThumbnailBrowserState_.closing || selectedMatchesCurrent)) {
            transitionBitmap = bitmap_;
        }
        if (!transitionBitmap) {
            if (normalThumbnailBrowserState_.closing && !holdFinalFrame &&
                normalThumbnailBrowserState_.sourceRect.right > normalThumbnailBrowserState_.sourceRect.left &&
                normalThumbnailBrowserState_.sourceRect.bottom > normalThumbnailBrowserState_.sourceRect.top) {
                const D2D1_RECT_F ghost = LerpRect(normalThumbnailBrowserState_.sourceRect, viewport, progress);
                ID2D1SolidColorBrush* placeholder = GetCachedSolidColorBrush(D2D1::ColorF(0.94f, 0.94f, 0.94f, 1.0f));
                if (placeholder) renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(ghost, UiF(6.0f), UiF(6.0f)), placeholder);
                SafeRelease(placeholder);
            } else {
                ID2D1SolidColorBrush* waiting = GetCachedSolidColorBrush(D2D1::ColorF(0.93f, 0.93f, 0.93f, 1.0f));
                if (waiting) renderTarget_->FillRectangle(viewport, waiting);
                SafeRelease(waiting);
            }
            return;
        }
        const bool tiledCanvas = transitionBitmap == bitmap_ && normalTiledPresentation_.Matches(currentImage_.get());
        const D2D1_SIZE_U sourceSize = tiledCanvas
            ? D2D1::SizeU(normalTiledPresentation_.width, normalTiledPresentation_.height)
            : transitionBitmap->GetPixelSize();
        const D2D1_RECT_F large = TargetImageDestinationRect(sourceSize, viewport);
        D2D1_RECT_F startRect = normalThumbnailBrowserState_.sourceRect;
        if (startRect.right <= startRect.left || startRect.bottom <= startRect.top) {
            const float centerX = (large.left + large.right) * 0.5f;
            const float centerY = (large.top + large.bottom) * 0.5f;
            const float smallScale = 0.34f;
            startRect = D2D1::RectF(
                centerX - (large.right - large.left) * smallScale * 0.5f,
                centerY - (large.bottom - large.top) * smallScale * 0.5f,
                centerX + (large.right - large.left) * smallScale * 0.5f,
                centerY + (large.bottom - large.top) * smallScale * 0.5f);
        }
        const D2D1_RECT_F destination = LerpRect(startRect, large, progress);
        const float imageOpacity = (normalThumbnailBrowserState_.closing || holdFinalFrame) ? 1.0f : progress;
        if (tiledCanvas) {
            DrawTiledD2dPresentation(normalTiledPresentation_, destination, imageOpacity,
                D2D1_INTERPOLATION_MODE_LINEAR);
            return;
        }
        const D2D1_RECT_F transitionSrc = D2D1::RectF(
            0.0f, 0.0f, static_cast<float>(sourceSize.width), static_cast<float>(sourceSize.height));
        DrawBitmapScaled(transitionBitmap, destination, imageOpacity,
            D2D1_INTERPOLATION_MODE_LINEAR, &transitionSrc);
    }

    float MeasureSingleLineTextWidth(const std::wstring& text, IDWriteTextFormat* format = nullptr) const {
        IDWriteTextFormat* effectiveFormat = format ? format : timelineTextFormat_;
        if (text.empty()) return 0.0f;
        const float fallbackSize = effectiveFormat ? effectiveFormat->GetFontSize()
            : UiF(fasticc::UiToastStyle::fontSize);
        if (!dwriteFactory_ || !effectiveFormat) {
            float est = 0.0f;
            for (wchar_t ch : text) est += (ch > 0x7Fu) ? fallbackSize : fallbackSize * 0.58f;
            return est;
        }
        IDWriteTextLayout* measure = nullptr;
        if (FAILED(dwriteFactory_->CreateTextLayout(
                text.c_str(), static_cast<UINT32>(text.size()), effectiveFormat,
                32768.0f, std::max(UiF(24.0f), fallbackSize * 2.0f), &measure)) || !measure) {
            SafeRelease(measure);
            float est = 0.0f;
            for (wchar_t ch : text) est += (ch > 0x7Fu) ? fallbackSize : fallbackSize * 0.58f;
            return est;
        }
        measure->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        DWRITE_TEXT_METRICS metrics{};
        const HRESULT hr = measure->GetMetrics(&metrics);
        SafeRelease(measure);
        if (SUCCEEDED(hr)) {
            return std::max(metrics.width, metrics.widthIncludingTrailingWhitespace);
        }
        float est = 0.0f;
        for (wchar_t ch : text) est += (ch > 0x7Fu) ? fallbackSize : fallbackSize * 0.58f;
        return est;
    }

    int MeasureControlButtonTextWidth(const std::wstring& text) const {
        if (text.empty()) return 0;
        if (hwnd_ && controlFont_) {
            HDC dc = GetDC(hwnd_);
            if (dc) {
                HGDIOBJ old = SelectObject(dc, controlFont_);
                SIZE sz{};
                const BOOL ok = GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()), &sz);
                if (old) SelectObject(dc, old);
                ReleaseDC(hwnd_, dc);
                if (ok && sz.cx > 0) return sz.cx;
            }
        }
        return static_cast<int>(std::ceil(MeasureSingleLineTextWidth(text)));
    }

    struct NormalThumbnailBrowserChromeLayout {
        D2D1_RECT_F canvas{};
        D2D1_RECT_F pickerHeader{};
        D2D1_RECT_F pickerCloseButton{};
        D2D1_RECT_F topBar{};
        D2D1_RECT_F grid{};
        D2D1_RECT_F sidebar{};
        D2D1_RECT_F sidebarContent{};
        D2D1_RECT_F sidebarToggle{};
        D2D1_RECT_F searchButton{};
        D2D1_RECT_F searchRecursiveToggle{};
        D2D1_RECT_F searchClearButton{};
        D2D1_RECT_F searchField{};
        D2D1_RECT_F addressBar{};
        D2D1_RECT_F compareButton{};
        D2D1_RECT_F collageButton{};
        D2D1_RECT_F quickTimeButton{};
        D2D1_RECT_F quickSizeButton{};
        D2D1_RECT_F quickResButton{};
        D2D1_RECT_F filterButton{};
        D2D1_RECT_F filterResetButton{};
        D2D1_RECT_F sortButton{};
        D2D1_RECT_F sortAscendingButton{};
        D2D1_RECT_F sortDescendingButton{};
        D2D1_RECT_F similarityButton{};
        D2D1_RECT_F sizeLargeButton{};
        D2D1_RECT_F sizeMediumButton{};
        D2D1_RECT_F sizeSmallButton{};
        D2D1_RECT_F resultCountRect{};
        D2D1_RECT_F backButton{};
        D2D1_RECT_F forwardButton{};
        D2D1_RECT_F refreshButton{};
        D2D1_RECT_F popupPanel{};
        D2D1_RECT_F customFilterField{};
        D2D1_RECT_F customFilterResetButton{};
        D2D1_RECT_F customFilterApplyButton{};
        std::wstring pickerTitle;
        std::wstring searchScopeLabel;
        std::wstring quickTimeLabel;
        std::wstring quickSizeLabel;
        std::wstring quickResLabel;
        std::wstring filterLabel;
        std::wstring filterResetLabel;
        std::wstring sortLabel;
        std::wstring similarityLabel;
        std::wstring compareLabel;
        std::wstring collageLabel;
        std::wstring resultCountLabel;
        bool showQuickFilterPills = false;
        bool sortDirectionIconOnly = false;
        bool popupCompact = false;
    };

    float ThumbnailSidebarVisibilityProgress() const noexcept {
        const float target = settings_.thumbnailSidebarExpanded ? 1.0f : 0.0f;
        if (!thumbnailSidebarAnimationActive_ || thumbnailSidebarAnimationStartedAt_ == 0u || !settings_.uiAnimations) return target;
        const ULONGLONG elapsed = UiMotionNowMs() - thumbnailSidebarAnimationStartedAt_;
        const float t = std::clamp(static_cast<float>(elapsed) / static_cast<float>(kThumbnailSidebarTransitionDurationMs), 0.0f, 1.0f);
        return thumbnailSidebarAnimationFrom_ + (target - thumbnailSidebarAnimationFrom_) * EaseOutCubic(t);
    }

    void SetThumbnailSidebarExpanded(bool expanded) {
        if (settings_.thumbnailSidebarExpanded == expanded) return;
        const float current = ThumbnailSidebarVisibilityProgress();
        settings_.thumbnailSidebarExpanded = expanded;
        if (settings_.uiAnimations) {
            thumbnailSidebarAnimationFrom_ = current;
            thumbnailSidebarAnimationStartedAt_ = UiMotionNowMs();
            thumbnailSidebarAnimationActive_ = true;
        } else {
            thumbnailSidebarAnimationFrom_ = expanded ? 1.0f : 0.0f;
            thumbnailSidebarAnimationStartedAt_ = 0u;
            thumbnailSidebarAnimationActive_ = false;
        }
        normalThumbnailBrowserState_.hoverItem.reset();
        for (auto& state : compareThumbnailBrowserStates_) state.hoverItem.reset();
        normalThumbnailBrowserState_.prefetchPending = true;
        QueueSettingsSave();
        LayoutThumbnailSearchEdit();
        QueueNormalThumbnailBrowserPrefetch();
        if (workspaceMode_ == WorkspaceMode::Compare) {
            for (int pane = 0; pane < ComparePaneCount(); ++pane) {
                if (ComparePaneShowsThumbnailBrowser(pane)) QueueCompareEmptyPickerPrefetch(pane);
            }
        }
        RefreshUiFeedbackTicker();
        InvalidateImageViewport();
    }

    struct ThumbnailFilterChipSlot {
        UINT command = 0u;
        const wchar_t* label = nullptr;
        D2D1_RECT_F rect{};
        bool available = true;
        bool dividerBefore = false;
        float dividerX = 0.0f;
        float dividerTop = 0.0f;
        float dividerBottom = 0.0f;
    };

    struct ThumbnailFilterGroupHeading {
        const wchar_t* label = nullptr;
        D2D1_RECT_F rect{};
    };

    struct ThumbnailFilterTextSlot {
        UINT command = 0u;
        std::wstring label;
        D2D1_RECT_F rect{};
        bool active = false;
        int extraInt = 0;
    };

    struct ThumbnailFilterRectLabel {
        std::wstring label;
        D2D1_RECT_F rect{};
        DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING;
        bool muted = true;
        bool bold = false;
    };

    struct ThumbnailFilterPopupLayout {
        D2D1_RECT_F headerRect{};
        D2D1_RECT_F headerTitleRect{};
        D2D1_RECT_F headerPreviewRect{};
        D2D1_RECT_F headerCancelRect{};
        D2D1_RECT_F scrollArea{};
        D2D1_RECT_F footerRect{};
        D2D1_RECT_F footerResetRect{};
        D2D1_RECT_F footerApplyRect{};
        D2D1_RECT_F timeModeModifiedRect{};
        D2D1_RECT_F timeModeCreatedRect{};
        D2D1_RECT_F dateStartRect{};
        D2D1_RECT_F dateEndRect{};
        D2D1_RECT_F sizeMinRect{};
        D2D1_RECT_F sizeMaxRect{};
        D2D1_RECT_F minWidthRect{};
        D2D1_RECT_F minHeightRect{};
        D2D1_RECT_F excludeInputRect{};
        D2D1_RECT_F advancedExtToggleRect{};
        D2D1_RECT_F advancedExtBoxRect{};
        std::vector<ThumbnailFilterGroupHeading> headings;
        std::vector<ThumbnailFilterRectLabel> labels;
        std::vector<std::pair<D2D1_POINT_2F, D2D1_POINT_2F>> dashedLines;
        std::vector<ThumbnailFilterChipSlot> chips;
        std::vector<ThumbnailFilterTextSlot> quickLinks;
        std::vector<ThumbnailFilterTextSlot> excludeTags;
        std::vector<ThumbnailFilterTextSlot> exactExtChips;
        std::vector<ThumbnailFilterChipSlot> orientChips;
        std::wstring previewLabel;
        std::wstring applyLabel;
        std::wstring excludeCounterLabel;
        bool twoColumn = true;
        float contentHeight = 0.0f;
        float panelBottom = 0.0f;
        float maxScroll = 0.0f;
        float scrollOffset = 0.0f;
    };

    static bool ParseThumbnailFilterDateYyyyMmDd(const std::wstring& raw, bool endOfDay, std::uint64_t& outUtcFileTime) {
        std::wstring text = raw;
        while (!text.empty() && std::iswspace(text.front())) text.erase(text.begin());
        while (!text.empty() && std::iswspace(text.back())) text.pop_back();
        if (text.empty()) return false;
        for (wchar_t& ch : text) {
            if (ch == L'/' || ch == L'.') ch = L'-';
        }
        int y = 0, m = 0, d = 0;
        wchar_t extra = 0;
        if (swscanf_s(text.c_str(), L"%d-%d-%d%lc", &y, &m, &d, &extra, 1u) != 3) return false;
        if (y < 1970 || y > 2100 || m < 1 || m > 12 || d < 1 || d > 31) return false;
        SYSTEMTIME st{};
        st.wYear = static_cast<WORD>(y);
        st.wMonth = static_cast<WORD>(m);
        st.wDay = static_cast<WORD>(d);
        st.wHour = endOfDay ? 23 : 0;
        st.wMinute = endOfDay ? 59 : 0;
        st.wSecond = endOfDay ? 59 : 0;
        st.wMilliseconds = endOfDay ? 999 : 0;
        FILETIME localFt{};
        if (!SystemTimeToFileTime(&st, &localFt)) return false;
        SYSTEMTIME roundTrip{};
        if (!FileTimeToSystemTime(&localFt, &roundTrip) ||
            roundTrip.wYear != st.wYear || roundTrip.wMonth != st.wMonth || roundTrip.wDay != st.wDay) {
            return false;
        }
        FILETIME utcFt{};
        if (!LocalFileTimeToFileTime(&localFt, &utcFt)) return false;
        ULARGE_INTEGER u{};
        u.LowPart = utcFt.dwLowDateTime;
        u.HighPart = utcFt.dwHighDateTime;
        outUtcFileTime = u.QuadPart;
        return true;
    }

    static std::wstring FormatThumbnailFilterDateYyyyMmDd(std::uint64_t utcFileTime) {
        if (utcFileTime == 0u) return {};
        ULARGE_INTEGER u{};
        u.QuadPart = utcFileTime;
        FILETIME utcFt{};
        utcFt.dwLowDateTime = u.LowPart;
        utcFt.dwHighDateTime = u.HighPart;
        FILETIME localFt{};
        SYSTEMTIME st{};
        if (!FileTimeToLocalFileTime(&utcFt, &localFt) || !FileTimeToSystemTime(&localFt, &st)) return {};
        wchar_t buf[32]{};
        swprintf_s(buf, L"%04u-%02u-%02u", st.wYear, st.wMonth, st.wDay);
        return buf;
    }

    static std::uint64_t ThumbnailFilterDaysAgoStartUtcFileTime(int days) {
        if (days <= 0) return 0u;
        FILETIME nowFt{};
        GetSystemTimeAsFileTime(&nowFt);
        ULARGE_INTEGER u{};
        u.LowPart = nowFt.dwLowDateTime;
        u.HighPart = nowFt.dwHighDateTime;
        const std::uint64_t span = static_cast<std::uint64_t>(days) * 24ull * 60ull * 60ull * 10000000ull;
        return u.QuadPart > span ? (u.QuadPart - span) : 0u;
    }

    static std::uint64_t ThumbnailFilterTodayUtcFileTime() {
        FILETIME nowFt{};
        GetSystemTimeAsFileTime(&nowFt);
        ULARGE_INTEGER u{};
        u.LowPart = nowFt.dwLowDateTime;
        u.HighPart = nowFt.dwHighDateTime;
        return u.QuadPart;
    }

    std::uint32_t ThumbnailPresentTypeMask() const {
        const auto& sourceFiles = NormalThumbnailBrowserSourceFiles();
        if (sourceFiles.empty()) return 0u;
        std::uint32_t mask = 0u;
        for (const auto& path : sourceFiles) {
            const BrowseContentKind kind = BrowseContentKindForPath(path);
            if (kind == BrowseContentKind::Model3D) {
                mask |= fasticc::kThumbnailTypeMask3d;
            } else if (kind == BrowseContentKind::PdfDocument) {
                mask |= fasticc::kThumbnailTypeMaskPdf;
            } else {
                const std::wstring ext = ToLower(std::filesystem::path(path).extension().wstring());
                if (fasticc::IsJpegFamilyExtension(ext)) mask |= fasticc::kThumbnailTypeMaskJpg;
                else if (ext == L".png") mask |= fasticc::kThumbnailTypeMaskPng;
                else if (ext == L".webp") mask |= fasticc::kThumbnailTypeMaskWebp;
                else if (ext == L".gif" || ext == L".apng") mask |= fasticc::kThumbnailTypeMaskGif;
                else if (ext == L".tif" || ext == L".tiff") mask |= fasticc::kThumbnailTypeMaskTiff;
                else if (fasticc::IsPsdExtension(ext)) mask |= fasticc::kThumbnailTypeMaskPsd;
                else if (IsRawExtension(path)) mask |= fasticc::kThumbnailTypeMaskRaw;
                else if (ext == L".hdr" || ext == L".exr" || ext == L".pic") mask |= fasticc::kThumbnailTypeMaskHdr;
                else if (ext == L".ai" || ext == L".svg") mask |= fasticc::kThumbnailTypeMaskVec;
            }
            if (mask == 0x7FFu) break;
        }
        return mask;
    }

    std::vector<std::wstring> ThumbnailPresentExactExtensions() const {
        const auto& sourceFiles = NormalThumbnailBrowserSourceFiles();
        std::unordered_set<std::wstring> seen;
        std::vector<std::wstring> exts;
        for (const auto& path : sourceFiles) {
            const std::wstring ext = ToLower(std::filesystem::path(path).extension().wstring());
            if (ext.empty()) continue;
            if (seen.insert(ext).second) exts.push_back(ext);
        }
        std::sort(exts.begin(), exts.end());
        return exts;
    }

    static bool ThumbnailFilterTimeUsesCreatedForState(
        const fasticc::ThumbnailFilterState& f, bool fallbackUseCreated) noexcept {
        if ((f.createdWithinDays > 0 || f.createdAfterFileTime || f.createdBeforeFileTime) &&
            f.modifiedWithinDays == 0 && !f.modifiedAfterFileTime && !f.modifiedBeforeFileTime) {
            return true;
        }
        if ((f.modifiedWithinDays > 0 || f.modifiedAfterFileTime || f.modifiedBeforeFileTime) &&
            f.createdWithinDays == 0 && !f.createdAfterFileTime && !f.createdBeforeFileTime) {
            return false;
        }
        return fallbackUseCreated;
    }

    bool ThumbnailFilterTimeUsesCreated() const noexcept {
        return ThumbnailFilterTimeUsesCreatedForState(folderBrowse_.ThumbnailFilter(), thumbnailFilterTimeUseCreated_);
    }

    bool ThumbnailFilterDraftTimeUsesCreated() const noexcept {
        return ThumbnailFilterTimeUsesCreatedForState(thumbnailFilterDraft_, thumbnailFilterDraftTimeUseCreated_);
    }

    int ThumbnailActiveFilterCountForState(const fasticc::ThumbnailFilterState& f) const noexcept {
        int count = 0;
        if (!f.extension.empty() || f.typeMask != 0u || !f.exactExtensions.empty()) ++count;
        if (f.createdWithinDays || f.modifiedWithinDays ||
            f.createdAfterFileTime || f.createdBeforeFileTime ||
            f.modifiedAfterFileTime || f.modifiedBeforeFileTime) ++count;
        if (f.minimumBytes || f.maximumBytes) ++count;
        if (f.minimumWidth || f.maximumWidth || f.minimumHeight || f.maximumHeight ||
            f.minimumLongEdge || f.maximumLongEdge || f.minimumPixels || f.maximumPixels) ++count;
        if (!f.excludeKeywords.empty()) ++count;
        if (f.orientation != fasticc::ThumbnailOrientationFilter::Any || f.aspectClass) ++count;
        return count;
    }

    std::pair<std::size_t, std::size_t> CountThumbnailMatchesForFilterState(
        const fasticc::ThumbnailFilterState& filter, bool compact) const {
        const auto& sourceFiles = NormalThumbnailBrowserSourceFiles();
        std::size_t total = 0u, matched = 0u;
        if (compact) {
            const std::wstring originalPath = compareSession_.PanePath()[CompareRoleIndex(CompareRole::Original)];
            for (const auto& path : sourceFiles) {
                if (!IsCompareRasterPath(path)) continue;
                if (!originalPath.empty() && SamePath(path, originalPath)) continue;
                ++total;
                if (ThumbnailMetadataPassesFilterState(path, filter)) ++matched;
            }
        } else {
            total = sourceFiles.size();
            for (const auto& path : sourceFiles) {
                if (ThumbnailMetadataPassesFilterState(path, filter)) ++matched;
            }
        }
        return {matched, total};
    }

    std::wstring ThumbnailQuickTimeLabel() const {
        const auto& f = folderBrowse_.ThumbnailFilter();
        const bool hasCreatedRange = f.createdAfterFileTime != 0u || f.createdBeforeFileTime != 0u;
        const bool hasModifiedRange = f.modifiedAfterFileTime != 0u || f.modifiedBeforeFileTime != 0u;
        if (!hasCreatedRange && !hasModifiedRange && f.modifiedWithinDays == 0) {
            if (f.createdWithinDays == 1) return L"最近一天";
            if (f.createdWithinDays == 7) return L"最近一周";
            if (f.createdWithinDays == 30) return L"最近一月";
            if (f.createdWithinDays == 365) return L"最近一年";
        }
        if (!hasCreatedRange && !hasModifiedRange && f.createdWithinDays == 0) {
            if (f.modifiedWithinDays == 1) return L"修改：1天";
            if (f.modifiedWithinDays == 7) return L"修改：7天";
            if (f.modifiedWithinDays == 30) return L"修改：30天";
            if (f.modifiedWithinDays == 365) return L"修改：1年";
        }
        if (f.createdWithinDays > 0 || f.modifiedWithinDays > 0 || hasCreatedRange || hasModifiedRange) {
            return L"自定义日期";
        }
        return L"不限时间";
    }

    std::wstring ThumbnailQuickSizeLabel() const {
        const auto& f = folderBrowse_.ThumbnailFilter();
        constexpr std::uint64_t kMB = 1024ull * 1024ull;
        if (!f.minimumBytes && !f.maximumBytes) return L"不限大小";
        if (!f.minimumBytes && (f.maximumBytes == kMB || f.maximumBytes == kMB - 1ull)) return L"1 MB 以下";
        if (f.minimumBytes == kMB && f.maximumBytes == 10ull * kMB) return L"1 – 10 MB";
        if ((f.minimumBytes == 10ull * kMB || f.minimumBytes == 10ull * kMB + 1ull) &&
            f.maximumBytes == 50ull * kMB) return L"10 – 50 MB";
        if ((f.minimumBytes == 50ull * kMB || f.minimumBytes == 50ull * kMB + 1ull) && !f.maximumBytes) return L"50 MB 以上";
        if (f.minimumBytes == 10ull * kMB + 1ull && !f.maximumBytes) return L">10 MB";
        return L"自定义大小";
    }

    std::wstring ThumbnailQuickResLabel() const {
        const auto& f = folderBrowse_.ThumbnailFilter();
        const bool hasOtherRes = f.minimumWidth || f.maximumWidth || f.minimumHeight ||
            f.maximumHeight || f.minimumPixels || f.maximumPixels;
        if (!hasOtherRes && !f.minimumLongEdge && !f.maximumLongEdge) return L"不限分辨率";
        if (!hasOtherRes && !f.minimumLongEdge && f.maximumLongEdge == 511u) return L"小于 0.5K";
        if (!hasOtherRes && !f.minimumLongEdge && f.maximumLongEdge == 1023u) return L"小于 1K";
        if (!hasOtherRes && !f.minimumLongEdge && f.maximumLongEdge == 2047u) return L"小于 2K";
        if (!hasOtherRes && !f.minimumLongEdge && f.maximumLongEdge == 3839u) return L"小于 4K";
        if (!hasOtherRes && f.minimumLongEdge == 3840u && !f.maximumLongEdge) return L"4K 及以上";
        return L"自定义分辨率";
    }

    bool ThumbnailQuickTimeActive() const noexcept {
        const auto& f = folderBrowse_.ThumbnailFilter();
        return f.createdWithinDays > 0 || f.modifiedWithinDays > 0 ||
            f.createdAfterFileTime != 0u || f.createdBeforeFileTime != 0u ||
            f.modifiedAfterFileTime != 0u || f.modifiedBeforeFileTime != 0u;
    }

    bool ThumbnailQuickSizeActive() const noexcept {
        const auto& f = folderBrowse_.ThumbnailFilter();
        return f.minimumBytes != 0u || f.maximumBytes != 0u;
    }

    bool ThumbnailQuickResActive() const noexcept {
        const auto& f = folderBrowse_.ThumbnailFilter();
        return f.minimumWidth || f.maximumWidth || f.minimumHeight || f.maximumHeight ||
            f.minimumLongEdge || f.maximumLongEdge || f.minimumPixels || f.maximumPixels;
    }

    ThumbnailFilterPopupLayout BuildThumbnailFilterPopupLayout(
        float left, float top, float right, float maxBottom, float scrollOffset, bool compact) const {
        ThumbnailFilterPopupLayout out{};
        const float width = std::max(UiF(240.0f), right - left);
        out.twoColumn = width >= UiF(560.0f);
        const float headerH = UiF(40.0f);
        const float footerH = UiF(48.0f);
        const float padX = UiF(out.twoColumn ? 18.0f : 14.0f);
        const float padTop = UiF(14.0f);
        const float colGap = UiF(24.0f);
        const float colW = out.twoColumn
            ? std::max(UiF(180.0f), (width - padX * 2.0f - colGap) * 0.5f)
            : std::max(UiF(180.0f), width - padX * 2.0f);
        const float col1Left = left + padX;
        const float col1Right = col1Left + colW;
        const float col2Left = out.twoColumn ? (col1Right + colGap) : col1Left;
        const float col2Right = out.twoColumn ? (right - padX) : col1Right;

        const auto& draft = thumbnailFilterDraft_;
        const auto counts = CountThumbnailMatchesForFilterState(draft, compact);
        out.previewLabel = L"预计匹配 " + std::to_wstring(counts.first) + L" / " + std::to_wstring(counts.second) + L" 项";
        out.applyLabel = L"应用筛选（" + std::to_wstring(counts.first) + L" 项）";
        out.excludeCounterLabel = std::to_wstring(draft.excludeKeywords.size()) + L"/5";

        out.headerRect = D2D1::RectF(left, top, right, top + headerH);
        const float titleW = std::ceil(MeasureSingleLineTextWidth(L"筛选条件")) + UiF(8.0f);
        out.headerTitleRect = D2D1::RectF(left + padX, top, left + padX + titleW, top + headerH);
        const float cancelW = UiF(44.0f);
        out.headerCancelRect = D2D1::RectF(right - padX - cancelW, top + UiF(7.0f), right - padX, top + headerH - UiF(7.0f));
        const float previewW = std::min(
            std::max(UiF(96.0f), out.headerCancelRect.left - out.headerTitleRect.right - UiF(14.0f)),
            std::ceil(MeasureSingleLineTextWidth(out.previewLabel)) + UiF(18.0f));
        if (previewW >= UiF(88.0f)) {
            out.headerPreviewRect = D2D1::RectF(
                out.headerTitleRect.right + UiF(6.0f), top + UiF(9.0f),
                out.headerTitleRect.right + UiF(6.0f) + previewW, top + headerH - UiF(9.0f));
        }

        const float bodyStartY = top + headerH + padTop;
        const std::uint32_t presentMask = ThumbnailPresentTypeMask();
        const bool useCreated = ThumbnailFilterDraftTimeUsesCreated();

        // ---- Left column: Time / Size / Resolution ----
        float y1 = bodyStartY;
        {
            out.headings.push_back(ThumbnailFilterGroupHeading{
                L"时间范围", D2D1::RectF(col1Left, y1, col1Left + UiF(80.0f), y1 + UiF(24.0f))});
            const float segW = UiF(112.0f);
            const float segH = UiF(24.0f);
            out.timeModeCreatedRect = D2D1::RectF(col1Right - segW, y1, col1Right - segW * 0.5f, y1 + segH);
            out.timeModeModifiedRect = D2D1::RectF(col1Right - segW * 0.5f, y1, col1Right, y1 + segH);
            y1 += UiF(30.0f);

            const float dashW = UiF(16.0f);
            const float boxW = std::max(UiF(60.0f), (colW - dashW) * 0.5f);
            const float boxH = UiF(28.0f);
            out.dateStartRect = D2D1::RectF(col1Left, y1, col1Left + boxW, y1 + boxH);
            out.labels.push_back({L"–", D2D1::RectF(col1Left + boxW, y1, col1Left + boxW + dashW, y1 + boxH), DWRITE_TEXT_ALIGNMENT_CENTER, true, false});
            out.dateEndRect = D2D1::RectF(col1Left + boxW + dashW, y1, col1Right, y1 + boxH);
            y1 += boxH + UiF(6.0f);

            float lx = col1Left;
            const auto addTimeLink = [&](UINT cmd, const wchar_t* text) {
                const float w = std::ceil(MeasureSingleLineTextWidth(text)) + UiF(6.0f);
                out.quickLinks.push_back({cmd, text, D2D1::RectF(lx, y1, lx + w, y1 + UiF(20.0f)),
                    ThumbnailFilterCommandActiveInState(cmd, draft), 0});
                lx += w + UiF(10.0f);
            };
            addTimeLink(useCreated ? ThumbnailFilterCreated1 : ThumbnailFilterModified1, L"最近一天");
            addTimeLink(useCreated ? ThumbnailFilterCreated7 : ThumbnailFilterModified7, L"最近一周");
            addTimeLink(useCreated ? ThumbnailFilterCreated30 : ThumbnailFilterModified30, L"最近一月");
            addTimeLink(useCreated ? ThumbnailFilterCreated365 : ThumbnailFilterModified365, L"最近一年");
            y1 += UiF(26.0f);
        }

        out.dashedLines.push_back({D2D1::Point2F(col1Left, y1), D2D1::Point2F(col1Right, y1)});
        y1 += UiF(12.0f);

        {
            out.headings.push_back(ThumbnailFilterGroupHeading{
                L"文件大小", D2D1::RectF(col1Left, y1, col1Left + UiF(80.0f), y1 + UiF(22.0f))});
            out.labels.push_back({L"单位 MB", D2D1::RectF(col1Right - UiF(72.0f), y1, col1Right, y1 + UiF(22.0f)), DWRITE_TEXT_ALIGNMENT_TRAILING, true, false});
            y1 += UiF(26.0f);

            const float dashW = UiF(16.0f);
            const float boxW = std::max(UiF(60.0f), (colW - dashW) * 0.5f);
            const float boxH = UiF(28.0f);
            out.sizeMinRect = D2D1::RectF(col1Left, y1, col1Left + boxW, y1 + boxH);
            out.labels.push_back({L"–", D2D1::RectF(col1Left + boxW, y1, col1Left + boxW + dashW, y1 + boxH), DWRITE_TEXT_ALIGNMENT_CENTER, true, false});
            out.sizeMaxRect = D2D1::RectF(col1Left + boxW + dashW, y1, col1Right, y1 + boxH);
            out.labels.push_back({L"MB", D2D1::RectF(out.sizeMinRect.right - UiF(28.0f), y1, out.sizeMinRect.right - UiF(6.0f), y1 + boxH), DWRITE_TEXT_ALIGNMENT_TRAILING, true, false});
            out.labels.push_back({L"MB", D2D1::RectF(out.sizeMaxRect.right - UiF(28.0f), y1, out.sizeMaxRect.right - UiF(6.0f), y1 + boxH), DWRITE_TEXT_ALIGNMENT_TRAILING, true, false});
            y1 += boxH + UiF(6.0f);

            float lx = col1Left;
            const auto addSizeLink = [&](UINT cmd, const wchar_t* text) {
                const float w = std::ceil(MeasureSingleLineTextWidth(text)) + UiF(6.0f);
                out.quickLinks.push_back({cmd, text, D2D1::RectF(lx, y1, lx + w, y1 + UiF(20.0f)),
                    ThumbnailFilterCommandActiveInState(cmd, draft), 0});
                lx += w + UiF(10.0f);
            };
            addSizeLink(ThumbnailFilterSizeLt1, L"<1MB");
            addSizeLink(ThumbnailFilterSize1to10, L"1–10MB");
            addSizeLink(ThumbnailFilterSize10to50, L"10–50MB");
            addSizeLink(ThumbnailFilterSizeGt50, L">50MB");
            y1 += UiF(26.0f);
        }

        out.dashedLines.push_back({D2D1::Point2F(col1Left, y1), D2D1::Point2F(col1Right, y1)});
        y1 += UiF(12.0f);

        {
            out.headings.push_back(ThumbnailFilterGroupHeading{
                L"分辨率", D2D1::RectF(col1Left, y1, col1Left + UiF(80.0f), y1 + UiF(22.0f))});
            out.labels.push_back({L"按长边 / 留空不限", D2D1::RectF(col1Right - UiF(130.0f), y1, col1Right, y1 + UiF(22.0f)), DWRITE_TEXT_ALIGNMENT_TRAILING, true, false});
            y1 += UiF(26.0f);

            const float chipH = UiF(25.0f);
            const float chipGap = UiF(6.0f);
            const float lineGap = UiF(6.0f);
            float cx = col1Left;
            for (const auto& [cmd, label] : std::initializer_list<std::pair<UINT, const wchar_t*>>{
                {ThumbnailFilterResLt05k, L"小于 0.5K"},
                {ThumbnailFilterResLt1k, L"小于 1K"},
                {ThumbnailFilterResLt2k, L"小于 2K"},
                {ThumbnailFilterResLt4k, L"小于 4K"},
                {ThumbnailFilterResGe4k, L"4K 及以上"}
            }) {
                const float chipW = std::min(colW, std::max(UiF(52.0f), std::ceil(MeasureSingleLineTextWidth(label)) + UiF(18.0f)));
                if (cx > col1Left && cx + chipW > col1Right) {
                    cx = col1Left;
                    y1 += chipH + lineGap;
                }
                out.chips.push_back(ThumbnailFilterChipSlot{
                    cmd, label, D2D1::RectF(cx, y1, std::min(col1Right, cx + chipW), y1 + chipH),
                    true, false, 0.0f, 0.0f, 0.0f});
                cx += chipW + chipGap;
            }
            y1 += chipH + UiF(8.0f);

            const float mulW = UiF(16.0f);
            const float boxW = std::max(UiF(60.0f), (colW - mulW) * 0.5f);
            const float boxH = UiF(28.0f);
            out.minWidthRect = D2D1::RectF(col1Left, y1, col1Left + boxW, y1 + boxH);
            out.labels.push_back({L"×", D2D1::RectF(col1Left + boxW, y1, col1Left + boxW + mulW, y1 + boxH), DWRITE_TEXT_ALIGNMENT_CENTER, true, false});
            out.minHeightRect = D2D1::RectF(col1Left + boxW + mulW, y1, col1Right, y1 + boxH);
            out.labels.push_back({L"px", D2D1::RectF(out.minWidthRect.right - UiF(24.0f), y1, out.minWidthRect.right - UiF(6.0f), y1 + boxH), DWRITE_TEXT_ALIGNMENT_TRAILING, true, false});
            out.labels.push_back({L"px", D2D1::RectF(out.minHeightRect.right - UiF(24.0f), y1, out.minHeightRect.right - UiF(6.0f), y1 + boxH), DWRITE_TEXT_ALIGNMENT_TRAILING, true, false});
            y1 += boxH + UiF(8.0f);
        }

        // ---- Right column: Exclude / Formats / Composition ----
        float y2 = out.twoColumn ? bodyStartY : (y1 + UiF(4.0f));
        if (!out.twoColumn) {
            out.dashedLines.push_back({D2D1::Point2F(col2Left, y2), D2D1::Point2F(col2Right, y2)});
            y2 += UiF(12.0f);
        }
        {
            out.headings.push_back(ThumbnailFilterGroupHeading{
                L"排除关键词", D2D1::RectF(col2Left, y2, col2Left + UiF(100.0f), y2 + UiF(24.0f))});
            out.labels.push_back({out.excludeCounterLabel, D2D1::RectF(col2Right - UiF(40.0f), y2, col2Right, y2 + UiF(24.0f)), DWRITE_TEXT_ALIGNMENT_TRAILING, true, false});
            y2 += UiF(30.0f);

            const float boxH = UiF(28.0f);
            out.excludeInputRect = D2D1::RectF(col2Left, y2, col2Right, y2 + boxH);
            y2 += boxH + UiF(5.0f);

            if (!draft.excludeKeywords.empty()) {
                const float tagH = UiF(22.0f);
                const float tagGap = UiF(5.0f);
                float tx = col2Left;
                for (std::size_t i = 0; i < draft.excludeKeywords.size(); ++i) {
                    const std::wstring text = draft.excludeKeywords[i] + L"  ×";
                    const float tagW = std::min(colW, std::max(UiF(42.0f), std::ceil(MeasureSingleLineTextWidth(text)) + UiF(16.0f)));
                    if (tx > col2Left && tx + tagW > col2Right) {
                        tx = col2Left;
                        y2 += tagH + UiF(5.0f);
                    }
                    out.excludeTags.push_back({0u, text, D2D1::RectF(tx, y2, std::min(col2Right, tx + tagW), y2 + tagH), true, static_cast<int>(i)});
                    tx += tagW + tagGap;
                }
                y2 += tagH + UiF(5.0f);
            }
            out.labels.push_back({L"命中任意排除词的文件将被隐藏。", D2D1::RectF(col2Left, y2, col2Right, y2 + UiF(18.0f)), DWRITE_TEXT_ALIGNMENT_LEADING, true, false});
            y2 += UiF(22.0f);
        }

        out.dashedLines.push_back({D2D1::Point2F(col2Left, y2), D2D1::Point2F(col2Right, y2)});
        y2 += UiF(12.0f);

        {
            out.headings.push_back(ThumbnailFilterGroupHeading{
                L"包含文件格式", D2D1::RectF(col2Left, y2, col2Left + UiF(110.0f), y2 + UiF(22.0f))});
            out.labels.push_back({L"可多选", D2D1::RectF(col2Right - UiF(60.0f), y2, col2Right, y2 + UiF(22.0f)), DWRITE_TEXT_ALIGNMENT_TRAILING, true, false});
            y2 += UiF(26.0f);

            const float chipH = UiF(25.0f);
            const float chipGap = UiF(6.0f);
            const float lineGap = UiF(5.0f);
            float cx = col2Left;
            for (const auto& [cmd, label, typeBit] : std::initializer_list<std::tuple<UINT, const wchar_t*, std::uint32_t>>{
                {ThumbnailFilterTypeJpg, L"JPG", fasticc::kThumbnailTypeMaskJpg},
                {ThumbnailFilterTypePng, L"PNG", fasticc::kThumbnailTypeMaskPng},
                {ThumbnailFilterTypeWebp, L"WEBP", fasticc::kThumbnailTypeMaskWebp},
                {ThumbnailFilterTypeGif, L"GIF", fasticc::kThumbnailTypeMaskGif},
                {ThumbnailFilterTypeTiff, L"TIFF", fasticc::kThumbnailTypeMaskTiff},
                {ThumbnailFilterTypePsd, L"PSD", fasticc::kThumbnailTypeMaskPsd},
                {ThumbnailFilterTypeRaw, L"RAW", fasticc::kThumbnailTypeMaskRaw},
                {ThumbnailFilterTypeHdr, L"HDR", fasticc::kThumbnailTypeMaskHdr},
                {ThumbnailFilterTypeVec, L"矢量", fasticc::kThumbnailTypeMaskVec},
                {ThumbnailFilterType3d, L"3D", fasticc::kThumbnailTypeMask3d},
                {ThumbnailFilterTypePdf, L"PDF", fasticc::kThumbnailTypeMaskPdf}
            }) {
                const float chipW = std::min(colW, std::max(UiF(38.0f), std::ceil(MeasureSingleLineTextWidth(label)) + UiF(18.0f)));
                if (cx > col2Left && cx + chipW > col2Right) {
                    cx = col2Left;
                    y2 += chipH + lineGap;
                }
                const bool avail = presentMask == 0u || (presentMask & typeBit) != 0u;
                out.chips.push_back(ThumbnailFilterChipSlot{
                    cmd, label, D2D1::RectF(cx, y2, std::min(col2Right, cx + chipW), y2 + chipH),
                    avail, false, 0.0f, 0.0f, 0.0f});
                cx += chipW + chipGap;
            }
            y2 += chipH + UiF(6.0f);

            const std::wstring toggleText = thumbnailFilterAdvancedExtExpanded_
                ? L"▾ 按具体扩展名筛选（高级）"
                : L"▸ 按具体扩展名筛选（高级）";
            out.advancedExtToggleRect = D2D1::RectF(col2Left, y2, col2Right, y2 + UiF(22.0f));
            y2 += UiF(24.0f);

            if (thumbnailFilterAdvancedExtExpanded_) {
                const auto presentExts = ThumbnailPresentExactExtensions();
                const float boxPad = UiF(8.0f);
                const float boxTop = y2;
                float exY = boxTop + boxPad;
                if (presentExts.empty()) {
                    exY += UiF(22.0f);
                } else {
                    float exX = col2Left + boxPad;
                    const float exMaxX = col2Right - boxPad;
                    const float exH = UiF(22.0f);
                    for (std::size_t i = 0; i < presentExts.size(); ++i) {
                        const std::wstring& ext = presentExts[i];
                        const float extW = std::min(colW - boxPad * 2.0f,
                            std::max(UiF(38.0f), std::ceil(MeasureSingleLineTextWidth(ext)) + UiF(14.0f)));
                        if (exX > col2Left + boxPad && exX + extW > exMaxX) {
                            exX = col2Left + boxPad;
                            exY += exH + UiF(5.0f);
                        }
                        const bool activeExt = std::any_of(draft.exactExtensions.begin(), draft.exactExtensions.end(),
                            [&](const std::wstring& item) { return _wcsicmp(item.c_str(), ext.c_str()) == 0; });
                        out.exactExtChips.push_back({0u, ext, D2D1::RectF(exX, exY, std::min(exMaxX, exX + extW), exY + exH), activeExt, static_cast<int>(i)});
                        exX += extW + UiF(5.0f);
                    }
                    exY += exH;
                }
                const float boxBottom = exY + boxPad;
                out.advancedExtBoxRect = D2D1::RectF(col2Left, boxTop, col2Right, boxBottom);
                y2 = boxBottom + UiF(8.0f);
            }
            (void)toggleText;
        }

        out.dashedLines.push_back({D2D1::Point2F(col2Left, y2), D2D1::Point2F(col2Right, y2)});
        y2 += UiF(12.0f);

        {
            out.headings.push_back(ThumbnailFilterGroupHeading{
                L"构图与比例", D2D1::RectF(col2Left, y2, col2Left + UiF(100.0f), y2 + UiF(22.0f))});
            y2 += UiF(26.0f);

            const float segH = UiF(26.0f);
            const float segW = colW * 0.25f;
            float sx = col2Left;
            for (const auto& [cmd, label] : std::initializer_list<std::pair<UINT, const wchar_t*>>{
                {ThumbnailFilterOrientAny, L"不限"},
                {ThumbnailFilterOrientLandscape, L"横向"},
                {ThumbnailFilterOrientPortrait, L"纵向"},
                {ThumbnailFilterOrientSquare, L"方形"}
            }) {
                out.orientChips.push_back(ThumbnailFilterChipSlot{
                    cmd, label, D2D1::RectF(sx, y2, sx + segW, y2 + segH), true, false, 0.0f, 0.0f, 0.0f});
                sx += segW;
            }
            y2 += segH + UiF(8.0f);

            const float ratioLabelW = UiF(58.0f);
            const float chipH = UiF(24.0f);
            out.labels.push_back({L"常用比例", D2D1::RectF(col2Left, y2, col2Left + ratioLabelW, y2 + chipH), DWRITE_TEXT_ALIGNMENT_LEADING, true, false});
            float rx = col2Left + ratioLabelW;
            for (const auto& [cmd, label] : std::initializer_list<std::pair<UINT, const wchar_t*>>{
                {ThumbnailFilterRatio11, L"1:1"},
                {ThumbnailFilterRatio43, L"4:3"},
                {ThumbnailFilterRatio32, L"3:2"},
                {ThumbnailFilterRatio169, L"16:9"}
            }) {
                const float chipW = std::min(col2Right - rx, std::max(UiF(36.0f), std::ceil(MeasureSingleLineTextWidth(label)) + UiF(16.0f)));
                if (chipW <= UiF(10.0f)) break;
                out.chips.push_back(ThumbnailFilterChipSlot{
                    cmd, label, D2D1::RectF(rx, y2, rx + chipW, y2 + chipH), true, false, 0.0f, 0.0f, 0.0f});
                rx += chipW + UiF(6.0f);
            }
            y2 += chipH + UiF(8.0f);
        }

        const float maxBodyBottom = std::max(y1, y2);
        out.contentHeight = (maxBodyBottom - bodyStartY) + padTop * 2.0f;
        const float desiredBottom = top + headerH + out.contentHeight + footerH;
        out.panelBottom = std::max(top + headerH + footerH + UiF(60.0f), std::min(maxBottom, desiredBottom));
        out.footerRect = D2D1::RectF(left, out.panelBottom - footerH, right, out.panelBottom);
        const float resetW = UiF(out.twoColumn ? 112.0f : 84.0f);
        const float btnTop = out.footerRect.top + UiF(8.0f);
        const float btnBottom = out.footerRect.bottom - UiF(8.0f);
        out.footerResetRect = D2D1::RectF(left + padX, btnTop, left + padX + resetW, btnBottom);
        out.footerApplyRect = D2D1::RectF(out.footerResetRect.right + UiF(10.0f), btnTop, right - padX, btnBottom);

        out.scrollArea = D2D1::RectF(left + UiF(1.0f), top + headerH + UiF(1.0f),
            right - UiF(1.0f), std::max(top + headerH + UiF(1.0f), out.footerRect.top - UiF(1.0f)));
        const float visibleH = std::max(0.0f, out.scrollArea.bottom - out.scrollArea.top);
        out.maxScroll = std::max(0.0f, out.contentHeight - visibleH);
        out.scrollOffset = std::clamp(scrollOffset, 0.0f, out.maxScroll);
        if (out.scrollOffset > 0.0f) {
            const auto shiftRect = [&](D2D1_RECT_F& r) { r.top -= out.scrollOffset; r.bottom -= out.scrollOffset; };
            for (auto& h : out.headings) shiftRect(h.rect);
            for (auto& l : out.labels) shiftRect(l.rect);
            for (auto& line : out.dashedLines) { line.first.y -= out.scrollOffset; line.second.y -= out.scrollOffset; }
            for (auto& c : out.chips) {
                shiftRect(c.rect);
                c.dividerTop -= out.scrollOffset; c.dividerBottom -= out.scrollOffset;
            }
            for (auto& q : out.quickLinks) shiftRect(q.rect);
            for (auto& t : out.excludeTags) shiftRect(t.rect);
            for (auto& e : out.exactExtChips) shiftRect(e.rect);
            for (auto& o : out.orientChips) shiftRect(o.rect);
            shiftRect(out.timeModeModifiedRect);
            shiftRect(out.timeModeCreatedRect);
            shiftRect(out.dateStartRect);
            shiftRect(out.dateEndRect);
            shiftRect(out.sizeMinRect);
            shiftRect(out.sizeMaxRect);
            shiftRect(out.minWidthRect);
            shiftRect(out.minHeightRect);
            shiftRect(out.excludeInputRect);
            shiftRect(out.advancedExtToggleRect);
            shiftRect(out.advancedExtBoxRect);
        }
        return out;
    }

    enum class ThumbnailQuickFilterPopup : std::uint8_t { None = 0, Time, Size, Resolution };

    D2D1_RECT_F BuildThumbnailQuickFilterPopupRect(
        const NormalThumbnailBrowserChromeLayout& layout, ThumbnailQuickFilterPopup kind, bool compact) const {
        D2D1_RECT_F anchor = layout.filterButton;
        if (kind == ThumbnailQuickFilterPopup::Time && layout.quickTimeButton.right > layout.quickTimeButton.left) {
            anchor = layout.quickTimeButton;
        } else if (kind == ThumbnailQuickFilterPopup::Size && layout.quickSizeButton.right > layout.quickSizeButton.left) {
            anchor = layout.quickSizeButton;
        } else if (kind == ThumbnailQuickFilterPopup::Resolution && layout.quickResButton.right > layout.quickResButton.left) {
            anchor = layout.quickResButton;
        }
        const float margin = UiF(compact ? 6.0f : 12.0f);
        const float width = UiF(186.0f);
        const float left = std::max(layout.canvas.left + margin,
            std::min(anchor.left, layout.canvas.right - margin - width));
        const float right = std::min(layout.canvas.right - margin, left + width);
        const float top = layout.topBar.bottom + UiF(compact ? 5.0f : 6.0f);
        const int rowCount = (kind == ThumbnailQuickFilterPopup::Resolution) ? 6 : 5;
        const float height = UiF(32.0f) + static_cast<float>(rowCount) * UiF(28.0f) + UiF(8.0f) + UiF(32.0f) + UiF(8.0f);
        const float bottom = std::min(layout.canvas.bottom - UiF(compact ? 8.0f : 12.0f), top + height);
        return D2D1::RectF(left, top, right, bottom);
    }

    float ThumbnailBrowserContentBottom(const D2D1_RECT_F& canvas) const {
        // Reserve the stable base footprint even while hidden: revealing the
        // toolbar must not move the grid or cover its pinned source information.
        const auto toolbar = ToolbarPanelBaseRect();
        if (RectsIntersect(canvas, toolbar)) {
            return std::clamp(toolbar.top - UiF(8.0f), canvas.top, canvas.bottom);
        }
        return canvas.bottom;
    }

    NormalThumbnailBrowserChromeLayout BuildThumbnailBrowserChromeLayout(
        const D2D1_RECT_F& canvas, int comparePane) const {
        const bool compact = comparePane >= 0;
        NormalThumbnailBrowserChromeLayout layout{};
        layout.canvas = canvas;
        const float paneWidth = std::max(UiF(1.0f), layout.canvas.right - layout.canvas.left);
        const float topHeight = UiF(compact ? 76.0f : 82.0f);
        const float pickerHeaderHeight = compact ? UiF(32.0f) : 0.0f;
        const float gap = UiF(compact ? 5.0f : 7.0f);
        const float edgePad = UiF(compact ? 6.0f : 12.0f);
        if (compact) {
            layout.pickerHeader = D2D1::RectF(layout.canvas.left, layout.canvas.top,
                layout.canvas.right, std::min(layout.canvas.bottom, layout.canvas.top + pickerHeaderHeight));
            const float closeSize = std::min(UiF(24.0f), std::max(UiF(18.0f),
                layout.pickerHeader.bottom - layout.pickerHeader.top - UiF(8.0f)));
            const float closeRight = layout.pickerHeader.right - edgePad;
            const float closeTop = (layout.pickerHeader.top + layout.pickerHeader.bottom - closeSize) * 0.5f;
            layout.pickerCloseButton = D2D1::RectF(closeRight - closeSize, closeTop,
                closeRight, closeTop + closeSize);
            layout.pickerTitle = std::wstring(CompareRoleImageLabel(CompareRoleAtPane(comparePane))) + L" · 选择图片";
        }
        const float chromeTop = layout.canvas.top + pickerHeaderHeight;
        layout.topBar = D2D1::RectF(layout.canvas.left, chromeTop, layout.canvas.right,
            std::min(layout.canvas.bottom, chromeTop + topHeight));

        // Explorer-style first row: navigation, address, search.
        float x = layout.canvas.left + edgePad;
        const float navTop = chromeTop + UiF(compact ? 7.0f : 8.0f);
        const float navBottom = navTop + UiF(compact ? 28.0f : 30.0f);
        const float navButtonW = UiF(compact ? 28.0f : 32.0f);
        const float navButtonGap = UiF(compact ? 4.0f : 5.0f);
        for (D2D1_RECT_F* navButton : {&layout.backButton, &layout.forwardButton, &layout.refreshButton}) {
            *navButton = D2D1::RectF(x, navTop, x + navButtonW, navBottom);
            x = navButton->right + navButtonGap;
        }
        const float availableWidth = std::max(UiF(compact ? 180.0f : 320.0f), layout.canvas.right - x - edgePad);
        const float searchScopeGap = gap;
        const float scopeTrackOverhead = UiF(compact ? 32.0f : 36.0f) + UiF(compact ? 10.0f : 12.0f);
        const float fullScopeWidth = std::ceil(MeasureSingleLineTextWidth(L"包括子目录")) + scopeTrackOverhead;
        const float shortScopeWidth = std::ceil(MeasureSingleLineTextWidth(L"含子目录")) + scopeTrackOverhead;
        const bool useShortScope = compact ? (paneWidth < UiF(520.0f)) : (availableWidth < UiF(500.0f));
        layout.searchScopeLabel = useShortScope ? L"含子目录" : L"包括子目录";
        const float searchScopeWidth = useShortScope ? shortScopeWidth : fullScopeWidth;
        const float searchScopeLimit = layout.canvas.right - edgePad - searchScopeWidth - searchScopeGap;
        float addressRight = 0.0f;
        float searchRight = 0.0f;
        if (compact) {
            const float searchClusterWidth = std::clamp(availableWidth * 0.54f,
                std::min(availableWidth - UiF(62.0f) - gap, std::max(UiF(210.0f), searchScopeWidth + searchScopeGap + UiF(110.0f))),
                UiF(380.0f));
            const float minAddressWidth = std::min(UiF(62.0f), std::max(UiF(24.0f), searchScopeLimit - x - gap - UiF(64.0f)));
            addressRight = std::min(
                std::max(x + minAddressWidth, searchScopeLimit - gap - UiF(64.0f)),
                std::max(x + minAddressWidth, layout.canvas.right - edgePad - searchClusterWidth - gap));
            searchRight = std::max(addressRight + gap + UiF(40.0f), searchScopeLimit);
        } else {
            const float searchClusterWidth = std::clamp(availableWidth * 0.44f,
                std::max(UiF(360.0f), searchScopeWidth + searchScopeGap + UiF(180.0f)), UiF(540.0f));
            addressRight = std::max(x + UiF(160.0f),
                layout.canvas.right - edgePad - searchClusterWidth - gap);
            searchRight = searchScopeLimit;
        }
        layout.addressBar = D2D1::RectF(x, navTop, addressRight, navBottom);
        const float searchLeft = addressRight + gap;
        layout.searchField = D2D1::RectF(searchLeft, navTop, searchRight, navBottom);
        layout.searchRecursiveToggle = D2D1::RectF(searchRight + searchScopeGap, navTop,
            compact ? std::max(searchRight + searchScopeGap, layout.canvas.right - edgePad) : (layout.canvas.right - edgePad),
            navBottom);
        const float searchIconWidth = UiF(compact ? 30.0f : 34.0f);
        const float searchClearWidth = UiF(compact ? (paneWidth < UiF(520.0f) ? 22.0f : 26.0f) : 28.0f);
        layout.searchButton = D2D1::RectF(layout.searchField.right - searchIconWidth, navTop,
            layout.searchField.right, navBottom);
        layout.searchClearButton = D2D1::RectF(layout.searchButton.left - searchClearWidth, navTop,
            layout.searchButton.left, navBottom);

        // Second row owns browse commands; measure widths from actual DirectWrite
        // text metrics and degrade labels cleanly when narrow.
        x = layout.canvas.left + edgePad;
        const float commandTop = chromeTop + UiF(compact ? 42.0f : 46.0f);
        const float commandBottom = commandTop + UiF(compact ? 27.0f : 28.0f);
        const float cmdRightLimit = layout.canvas.right - edgePad;
        const float cmdAvailable = std::max(UiF(compact ? 140.0f : 160.0f), cmdRightLimit - x);
        const int filterCount = ThumbnailActiveFilterCount();
        layout.quickTimeLabel = ThumbnailQuickTimeLabel();
        layout.quickSizeLabel = ThumbnailQuickSizeLabel();
        layout.quickResLabel = ThumbnailQuickResLabel();
        layout.filterLabel = filterCount ? L"筛选条件 · " + std::to_wstring(filterCount) : L"筛选条件";
        layout.filterResetLabel = filterCount ? L"重置" : L"";
        layout.sortLabel = ThumbnailSortLabel();
        layout.similarityLabel = compact ? L"相似度" : L"相似度匹配";
        layout.compareLabel = compact ? L"追加对比" : L"对比";
        layout.collageLabel = compact ? L"" : L"拼合";
        layout.sortDirectionIconOnly = false;
        bool compactSizeSeg = false;

        const auto measureQuickDropdownW = [&](const std::wstring& label) {
            return std::max(UiF(72.0f), std::ceil(MeasureSingleLineTextWidth(label)) + UiF(28.0f));
        };
        const auto measureDropdownW = [&](const std::wstring& label, float minW) {
            return std::max(minW, std::ceil(MeasureSingleLineTextWidth(label)) + UiF(24.0f) + UiF(18.0f) + UiF(compact ? 8.0f : 10.0f));
        };
        const auto measureDirW = [&](bool iconOnly) {
            return iconOnly ? UiF(compact ? 28.0f : 32.0f)
                : std::max(UiF(compact ? 52.0f : 54.0f), std::ceil(MeasureSingleLineTextWidth(L"顺序")) + UiF(17.5f) + UiF(compact ? 10.0f : 12.0f));
        };
        const auto measureSimW = [&](const std::wstring& label) {
            return compact
                ? (std::ceil(MeasureSingleLineTextWidth(label)) + UiF(6.0f) + UiF(6.0f) + UiF(24.0f) + UiF(6.0f))
                : (std::ceil(MeasureSingleLineTextWidth(label)) + UiF(8.0f) + UiF(8.0f) + UiF(32.0f) + UiF(9.0f));
        };
        const auto measurePlainW = [&](const std::wstring& label, float minW) {
            return std::max(minW, std::ceil(MeasureSingleLineTextWidth(label)) + UiF(compact ? 16.0f : 24.0f));
        };
        const auto measureResetW = [&]() {
            if (filterCount <= 0) return 0.0f;
            return layout.filterResetLabel == L"×"
                ? UiF(compact ? 24.0f : 26.0f)
                : std::max(UiF(compact ? 40.0f : 46.0f), std::ceil(MeasureSingleLineTextWidth(layout.filterResetLabel)) + UiF(compact ? 12.0f : 16.0f));
        };
        const float resetGap = filterCount > 0 ? UiF(compact ? 3.0f : 4.0f) : 0.0f;
        const float sortDirGap = UiF(compact ? 3.0f : 4.0f);
        const float dirSimGap = gap + UiF(compact ? 1.0f : 2.0f);
        const float collageGap = compact ? 0.0f : gap;
        const float cmdGaps = resetGap + gap + sortDirGap + UiF(2.0f) + dirSimGap + gap + gap + collageGap + UiF(4.0f);
        const float quickTimeW = measureQuickDropdownW(layout.quickTimeLabel);
        const float quickSizeW = measureQuickDropdownW(layout.quickSizeLabel);
        const float quickResW = measureQuickDropdownW(layout.quickResLabel);
        const float quickClusterW = quickTimeW + quickSizeW + quickResW + gap * 3.0f;
        layout.showQuickFilterPills = !compact && (cmdAvailable >= UiF(920.0f));
        auto computeWidths = [&](float& filterW, float& resetW, float& sortW, float& dirW, float& simW, float& cmpW, float& colW, float& sizeSegW) {
            filterW = measureDropdownW(layout.filterLabel, UiF(compact ? 68.0f : 78.0f));
            resetW = measureResetW();
            sortW = measureDropdownW(layout.sortLabel, UiF(compact ? 76.0f : 90.0f));
            dirW = measureDirW(layout.sortDirectionIconOnly);
            simW = measureSimW(layout.similarityLabel);
            cmpW = measurePlainW(layout.compareLabel, UiF(compact ? 46.0f : 64.0f));
            colW = compact ? 0.0f : measurePlainW(layout.collageLabel, UiF(58.0f));
            sizeSegW = compact
                ? (compactSizeSeg ? UiF(22.0f) : UiF(28.0f))
                : (compactSizeSeg ? UiF(24.0f) : UiF(32.0f));
            return (layout.showQuickFilterPills ? quickClusterW : 0.0f) +
                filterW + resetW + sortW + dirW * 2.0f + simW + cmpW + colW + sizeSegW * 3.0f + cmdGaps;
        };
        float filterW = 0.0f, resetW = 0.0f, sortW = 0.0f, dirW = 0.0f, simW = 0.0f, cmpW = 0.0f, colW = 0.0f, sizeSegW = 0.0f;
        float totalCmdW = computeWidths(filterW, resetW, sortW, dirW, simW, cmpW, colW, sizeSegW);
        if (totalCmdW > cmdAvailable) {
            layout.filterLabel = filterCount ? L"筛选 · " + std::to_wstring(filterCount) : L"筛选";
            layout.sortDirectionIconOnly = true;
            totalCmdW = computeWidths(filterW, resetW, sortW, dirW, simW, cmpW, colW, sizeSegW);
        }
        if (totalCmdW > cmdAvailable) {
            layout.sortLabel = ThumbnailSortKeyLabel();
            if (filterCount) {
                layout.filterLabel = L"筛选·" + std::to_wstring(filterCount);
                layout.filterResetLabel = L"×";
            }
            if (!compact) layout.collageLabel = L"拼合";
            totalCmdW = computeWidths(filterW, resetW, sortW, dirW, simW, cmpW, colW, sizeSegW);
        }
        if (totalCmdW > cmdAvailable) {
            if (compact) layout.compareLabel = L"追加";
            else layout.similarityLabel = L"相似度";
            compactSizeSeg = true;
            totalCmdW = computeWidths(filterW, resetW, sortW, dirW, simW, cmpW, colW, sizeSegW);
        }
        if (totalCmdW > cmdAvailable) {
            layout.similarityLabel = L"相似";
            totalCmdW = computeWidths(filterW, resetW, sortW, dirW, simW, cmpW, colW, sizeSegW);
        }
        if (layout.showQuickFilterPills && totalCmdW > cmdAvailable) {
            layout.showQuickFilterPills = false;
            totalCmdW = computeWidths(filterW, resetW, sortW, dirW, simW, cmpW, colW, sizeSegW);
        }
        if (totalCmdW > cmdAvailable && totalCmdW > cmdGaps + UiF(1.0f)) {
            const float scale = std::max(0.45f, (cmdAvailable - cmdGaps) / (totalCmdW - cmdGaps));
            filterW = std::floor(filterW * scale);
            resetW = std::floor(resetW * scale);
            sortW = std::floor(sortW * scale);
            dirW = std::floor(dirW * scale);
            simW = std::floor(simW * scale);
            cmpW = std::floor(cmpW * scale);
            colW = std::floor(colW * scale);
            sizeSegW = std::max(UiF(compact ? 18.0f : 20.0f), std::floor(sizeSegW * scale));
        }
        if (layout.showQuickFilterPills) {
            layout.quickTimeButton = D2D1::RectF(x, commandTop, std::min(cmdRightLimit, x + quickTimeW), commandBottom);
            x = layout.quickTimeButton.right + gap;
            layout.quickSizeButton = D2D1::RectF(x, commandTop, std::min(cmdRightLimit, x + quickSizeW), commandBottom);
            x = layout.quickSizeButton.right + gap;
            layout.quickResButton = D2D1::RectF(x, commandTop, std::min(cmdRightLimit, x + quickResW), commandBottom);
            x = layout.quickResButton.right + gap;
        }
        layout.filterButton = D2D1::RectF(x, commandTop, std::min(cmdRightLimit, x + filterW), commandBottom);
        if (filterCount > 0 && resetW > UiF(1.0f)) {
            x = layout.filterButton.right + resetGap;
            layout.filterResetButton = D2D1::RectF(x, commandTop, std::min(cmdRightLimit, x + resetW), commandBottom);
            x = layout.filterResetButton.right + gap;
        } else {
            x = layout.filterButton.right + gap;
        }
        layout.sortButton = D2D1::RectF(x, commandTop, std::min(cmdRightLimit, x + sortW), commandBottom); x = layout.sortButton.right + sortDirGap;
        layout.sortAscendingButton = D2D1::RectF(x, commandTop, std::min(cmdRightLimit, x + dirW), commandBottom); x = layout.sortAscendingButton.right + UiF(2.0f);
        layout.sortDescendingButton = D2D1::RectF(x, commandTop, std::min(cmdRightLimit, x + dirW), commandBottom); x = layout.sortDescendingButton.right + dirSimGap;
        layout.similarityButton = D2D1::RectF(x, commandTop, std::min(cmdRightLimit, x + simW), commandBottom); x = layout.similarityButton.right + gap;
        layout.compareButton = D2D1::RectF(x, commandTop, std::min(cmdRightLimit, x + cmpW), commandBottom); x = layout.compareButton.right + gap;
        if (!compact && colW > UiF(1.0f)) {
            layout.collageButton = D2D1::RectF(x, commandTop, std::min(cmdRightLimit, x + colW), commandBottom); x = layout.collageButton.right + gap;
        }
        layout.sizeLargeButton = D2D1::RectF(x, commandTop, std::min(cmdRightLimit, x + sizeSegW), commandBottom); x = layout.sizeLargeButton.right + UiF(2.0f);
        layout.sizeMediumButton = D2D1::RectF(x, commandTop, std::min(cmdRightLimit, x + sizeSegW), commandBottom); x = layout.sizeMediumButton.right + UiF(2.0f);
        layout.sizeSmallButton = D2D1::RectF(x, commandTop, std::min(cmdRightLimit, x + sizeSegW), commandBottom);
        const std::size_t selectedCount = normalThumbnailSelection_.size();
        const float countSpaceLeft = layout.sizeSmallButton.right + UiF(compact ? 8.0f : 10.0f);
        const float minimumCountWidth = UiF(compact ? 180.0f : 160.0f);
        if (cmdRightLimit - countSpaceLeft >= minimumCountWidth) {
            layout.resultCountRect = D2D1::RectF(countSpaceLeft, commandTop, cmdRightLimit, commandBottom);
        } else {
            const float statusTop = commandBottom + UiF(2.0f);
            const float statusBottom = std::min(layout.canvas.bottom, statusTop + UiF(20.0f));
            layout.resultCountRect = D2D1::RectF(layout.canvas.left + edgePad,
                statusTop, cmdRightLimit, statusBottom);
            layout.topBar.bottom = std::max(layout.topBar.bottom,
                std::min(layout.canvas.bottom, statusBottom + UiF(4.0f)));
        }

        const float contentTop = layout.topBar.bottom;
        const float contentBottom = std::max(contentTop, ThumbnailBrowserContentBottom(layout.canvas));
        // Keep the Compare folder dock attached to the pane bottom. Its content
        // avoids the toolbar only where the dock itself actually intersects it.
        const float sidebarBottom = compact ? std::max(contentTop, layout.canvas.bottom) : contentBottom;
        const float visibility = ThumbnailSidebarVisibilityProgress();
        const float fullSidebarWidth = compact
            ? std::min(std::clamp(paneWidth * 0.30f, UiF(178.0f), UiF(238.0f)), std::max(UiF(144.0f), paneWidth * 0.42f))
            : UiF(static_cast<float>(std::clamp(settings_.thumbnailSidebarWidth, 250, 320)));
        const float sidebarWidth = std::max(0.0f, fullSidebarWidth * visibility);
        const float gridVisibility = thumbnailSidebarAnimationActive_
            ? (thumbnailSidebarAnimationFrom_ >= 0.5f ? 1.0f : 0.0f)
            : visibility;
        const float gridSidebarWidth = std::max(0.0f, fullSidebarWidth * gridVisibility);
        layout.sidebar = D2D1::RectF(layout.canvas.left, contentTop,
            std::min(layout.canvas.right, layout.canvas.left + sidebarWidth), sidebarBottom);
        layout.sidebarContent = layout.sidebar;
        layout.sidebarContent.bottom = std::max(contentTop, ThumbnailBrowserContentBottom(layout.sidebar));
        layout.grid = D2D1::RectF(std::min(layout.canvas.right, layout.canvas.left + gridSidebarWidth),
            contentTop, layout.canvas.right, contentBottom);

        const auto& sourceFiles = NormalThumbnailBrowserSourceFiles();
        std::size_t total = 0u, matched = 0u;
        if (compact) {
            matched = CompareEmptyPickerCandidateIndices(comparePane).size();
            total = static_cast<std::size_t>(std::count_if(sourceFiles.begin(), sourceFiles.end(),
                [](const std::wstring& path) { return IsCompareRasterPath(path); }));
        } else {
            matched = NormalThumbnailBrowserCandidateIndices().size();
            total = sourceFiles.size();
        }
        if (compact) {
            layout.resultCountLabel = (filterCount > 0 || ThumbnailSearchApplied())
                ? (L"匹配 " + std::to_wstring(matched) + L" / " + std::to_wstring(total) + L" 项")
                : (L"共 " + std::to_wstring(matched) + L" 项");
            const std::size_t folderCount = ThumbnailBrowserChildFolders().size();
            const std::size_t totalItems = folderCount + matched;
            int scrollRow = compareThumbnailBrowserStates_[
                CompareRoleIndex(CompareRoleAtPane(comparePane))].scrollRow;
            const auto gridLayout = BuildCompareEmptyPickerLayout(layout.grid, totalItems, scrollRow);
            const std::size_t visibleEnd = std::min(totalItems, gridLayout.firstItem + gridLayout.visibleCapacity);
            const std::size_t firstVisibleImage = std::max(folderCount, gridLayout.firstItem);
            const std::size_t displayed = visibleEnd > firstVisibleImage ? visibleEnd - firstVisibleImage : 0u;
            if (matched > displayed) {
                layout.resultCountLabel += L" · 当前显示 " + std::to_wstring(displayed);
            }
        } else {
            if (selectedCount > 0u) {
                layout.resultCountLabel = L"已选 " + std::to_wstring(selectedCount) + L" 张";
                if (filterCount > 0 || ThumbnailSearchApplied()) {
                    layout.resultCountLabel += L" · 匹配 " + std::to_wstring(matched) + L" / " + std::to_wstring(total);
                } else {
                    layout.resultCountLabel += L" · 共 " + std::to_wstring(matched);
                }
            } else if (filterCount > 0 || ThumbnailSearchApplied()) {
                layout.resultCountLabel = L"匹配 " + std::to_wstring(matched) + L" / " + std::to_wstring(total) + L" 项";
            } else {
                layout.resultCountLabel = L"共 " + std::to_wstring(matched) + L" 项";
            }
        }

        const float toggleHeight = UiF(compact ? 38.0f : 42.0f);
        const float toggleY = contentTop + std::max(0.0f, (layout.canvas.bottom - contentTop - toggleHeight) * 0.5f);
        const float toggleHalfW = UiF(compact ? 7.0f : 9.0f);
        if (sidebarWidth > UiF(2.0f)) {
            const float toggleX = layout.sidebar.right;
            layout.sidebarToggle = D2D1::RectF(toggleX - toggleHalfW, toggleY, toggleX + toggleHalfW, toggleY + toggleHeight);
        } else {
            layout.sidebarToggle = D2D1::RectF(
                layout.canvas.left + UiF(1.0f), toggleY,
                std::min(layout.canvas.right, layout.canvas.left + UiF(1.0f) + toggleHalfW * 2.0f),
                toggleY + toggleHeight);
        }

        const bool ownsExpandedChrome = !compact || thumbnailChromeActiveComparePane_ == comparePane;
        if (normalThumbnailFilterExpanded_ && ownsExpandedChrome) {
            const float margin = edgePad;
            const float maxPanelW = std::max(UiF(240.0f), layout.canvas.right - layout.canvas.left - margin * 2.0f);
            const float width = std::min(maxPanelW, compact ? UiF(620.0f) : UiF(690.0f));
            layout.popupCompact = compact;
            const float desiredLeft = layout.showQuickFilterPills ? layout.quickTimeButton.left : layout.filterButton.left;
            const float left = std::max(layout.canvas.left + margin,
                std::min(desiredLeft, layout.canvas.right - margin - width));
            const float top = layout.topBar.bottom + UiF(compact ? 5.0f : 6.0f);
            const float right = std::min(layout.canvas.right - margin, left + width);
            const float maxBottom = layout.canvas.bottom - UiF(compact ? 8.0f : 12.0f);
            const auto popup = BuildThumbnailFilterPopupLayout(left, top, right, maxBottom, thumbnailFilterPopupScrollOffset_, compact);
            layout.popupPanel = D2D1::RectF(left, top, right, popup.panelBottom);
            layout.customFilterResetButton = popup.footerResetRect;
            layout.customFilterApplyButton = popup.footerApplyRect;
            layout.customFilterField = D2D1::RectF();
        } else if (thumbnailQuickFilterPopup_ != ThumbnailQuickFilterPopup::None && ownsExpandedChrome) {
            layout.popupPanel = BuildThumbnailQuickFilterPopupRect(layout, thumbnailQuickFilterPopup_, compact);
        } else if (normalThumbnailSortExpanded_ && ownsExpandedChrome) {
            const float width = compact
                ? std::min(UiF(210.0f), std::max(UiF(168.0f), layout.canvas.right - layout.sortButton.left - UiF(6.0f)))
                : std::min(UiF(220.0f), std::max(UiF(176.0f), layout.canvas.right - layout.sortButton.left - UiF(14.0f)));
            const float top = layout.topBar.bottom + UiF(compact ? 5.0f : 6.0f);
            const float right = compact
                ? std::min(layout.canvas.right - UiF(6.0f), layout.sortButton.left + width)
                : (layout.sortButton.left + width);
            const float bottom = std::min(layout.canvas.bottom - UiF(compact ? 8.0f : 12.0f), layout.topBar.bottom + UiF(290.0f));
            layout.popupPanel = D2D1::RectF(layout.sortButton.left, top, right, bottom);
        }
        return layout;
    }

    NormalThumbnailBrowserChromeLayout BuildNormalThumbnailBrowserChromeLayout() const {
        const RECT raw = ImageCanvasRect();
        return BuildThumbnailBrowserChromeLayout(
            D2D1::RectF(static_cast<float>(raw.left), static_cast<float>(raw.top),
                static_cast<float>(raw.right), static_cast<float>(raw.bottom)),
            -1);
    }

    D2D1_RECT_F NormalThumbnailBrowserGridRect() const {
        return BuildNormalThumbnailBrowserChromeLayout().grid;
    }

    void UpdateThumbnailSearchCueBanner() {
        if (!thumbnailSearchEdit_ || !IsWindow(thumbnailSearchEdit_)) return;
        const wchar_t* cue = thumbnailSearchIncludeSubfoldersDraft_
            ? L"搜索当前文件夹及子目录"
            : L"搜索当前文件夹";
        SendMessageW(thumbnailSearchEdit_, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(cue));
    }

    void EnsureThumbnailSearchEdit() {
        if (thumbnailSearchEdit_ && IsWindow(thumbnailSearchEdit_)) return;
        thumbnailSearchEdit_ = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
            0, 0, 10, 10, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kThumbnailSearchEdit)), instance_, nullptr);
        if (thumbnailSearchEdit_) {
            SendMessageW(thumbnailSearchEdit_, WM_SETFONT, reinterpret_cast<WPARAM>(controlFont_), TRUE);
            fasticc::MakeEditControlVerticallyCentered(thumbnailSearchEdit_);
            SendMessageW(thumbnailSearchEdit_, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(Ui(8), Ui(8)));
            SendMessageW(thumbnailSearchEdit_, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(
                thumbnailSearchIncludeSubfoldersDraft_ ? L"搜索当前文件夹及子目录" : L"搜索当前文件夹"));
            SendMessageW(thumbnailSearchEdit_, EM_SETREADONLY, FALSE, 0);
            EnableWindow(thumbnailSearchEdit_, TRUE);
            SetPropW(thumbnailSearchEdit_, L"QiewerOwner", this);
            oldThumbnailSearchEditWndProc_ = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(
                thumbnailSearchEdit_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&ViewerApp::ThumbnailSearchEditSubclassProc)));
            thumbnailSearchDraftQuery_ = folderBrowse_.ThumbnailFilter().filenameQuery;
            SetWindowTextW(thumbnailSearchEdit_, thumbnailSearchDraftQuery_.c_str());
        }
    }

    void CancelThumbnailSearchDebounce() {
        thumbnailSearchDebounceArmed_ = false;
        if (hwnd_) KillTimer(hwnd_, kThumbnailSearchDebounceTimerId);
    }

    void ArmThumbnailSearchDebounce() {
        CancelThumbnailSearchDebounce();
        if (!hwnd_ || !ViewportThumbnailBrowserActive() || !thumbnailSearchEdit_ || !IsWindow(thumbnailSearchEdit_)) return;
        thumbnailSearchDebounceArmed_ = true;
        const UINT debounceMs = thumbnailSearchIncludeSubfoldersDraft_
            ? kThumbnailRecursiveSearchDebounceMs
            : kThumbnailSearchDebounceMs;
        if (SetTimer(hwnd_, kThumbnailSearchDebounceTimerId, debounceMs, nullptr) == 0u) {
            thumbnailSearchDebounceArmed_ = false;
            CommitThumbnailSearchQuery();
        }
    }

    void CommitThumbnailSearchQuery() {
        StopThumbnailRecursiveSearch();
        CancelThumbnailSearchDebounce();
        if (thumbnailSearchEdit_ && IsWindow(thumbnailSearchEdit_)) {
            const int length = GetWindowTextLengthW(thumbnailSearchEdit_);
            std::wstring query(static_cast<std::size_t>(std::max(0, length)) + 1u, L'\0');
            if (length > 0) GetWindowTextW(thumbnailSearchEdit_, query.data(), length + 1);
            query.resize(static_cast<std::size_t>(std::max(0, length)));
            thumbnailSearchDraftQuery_ = std::move(query);
        }
        const bool queryChanged = folderBrowse_.ThumbnailFilter().filenameQuery != thumbnailSearchDraftQuery_;
        const bool scopeChanged = thumbnailSearchIncludeSubfoldersApplied_ != thumbnailSearchIncludeSubfoldersDraft_;
        if (!queryChanged && !scopeChanged) return;
        folderBrowse_.ThumbnailFilter().filenameQuery = thumbnailSearchDraftQuery_;
        thumbnailSearchIncludeSubfoldersApplied_ = thumbnailSearchIncludeSubfoldersDraft_;
        normalThumbnailRecursiveSearchActive_ = false;
        normalThumbnailRecursiveSearchPending_ = false;
        normalThumbnailRecursiveSearchFiles_.clear();
        normalThumbnailRecursiveSearchSeen_.clear();
        normalThumbnailRecursiveSearchDiscoveredCount_ = 0u;
        normalThumbnailRecursiveSearchStartedAt_ = 0u;
        normalThumbnailRecursiveSearchLastAnimationInvalidateAt_ = 0u;
        ApplyThumbnailFilterMutation();
        if (!folderBrowse_.ThumbnailFilter().filenameQuery.empty() && thumbnailSearchIncludeSubfoldersApplied_) {
            QueueThumbnailRecursiveSearch();
        }
        RefreshThumbnailSearchVisuals();
    }

    void RefreshThumbnailSearchVisuals() {
        LayoutThumbnailSearchEdit();
        InvalidateImageViewport();
        if (hwnd_ && IsWindow(hwnd_)) {
            RedrawWindow(hwnd_, nullptr, nullptr,
                RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
        }
        if (thumbnailSearchEdit_ && IsWindow(thumbnailSearchEdit_)) {
            RedrawWindow(thumbnailSearchEdit_, nullptr, nullptr,
                RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_UPDATENOW);
        }
    }

    void ToggleThumbnailSearchSubfolders() {
        thumbnailSearchIncludeSubfoldersDraft_ = !thumbnailSearchIncludeSubfoldersDraft_;
        CancelThumbnailSearchDebounce();
        UpdateThumbnailSearchCueBanner();
        if (!thumbnailSearchDraftQuery_.empty() || ThumbnailSearchApplied()) {
            CommitThumbnailSearchQuery();
        } else {
            thumbnailSearchIncludeSubfoldersApplied_ = thumbnailSearchIncludeSubfoldersDraft_;
        }
        RefreshThumbnailSearchVisuals();
    }

    bool ThumbnailSearchApplied() const noexcept {
        return !folderBrowse_.ThumbnailFilter().filenameQuery.empty();
    }

    void DrawThumbnailDimensionProbeStatus(const D2D1_RECT_F& grid, float opacity) {
        if (!thumbnailDimensionProbeInFlight_ || !ThumbnailSortOrFilterNeedsDimensions() ||
            !renderTarget_ || grid.right <= grid.left || grid.bottom <= grid.top) return;
        const float width = std::min(UiF(172.0f), std::max(UiF(128.0f), grid.right - grid.left - UiF(20.0f)));
        const float topOffset = normalThumbnailRecursiveSearchPending_ ? UiF(41.0f) : UiF(9.0f);
        const D2D1_RECT_F chip = D2D1::RectF(grid.right - width - UiF(10.0f), grid.top + topOffset,
            grid.right - UiF(10.0f), grid.top + topOffset + UiF(26.0f));
        ID2D1SolidColorBrush* fill = GetCachedSolidColorBrush(D2D1::ColorF(0.985f, 0.985f, 0.985f, 0.94f * opacity));
        ID2D1SolidColorBrush* border = GetCachedSolidColorBrush(D2D1::ColorF(0.45f, 0.45f, 0.45f, 0.24f * opacity));
        ID2D1SolidColorBrush* text = GetCachedSolidColorBrush(D2D1::ColorF(0.24f, 0.24f, 0.24f, 0.92f * opacity));
        if (fill) renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(chip, UiF(13.0f), UiF(13.0f)), fill);
        if (border) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(chip, UiF(13.0f), UiF(13.0f)), border, UiF(1.0f));
        DrawThumbnailText(L"正在读取图片尺寸…", chip, text, DWRITE_TEXT_ALIGNMENT_CENTER);
        SafeRelease(text); SafeRelease(border); SafeRelease(fill);
    }

    bool ThumbnailSearchNoResultsReady(std::size_t totalItems) const noexcept {
        if (!ThumbnailSearchApplied() || totalItems != 0u || normalThumbnailRecursiveSearchPending_) return false;
        if (thumbnailSearchIncludeSubfoldersApplied_ && !normalThumbnailRecursiveSearchActive_) return false;
        return true;
    }

    bool ThumbnailEmptyFilterOrSearchActive() const noexcept {
        return !ThumbnailDirectoryLoading() && !normalThumbnailRecursiveSearchPending_ &&
            (ThumbnailActiveFilterCount() > 0 || !thumbnailCustomFilterExpression_.empty() || ThumbnailSearchApplied());
    }

    D2D1_RECT_F ThumbnailEmptyStateClearButtonRect(const D2D1_RECT_F& side) const {
        if (side.right <= side.left || side.bottom <= side.top) return D2D1::RectF();
        const float cx = (side.left + side.right) * 0.5f;
        const float cy = (side.top + side.bottom) * 0.5f + UiF(24.0f);
        const float w = std::min(UiF(112.0f), std::max(UiF(80.0f), side.right - side.left - UiF(24.0f)));
        const float h = UiF(30.0f);
        return D2D1::RectF(cx - w * 0.5f, cy - h * 0.5f, cx + w * 0.5f, cy + h * 0.5f);
    }

    void DrawThumbnailEmptyStateClearButton(const D2D1_RECT_F& side, float progress) {
        if (!renderTarget_) return;
        const D2D1_RECT_F rect = ThumbnailEmptyStateClearButtonRect(side);
        if (rect.right <= rect.left || rect.bottom <= rect.top) return;
        const bool hovered = ThumbnailChromeHovered(rect);
        ID2D1SolidColorBrush* fill = GetCachedSolidColorBrush(hovered
            ? D2D1::ColorF(0.955f, 0.875f, 0.785f, 0.98f * progress)
            : D2D1::ColorF(0.965f, 0.90f, 0.82f, 0.96f * progress));
        ID2D1SolidColorBrush* border = GetCachedSolidColorBrush(
            D2D1::ColorF(0.75f, 0.47f, 0.20f, (hovered ? 0.64f : 0.45f) * progress));
        ID2D1SolidColorBrush* text = GetCachedSolidColorBrush(
            D2D1::ColorF(0.70f, 0.42f, 0.16f, 0.98f * progress));
        if (fill) renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(rect, UiF(7.0f), UiF(7.0f)), fill);
        if (border) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(rect, UiF(7.0f), UiF(7.0f)), border, UiF(1.0f));
        if (text) DrawThumbnailText(L"清除筛选", rect, text, DWRITE_TEXT_ALIGNMENT_CENTER);
        SafeRelease(text); SafeRelease(border); SafeRelease(fill);
    }

    void ClearThumbnailEmptyStateFilters() {
        const bool hadSearch = ThumbnailSearchApplied() || !thumbnailSearchDraftQuery_.empty();
        if (hadSearch) {
            StopThumbnailRecursiveSearch();
            EnsureThumbnailSearchEdit();
            thumbnailSearchDraftQuery_.clear();
            if (thumbnailSearchEdit_ && IsWindow(thumbnailSearchEdit_)) {
                SetWindowTextW(thumbnailSearchEdit_, L"");
            }
            CancelThumbnailSearchDebounce();
            folderBrowse_.ThumbnailFilter().filenameQuery.clear();
            normalThumbnailRecursiveSearchActive_ = false;
            normalThumbnailRecursiveSearchPending_ = false;
            normalThumbnailRecursiveSearchFiles_.clear();
            normalThumbnailRecursiveSearchSeen_.clear();
            normalThumbnailRecursiveSearchDiscoveredCount_ = 0u;
            normalThumbnailRecursiveSearchStartedAt_ = 0u;
            normalThumbnailRecursiveSearchLastAnimationInvalidateAt_ = 0u;
        }
        ApplyThumbnailFilterCommand(ThumbnailFilterReset);
        RefreshThumbnailSearchVisuals();
    }

    bool ThumbnailDirectoryLoading() const {
        const auto& directory = folderBrowse_.ThumbnailDirectory();
        return !directory.empty() && folderBrowse_.FolderScanPending() &&
            folderBrowse_.PendingScanKind() != fasticc::FolderBrowseRuntime::ScanKind::ThumbnailRecursive &&
            SamePath(directory, std::filesystem::path(folderBrowse_.PendingFolderPath()).parent_path().wstring()) &&
            (!normalThumbnailBrowseOverrideActive_ || !SamePath(directory, normalThumbnailBrowseCommittedDirectory_));
    }

    void DrawThumbnailRecursiveSearchStatus(const D2D1_RECT_F& grid, float opacity) {
        if (!normalThumbnailRecursiveSearchPending_ || !renderTarget_ ||
            grid.right <= grid.left || grid.bottom <= grid.top) return;
        const float width = std::min(UiF(184.0f), std::max(UiF(136.0f), grid.right - grid.left - UiF(20.0f)));
        const D2D1_RECT_F chip = D2D1::RectF(grid.right - width - UiF(10.0f), grid.top + UiF(9.0f),
            grid.right - UiF(10.0f), grid.top + UiF(35.0f));
        ID2D1SolidColorBrush* fill = GetCachedSolidColorBrush(D2D1::ColorF(1.0f,1.0f,1.0f,0.94f*opacity));
        ID2D1SolidColorBrush* border = GetCachedSolidColorBrush(D2D1::ColorF(0.75f,0.47f,0.20f,0.42f*opacity));
        ID2D1SolidColorBrush* text = GetCachedSolidColorBrush(D2D1::ColorF(0.34f,0.29f,0.24f,0.90f*opacity));
        if (fill) renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(chip,UiF(7),UiF(7)),fill);

        if (settings_.uiAnimations && normalThumbnailRecursiveSearchStartedAt_ != 0u) {
            const float chipWidth = std::max(1.0f, chip.right - chip.left);
            const float bandWidth = std::max(UiF(32.0f), chipWidth * 0.34f);
            const ULONGLONG elapsed = UiMotionNowMs() - normalThumbnailRecursiveSearchStartedAt_;
            const float phase = std::fmod(static_cast<float>(elapsed),
                static_cast<float>(kThumbnailRecursiveSearchBandPeriodMs)) /
                static_cast<float>(kThumbnailRecursiveSearchBandPeriodMs);
            const float center = chip.left - bandWidth * 0.5f +
                (chipWidth + bandWidth) * phase;
            ID2D1SolidColorBrush* band = GetCachedSolidColorBrush(
                D2D1::ColorF(1.0f, 0.36f, 0.0f, 1.0f));
            ID2D1RoundedRectangleGeometry* maskGeometry = nullptr;
            if (d2dFactory_) {
                d2dFactory_->CreateRoundedRectangleGeometry(
                    D2D1::RoundedRect(chip,UiF(7),UiF(7)), &maskGeometry);
            }
            if (band) {
                if (maskGeometry) {
                    if (!metadataHudLayer_) renderTarget_->CreateLayer(nullptr, &metadataHudLayer_);
                    if (metadataHudLayer_) {
                        renderTarget_->PushLayer(
                            D2D1::LayerParameters(chip, maskGeometry, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE),
                            metadataHudLayer_);
                    } else {
                        renderTarget_->PushAxisAlignedClip(chip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                    }
                } else {
                    renderTarget_->PushAxisAlignedClip(chip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                }
                constexpr int kFeatherLayers = 6;
                for (int layer = 0; layer < kFeatherLayers; ++layer) {
                    const float u = static_cast<float>(layer) / static_cast<float>(kFeatherLayers - 1);
                    const float half = bandWidth * (1.0f - u * 0.44f) * 0.5f;
                    band->SetOpacity(opacity * (0.025f + 0.13f * u * u));
                    renderTarget_->FillRectangle(
                        D2D1::RectF(center-half,chip.top,center+half,chip.bottom), band);
                }
                band->SetOpacity(opacity * 0.20f);
                renderTarget_->FillRectangle(
                    D2D1::RectF(center-bandWidth*0.18f,chip.top,center+bandWidth*0.18f,chip.bottom), band);
                band->SetOpacity(1.0f);
                if (maskGeometry && metadataHudLayer_) renderTarget_->PopLayer();
                else renderTarget_->PopAxisAlignedClip();
            }
            SafeRelease(maskGeometry);
            SafeRelease(band);
        }

        if (border) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(chip,UiF(7),UiF(7)),border,UiF(1.0f));
        std::wstring status = L"正在搜索子目录…";
        if (normalThumbnailRecursiveSearchDiscoveredCount_ > 0u) {
            status += L"  " + std::to_wstring(normalThumbnailRecursiveSearchDiscoveredCount_);
        }
        DrawThumbnailText(status, chip, text, DWRITE_TEXT_ALIGNMENT_CENTER);
        SafeRelease(text); SafeRelease(border); SafeRelease(fill);
    }

    void StopThumbnailRecursiveSearch() {
        CancelThumbnailSearchDebounce();
        // Identify this recursive request inside the existing scan owner; never
        // cancel a newer directory refresh/navigation request.
        if ((normalThumbnailRecursiveSearchActive_ || normalThumbnailRecursiveSearchPending_) &&
            thumbnailRecursiveSearchScanGeneration_ != 0u &&
            thumbnailRecursiveSearchScanGeneration_ == folderBrowse_.CurrentScanGeneration()) {
            folderBrowse_.CancelScanAuthority();
            folderBrowse_.NextThumbnailScanGeneration(); // terminal messages carry generation, not a ticket
            folderBrowse_.SetFolderScanPending(false);
            folderBrowse_.ClearPendingFolderPath();
        }
        if (!normalThumbnailRecursiveSearchPending_) return;
        normalThumbnailRecursiveSearchPending_ = false;
        normalThumbnailRecursiveSearchActive_ = true;
        normalThumbnailRecursiveSearchStartedAt_ = 0u;
        normalThumbnailRecursiveSearchLastAnimationInvalidateAt_ = 0u;
        RefreshUiFeedbackTicker();
    }

    int ThumbnailInputComparePane() const noexcept {
        if (workspaceMode_ != WorkspaceMode::Compare || ComparePaneCount() == 0) return -1;
        const HWND focus = GetFocus();
        if (focus && (focus == thumbnailSearchEdit_ || IsThumbnailFilterEditHwnd(focus)) &&
            thumbnailChromeActiveComparePane_ >= 0 && thumbnailChromeActiveComparePane_ < ComparePaneCount() &&
            ComparePaneShowsThumbnailBrowser(thumbnailChromeActiveComparePane_)) return thumbnailChromeActiveComparePane_;
        const int activePane = std::clamp(compareSession_.ActivePane(), 0, ComparePaneCount() - 1);
        if (ComparePaneShowsThumbnailBrowser(activePane)) return activePane;
        return -1;
    }

    bool ThumbnailInputActive() const noexcept {
        return (workspaceMode_ == WorkspaceMode::Normal && normalThumbnailBrowserState_.visible) ||
            ThumbnailInputComparePane() >= 0;
    }

    int ThumbnailEscapeComparePane() const noexcept {
        if (const int pane = ThumbnailInputComparePane(); pane >= 0) return pane;
        if (workspaceMode_ != WorkspaceMode::Compare) return -1;
        // Automatically displayed empty-pane pickers retain the Escape fallback
        // without stealing ordinary image shortcuts from the active pane.
        for (int pane = 0; pane < ComparePaneCount(); ++pane) {
            if (ComparePaneShowsThumbnailBrowser(pane) && !ComparePaneExplicitThumbnailBrowser(pane)) return pane;
        }
        return -1;
    }

    bool ThumbnailEscapeInputActive() const noexcept {
        return (workspaceMode_ == WorkspaceMode::Normal && normalThumbnailBrowserState_.visible) ||
            ThumbnailEscapeComparePane() >= 0;
    }

    void CloseThumbnailInputOwner() {
        pendingThumbnailCompareRestore_.reset();
        if (workspaceMode_ == WorkspaceMode::Normal) ToggleViewportThumbnailBrowserAtCursor(false, true);
        else if (const int pane = ThumbnailEscapeComparePane(); pane >= 0) {
            CloseCompareThumbnailBrowser(pane);
        }
    }

    bool HandleThumbnailSearchEscape() {
        if (!ThumbnailEscapeInputActive()) return false;
        const HWND focus = GetFocus();
        if (focus && EditImeComposing(focus)) return true;
        if (contextPopupWindow_ && IsWindowVisible(contextPopupWindow_)) { CloseContextPopup(); return true; }
        if (normalThumbnailSortExpanded_) {
            normalThumbnailSortExpanded_ = false;
            InvalidateImageViewport();
            return true;
        }
        if (thumbnailQuickFilterPopup_ != ThumbnailQuickFilterPopup::None) {
            thumbnailQuickFilterPopup_ = ThumbnailQuickFilterPopup::None;
            InvalidateImageViewport();
            return true;
        }
        if (normalThumbnailFilterExpanded_) {
            normalThumbnailFilterExpanded_ = false;
            HideThumbnailCustomFilterEdit();
            InvalidateImageViewport();
            return true;
        }
        const auto action = fasticc::ThumbnailEscapeDecision(normalThumbnailRecursiveSearchPending_,
            ThumbnailSearchApplied(), thumbnailSearchDraftQuery_ != folderBrowse_.ThumbnailFilter().filenameQuery);
        switch (action) {
            case fasticc::ThumbnailEscapeAction::StopSearch:
                StopThumbnailRecursiveSearch();
                ApplyThumbnailFilterMutation();
                RefreshThumbnailSearchVisuals();
                break;
            case fasticc::ThumbnailEscapeAction::ClearQuery:
                ClearThumbnailSearchQuery();
                break;
            case fasticc::ThumbnailEscapeAction::RevertDraft:
                CancelThumbnailSearchDebounce();
                thumbnailSearchDraftQuery_ = folderBrowse_.ThumbnailFilter().filenameQuery;
                if (thumbnailSearchEdit_) SetWindowTextW(thumbnailSearchEdit_, thumbnailSearchDraftQuery_.c_str());
                CancelThumbnailSearchDebounce(); // native EN_CHANGE may arm it synchronously
                RefreshThumbnailSearchVisuals();
                break;
            case fasticc::ThumbnailEscapeAction::CloseWall:
                if (ThumbnailActiveFilterCount() > 0 || !thumbnailCustomFilterExpression_.empty()) {
                    ApplyThumbnailFilterCommand(ThumbnailFilterReset);
                    RefreshThumbnailSearchVisuals();
                } else CloseThumbnailInputOwner();
                break;
        }
        return true;
    }

    std::vector<std::wstring> ThumbnailInputCandidates() const {
        std::vector<std::wstring> candidates;
        const auto& source = NormalThumbnailBrowserSourceFiles();
        for (const auto index : NormalThumbnailBrowserCandidateIndices()) {
            if (index < source.size()) candidates.push_back(source[index]);
        }
        return candidates;
    }

    std::optional<fasticc::ThumbnailDeleteTarget> ThumbnailInputDeleteTarget() const {
        return fasticc::ResolveThumbnailDeleteTarget(normalThumbnailSelection_, ThumbnailInputCandidates(),
            [](const auto& left, const auto& right) { return SamePath(left, right); },
            [this](const auto& path) { return BrowseContentKindForPath(path) == BrowseContentKind::Image2D; });
    }

    void PruneThumbnailInputSelection() {
        NavigationUiTrace uiTrace(L"PruneThumbnailInputSelection", navigationActiveSerial_, imageLoad_.CurrentGeneration());
        if (normalThumbnailSelection_.empty()) {
            normalThumbnailSelectionAnchor_.reset();
            return;
        }
        const auto candidates = ThumbnailInputCandidates();
        normalThumbnailSelection_.erase(std::remove_if(normalThumbnailSelection_.begin(), normalThumbnailSelection_.end(),
            [&](const auto& path) {
                return std::none_of(candidates.begin(), candidates.end(), [&](const auto& candidate) { return SamePath(path, candidate); });
            }), normalThumbnailSelection_.end());
        if (normalThumbnailSelection_.empty()) normalThumbnailSelectionAnchor_.reset();
    }

    void ApplyThumbnailDeletionSelection(const DeletePhotoAsyncResult& result) {
        const bool sameContext = result.fromThumbnailSelection && workspaceMode_ == WorkspaceMode::Normal &&
            normalThumbnailBrowserState_.visible && !folderBrowse_.FolderScanPending() &&
            result.thumbnailCandidateRevision == normalThumbnailCandidateRevision_ &&
            SamePath(result.thumbnailDirectory, ThumbnailCommittedDirectory());
        const auto wasDeleted = [&](const std::wstring& path) {
            return std::any_of(result.paths.begin(), result.paths.end(), [&](const auto& deleted) { return SamePath(path, deleted); });
        };
        normalThumbnailSelection_.erase(std::remove_if(normalThumbnailSelection_.begin(), normalThumbnailSelection_.end(), wasDeleted), normalThumbnailSelection_.end());
        if (!result.fromThumbnailSelection) return;
        const auto removeDeleted = [&](auto& paths) { paths.erase(std::remove_if(paths.begin(), paths.end(), wasDeleted), paths.end()); };
        removeDeleted(normalThumbnailBrowseFiles_);
        removeDeleted(normalThumbnailRecursiveSearchFiles_);
        if (!result.deletingCurrentNormalPhoto) {
            const auto currentPath = CurrentSourcePath();
            if (!result.success ||
                !ApplyVerifiedBrowseChange(currentPath, result.paths, {}, currentPath, nullptr, true)) {
                removeDeleted(files_);
                const auto current = std::find_if(files_.begin(), files_.end(),
                    [&](const auto& path) { return SamePath(path, currentPath); });
                if (current != files_.end()) {
                    currentIndex_ = static_cast<std::size_t>(current - files_.begin());
                } else {
                    folderBrowse_.SetCompleteFolderProjection(fasticc::PathCasePolicy::Unknown);
                }
                RebuildNavigationIndex();
            }
        }
        InvalidateNormalThumbnailBrowserCandidateCache();
        normalThumbnailSelection_.clear();
        normalThumbnailSelectionAnchor_.reset();
        if (sameContext && !result.thumbnailNeighbor.empty()) {
            const auto candidates = ThumbnailInputCandidates();
            if (std::any_of(candidates.begin(), candidates.end(), [&](const auto& path) { return SamePath(path, result.thumbnailNeighbor); })) {
                normalThumbnailSelection_.push_back(result.thumbnailNeighbor);
            }
        }
    }

    bool CaptureControlledInputAction(const wchar_t* action) {
        if (!controlledInputCapture_ || !ControlledGuiValidationMode()) return false;
        controlledInputActions_.emplace_back(action);
        return true;
    }

    #include "viewer_app_input_tests.inc"
    #include "viewer_app_edit_session_tests.inc"
    #include "viewer_app_async_terminal_tests.inc"
    #include "viewer_app_format_loading_tests.inc"
    #include "viewer_app_cache_budget_tests.inc"
    #include "viewer_app_stage3_tests.inc"

    bool HandleThumbnailKey(WPARAM key) {
        if (!ThumbnailInputActive()) return false;
        if (pendingThumbnailCompareRestore_) {
            if (key == VK_ESCAPE) pendingThumbnailCompareRestore_.reset();
            else { ShowToast(L"正在恢复选片状态"); return true; }
        }
        if (key == VK_ESCAPE) { HandleThumbnailSearchEscape(); return true; }
        const bool ctrlDown = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        const bool shiftDown = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        const HWND focus = GetFocus();
        const bool editFocused = (focus && (focus == thumbnailSearchEdit_ || IsThumbnailFilterEditHwnd(focus)));
        if (ctrlDown && (key == 'F' || key == 'f')) {
            EnsureThumbnailSearchEdit();
            LayoutThumbnailSearchEdit();
            if (thumbnailSearchEdit_ && IsWindow(thumbnailSearchEdit_)) {
                SetFocus(thumbnailSearchEdit_);
                SendMessageW(thumbnailSearchEdit_, EM_SETSEL, 0, -1);
            }
            InvalidateImageViewport();
            return true;
        }
        if (!editFocused && workspaceMode_ == WorkspaceMode::Normal &&
            normalThumbnailBrowserState_.visible && !normalThumbnailBrowserState_.closing &&
            !AnyThumbnailPopupExpanded()) {
            const auto& folders = ThumbnailBrowserChildFolders();
            const auto& candidates = NormalThumbnailBrowserCandidateIndices();
            const auto& sourceFiles = NormalThumbnailBrowserSourceFiles();
            const std::size_t totalItems = folders.size() + candidates.size();
            if (ctrlDown && (key == 'A' || key == 'a')) {
                normalThumbnailSelection_.clear();
                normalThumbnailSelection_.reserve(candidates.size());
                for (const std::size_t idx : candidates) {
                    if (idx < sourceFiles.size()) normalThumbnailSelection_.push_back(sourceFiles[idx]);
                }
                if (!candidates.empty()) {
                    normalThumbnailSelectionAnchor_ = 0u;
                    normalThumbnailFocusedItem_ = folders.size();
                } else {
                    normalThumbnailSelectionAnchor_.reset();
                }
                InvalidateImageViewport();
                return true;
            }
            if (key == VK_RETURN) {
                if (normalThumbnailFocusedItem_ && *normalThumbnailFocusedItem_ < totalItems) {
                    OpenNormalThumbnailBrowserItem(*normalThumbnailFocusedItem_);
                    return true;
                }
                if (!normalThumbnailSelection_.empty()) {
                    for (std::size_t i = 0; i < candidates.size(); ++i) {
                        if (candidates[i] < sourceFiles.size() &&
                            SamePath(sourceFiles[candidates[i]], normalThumbnailSelection_.front())) {
                            OpenNormalThumbnailBrowserItem(folders.size() + i);
                            return true;
                        }
                    }
                }
                return true;
            }
            if ((key == VK_LEFT || key == VK_RIGHT || key == VK_UP || key == VK_DOWN ||
                 key == VK_HOME || key == VK_END || key == VK_PRIOR || key == VK_NEXT) && totalItems > 0u) {
                const CompareEmptyPickerLayout layout = BuildNormalThumbnailBrowserLayout(
                    NormalThumbnailBrowserGridRect(), totalItems);
                const std::size_t cols = static_cast<std::size_t>(std::max(1, layout.columns));
                const std::size_t pageStep = static_cast<std::size_t>(std::max(1, layout.visibleRows)) * cols;
                std::size_t cur = 0u;
                bool hadAnchor = false;
                if (normalThumbnailFocusedItem_ && *normalThumbnailFocusedItem_ < totalItems) {
                    cur = *normalThumbnailFocusedItem_;
                    hadAnchor = true;
                } else if (normalThumbnailSelectionAnchor_ &&
                           folders.size() + *normalThumbnailSelectionAnchor_ < totalItems) {
                    cur = folders.size() + *normalThumbnailSelectionAnchor_;
                    hadAnchor = true;
                } else if (!CurrentSourcePath().empty()) {
                    for (std::size_t i = 0; i < candidates.size(); ++i) {
                        if (candidates[i] < sourceFiles.size() && SamePath(sourceFiles[candidates[i]], CurrentSourcePath())) {
                            cur = folders.size() + i;
                            hadAnchor = true;
                            break;
                        }
                    }
                }
                std::size_t next = cur;
                if (!hadAnchor && (key == VK_LEFT || key == VK_UP)) {
                    next = 0u;
                } else {
                    switch (key) {
                        case VK_LEFT: next = cur > 0u ? cur - 1u : 0u; break;
                        case VK_RIGHT: next = std::min(totalItems - 1u, cur + 1u); break;
                        case VK_UP: next = cur >= cols ? cur - cols : cur; break;
                        case VK_DOWN: next = std::min(totalItems - 1u, cur + cols); break;
                        case VK_HOME: next = 0u; break;
                        case VK_END: next = totalItems - 1u; break;
                        case VK_PRIOR: next = cur >= pageStep ? cur - pageStep : 0u; break;
                        case VK_NEXT: next = std::min(totalItems - 1u, cur + pageStep); break;
                        default: break;
                    }
                }
                normalThumbnailFocusedItem_ = next;
                ClearThumbnailFilenameTooltip();
                if (next < folders.size()) {
                    if (!shiftDown) {
                        normalThumbnailSelection_.clear();
                        normalThumbnailSelectionAnchor_.reset();
                    }
                } else if (shiftDown) {
                    ExtendNormalThumbnailSelection(next);
                } else {
                    SetNormalThumbnailSingleSelection(next);
                }
                const int targetRow = static_cast<int>(next / cols);
                const int maxScroll = std::max(0, layout.totalRows - layout.visibleRows);
                int scrollRow = std::clamp(normalThumbnailBrowserState_.scrollRow, 0, maxScroll);
                if (targetRow < scrollRow) scrollRow = targetRow;
                else if (targetRow >= scrollRow + std::max(1, layout.visibleRows)) {
                    scrollRow = std::clamp(targetRow - std::max(1, layout.visibleRows) + 1, 0, maxScroll);
                }
                if (scrollRow != normalThumbnailBrowserState_.scrollRow) {
                    normalThumbnailBrowserState_.scrollRow = scrollRow;
                    normalThumbnailBrowserState_.hoverItem.reset();
                    normalThumbnailBrowserState_.prefetchPending = true;
                    QueueNormalThumbnailBrowserPrefetch();
                }
                InvalidateImageViewport();
                return true;
            }
        }
        const auto binding = CurrentShortcutBinding(key);
        // Check Normal scope first so unvalidated duplicate-key fixtures or
        // hand-edited INIs (e.g. shortcutCopy = VK_DELETE while shortcutDelete
        // remains default) consume the ambiguous key fail-closed instead of
        // falling through to destructive Delete in Thumbnail scope.
        const auto normalAction = fasticc::ResolveConfiguredShortcut(
            settings_, binding, fasticc::ShortcutContext::Normal);
        if (normalAction != fasticc::ShortcutAction::None &&
            !fasticc::ShortcutActionAllowed(normalAction, fasticc::ShortcutContext::Thumbnail)) {
            return true;
        }
        if (binding != 0u) {
            const auto normalScope = fasticc::ShortcutContextScopeMask(fasticc::ShortcutContext::Normal);
            const auto thumbScope = fasticc::ShortcutContextScopeMask(fasticc::ShortcutContext::Thumbnail);
            int normalMatches = 0;
            bool hasDisallowedMatch = false;
            for (const auto& def : fasticc::kShortcutDefinitions) {
                if ((def.scopeMask & normalScope) == 0u) continue;
                if (settings_.*def.member != binding) continue;
                ++normalMatches;
                if ((def.scopeMask & thumbScope) == 0u) hasDisallowedMatch = true;
            }
            if (normalMatches > 1 && hasDisallowedMatch) return true;
        }
        const auto action = fasticc::ResolveConfiguredShortcut(
            settings_, binding, fasticc::ShortcutContext::Thumbnail);
        if (action != fasticc::ShortcutAction::None) {
            ExecuteShortcutAction(action, key);
            return true;
        }
        return true; // Unlisted browse/edit keys cannot fall through a wall.
    }

    void ClearThumbnailSearchQuery() {
        StopThumbnailRecursiveSearch();
        EnsureThumbnailSearchEdit();
        thumbnailSearchDraftQuery_.clear();
        if (thumbnailSearchEdit_ && IsWindow(thumbnailSearchEdit_)) {
            SetWindowTextW(thumbnailSearchEdit_, L"");
        }
        // SetWindowText sends EN_CHANGE synchronously. X/explicit clear is itself
        // the committed action, so retire any debounce that EN_CHANGE just armed.
        CancelThumbnailSearchDebounce();
        const bool hadAppliedQuery = !folderBrowse_.ThumbnailFilter().filenameQuery.empty();
        folderBrowse_.ThumbnailFilter().filenameQuery.clear();
        normalThumbnailRecursiveSearchActive_ = false;
        normalThumbnailRecursiveSearchPending_ = false;
        normalThumbnailRecursiveSearchFiles_.clear();
        normalThumbnailRecursiveSearchSeen_.clear();
        normalThumbnailRecursiveSearchDiscoveredCount_ = 0u;
        normalThumbnailRecursiveSearchStartedAt_ = 0u;
        normalThumbnailRecursiveSearchLastAnimationInvalidateAt_ = 0u;
        if (hadAppliedQuery) ApplyThumbnailFilterMutation();
        RefreshThumbnailSearchVisuals();
    }

    static LRESULT CALLBACK ThumbnailCustomFilterEditSubclassProc(
        HWND edit, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR owner) {
        auto* app = reinterpret_cast<ViewerApp*>(owner);
        TrackEditImeComposition(edit, message);
        if (message == WM_KEYDOWN && wParam == VK_ESCAPE && !EditImeComposing(edit)) {
            app->HandleKey(wParam);
            return 0;
        }
        if (message == WM_KEYDOWN && wParam == VK_RETURN && !EditImeComposing(edit)) {
            app->ApplyThumbnailCustomFilterFromControl();
            return 0;
        }
        if (message == WM_CHAR && wParam == L'\r') {
            return 0;
        }
        if (message == WM_NCDESTROY) RemoveWindowSubclass(edit, ThumbnailCustomFilterEditSubclassProc, id);
        return DefSubclassProc(edit, message, wParam, lParam);
    }

    static LRESULT CALLBACK ThumbnailFilterPanelEditSubclassProc(
        HWND edit, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR owner) {
        auto* app = reinterpret_cast<ViewerApp*>(owner);
        TrackEditImeComposition(edit, message);
        if (message == WM_KEYDOWN && wParam == VK_ESCAPE && !EditImeComposing(edit)) {
            app->CloseThumbnailPopupPanels(true);
            return 0;
        }
        if (message == WM_KEYDOWN && wParam == VK_RETURN && !EditImeComposing(edit)) {
            if (id == kThumbnailFilterExcludeEdit) {
                app->AddThumbnailFilterDraftExcludeKeywordFromControl();
            } else {
                app->CommitThumbnailFilterDraft();
            }
            return 0;
        }
        if (message == WM_CHAR && (wParam == L'\r' || wParam == VK_ESCAPE)) {
            return 0;
        }
        if (message == WM_NCDESTROY) RemoveWindowSubclass(edit, ThumbnailFilterPanelEditSubclassProc, id);
        return DefSubclassProc(edit, message, wParam, lParam);
    }

    static std::wstring ReadEditWindowTextTrimmed(HWND edit) {
        if (!edit || !IsWindow(edit)) return {};
        const int length = GetWindowTextLengthW(edit);
        std::wstring text(static_cast<std::size_t>(std::max(0, length)) + 1u, L'\0');
        if (length > 0) GetWindowTextW(edit, text.data(), length + 1);
        text.resize(static_cast<std::size_t>(std::max(0, length)));
        while (!text.empty() && std::iswspace(text.front())) text.erase(text.begin());
        while (!text.empty() && std::iswspace(text.back())) text.pop_back();
        return text;
    }

    void EnsureThumbnailFilterPanelEdits() {
        auto ensureEdit = [&](HWND& handle, UINT id, const wchar_t* cue) {
            if (handle && IsWindow(handle)) return;
            handle = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
                0, 0, 10, 10, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance_, nullptr);
            if (handle) {
                SetWindowSubclass(handle, ThumbnailFilterPanelEditSubclassProc, id, reinterpret_cast<DWORD_PTR>(this));
                SendMessageW(handle, WM_SETFONT, reinterpret_cast<WPARAM>(controlFont_), TRUE);
                fasticc::MakeEditControlVerticallyCentered(handle);
                SendMessageW(handle, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(Ui(6), Ui(6)));
                SendMessageW(handle, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(cue));
            }
        };
        ensureEdit(thumbnailFilterDateStartEdit_, kThumbnailFilterDateStartEdit, L"YYYY-MM-DD");
        ensureEdit(thumbnailFilterDateEndEdit_, kThumbnailFilterDateEndEdit, L"YYYY-MM-DD");
        ensureEdit(thumbnailFilterSizeMinEdit_, kThumbnailFilterSizeMinEdit, L"最小");
        ensureEdit(thumbnailFilterSizeMaxEdit_, kThumbnailFilterSizeMaxEdit, L"最大");
        ensureEdit(thumbnailFilterMinWidthEdit_, kThumbnailFilterMinWidthEdit, L"最小宽");
        ensureEdit(thumbnailFilterMinHeightEdit_, kThumbnailFilterMinHeightEdit, L"最小高");
        ensureEdit(thumbnailFilterExcludeEdit_, kThumbnailFilterExcludeEdit, L"输入后回车添加，如 _thumb");
    }

    void EnsureThumbnailCustomFilterEdit() {
        if (!thumbnailCustomFilterEdit_ || !IsWindow(thumbnailCustomFilterEdit_)) {
            thumbnailCustomFilterEdit_ = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
                0, 0, 10, 10, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kThumbnailCustomFilterEdit)), instance_, nullptr);
            if (thumbnailCustomFilterEdit_) {
                SetWindowSubclass(thumbnailCustomFilterEdit_, ThumbnailCustomFilterEditSubclassProc,
                    kThumbnailCustomFilterEdit, reinterpret_cast<DWORD_PTR>(this));
                SendMessageW(thumbnailCustomFilterEdit_, WM_SETFONT, reinterpret_cast<WPARAM>(controlFont_), TRUE);
                fasticc::MakeEditControlVerticallyCentered(thumbnailCustomFilterEdit_);
                SendMessageW(thumbnailCustomFilterEdit_, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(Ui(8), Ui(8)));
                SendMessageW(thumbnailCustomFilterEdit_, EM_SETCUEBANNER, TRUE,
                    reinterpret_cast<LPARAM>(L"例如：宽>=2560 高>=1440 大小>=5MB 修改<=14天"));
                SetWindowTextW(thumbnailCustomFilterEdit_, thumbnailCustomFilterExpression_.c_str());
            }
        }
        EnsureThumbnailFilterPanelEdits();
    }

    static std::wstring FormatThumbnailMegabytesValue(std::uint64_t bytes) {
        if (bytes == 0u) return {};
        const double mb = static_cast<double>(bytes) / (1024.0 * 1024.0);
        wchar_t buf[32]{};
        if (std::fabs(mb - std::round(mb)) < 0.01) {
            swprintf_s(buf, L"%llu", static_cast<unsigned long long>(std::llround(mb)));
        } else {
            swprintf_s(buf, L"%.2f", mb);
            std::wstring s(buf);
            while (!s.empty() && s.back() == L'0') s.pop_back();
            if (!s.empty() && s.back() == L'.') s.pop_back();
            return s;
        }
        return buf;
    }

    void SyncThumbnailFilterPanelControlsFromDraft() {
        EnsureThumbnailFilterPanelEdits();
        thumbnailFilterSyncingControls_ = true;
        const auto& f = thumbnailFilterDraft_;
        const bool useCreated = ThumbnailFilterDraftTimeUsesCreated();
        std::wstring startDateText, endDateText;
        if (useCreated) {
            if (f.createdAfterFileTime || f.createdBeforeFileTime) {
                startDateText = FormatThumbnailFilterDateYyyyMmDd(f.createdAfterFileTime);
                endDateText = FormatThumbnailFilterDateYyyyMmDd(f.createdBeforeFileTime);
            } else if (f.createdWithinDays > 0) {
                startDateText = FormatThumbnailFilterDateYyyyMmDd(ThumbnailFilterDaysAgoStartUtcFileTime(f.createdWithinDays));
                endDateText = FormatThumbnailFilterDateYyyyMmDd(ThumbnailFilterTodayUtcFileTime());
            }
        } else {
            if (f.modifiedAfterFileTime || f.modifiedBeforeFileTime) {
                startDateText = FormatThumbnailFilterDateYyyyMmDd(f.modifiedAfterFileTime);
                endDateText = FormatThumbnailFilterDateYyyyMmDd(f.modifiedBeforeFileTime);
            } else if (f.modifiedWithinDays > 0) {
                startDateText = FormatThumbnailFilterDateYyyyMmDd(ThumbnailFilterDaysAgoStartUtcFileTime(f.modifiedWithinDays));
                endDateText = FormatThumbnailFilterDateYyyyMmDd(ThumbnailFilterTodayUtcFileTime());
            }
        }
        if (thumbnailFilterDateStartEdit_) SetWindowTextW(thumbnailFilterDateStartEdit_, startDateText.c_str());
        if (thumbnailFilterDateEndEdit_) SetWindowTextW(thumbnailFilterDateEndEdit_, endDateText.c_str());

        const std::wstring minSizeText = FormatThumbnailMegabytesValue(f.minimumBytes);
        const std::wstring maxSizeText = FormatThumbnailMegabytesValue(f.maximumBytes);
        if (thumbnailFilterSizeMinEdit_) SetWindowTextW(thumbnailFilterSizeMinEdit_, minSizeText.c_str());
        if (thumbnailFilterSizeMaxEdit_) SetWindowTextW(thumbnailFilterSizeMaxEdit_, maxSizeText.c_str());

        const std::wstring minWText = f.minimumWidth ? std::to_wstring(f.minimumWidth) : L"";
        const std::wstring minHText = f.minimumHeight ? std::to_wstring(f.minimumHeight) : L"";
        if (thumbnailFilterMinWidthEdit_) SetWindowTextW(thumbnailFilterMinWidthEdit_, minWText.c_str());
        if (thumbnailFilterMinHeightEdit_) SetWindowTextW(thumbnailFilterMinHeightEdit_, minHText.c_str());
        thumbnailFilterSyncingControls_ = false;
    }

    void ParseThumbnailFilterDraftFieldsFromControls(UINT changedId = 0u) {
        auto& f = thumbnailFilterDraft_;
        const bool useCreated = ThumbnailFilterDraftTimeUsesCreated();
        if (changedId == 0u || changedId == kThumbnailFilterDateStartEdit || changedId == kThumbnailFilterDateEndEdit) {
            const std::wstring startRaw = ReadEditWindowTextTrimmed(thumbnailFilterDateStartEdit_);
            const std::wstring endRaw = ReadEditWindowTextTrimmed(thumbnailFilterDateEndEdit_);
            std::uint64_t afterFt = 0u, beforeFt = 0u;
            const bool startOk = ParseThumbnailFilterDateYyyyMmDd(startRaw, false, afterFt);
            const bool endOk = ParseThumbnailFilterDateYyyyMmDd(endRaw, true, beforeFt);
            if (startRaw.empty() && endRaw.empty()) {
                f.createdWithinDays = 0;
                f.modifiedWithinDays = 0;
                f.createdAfterFileTime = f.createdBeforeFileTime = 0u;
                f.modifiedAfterFileTime = f.modifiedBeforeFileTime = 0u;
            } else if ((startRaw.empty() || startOk) && (endRaw.empty() || endOk)) {
                f.createdWithinDays = 0;
                f.modifiedWithinDays = 0;
                if (useCreated) {
                    f.createdAfterFileTime = startOk ? afterFt : 0u;
                    f.createdBeforeFileTime = endOk ? beforeFt : 0u;
                    f.modifiedAfterFileTime = f.modifiedBeforeFileTime = 0u;
                } else {
                    f.modifiedAfterFileTime = startOk ? afterFt : 0u;
                    f.modifiedBeforeFileTime = endOk ? beforeFt : 0u;
                    f.createdAfterFileTime = f.createdBeforeFileTime = 0u;
                }
            }
        }
        if (changedId == 0u || changedId == kThumbnailFilterSizeMinEdit || changedId == kThumbnailFilterSizeMaxEdit) {
            const std::wstring minRaw = ReadEditWindowTextTrimmed(thumbnailFilterSizeMinEdit_);
            const std::wstring maxRaw = ReadEditWindowTextTrimmed(thumbnailFilterSizeMaxEdit_);
            double vMin = 0.0, vMax = 0.0;
            if (minRaw.empty()) {
                f.minimumBytes = 0u;
            } else if (ParseThumbnailCustomScalar(minRaw, vMin)) {
                f.minimumBytes = static_cast<std::uint64_t>(std::clamp(vMin * 1024.0 * 1024.0, 0.0, 9.0e18));
            }
            if (maxRaw.empty()) {
                f.maximumBytes = 0u;
            } else if (ParseThumbnailCustomScalar(maxRaw, vMax)) {
                f.maximumBytes = static_cast<std::uint64_t>(std::clamp(vMax * 1024.0 * 1024.0, 0.0, 9.0e18));
            }
        }
        if (changedId == 0u || changedId == kThumbnailFilterMinWidthEdit || changedId == kThumbnailFilterMinHeightEdit) {
            const std::wstring wRaw = ReadEditWindowTextTrimmed(thumbnailFilterMinWidthEdit_);
            const std::wstring hRaw = ReadEditWindowTextTrimmed(thumbnailFilterMinHeightEdit_);
            double vw = 0.0, vh = 0.0;
            if (wRaw.empty()) {
                f.minimumWidth = 0u;
            } else if (ParseThumbnailCustomScalar(wRaw, vw)) {
                f.minimumWidth = static_cast<std::uint32_t>(std::clamp(vw, 0.0, 1000000.0));
            }
            if (hRaw.empty()) {
                f.minimumHeight = 0u;
            } else if (ParseThumbnailCustomScalar(hRaw, vh)) {
                f.minimumHeight = static_cast<std::uint32_t>(std::clamp(vh, 0.0, 1000000.0));
            }
        }
    }

    void AddThumbnailFilterDraftExcludeKeywordFromControl() {
        std::wstring kw = ReadEditWindowTextTrimmed(thumbnailFilterExcludeEdit_);
        if (kw.empty()) return;
        if (kw.size() > 20u) kw.resize(20u);
        if (thumbnailFilterDraft_.excludeKeywords.size() >= 5u) {
            ShowToast(L"排除关键词最多添加 5 个", fasticc::UiToastKind::WarningOrError);
            return;
        }
        const bool exists = std::any_of(thumbnailFilterDraft_.excludeKeywords.begin(),
            thumbnailFilterDraft_.excludeKeywords.end(),
            [&](const std::wstring& existing) { return _wcsicmp(existing.c_str(), kw.c_str()) == 0; });
        if (!exists) {
            thumbnailFilterDraft_.excludeKeywords.push_back(std::move(kw));
        }
        if (thumbnailFilterExcludeEdit_ && IsWindow(thumbnailFilterExcludeEdit_)) {
            SetWindowTextW(thumbnailFilterExcludeEdit_, L"");
        }
        InvalidateImageViewport();
    }

    void OpenThumbnailFilterPanelWithDraft(bool forceCreatedTime = false) {
        thumbnailFilterDraft_ = folderBrowse_.ThumbnailFilter();
        thumbnailFilterDraftTimeUseCreated_ = forceCreatedTime ? true : ThumbnailFilterTimeUsesCreated();
        if (forceCreatedTime) {
            if (thumbnailFilterDraft_.modifiedWithinDays > 0 && thumbnailFilterDraft_.createdWithinDays == 0) {
                thumbnailFilterDraft_.createdWithinDays = thumbnailFilterDraft_.modifiedWithinDays;
                thumbnailFilterDraft_.modifiedWithinDays = 0;
            }
            if ((thumbnailFilterDraft_.modifiedAfterFileTime || thumbnailFilterDraft_.modifiedBeforeFileTime) &&
                !thumbnailFilterDraft_.createdAfterFileTime && !thumbnailFilterDraft_.createdBeforeFileTime) {
                thumbnailFilterDraft_.createdAfterFileTime = thumbnailFilterDraft_.modifiedAfterFileTime;
                thumbnailFilterDraft_.createdBeforeFileTime = thumbnailFilterDraft_.modifiedBeforeFileTime;
                thumbnailFilterDraft_.modifiedAfterFileTime = thumbnailFilterDraft_.modifiedBeforeFileTime = 0u;
            }
        }
        normalThumbnailFilterExpanded_ = true;
        thumbnailFilterPopupScrollOffset_ = 0.0f;
        SyncThumbnailFilterPanelControlsFromDraft();
        if (thumbnailFilterExcludeEdit_ && IsWindow(thumbnailFilterExcludeEdit_)) {
            SetWindowTextW(thumbnailFilterExcludeEdit_, L"");
        }
        LayoutThumbnailSearchEdit();
    }

    void CommitThumbnailFilterDraft() {
        ParseThumbnailFilterDraftFieldsFromControls();
        if (thumbnailFilterExcludeEdit_ && IsWindow(thumbnailFilterExcludeEdit_)) {
            std::wstring pendingKw = ReadEditWindowTextTrimmed(thumbnailFilterExcludeEdit_);
            if (!pendingKw.empty() && thumbnailFilterDraft_.excludeKeywords.size() < 5u) {
                if (pendingKw.size() > 20u) pendingKw.resize(20u);
                const bool exists = std::any_of(thumbnailFilterDraft_.excludeKeywords.begin(),
                    thumbnailFilterDraft_.excludeKeywords.end(),
                    [&](const std::wstring& existing) { return _wcsicmp(existing.c_str(), pendingKw.c_str()) == 0; });
                if (!exists) thumbnailFilterDraft_.excludeKeywords.push_back(std::move(pendingKw));
                SetWindowTextW(thumbnailFilterExcludeEdit_, L"");
            }
        }
        const std::wstring preservedQuery = folderBrowse_.ThumbnailFilter().filenameQuery;
        const bool preservedSim = folderBrowse_.ThumbnailFilter().similarityEnabled;
        folderBrowse_.ThumbnailFilter() = thumbnailFilterDraft_;
        folderBrowse_.ThumbnailFilter().filenameQuery = preservedQuery;
        folderBrowse_.ThumbnailFilter().similarityEnabled = preservedSim;
        thumbnailFilterTimeUseCreated_ = thumbnailFilterDraftTimeUseCreated_;
        thumbnailCustomOwnedMask_ = 0u;
        thumbnailCustomFilterExpression_.clear();
        CloseThumbnailPopupPanels(false);
        ApplyThumbnailFilterMutation();
    }

    static void ReplaceAllText(std::wstring& value, const std::wstring& from, const std::wstring& to) {
        if (from.empty()) return;
        std::size_t at = 0u;
        while ((at = value.find(from, at)) != std::wstring::npos) {
            value.replace(at, from.size(), to);
            at += to.size();
        }
    }

    static bool ParseThumbnailCustomScalar(std::wstring text, double& value) {
        while (!text.empty() && std::iswspace(text.front())) text.erase(text.begin());
        while (!text.empty() && std::iswspace(text.back())) text.pop_back();
        if (text.empty()) return false;
        wchar_t* end = nullptr;
        value = std::wcstod(text.c_str(), &end);
        return end && end != text.c_str() && std::isfinite(value) && value >= 0.0;
    }

    static constexpr std::uint32_t kCustomFilterOwnedType = 1u << 0;
    static constexpr std::uint32_t kCustomFilterOwnedCreated = 1u << 1;
    static constexpr std::uint32_t kCustomFilterOwnedModified = 1u << 2;
    static constexpr std::uint32_t kCustomFilterOwnedBytes = 1u << 3;
    static constexpr std::uint32_t kCustomFilterOwnedWidth = 1u << 4;
    static constexpr std::uint32_t kCustomFilterOwnedHeight = 1u << 5;
    static constexpr std::uint32_t kCustomFilterOwnedPixels = 1u << 6;
    static constexpr std::uint32_t kCustomFilterOwnedOrientation = 1u << 7;
    static constexpr std::uint32_t kCustomFilterOwnedAspect = 1u << 8;

    void ClearCustomOwnedFilterFields() noexcept {
        auto& filter = folderBrowse_.ThumbnailFilter();
        if (thumbnailCustomOwnedMask_ & kCustomFilterOwnedType) {
            filter.extension.clear();
            filter.typeMask = 0u;
        }
        if (thumbnailCustomOwnedMask_ & kCustomFilterOwnedCreated) filter.createdWithinDays = 0;
        if (thumbnailCustomOwnedMask_ & kCustomFilterOwnedModified) filter.modifiedWithinDays = 0;
        if (thumbnailCustomOwnedMask_ & kCustomFilterOwnedBytes) filter.minimumBytes = filter.maximumBytes = 0u;
        if (thumbnailCustomOwnedMask_ & kCustomFilterOwnedWidth) filter.minimumWidth = filter.maximumWidth = 0u;
        if (thumbnailCustomOwnedMask_ & kCustomFilterOwnedHeight) filter.minimumHeight = filter.maximumHeight = 0u;
        if (thumbnailCustomOwnedMask_ & kCustomFilterOwnedPixels) filter.minimumPixels = filter.maximumPixels = 0u;
        if (thumbnailCustomOwnedMask_ & kCustomFilterOwnedOrientation) filter.orientation = fasticc::ThumbnailOrientationFilter::Any;
        if (thumbnailCustomOwnedMask_ & kCustomFilterOwnedAspect) filter.aspectClass = 0;
        thumbnailCustomOwnedMask_ = 0u;
    }

    bool ApplyThumbnailCustomFilterExpression(std::wstring expression) {
        const std::wstring rawExpression = expression;
        ReplaceAllText(expression, L"≥", L">=");
        ReplaceAllText(expression, L"≤", L"<=");
        for (wchar_t& ch : expression) {
            if (ch == L'；' || ch == L';') ch = L' ';
        }
        fasticc::ThumbnailFilterState parsed{};
        std::uint32_t newOwnedMask = 0u;

        bool recognized = false;
        std::vector<std::wstring> unrecognized;
        std::wistringstream stream(expression);
        std::wstring rawToken;
        auto processToken = [&](const std::wstring& token) {
            if (token.empty()) return;
            auto parseIntegerRule = [&](const wchar_t* prefix, std::uint32_t& target, std::uint32_t ownedBit) {
                const std::wstring pfx(prefix);
                if (token.rfind(pfx, 0u) != 0u) return false;
                double parsedScalar = 0.0;
                if (!ParseThumbnailCustomScalar(token.substr(pfx.size()), parsedScalar)) return false;
                target = static_cast<std::uint32_t>(std::clamp(parsedScalar, 0.0, 1000000.0));
                newOwnedMask |= ownedBit;
                return true;
            };
            if (parseIntegerRule(L"宽>=", parsed.minimumWidth, kCustomFilterOwnedWidth) ||
                parseIntegerRule(L"宽<=", parsed.maximumWidth, kCustomFilterOwnedWidth) ||
                parseIntegerRule(L"高>=", parsed.minimumHeight, kCustomFilterOwnedHeight) ||
                parseIntegerRule(L"高<=", parsed.maximumHeight, kCustomFilterOwnedHeight)) {
                recognized = true; return;
            }
            auto parseDays = [&](const wchar_t* prefix, int& target, std::uint32_t ownedBit) {
                const std::wstring pfx(prefix);
                if (token.rfind(pfx, 0u) != 0u) return false;
                std::wstring value = token.substr(pfx.size());
                ReplaceAllText(value, L"天", L""); ReplaceAllText(value, L"d", L""); ReplaceAllText(value, L"D", L"");
                double parsedScalar = 0.0;
                if (!ParseThumbnailCustomScalar(value, parsedScalar)) return false;
                target = static_cast<int>(std::clamp(parsedScalar, 0.0, 36500.0));
                newOwnedMask |= ownedBit;
                return true;
            };
            if (parseDays(L"创建<=", parsed.createdWithinDays, kCustomFilterOwnedCreated) ||
                parseDays(L"修改<=", parsed.modifiedWithinDays, kCustomFilterOwnedModified)) {
                recognized = true; return;
            }
            auto stripUnit = [](std::wstring& value, const wchar_t* unit) {
                const std::wstring u(unit);
                if (value.size() >= u.size() &&
                    _wcsicmp(value.substr(value.size() - u.size()).c_str(), u.c_str()) == 0) {
                    value.resize(value.size() - u.size());
                    return true;
                }
                return false;
            };
            auto parseBytesRule = [&](const wchar_t* prefix, std::uint64_t& target) {
                const std::wstring pfx(prefix);
                if (token.rfind(pfx, 0u) != 0u) return false;
                std::wstring value = token.substr(pfx.size());
                double scale = 1024.0 * 1024.0;
                if (stripUnit(value, L"GB") || stripUnit(value, L"G")) scale = 1024.0 * 1024.0 * 1024.0;
                else if (stripUnit(value, L"MB") || stripUnit(value, L"M")) scale = 1024.0 * 1024.0;
                else if (stripUnit(value, L"KB") || stripUnit(value, L"K")) scale = 1024.0;
                else if (stripUnit(value, L"B")) scale = 1.0;
                double parsedScalar = 0.0;
                if (!ParseThumbnailCustomScalar(value, parsedScalar)) return false;
                target = static_cast<std::uint64_t>(std::clamp(parsedScalar * scale, 0.0, 9.0e18));
                newOwnedMask |= kCustomFilterOwnedBytes;
                return true;
            };
            auto parsePixelsRule = [&](const wchar_t* prefix, std::uint64_t& target) {
                const std::wstring pfx(prefix);
                if (token.rfind(pfx, 0u) != 0u) return false;
                std::wstring value = token.substr(pfx.size());
                double scale = 1000000.0;
                if (stripUnit(value, L"MP") || stripUnit(value, L"M")) scale = 1000000.0;
                else if (stripUnit(value, L"KP") || stripUnit(value, L"K")) scale = 1000.0;
                double parsedScalar = 0.0;
                if (!ParseThumbnailCustomScalar(value, parsedScalar)) return false;
                target = static_cast<std::uint64_t>(std::clamp(parsedScalar * scale, 0.0, 9.0e18));
                newOwnedMask |= kCustomFilterOwnedPixels;
                return true;
            };
            if (parseBytesRule(L"大小>=", parsed.minimumBytes) ||
                parseBytesRule(L"大小<=", parsed.maximumBytes) ||
                parsePixelsRule(L"像素>=", parsed.minimumPixels) ||
                parsePixelsRule(L"像素<=", parsed.maximumPixels)) {
                recognized = true; return;
            }
            if (token.rfind(L"类型=", 0u) == 0u || token.rfind(L"格式=", 0u) == 0u) {
                std::wstring value = token.substr(3u);
                for (wchar_t& ch : value) if (ch == L'，' || ch == L',' || ch == L'/' || ch == L'|') ch = L' ';
                std::wistringstream typeStream(value);
                std::wstring item;
                bool anyMatched = false;
                while (typeStream >> item) {
                    const std::wstring lower = ToLower(item);
                    if (lower == L"jpg" || lower == L"jpeg" || lower == L"jfif") { parsed.typeMask |= fasticc::kThumbnailTypeMaskJpg; anyMatched = true; }
                    else if (lower == L"png") { parsed.typeMask |= fasticc::kThumbnailTypeMaskPng; anyMatched = true; }
                    else if (lower == L"webp") { parsed.typeMask |= fasticc::kThumbnailTypeMaskWebp; anyMatched = true; }
                    else if (lower == L"gif" || lower == L"apng") { parsed.typeMask |= fasticc::kThumbnailTypeMaskGif; anyMatched = true; }
                    else if (lower == L"tif" || lower == L"tiff") { parsed.typeMask |= fasticc::kThumbnailTypeMaskTiff; anyMatched = true; }
                    else if (lower == L"psd" || lower == L"psb") { parsed.typeMask |= fasticc::kThumbnailTypeMaskPsd; anyMatched = true; }
                    else if (lower == L"raw") { parsed.typeMask |= fasticc::kThumbnailTypeMaskRaw; anyMatched = true; }
                    else if (lower == L"hdr" || lower == L"exr" || lower == L"pic") { parsed.typeMask |= fasticc::kThumbnailTypeMaskHdr; anyMatched = true; }
                    else if (lower == L"ai" || lower == L"svg" || lower == L"vec" || lower == L"矢量") { parsed.typeMask |= fasticc::kThumbnailTypeMaskVec; anyMatched = true; }
                    else { unrecognized.push_back(item); }
                }
                if (anyMatched) {
                    recognized = true;
                    newOwnedMask |= kCustomFilterOwnedType;
                } else if (unrecognized.empty()) unrecognized.push_back(token);
                return;
            }
            if (token.rfind(L"方向=", 0u) == 0u) {
                const std::wstring value = token.substr(3u);
                if (value == L"横" || value == L"横向") parsed.orientation = fasticc::ThumbnailOrientationFilter::Landscape;
                else if (value == L"纵" || value == L"纵向") parsed.orientation = fasticc::ThumbnailOrientationFilter::Portrait;
                else if (value == L"方" || value == L"方形") parsed.orientation = fasticc::ThumbnailOrientationFilter::Square;
                else { unrecognized.push_back(token); return; }
                newOwnedMask |= kCustomFilterOwnedOrientation;
                recognized = true; return;
            }
            if (token.rfind(L"比例=", 0u) == 0u) {
                const std::wstring value = token.substr(3u);
                if (value == L"1:1") parsed.aspectClass = 1;
                else if (value == L"4:3") parsed.aspectClass = 2;
                else if (value == L"3:2") parsed.aspectClass = 3;
                else if (value == L"16:9") parsed.aspectClass = 4;
                else { unrecognized.push_back(token); return; }
                newOwnedMask |= kCustomFilterOwnedAspect;
                recognized = true; return;
            }
            unrecognized.push_back(token);
        };
        while (stream >> rawToken) {
            if (rawToken.rfind(L"类型=", 0u) == 0u || rawToken.rfind(L"格式=", 0u) == 0u) {
                processToken(rawToken);
                continue;
            }
            std::wstring splitToken = rawToken;
            for (wchar_t& ch : splitToken) if (ch == L'，' || ch == L',') ch = L' ';
            std::wistringstream subStream(splitToken);
            std::wstring sub;
            while (subStream >> sub) processToken(sub);
        }
        if (!recognized) {
            if (!unrecognized.empty()) {
                ShowToast(L"未识别自定义筛选词：「" + unrecognized.front() + L"」", fasticc::UiToastKind::WarningOrError);
            }
            return false;
        }
        if (!unrecognized.empty()) {
            ShowToast(L"未识别自定义筛选词：「" + unrecognized.front() + L"」", fasticc::UiToastKind::WarningOrError);
        }
        ClearCustomOwnedFilterFields();
        auto& filter = folderBrowse_.ThumbnailFilter();
        if (newOwnedMask & kCustomFilterOwnedType) {
            filter.extension.clear();
            filter.typeMask = filter.typeMask != 0u && (filter.typeMask & parsed.typeMask) != 0u
                ? (filter.typeMask & parsed.typeMask)
                : parsed.typeMask;
        }
        if (newOwnedMask & kCustomFilterOwnedCreated) {
            filter.createdWithinDays = parsed.createdWithinDays;
            thumbnailFilterTimeUseCreated_ = true;
        }
        if (newOwnedMask & kCustomFilterOwnedModified) {
            filter.modifiedWithinDays = parsed.modifiedWithinDays;
            thumbnailFilterTimeUseCreated_ = false;
        }
        if (newOwnedMask & kCustomFilterOwnedBytes) {
            if (parsed.minimumBytes) filter.minimumBytes = std::max(filter.minimumBytes, parsed.minimumBytes);
            if (parsed.maximumBytes) {
                filter.maximumBytes = filter.maximumBytes
                    ? std::min(filter.maximumBytes, parsed.maximumBytes)
                    : parsed.maximumBytes;
            }
        }
        if (newOwnedMask & kCustomFilterOwnedWidth) {
            if (parsed.minimumWidth) filter.minimumWidth = std::max(filter.minimumWidth, parsed.minimumWidth);
            if (parsed.maximumWidth) {
                filter.maximumWidth = filter.maximumWidth
                    ? std::min(filter.maximumWidth, parsed.maximumWidth)
                    : parsed.maximumWidth;
            }
        }
        if (newOwnedMask & kCustomFilterOwnedHeight) {
            if (parsed.minimumHeight) filter.minimumHeight = std::max(filter.minimumHeight, parsed.minimumHeight);
            if (parsed.maximumHeight) {
                filter.maximumHeight = filter.maximumHeight
                    ? std::min(filter.maximumHeight, parsed.maximumHeight)
                    : parsed.maximumHeight;
            }
        }
        if (newOwnedMask & kCustomFilterOwnedPixels) {
            if (parsed.minimumPixels) filter.minimumPixels = std::max(filter.minimumPixels, parsed.minimumPixels);
            if (parsed.maximumPixels) {
                filter.maximumPixels = filter.maximumPixels
                    ? std::min(filter.maximumPixels, parsed.maximumPixels)
                    : parsed.maximumPixels;
            }
        }
        if (newOwnedMask & kCustomFilterOwnedOrientation) filter.orientation = parsed.orientation;
        if (newOwnedMask & kCustomFilterOwnedAspect) filter.aspectClass = parsed.aspectClass;
        thumbnailCustomOwnedMask_ = newOwnedMask;
        thumbnailCustomFilterExpression_ = rawExpression;
        ApplyThumbnailFilterMutation();
        return true;
    }

    void ApplyThumbnailCustomFilterFromControl() {
        if (!thumbnailCustomFilterEdit_ || !IsWindow(thumbnailCustomFilterEdit_)) return;
        const int length = GetWindowTextLengthW(thumbnailCustomFilterEdit_);
        std::wstring expression(static_cast<std::size_t>(std::max(0, length)) + 1u, L'\0');
        if (length > 0) GetWindowTextW(thumbnailCustomFilterEdit_, expression.data(), length + 1);
        expression.resize(static_cast<std::size_t>(std::max(0, length)));
        while (!expression.empty() && std::iswspace(expression.front())) expression.erase(expression.begin());
        while (!expression.empty() && std::iswspace(expression.back())) expression.pop_back();
        if (expression.empty()) {
            thumbnailCustomFilterExpression_.clear();
            ClearCustomOwnedFilterFields();
            ApplyThumbnailFilterMutation();
            return;
        }
        if (!ApplyThumbnailCustomFilterExpression(expression)) {
            ShowToast(L"未识别自定义筛选。示例：宽>=2560 高>=1440 大小>=5MB 修改<=14天 类型=jpg,png", fasticc::UiToastKind::WarningOrError);
        }
    }

    void LayoutThumbnailCustomFilterEdit() {
        if (thumbnailCustomFilterEdit_ && IsWindow(thumbnailCustomFilterEdit_)) {
            ShowWindow(thumbnailCustomFilterEdit_, SW_HIDE);
        }
        if (!ViewportThumbnailBrowserActive() || !normalThumbnailFilterExpanded_) {
            HideThumbnailCustomFilterEdit();
            return;
        }
        bool compact = false;
        NormalThumbnailBrowserChromeLayout chrome{};
        if (workspaceMode_ == WorkspaceMode::Normal &&
            normalThumbnailBrowserState_.visible && !normalThumbnailBrowserState_.closing) {
            chrome = BuildNormalThumbnailBrowserChromeLayout();
        } else if (workspaceMode_ == WorkspaceMode::Compare) {
            int pane = thumbnailChromeActiveComparePane_;
            if (pane < 0 || pane >= ComparePaneCount() || !ComparePaneShowsThumbnailBrowser(pane) ||
                compareThumbnailBrowserStates_[CompareRoleIndex(CompareRoleAtPane(pane))].closing) {
                HideThumbnailCustomFilterEdit();
                return;
            }
            compact = true;
            chrome = BuildCompareThumbnailBrowserChromeLayout(pane);
        } else {
            HideThumbnailCustomFilterEdit();
            return;
        }
        if (chrome.popupPanel.right <= chrome.popupPanel.left || chrome.popupPanel.bottom <= chrome.popupPanel.top) {
            HideThumbnailCustomFilterEdit();
            return;
        }
        EnsureThumbnailFilterPanelEdits();
        const float maxBottom = chrome.canvas.bottom - UiF(compact ? 8.0f : 12.0f);
        const auto popup = BuildThumbnailFilterPopupLayout(
            chrome.popupPanel.left, chrome.popupPanel.top, chrome.popupPanel.right,
            maxBottom, thumbnailFilterPopupScrollOffset_, compact);
        const auto placeEdit = [&](HWND edit, const D2D1_RECT_F& rect, float rightInsetDip) {
            if (!edit || !IsWindow(edit)) return;
            const bool inside = rect.right > rect.left + UiF(8.0f) &&
                rect.top >= popup.scrollArea.top - UiF(1.0f) &&
                rect.bottom <= popup.scrollArea.bottom + UiF(1.0f);
            if (!inside) {
                ShowWindow(edit, SW_HIDE);
                return;
            }
            const float rightInset = UiF(rightInsetDip);
            SetWindowPos(edit, HWND_TOP,
                static_cast<int>(std::lround(rect.left + UiF(1.5f))),
                static_cast<int>(std::lround(rect.top + UiF(1.5f))),
                std::max(20, static_cast<int>(std::lround(rect.right - rect.left - UiF(3.0f) - rightInset))),
                std::max(18, static_cast<int>(std::lround(rect.bottom - rect.top - UiF(3.0f)))),
                SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_FRAMECHANGED);
        };
        placeEdit(thumbnailFilterDateStartEdit_, popup.dateStartRect, 0.0f);
        placeEdit(thumbnailFilterDateEndEdit_, popup.dateEndRect, 0.0f);
        placeEdit(thumbnailFilterSizeMinEdit_, popup.sizeMinRect, 26.0f);
        placeEdit(thumbnailFilterSizeMaxEdit_, popup.sizeMaxRect, 26.0f);
        placeEdit(thumbnailFilterMinWidthEdit_, popup.minWidthRect, 22.0f);
        placeEdit(thumbnailFilterMinHeightEdit_, popup.minHeightRect, 22.0f);
        placeEdit(thumbnailFilterExcludeEdit_, popup.excludeInputRect, 0.0f);
    }

    void HideThumbnailSearchEdit() {
        CancelThumbnailSearchDebounce();
        if (thumbnailSearchEdit_ && IsWindow(thumbnailSearchEdit_)) ShowWindow(thumbnailSearchEdit_, SW_HIDE);
    }

    void HideThumbnailCustomFilterEdit() {
        for (HWND edit : {
            thumbnailCustomFilterEdit_,
            thumbnailFilterDateStartEdit_,
            thumbnailFilterDateEndEdit_,
            thumbnailFilterSizeMinEdit_,
            thumbnailFilterSizeMaxEdit_,
            thumbnailFilterMinWidthEdit_,
            thumbnailFilterMinHeightEdit_,
            thumbnailFilterExcludeEdit_
        }) {
            if (edit && IsWindow(edit)) ShowWindow(edit, SW_HIDE);
        }
    }

    void CloseThumbnailPopupPanels(bool invalidate = true) {
        const bool changed = AnyThumbnailPopupExpanded();
        normalThumbnailFilterExpanded_ = false;
        normalThumbnailSortExpanded_ = false;
        thumbnailQuickFilterPopup_ = ThumbnailQuickFilterPopup::None;
        thumbnailFilterPopupScrollOffset_ = 0.0f;
        thumbnailSortPopupScrollOffset_ = 0.0f;
        HideThumbnailCustomFilterEdit();
        if (changed && invalidate) InvalidateImageViewport();
    }

    void LayoutThumbnailSearchEdit() {
        LayoutThumbnailCustomFilterEdit();
        if (!thumbnailSearchEdit_ || !IsWindow(thumbnailSearchEdit_)) return;
        if (!ViewportThumbnailBrowserActive()) {
            ShowWindow(thumbnailSearchEdit_, SW_HIDE);
            return;
        }
        NormalThumbnailBrowserChromeLayout chrome{};
        if (workspaceMode_ == WorkspaceMode::Normal &&
            normalThumbnailBrowserState_.visible && !normalThumbnailBrowserState_.closing) {
            chrome = BuildNormalThumbnailBrowserChromeLayout();
        } else if (workspaceMode_ == WorkspaceMode::Compare) {
            const auto paneUsable = [&](int candidate) {
                return candidate >= 0 && candidate < ComparePaneCount() &&
                    ComparePaneShowsThumbnailBrowser(candidate) &&
                    !compareThumbnailBrowserStates_[CompareRoleIndex(CompareRoleAtPane(candidate))].closing;
            };
            int browserPane = thumbnailChromeActiveComparePane_;
            if (!paneUsable(browserPane)) {
                browserPane = -1;
                for (int pane = 0; pane < ComparePaneCount(); ++pane) {
                    if (paneUsable(pane)) { browserPane = pane; break; }
                }
            }
            if (browserPane < 0) {
                ShowWindow(thumbnailSearchEdit_, SW_HIDE);
                return;
            }
            chrome = BuildCompareThumbnailBrowserChromeLayout(browserPane);
        } else {
            ShowWindow(thumbnailSearchEdit_, SW_HIDE);
            return;
        }
        if (chrome.searchField.right <= chrome.searchField.left || chrome.searchField.bottom <= chrome.searchField.top) {
            ShowWindow(thumbnailSearchEdit_, SW_HIDE);
            return;
        }
        const int left = static_cast<int>(std::lround(chrome.searchField.left + UiF(8.0f)));
        const float editRightF = thumbnailSearchDraftQuery_.empty()
            ? chrome.searchButton.left - UiF(4.0f)
            : chrome.searchClearButton.left - UiF(2.0f);
        const int right = static_cast<int>(std::lround(editRightF));
        const int width = std::max(Ui(32), right - left);
        const int borderInset = std::max(1, static_cast<int>(std::lround(UiF(1.0f))));
        const int fieldTop = static_cast<int>(std::lround(chrome.searchField.top)) + borderInset;
        const int fieldBottom = static_cast<int>(std::lround(chrome.searchField.bottom)) - borderInset;
        const int fieldHeight = std::max(1, fieldBottom - fieldTop);
        EnableWindow(thumbnailSearchEdit_, TRUE);
        SetWindowPos(thumbnailSearchEdit_, HWND_TOP, left, fieldTop, width, fieldHeight,
            SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_FRAMECHANGED);
    }

    void PersistThumbnailFolderLists() {
        settings_.thumbnailRecentFolders = folderBrowse_.EncodeThumbnailRecentFolders();
        settings_.thumbnailFrequentFolders = folderBrowse_.EncodeThumbnailFrequentFolders();
        settings_.thumbnailSortMode = static_cast<int>(folderBrowse_.ThumbnailSort());
        QueueSettingsSave();
    }

    void ToggleThumbnailSidebar() {
        if (!ViewportThumbnailBrowserActive()) return;
        SetThumbnailSidebarExpanded(!settings_.thumbnailSidebarExpanded);
    }

    int ThumbnailActiveFilterCount() const noexcept {
        return ThumbnailActiveFilterCountForState(folderBrowse_.ThumbnailFilter());
    }

    std::wstring ThumbnailSortKeyLabel() const {
        switch (folderBrowse_.ThumbnailSort()) {
            case fasticc::ThumbnailSortMode::Explorer: return L"文件夹";
            case fasticc::ThumbnailSortMode::NameAscending:
            case fasticc::ThumbnailSortMode::NameDescending: return L"名称";
            case fasticc::ThumbnailSortMode::CreatedDescending:
            case fasticc::ThumbnailSortMode::CreatedAscending: return L"创建";
            case fasticc::ThumbnailSortMode::ModifiedDescending:
            case fasticc::ThumbnailSortMode::ModifiedAscending: return L"修改";
            case fasticc::ThumbnailSortMode::SizeDescending:
            case fasticc::ThumbnailSortMode::SizeAscending: return L"大小";
            case fasticc::ThumbnailSortMode::PixelCountDescending:
            case fasticc::ThumbnailSortMode::PixelCountAscending: return L"像素";
            case fasticc::ThumbnailSortMode::WidthDescending:
            case fasticc::ThumbnailSortMode::WidthAscending: return L"宽";
            case fasticc::ThumbnailSortMode::HeightDescending:
            case fasticc::ThumbnailSortMode::HeightAscending: return L"高";
            case fasticc::ThumbnailSortMode::ExtensionAscending:
            case fasticc::ThumbnailSortMode::ExtensionDescending: return L"类型";
            case fasticc::ThumbnailSortMode::AspectRatioDescending:
            case fasticc::ThumbnailSortMode::AspectRatioAscending: return L"宽高比";
        }
        return L"排序";
    }

    std::wstring ThumbnailSortLabel() const {
        return L"排序 · " + ThumbnailSortKeyLabel();
    }

    bool ThumbnailSortDirectionDescending() const noexcept {
        switch (folderBrowse_.ThumbnailSort()) {
            case fasticc::ThumbnailSortMode::NameDescending:
            case fasticc::ThumbnailSortMode::CreatedDescending:
            case fasticc::ThumbnailSortMode::ModifiedDescending:
            case fasticc::ThumbnailSortMode::SizeDescending:
            case fasticc::ThumbnailSortMode::PixelCountDescending:
            case fasticc::ThumbnailSortMode::WidthDescending:
            case fasticc::ThumbnailSortMode::HeightDescending:
            case fasticc::ThumbnailSortMode::ExtensionDescending:
            case fasticc::ThumbnailSortMode::AspectRatioDescending:
                return true;
            default:
                return false;
        }
    }

    bool ThumbnailSortSupportsDirection() const noexcept {
        return folderBrowse_.ThumbnailSort() != fasticc::ThumbnailSortMode::Explorer;
    }

    std::wstring EffectiveThumbnailSimilarityReferencePath() const {
        if (!folderBrowse_.ThumbnailSimilarityReferencePath().empty()) {
            return folderBrowse_.ThumbnailSimilarityReferencePath();
        }
        return CurrentSourcePath();
    }

    std::wstring EffectiveCompareThumbnailSimilarityReferencePath(int pane) const {
        if (!folderBrowse_.ThumbnailSimilarityReferencePath().empty()) {
            return folderBrowse_.ThumbnailSimilarityReferencePath();
        }
        std::wstring referencePath;
        if (pane >= 0 && pane < ComparePaneCount()) {
            const std::size_t storageIndex = CompareStorageIndexForPane(pane);
            if (storageIndex < compareSession_.PanePath().size()) {
                referencePath = compareSession_.PanePath()[storageIndex];
            }
        }
        if (referencePath.empty()) {
            referencePath = compareSession_.PanePath()[CompareRoleIndex(CompareRole::Original)];
        }
        return referencePath;
    }

    void ApplyThumbnailFilterMutation() {
        ApplyThumbnailFilterMutationImpl(false);
    }

    void ApplyThumbnailFilterMutationImpl(bool preserveSelection) {
        pendingThumbnailCompareRestore_.reset();
        std::wstring anchorPath;
        std::wstring focusPath;
        bool focusIsFolder = false;
        if (preserveSelection) {
            if (normalThumbnailSelectionAnchor_.has_value()) {
                if (const auto resolvedAnchor = NormalThumbnailBrowserImagePathForItem(*normalThumbnailSelectionAnchor_)) {
                    anchorPath = *resolvedAnchor;
                }
            }
            if (normalThumbnailFocusedItem_.has_value()) {
                const auto& oldFolders = ThumbnailBrowserChildFolders();
                if (*normalThumbnailFocusedItem_ < oldFolders.size()) {
                    focusPath = oldFolders[*normalThumbnailFocusedItem_];
                    focusIsFolder = true;
                } else if (const auto resolvedFocus = NormalThumbnailBrowserImagePathForItem(*normalThumbnailFocusedItem_)) {
                    focusPath = *resolvedFocus;
                }
            }
        }
        if (!preserveSelection) {
            normalThumbnailSelection_.clear();
            normalThumbnailSelectionAnchor_.reset();
            normalThumbnailFocusedItem_.reset();
            normalThumbnailBrowserState_.scrollRow = 0;
        }
        normalThumbnailBrowserState_.hoverItem.reset();
        for (auto& state : compareThumbnailBrowserStates_) {
            state.scrollRow = 0;
            state.hoverItem.reset();
            if (state.visible && !state.closing) state.prefetchPending = true;
        }
        InvalidateNormalThumbnailBrowserCandidateCache();
        if (preserveSelection) {
            PruneThumbnailInputSelection();
            const auto& newFolders = ThumbnailBrowserChildFolders();
            const auto newCandidates = ThumbnailInputCandidates();
            const auto findGridItemForImage = [&](const std::wstring& target) -> std::optional<std::size_t> {
                if (target.empty()) return std::nullopt;
                for (std::size_t i = 0; i < newCandidates.size(); ++i) {
                    if (SamePath(newCandidates[i], target)) return newFolders.size() + i;
                }
                return std::nullopt;
            };
            const auto findGridItemForFolder = [&](const std::wstring& target) -> std::optional<std::size_t> {
                if (target.empty()) return std::nullopt;
                for (std::size_t i = 0; i < newFolders.size(); ++i) {
                    if (SamePath(newFolders[i], target)) return i;
                }
                return std::nullopt;
            };
            normalThumbnailSelectionAnchor_ = findGridItemForImage(anchorPath);
            if (!normalThumbnailSelectionAnchor_.has_value() && !normalThumbnailSelection_.empty()) {
                normalThumbnailSelectionAnchor_ = findGridItemForImage(normalThumbnailSelection_.front());
            }
            if (focusIsFolder) {
                normalThumbnailFocusedItem_ = findGridItemForFolder(focusPath);
            } else if (!focusPath.empty()) {
                normalThumbnailFocusedItem_ = findGridItemForImage(focusPath);
            }
            const std::wstring revealTarget = !normalThumbnailSelection_.empty()
                ? normalThumbnailSelection_.front()
                : CurrentSourcePath();
            const auto revealItemIndex = findGridItemForImage(revealTarget);
            if (normalThumbnailBrowserState_.visible && revealItemIndex.has_value()) {
                const auto total = newFolders.size() + newCandidates.size();
                normalThumbnailBrowserState_.scrollRow = 0;
                const auto layout = BuildNormalThumbnailBrowserLayout(NormalThumbnailBrowserGridRect(), total);
                const int cols = std::max(1, layout.columns);
                const int targetRow = static_cast<int>(*revealItemIndex / static_cast<std::size_t>(cols));
                const int maxScroll = std::max(0, layout.totalRows - layout.visibleRows);
                normalThumbnailBrowserState_.scrollRow = std::clamp(targetRow, 0, maxScroll);
            } else {
                normalThumbnailBrowserState_.scrollRow = 0;
            }
        }
        QueueMissingThumbnailDimensionsProbe();
        if (folderBrowse_.ThumbnailFilter().similarityEnabled) {
            normalThumbnailSimilarityGeneration_ = folderBrowse_.AdvanceSimilarityGeneration();
            QueueVisibleThumbnailSimilarityWork();
            if (workspaceMode_ == WorkspaceMode::Compare) {
                for (int pane = 0; pane < ComparePaneCount(); ++pane) {
                    if (ComparePaneShowsThumbnailBrowser(pane)) QueueCompareThumbnailSimilarityWork(pane);
                }
            }
        }
        normalThumbnailBrowserState_.prefetchPending = true;
        QueueNormalThumbnailBrowserPrefetch();
        if (workspaceMode_ == WorkspaceMode::Compare) {
            for (int pane = 0; pane < ComparePaneCount(); ++pane) {
                if (ComparePaneShowsThumbnailBrowser(pane)) QueueCompareEmptyPickerPrefetch(pane);
            }
        }
        InvalidateImageViewport();
    }

    std::shared_ptr<DecodedImage> CachedThumbnailDecodedImage(const std::wstring& logicalPath) {
        if (logicalPath.empty()) return {};
        if (currentImage_ && currentImageMatchesSource_ && SamePath(logicalPath, CurrentSourcePath())) {
            return currentImage_;
        }
        return LookupThumbnailImage(LogicalCacheKey(logicalPath), CachedFolderIdentity(logicalPath)).image;
    }

    bool RefreshThumbnailMetadataFromDecodedImage(const std::wstring& path,
                                                   const std::shared_ptr<DecodedImage>& image) {
        if (path.empty() || !image || image->width == 0u || image->height == 0u) return false;
        // The decoded axes describe the proxy payload.  They are valid for
        // similarity sampling, but they are not the source dimensions used by
        // the thumbnail width/height/pixel filters.  Explorer cache-only
        // thumbnails intentionally leave sourceWidth/sourceHeight unknown, so
        // keep those entries provisional until an existing source decode
        // supplies the real dimensions.
        std::uint32_t width = image->sourceWidth;
        std::uint32_t height = image->sourceHeight;
        if (width == 0u || height == 0u) {
            if (image->displayProxy || image->maximumDecodedEdge != 0u) return false;
            width = image->width;
            height = image->height;
        }
        if (width == 0u || height == 0u) return false;
        const auto before = folderBrowse_.FindThumbnailMetadata(path);
        if (before && before->dimensionsKnown && before->width == width && before->height == height) {
            return false;
        }
        fasticc::ThumbnailFileMetadata metadata = before.value_or(fasticc::ThumbnailFileMetadata{});
        metadata.width = width;
        metadata.height = height;
        metadata.dimensionsKnown = true;
        metadata.dimensionsProbed = true;
        folderBrowse_.UpsertThumbnailMetadata(path, metadata);
        return true;
    }

    bool RefreshVisibleThumbnailMetadataFromCache() {
        if (!normalThumbnailBrowserState_.visible || normalThumbnailBrowserState_.closing) return false;
        const auto& folders = ThumbnailBrowserChildFolders();
        const auto& candidates = NormalThumbnailBrowserCandidateIndices();
        const auto& sourceFiles = NormalThumbnailBrowserSourceFiles();
        const std::size_t totalItems = folders.size() + candidates.size();
        const CompareEmptyPickerLayout layout = BuildNormalThumbnailBrowserLayout(
            NormalThumbnailBrowserGridRect(), totalItems);
        const std::size_t lastItem = fasticc::CalculateVisibleThumbnailPrefetchEnd(
            totalItems, layout.firstItem, layout.visibleCapacity, layout.columns);
        const std::vector<std::wstring> visibleCandidates = fasticc::CollectVisibleThumbnailPaths(
            layout.firstItem, lastItem, folders.size(), candidates.size(),
            [&](std::size_t ordinal) {
                return sourceFiles[candidates[ordinal]];
            });
        bool metadataChanged = false;
        for (const auto& path : visibleCandidates) {
            const auto image = CachedThumbnailDecodedImage(path);
            if (image) {
                metadataChanged = RefreshThumbnailMetadataFromDecodedImage(path, image) || metadataChanged;
            }
        }
        return metadataChanged;
    }

    void QueueVisibleThumbnailSimilarityWork() {
        if (!normalThumbnailBrowserState_.visible || normalThumbnailBrowserState_.closing ||
            !folderBrowse_.ThumbnailFilter().similarityEnabled) return;
        if (normalThumbnailSimilarityGeneration_ == 0u ||
            normalThumbnailSimilarityGeneration_ != folderBrowse_.SimilarityGeneration()) {
            normalThumbnailSimilarityGeneration_ = folderBrowse_.AdvanceSimilarityGeneration();
        }
        folderBrowse_.EnsureSimilarityWorkersStarted([this]() {
            const HWND owner = hwnd_;
            if (owner && IsWindow(owner)) PostMessageW(owner, kMessageThumbnailSimilarityReady, 0, 0);
        });

        bool metadataChanged = false;
        const std::wstring referencePath = EffectiveThumbnailSimilarityReferencePath();
        std::vector<std::wstring> needDecode;
        needDecode.reserve(25u);
        if (!referencePath.empty()) {
            const auto referenceImage = CachedThumbnailDecodedImage(referencePath);
            if (referenceImage) {
                metadataChanged = RefreshThumbnailMetadataFromDecodedImage(referencePath, referenceImage) || metadataChanged;
                const auto metadata = folderBrowse_.FindThumbnailMetadata(referencePath);
                if (metadata) folderBrowse_.QueueSimilarity(referencePath, referenceImage,
                    metadata->fileSize, metadata->modified, normalThumbnailSimilarityGeneration_);
            } else {
                needDecode.push_back(referencePath);
            }
        }

        const auto& sourceFiles = NormalThumbnailBrowserSourceFiles();
        const auto& candidates = NormalThumbnailBrowserCandidateIndices();
        for (const std::size_t sourceIndex : candidates) {
            if (sourceIndex >= sourceFiles.size()) continue;
            const std::wstring& path = sourceFiles[sourceIndex];
            const auto image = CachedThumbnailDecodedImage(path);
            if (image) {
                metadataChanged = RefreshThumbnailMetadataFromDecodedImage(path, image) || metadataChanged;
                const auto metadata = folderBrowse_.FindThumbnailMetadata(path);
                if (metadata) folderBrowse_.QueueSimilarity(path, image,
                    metadata->fileSize, metadata->modified, normalThumbnailSimilarityGeneration_);
            } else if (needDecode.size() < 24u) {
                needDecode.push_back(path);
            }
        }
        if (metadataChanged) InvalidateNormalThumbnailBrowserCandidateCache();
        if (!needDecode.empty()) EnqueuePrefetchCandidates(needDecode, false, kThumbnailPreviewEdge, false, true);
    }

    void QueueCompareThumbnailSimilarityWork(int pane) {
        if (workspaceMode_ != WorkspaceMode::Compare || pane < 0 || pane >= ComparePaneCount() ||
            !ComparePaneShowsThumbnailBrowser(pane) || folderBrowse_.ThumbnailFilter().similarityEnabled == false) return;
        if (normalThumbnailSimilarityGeneration_ == 0u ||
            normalThumbnailSimilarityGeneration_ != folderBrowse_.SimilarityGeneration()) {
            normalThumbnailSimilarityGeneration_ = folderBrowse_.AdvanceSimilarityGeneration();
        }
        folderBrowse_.EnsureSimilarityWorkersStarted([this]() {
            const HWND owner = hwnd_;
            if (owner && IsWindow(owner)) PostMessageW(owner, kMessageThumbnailSimilarityReady, 0, 0);
        });
        const std::wstring referencePath = EffectiveCompareThumbnailSimilarityReferencePath(pane);
        const std::size_t storageIndex = CompareStorageIndexForPane(pane);
        bool metadataChanged = false;
        std::vector<std::wstring> needDecode;
        needDecode.reserve(25u);
        if (!referencePath.empty()) {
            std::shared_ptr<DecodedImage> referenceImage;
            if (storageIndex < compareSession_.PaneImage().size() &&
                storageIndex < compareSession_.PanePath().size() &&
                SamePath(referencePath, compareSession_.PanePath()[storageIndex])) {
                referenceImage = compareSession_.PaneImage()[storageIndex];
            }
            if (!referenceImage) referenceImage = CachedThumbnailDecodedImage(referencePath);
            if (referenceImage) {
                metadataChanged = RefreshThumbnailMetadataFromDecodedImage(referencePath, referenceImage) || metadataChanged;
                const auto metadata = folderBrowse_.FindThumbnailMetadata(referencePath);
                if (metadata) folderBrowse_.QueueSimilarity(referencePath, referenceImage,
                    metadata->fileSize, metadata->modified, normalThumbnailSimilarityGeneration_);
            } else {
                needDecode.push_back(referencePath);
            }
        }
        const auto& sourceFiles = NormalThumbnailBrowserSourceFiles();
        const auto candidates = CompareEmptyPickerCandidateIndices(pane);
        for (const std::size_t index : candidates) {
            if (index >= sourceFiles.size()) continue;
            const std::wstring& path = sourceFiles[index];
            const auto image = CachedThumbnailDecodedImage(path);
            if (image) {
                metadataChanged = RefreshThumbnailMetadataFromDecodedImage(path, image) || metadataChanged;
                const auto metadata = folderBrowse_.FindThumbnailMetadata(path);
                if (metadata) folderBrowse_.QueueSimilarity(path, image,
                    metadata->fileSize, metadata->modified, normalThumbnailSimilarityGeneration_);
            } else if (needDecode.size() < 24u) {
                needDecode.push_back(path);
            }
        }
        if (metadataChanged) InvalidateNormalThumbnailBrowserCandidateCache();
        if (!needDecode.empty()) EnqueuePrefetchCandidates(needDecode, false, kThumbnailPreviewEdge, false, true);
    }

    void CommitThumbnailSimilarityRerank() {
        normalThumbnailSimilarityRerankPending_ = false;
        normalThumbnailSimilarityLastRerankAt_ = UiMotionNowMs();
        InvalidateNormalThumbnailBrowserCandidateCache();
        QueueVisibleThumbnailSimilarityWork();
        if (workspaceMode_ == WorkspaceMode::Compare) {
            for (int pane = 0; pane < ComparePaneCount(); ++pane) {
                if (ComparePaneShowsThumbnailBrowser(pane)) QueueCompareThumbnailSimilarityWork(pane);
            }
        }
        InvalidateImageViewport();
    }

    void HandleThumbnailSimilarityReady() {
        folderBrowse_.AcknowledgeSimilarityNotification();
        if (!folderBrowse_.ThumbnailFilter().similarityEnabled ||
            normalThumbnailSimilarityGeneration_ != folderBrowse_.SimilarityGeneration()) return;
        const ULONGLONG now = UiMotionNowMs();
        if ((normalThumbnailBrowserState_.visible && !normalThumbnailBrowserState_.closing && normalThumbnailPointerDown_) ||
            (normalThumbnailSimilarityLastRerankAt_ != 0u &&
             now - normalThumbnailSimilarityLastRerankAt_ < kThumbnailSimilarityRerankIntervalMs)) {
            normalThumbnailSimilarityRerankPending_ = true;
            RefreshUiFeedbackTicker();
            return;
        }
        CommitThumbnailSimilarityRerank();
    }

    enum ThumbnailFilterCommand : UINT {
        ThumbnailFilterReset=3100, ThumbnailFilterTypeAll, ThumbnailFilterTypeJpg, ThumbnailFilterTypePng,
        ThumbnailFilterTypeWebp, ThumbnailFilterTypeGif, ThumbnailFilterTypeTiff,
        ThumbnailFilterTypePsd, ThumbnailFilterTypeRaw, ThumbnailFilterTypeHdr, ThumbnailFilterTypeVec,
        ThumbnailFilterType3d, ThumbnailFilterTypePdf,
        ThumbnailFilterTimeModeModified=3118, ThumbnailFilterTimeModeCreated=3119,
        ThumbnailFilterCreatedAny=3120, ThumbnailFilterCreated1, ThumbnailFilterCreated7, ThumbnailFilterCreated30, ThumbnailFilterCreated365,
        ThumbnailFilterModifiedAny=3130, ThumbnailFilterModified1, ThumbnailFilterModified7, ThumbnailFilterModified30, ThumbnailFilterModified365,
        ThumbnailFilterSizeAny=3140, ThumbnailFilterSizeSmall, ThumbnailFilterSizeMedium, ThumbnailFilterSizeLarge,
        ThumbnailFilterSizeLt1, ThumbnailFilterSize1to10, ThumbnailFilterSize10to50, ThumbnailFilterSizeGt50,
        ThumbnailFilterWidthAny=3150, ThumbnailFilterWidth1920, ThumbnailFilterWidth3840,
        ThumbnailFilterHeightAny=3160, ThumbnailFilterHeight1080, ThumbnailFilterHeight2160,
        ThumbnailFilterPixelsAny=3170, ThumbnailFilterPixelsSmall, ThumbnailFilterPixelsMedium, ThumbnailFilterPixelsLarge,
        ThumbnailFilterOrientAny=3180, ThumbnailFilterOrientLandscape, ThumbnailFilterOrientPortrait, ThumbnailFilterOrientSquare,
        ThumbnailFilterRatioAny=3190, ThumbnailFilterRatio11, ThumbnailFilterRatio43, ThumbnailFilterRatio32, ThumbnailFilterRatio169,
        ThumbnailFilterResAny=3200, ThumbnailFilterResLt05k, ThumbnailFilterResLt1k, ThumbnailFilterResLt2k, ThumbnailFilterResLt4k, ThumbnailFilterResGe4k
    };

    bool ApplyThumbnailFilterCommandToState(UINT command, fasticc::ThumbnailFilterState& filter,
                                            bool& useCreatedFlag, bool clearCustomOwned = false) {
        if (command == ThumbnailFilterTimeModeModified || command == ThumbnailFilterTimeModeCreated) {
            const bool nextCreated = (command == ThumbnailFilterTimeModeCreated);
            if (useCreatedFlag != nextCreated) {
                useCreatedFlag = nextCreated;
                if (nextCreated) {
                    if (filter.modifiedWithinDays > 0 && filter.createdWithinDays == 0) {
                        filter.createdWithinDays = filter.modifiedWithinDays;
                        filter.modifiedWithinDays = 0;
                    }
                    if ((filter.modifiedAfterFileTime || filter.modifiedBeforeFileTime) &&
                        !filter.createdAfterFileTime && !filter.createdBeforeFileTime) {
                        filter.createdAfterFileTime = filter.modifiedAfterFileTime;
                        filter.createdBeforeFileTime = filter.modifiedBeforeFileTime;
                        filter.modifiedAfterFileTime = filter.modifiedBeforeFileTime = 0u;
                    }
                } else {
                    if (filter.createdWithinDays > 0 && filter.modifiedWithinDays == 0) {
                        filter.modifiedWithinDays = filter.createdWithinDays;
                        filter.createdWithinDays = 0;
                    }
                    if ((filter.createdAfterFileTime || filter.createdBeforeFileTime) &&
                        !filter.modifiedAfterFileTime && !filter.modifiedBeforeFileTime) {
                        filter.modifiedAfterFileTime = filter.createdAfterFileTime;
                        filter.modifiedBeforeFileTime = filter.createdBeforeFileTime;
                        filter.createdAfterFileTime = filter.createdBeforeFileTime = 0u;
                    }
                }
            }
            return true;
        }
        const bool wasActive = ThumbnailFilterCommandActiveInState(command, filter);
        bool changed = true;
        auto toggleTypeBit = [&](std::uint32_t bit) {
            filter.extension.clear();
            if ((filter.typeMask & bit) != 0u) filter.typeMask &= ~bit;
            else filter.typeMask |= bit;
            if (clearCustomOwned) thumbnailCustomOwnedMask_ &= ~kCustomFilterOwnedType;
        };
        auto clearAllTimes = [&]() {
            filter.createdWithinDays = 0;
            filter.modifiedWithinDays = 0;
            filter.createdAfterFileTime = filter.createdBeforeFileTime = 0u;
            filter.modifiedAfterFileTime = filter.modifiedBeforeFileTime = 0u;
        };
        auto setCreatedDays = [&](int days) {
            clearAllTimes();
            filter.createdWithinDays = wasActive ? 0 : days;
            useCreatedFlag = true;
            if (clearCustomOwned) thumbnailCustomOwnedMask_ &= ~(kCustomFilterOwnedCreated | kCustomFilterOwnedModified);
        };
        auto setModifiedDays = [&](int days) {
            clearAllTimes();
            filter.modifiedWithinDays = wasActive ? 0 : days;
            useCreatedFlag = false;
            if (clearCustomOwned) thumbnailCustomOwnedMask_ &= ~(kCustomFilterOwnedCreated | kCustomFilterOwnedModified);
        };
        constexpr std::uint64_t kMB = 1024ull * 1024ull;
        switch (command) {
            case ThumbnailFilterReset: {
                const std::wstring q = filter.filenameQuery;
                const bool sim = filter.similarityEnabled;
                filter = fasticc::ThumbnailFilterState{};
                filter.filenameQuery = q;
                filter.similarityEnabled = sim;
                if (clearCustomOwned) {
                    thumbnailCustomOwnedMask_ = 0u;
                    thumbnailCustomFilterExpression_.clear();
                    if (thumbnailCustomFilterEdit_ && IsWindow(thumbnailCustomFilterEdit_)) SetWindowTextW(thumbnailCustomFilterEdit_, L"");
                }
                break;
            }
            case ThumbnailFilterTypeAll: filter.typeMask = 0u; filter.extension.clear(); filter.exactExtensions.clear(); if (clearCustomOwned) thumbnailCustomOwnedMask_ &= ~kCustomFilterOwnedType; break;
            case ThumbnailFilterTypeJpg: toggleTypeBit(fasticc::kThumbnailTypeMaskJpg); break;
            case ThumbnailFilterTypePng: toggleTypeBit(fasticc::kThumbnailTypeMaskPng); break;
            case ThumbnailFilterTypeWebp: toggleTypeBit(fasticc::kThumbnailTypeMaskWebp); break;
            case ThumbnailFilterTypeGif: toggleTypeBit(fasticc::kThumbnailTypeMaskGif); break;
            case ThumbnailFilterTypeTiff: toggleTypeBit(fasticc::kThumbnailTypeMaskTiff); break;
            case ThumbnailFilterTypePsd: toggleTypeBit(fasticc::kThumbnailTypeMaskPsd); break;
            case ThumbnailFilterTypeRaw: toggleTypeBit(fasticc::kThumbnailTypeMaskRaw); break;
            case ThumbnailFilterTypeHdr: toggleTypeBit(fasticc::kThumbnailTypeMaskHdr); break;
            case ThumbnailFilterTypeVec: toggleTypeBit(fasticc::kThumbnailTypeMaskVec); break;
            case ThumbnailFilterType3d: toggleTypeBit(fasticc::kThumbnailTypeMask3d); break;
            case ThumbnailFilterTypePdf: toggleTypeBit(fasticc::kThumbnailTypeMaskPdf); break;
            case ThumbnailFilterCreatedAny: filter.createdWithinDays = 0; filter.createdAfterFileTime = filter.createdBeforeFileTime = 0u; if (clearCustomOwned) thumbnailCustomOwnedMask_ &= ~kCustomFilterOwnedCreated; break;
            case ThumbnailFilterCreated1: setCreatedDays(1); break;
            case ThumbnailFilterCreated7: setCreatedDays(7); break;
            case ThumbnailFilterCreated30: setCreatedDays(30); break;
            case ThumbnailFilterCreated365: setCreatedDays(365); break;
            case ThumbnailFilterModifiedAny: filter.modifiedWithinDays = 0; filter.modifiedAfterFileTime = filter.modifiedBeforeFileTime = 0u; if (clearCustomOwned) thumbnailCustomOwnedMask_ &= ~kCustomFilterOwnedModified; break;
            case ThumbnailFilterModified1: setModifiedDays(1); break;
            case ThumbnailFilterModified7: setModifiedDays(7); break;
            case ThumbnailFilterModified30: setModifiedDays(30); break;
            case ThumbnailFilterModified365: setModifiedDays(365); break;
            case ThumbnailFilterSizeAny: filter.minimumBytes = filter.maximumBytes = 0u; if (clearCustomOwned) thumbnailCustomOwnedMask_ &= ~kCustomFilterOwnedBytes; break;
            case ThumbnailFilterSizeSmall:
                if (wasActive) { filter.minimumBytes = filter.maximumBytes = 0u; }
                else { filter.minimumBytes = 0u; filter.maximumBytes = kMB - 1ull; }
                if (clearCustomOwned) thumbnailCustomOwnedMask_ &= ~kCustomFilterOwnedBytes;
                break;
            case ThumbnailFilterSizeLt1:
                if (wasActive) { filter.minimumBytes = filter.maximumBytes = 0u; }
                else { filter.minimumBytes = 0u; filter.maximumBytes = kMB; }
                if (clearCustomOwned) thumbnailCustomOwnedMask_ &= ~kCustomFilterOwnedBytes;
                break;
            case ThumbnailFilterSizeMedium:
            case ThumbnailFilterSize1to10:
                if (wasActive) { filter.minimumBytes = filter.maximumBytes = 0u; }
                else { filter.minimumBytes = kMB; filter.maximumBytes = 10ull * kMB; }
                if (clearCustomOwned) thumbnailCustomOwnedMask_ &= ~kCustomFilterOwnedBytes;
                break;
            case ThumbnailFilterSizeLarge:
                if (wasActive) { filter.minimumBytes = filter.maximumBytes = 0u; }
                else { filter.minimumBytes = 10ull * kMB + 1ull; filter.maximumBytes = 0u; }
                if (clearCustomOwned) thumbnailCustomOwnedMask_ &= ~kCustomFilterOwnedBytes;
                break;
            case ThumbnailFilterSize10to50:
                if (wasActive) { filter.minimumBytes = filter.maximumBytes = 0u; }
                else { filter.minimumBytes = 10ull * kMB; filter.maximumBytes = 50ull * kMB; }
                if (clearCustomOwned) thumbnailCustomOwnedMask_ &= ~kCustomFilterOwnedBytes;
                break;
            case ThumbnailFilterSizeGt50:
                if (wasActive) { filter.minimumBytes = filter.maximumBytes = 0u; }
                else { filter.minimumBytes = 50ull * kMB; filter.maximumBytes = 0u; }
                if (clearCustomOwned) thumbnailCustomOwnedMask_ &= ~kCustomFilterOwnedBytes;
                break;
            case ThumbnailFilterWidthAny: filter.minimumWidth = filter.maximumWidth = 0u; if (clearCustomOwned) thumbnailCustomOwnedMask_ &= ~kCustomFilterOwnedWidth; break;
            case ThumbnailFilterWidth1920: filter.minimumWidth = wasActive ? 0u : 1920u; filter.maximumWidth = 0u; if (clearCustomOwned) thumbnailCustomOwnedMask_ &= ~kCustomFilterOwnedWidth; break;
            case ThumbnailFilterWidth3840: filter.minimumWidth = wasActive ? 0u : 3840u; filter.maximumWidth = 0u; if (clearCustomOwned) thumbnailCustomOwnedMask_ &= ~kCustomFilterOwnedWidth; break;
            case ThumbnailFilterHeightAny: filter.minimumHeight = filter.maximumHeight = 0u; if (clearCustomOwned) thumbnailCustomOwnedMask_ &= ~kCustomFilterOwnedHeight; break;
            case ThumbnailFilterHeight1080: filter.minimumHeight = wasActive ? 0u : 1080u; filter.maximumHeight = 0u; if (clearCustomOwned) thumbnailCustomOwnedMask_ &= ~kCustomFilterOwnedHeight; break;
            case ThumbnailFilterHeight2160: filter.minimumHeight = wasActive ? 0u : 2160u; filter.maximumHeight = 0u; if (clearCustomOwned) thumbnailCustomOwnedMask_ &= ~kCustomFilterOwnedHeight; break;
            case ThumbnailFilterPixelsAny: filter.minimumPixels = filter.maximumPixels = 0u; if (clearCustomOwned) thumbnailCustomOwnedMask_ &= ~kCustomFilterOwnedPixels; break;
            case ThumbnailFilterPixelsSmall:
                if (wasActive) { filter.minimumPixels = filter.maximumPixels = 0u; }
                else { filter.minimumPixels = 0u; filter.maximumPixels = 1999999u; }
                if (clearCustomOwned) thumbnailCustomOwnedMask_ &= ~kCustomFilterOwnedPixels;
                break;
            case ThumbnailFilterPixelsMedium:
                if (wasActive) { filter.minimumPixels = filter.maximumPixels = 0u; }
                else { filter.minimumPixels = 2000000u; filter.maximumPixels = 12000000u; }
                if (clearCustomOwned) thumbnailCustomOwnedMask_ &= ~kCustomFilterOwnedPixels;
                break;
            case ThumbnailFilterPixelsLarge:
                if (wasActive) { filter.minimumPixels = filter.maximumPixels = 0u; }
                else { filter.minimumPixels = 12000001u; filter.maximumPixels = 0u; }
                if (clearCustomOwned) thumbnailCustomOwnedMask_ &= ~kCustomFilterOwnedPixels;
                break;
            case ThumbnailFilterResAny:
                filter.minimumLongEdge = filter.maximumLongEdge = 0u;
                filter.minimumWidth = filter.maximumWidth = 0u;
                filter.minimumHeight = filter.maximumHeight = 0u;
                filter.minimumPixels = filter.maximumPixels = 0u;
                break;
            case ThumbnailFilterResLt05k:
                filter.minimumLongEdge = 0u;
                filter.maximumLongEdge = wasActive ? 0u : 511u;
                break;
            case ThumbnailFilterResLt1k:
                filter.minimumLongEdge = 0u;
                filter.maximumLongEdge = wasActive ? 0u : 1023u;
                break;
            case ThumbnailFilterResLt2k:
                filter.minimumLongEdge = 0u;
                filter.maximumLongEdge = wasActive ? 0u : 2047u;
                break;
            case ThumbnailFilterResLt4k:
                filter.minimumLongEdge = 0u;
                filter.maximumLongEdge = wasActive ? 0u : 3839u;
                break;
            case ThumbnailFilterResGe4k:
                filter.maximumLongEdge = 0u;
                filter.minimumLongEdge = wasActive ? 0u : 3840u;
                break;
            case ThumbnailFilterOrientAny: filter.orientation = fasticc::ThumbnailOrientationFilter::Any; if (clearCustomOwned) thumbnailCustomOwnedMask_ &= ~kCustomFilterOwnedOrientation; break;
            case ThumbnailFilterOrientLandscape: filter.orientation = wasActive ? fasticc::ThumbnailOrientationFilter::Any : fasticc::ThumbnailOrientationFilter::Landscape; if (clearCustomOwned) thumbnailCustomOwnedMask_ &= ~kCustomFilterOwnedOrientation; break;
            case ThumbnailFilterOrientPortrait: filter.orientation = wasActive ? fasticc::ThumbnailOrientationFilter::Any : fasticc::ThumbnailOrientationFilter::Portrait; if (clearCustomOwned) thumbnailCustomOwnedMask_ &= ~kCustomFilterOwnedOrientation; break;
            case ThumbnailFilterOrientSquare: filter.orientation = wasActive ? fasticc::ThumbnailOrientationFilter::Any : fasticc::ThumbnailOrientationFilter::Square; if (clearCustomOwned) thumbnailCustomOwnedMask_ &= ~kCustomFilterOwnedOrientation; break;
            case ThumbnailFilterRatioAny: filter.aspectClass = 0; if (clearCustomOwned) thumbnailCustomOwnedMask_ &= ~kCustomFilterOwnedAspect; break;
            case ThumbnailFilterRatio11: filter.aspectClass = wasActive ? 0 : 1; if (clearCustomOwned) thumbnailCustomOwnedMask_ &= ~kCustomFilterOwnedAspect; break;
            case ThumbnailFilterRatio43: filter.aspectClass = wasActive ? 0 : 2; if (clearCustomOwned) thumbnailCustomOwnedMask_ &= ~kCustomFilterOwnedAspect; break;
            case ThumbnailFilterRatio32: filter.aspectClass = wasActive ? 0 : 3; if (clearCustomOwned) thumbnailCustomOwnedMask_ &= ~kCustomFilterOwnedAspect; break;
            case ThumbnailFilterRatio169: filter.aspectClass = wasActive ? 0 : 4; if (clearCustomOwned) thumbnailCustomOwnedMask_ &= ~kCustomFilterOwnedAspect; break;
            default: changed = false; break;
        }
        return changed;
    }

    bool ApplyThumbnailFilterCommand(UINT command) {
        auto& filter = folderBrowse_.ThumbnailFilter();
        const bool prevCreated = thumbnailFilterTimeUseCreated_;
        if (!ApplyThumbnailFilterCommandToState(command, filter, thumbnailFilterTimeUseCreated_, true)) {
            return false;
        }
        if (command == ThumbnailFilterTimeModeModified || command == ThumbnailFilterTimeModeCreated) {
            if (prevCreated != thumbnailFilterTimeUseCreated_) ApplyThumbnailFilterMutation();
            else InvalidateImageViewport();
            return true;
        }
        ApplyThumbnailFilterMutation();
        return true;
    }

    struct ThumbnailSidebarTreeRow {
        std::wstring path;
        std::size_t depth = 0u;
        bool current = false;
        bool expanded = false;
        bool canExpand = true;
    };

    struct ThumbnailSidebarHit {
        std::wstring path;
        bool chevron = false;
        bool favorite = false;
    };

    std::wstring ThumbnailSidebarPathKey(const std::wstring& path) const {
        if (path.empty()) return {};
        try { return ToLower(std::filesystem::path(path).lexically_normal().wstring()); }
        catch (...) { return ToLower(path); }
    }

    void LoadThumbnailFavoriteFoldersFromSettings() {
        thumbnailFavoriteFolders_.clear();
        // Explorer-like default: keep Desktop at the head of Favorites even on a
        // fresh profile. Other manually pinned favorites follow.
        PWSTR desktopPath = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop, KF_FLAG_DEFAULT, nullptr, &desktopPath)) && desktopPath) {
            std::wstring desktop(desktopPath);
            CoTaskMemFree(desktopPath);
            try { desktop = std::filesystem::path(desktop).lexically_normal().wstring(); } catch (...) {}
            if (!desktop.empty()) thumbnailFavoriteFolders_.push_back(std::move(desktop));
        } else if (desktopPath) {
            CoTaskMemFree(desktopPath);
        }
        std::size_t start = 0u;
        while (start <= settings_.thumbnailFavoriteFolders.size()) {
            const std::size_t end = settings_.thumbnailFavoriteFolders.find(L'|', start);
            std::wstring value = settings_.thumbnailFavoriteFolders.substr(
                start, end == std::wstring::npos ? std::wstring::npos : end - start);
            if (!value.empty()) {
                try { value = std::filesystem::path(value).lexically_normal().wstring(); } catch (...) {}
                if (std::none_of(thumbnailFavoriteFolders_.begin(), thumbnailFavoriteFolders_.end(),
                        [&](const std::wstring& existing) { return SamePath(existing, value); })) {
                    thumbnailFavoriteFolders_.push_back(std::move(value));
                    if (thumbnailFavoriteFolders_.size() >= 24u) break;
                }
            }
            if (end == std::wstring::npos) break;
            start = end + 1u;
        }
    }

    void PersistThumbnailFavoriteFolders() {
        std::wstring serialized;
        for (const auto& path : thumbnailFavoriteFolders_) {
            if (!serialized.empty()) serialized += L"|";
            serialized += path;
        }
        settings_.thumbnailFavoriteFolders = std::move(serialized);
        QueueSettingsSave();
    }

    bool ThumbnailFolderIsFavorite(const std::wstring& path) const {
        return std::any_of(thumbnailFavoriteFolders_.begin(), thumbnailFavoriteFolders_.end(),
            [&](const std::wstring& existing) { return SamePath(existing, path); });
    }

    void SetThumbnailFolderFavorite(const std::wstring& path, bool favorite) {
        if (path.empty()) return;
        const auto found = std::find_if(thumbnailFavoriteFolders_.begin(), thumbnailFavoriteFolders_.end(),
            [&](const std::wstring& existing) { return SamePath(existing, path); });
        if (favorite) {
            if (found == thumbnailFavoriteFolders_.end()) {
                std::wstring normalized = path;
                try { normalized = std::filesystem::path(path).lexically_normal().wstring(); } catch (...) {}
                thumbnailFavoriteFolders_.push_back(std::move(normalized));
            }
        } else if (found != thumbnailFavoriteFolders_.end()) {
            thumbnailFavoriteFolders_.erase(found);
        }
        PersistThumbnailFavoriteFolders();
        InvalidateImageViewport();
    }

    bool ThumbnailSidebarFolderVisible(const std::wstring& path) const {
        if (path.empty()) return false;
        const DWORD attributes = GetFileAttributesW(path.c_str());
        const std::filesystem::path normalized = std::filesystem::path(path).lexically_normal();
        const bool driveRoot = normalized.has_root_name() && normalized == normalized.root_path();
        return attributes != INVALID_FILE_ATTRIBUTES &&
            (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0u &&
            (driveRoot || (attributes & FILE_ATTRIBUTE_HIDDEN) == 0u);
    }

    std::vector<std::wstring> ThumbnailSidebarFavoriteRows(std::size_t maximumRows) const {
        std::vector<std::wstring> rows;
        if (maximumRows == 0u) return rows;
        for (const auto& path : thumbnailFavoriteFolders_) {
            if (rows.size() >= maximumRows) return rows;
            if (!ThumbnailSidebarFolderVisible(path)) continue;
            rows.push_back(path);
        }
        return rows;
    }

    std::vector<std::wstring> ThumbnailSidebarRecentRows(std::size_t maximumRows) const {
        std::vector<std::wstring> rows;
        if (maximumRows == 0u) return rows;
        for (const auto& path : folderBrowse_.ThumbnailRecentFolders()) {
            if (rows.size() >= maximumRows) return rows;
            if (!ThumbnailSidebarFolderVisible(path) || ThumbnailFolderIsFavorite(path)) continue;
            if (std::any_of(rows.begin(), rows.end(), [&](const std::wstring& existing) {
                    return SamePath(existing, path);
                })) continue;
            rows.push_back(path);
        }
        return rows;
    }

    std::wstring ThumbnailCommittedDirectory() const {
        if (!normalThumbnailBrowseCommittedDirectory_.empty()) return normalThumbnailBrowseCommittedDirectory_;
        return folderBrowse_.ThumbnailDirectory();
    }

    std::vector<std::wstring> ThumbnailBreadcrumbFolders() const {
        std::vector<std::wstring> result;
        std::filesystem::path current(ThumbnailCommittedDirectory());
        while (!current.empty()) {
            result.push_back(current.wstring());
            const auto parent = current.parent_path();
            if (parent.empty() || parent == current) break;
            current = parent;
        }
        std::reverse(result.begin(), result.end());
        result.erase(std::unique(result.begin(), result.end(), [&](const std::wstring& a, const std::wstring& b) {
            return SamePath(a, b);
        }), result.end());
        return result;
    }

    std::vector<std::wstring> ThumbnailLogicalDriveRoots() const {
        std::vector<std::wstring> drives;
        const DWORD required = GetLogicalDriveStringsW(0u, nullptr);
        if (required != 0u) {
            std::vector<wchar_t> buffer(static_cast<std::size_t>(required) + 2u, L'\0');
            const DWORD written = GetLogicalDriveStringsW(
                static_cast<DWORD>(buffer.size()), buffer.data());
            if (written != 0u && written < buffer.size()) {
                for (const wchar_t* cursor = buffer.data(); *cursor != L'\0';
                     cursor += std::wcslen(cursor) + 1u) {
                    drives.emplace_back(std::filesystem::path(cursor).lexically_normal().wstring());
                }
            }
        }
        const auto breadcrumbs = ThumbnailBreadcrumbFolders();
        if (!breadcrumbs.empty() && std::none_of(drives.begin(), drives.end(), [&](const std::wstring& path) {
                return SamePath(path, breadcrumbs.front());
            })) {
            drives.push_back(breadcrumbs.front());
        }
        std::stable_sort(drives.begin(), drives.end(), [](const std::wstring& left, const std::wstring& right) {
            return _wcsicmp(left.c_str(), right.c_str()) < 0;
        });
        return drives;
    }

    const std::vector<std::wstring>* ThumbnailSidebarKnownChildren(const std::wstring& path) const {
        if (SamePath(path, ThumbnailCommittedDirectory())) return &normalThumbnailBrowseFolders_;
        for (const auto& level : normalThumbnailBrowseTreeLevels_) {
            if (SamePath(level.parentPath, path)) return &level.folders;
        }
        const auto found = thumbnailSidebarChildrenCache_.find(ThumbnailSidebarPathKey(path));
        return found == thumbnailSidebarChildrenCache_.end() ? nullptr : &found->second;
    }

    bool ThumbnailSidebarPathOnCurrentBranch(const std::wstring& path) const {
        const auto breadcrumbs = ThumbnailBreadcrumbFolders();
        return std::any_of(breadcrumbs.begin(), breadcrumbs.end(),
            [&](const std::wstring& entry) { return SamePath(entry, path); });
    }

    bool ThumbnailSidebarPathExpanded(const std::wstring& path) const {
        const std::wstring key = ThumbnailSidebarPathKey(path);
        if (key.empty()) return false;
        if (thumbnailSidebarCollapsedFolders_.find(key) != thumbnailSidebarCollapsedFolders_.end()) return false;
        if (thumbnailSidebarExpandedFolders_.find(key) != thumbnailSidebarExpandedFolders_.end()) return true;
        return ThumbnailSidebarPathOnCurrentBranch(path) && !SamePath(path, ThumbnailCommittedDirectory());
    }

    void RevealThumbnailSidebarBranch(const std::wstring& directory) {
        if (directory.empty()) return;
        // Auto-reveal expands ancestors only. The current folder itself remains a
        // selected row until the user opens its chevron, matching Explorer. An
        // explicit user collapse is authoritative and is never erased by async
        // path synchronization.
        std::filesystem::path cursor = std::filesystem::path(directory).parent_path();
        while (!cursor.empty()) {
            const std::wstring key = ThumbnailSidebarPathKey(cursor.wstring());
            if (!key.empty() && thumbnailSidebarCollapsedFolders_.find(key) == thumbnailSidebarCollapsedFolders_.end()) {
                thumbnailSidebarExpandedFolders_.insert(key);
            }
            const std::filesystem::path parent = cursor.parent_path();
            if (parent.empty() || parent == cursor) break;
            cursor = parent.lexically_normal();
        }
    }

    void QueueThumbnailSidebarProbe(const std::wstring& path) {
        if (path.empty() || shuttingDown_.load(std::memory_order_acquire)) return;
        const std::wstring key = ThumbnailSidebarPathKey(path);
        if (key.empty() || thumbnailSidebarChildrenCache_.find(key) != thumbnailSidebarChildrenCache_.end()) return;
        const std::uint64_t generation = thumbnailSidebarProbeGeneration_.fetch_add(1u, std::memory_order_acq_rel) + 1u;
        thumbnailSidebarProbePending_[key] = generation;
        const HWND owner = hwnd_;
        (void)fasticc::GlobalThreadPool().Submit([owner, generation, path]() {
            auto result = std::make_unique<ThumbnailSidebarProbeAsyncResult>();
            result->generation = generation;
            result->path = path;
            try {
                std::error_code directoryError;
                for (std::filesystem::directory_iterator iterator(std::filesystem::path(path), directoryError), end;
                     !directoryError && iterator != end; iterator.increment(directoryError)) {
                    std::error_code typeError;
                    if (!iterator->is_directory(typeError) || typeError) continue;
                    const std::wstring child = iterator->path().lexically_normal().wstring();
                    const DWORD attributes = GetFileAttributesW(child.c_str());
                    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_HIDDEN) != 0u) continue;
                    const auto name = iterator->path().filename().wstring();
                    if (name.empty() || name == L"." || name == L"..") continue;
                    result->children.push_back(child);
                    if (result->children.size() >= 512u) break;
                }
                std::stable_sort(result->children.begin(), result->children.end(), [](const std::wstring& left, const std::wstring& right) {
                    const std::wstring leftName = std::filesystem::path(left).filename().wstring();
                    const std::wstring rightName = std::filesystem::path(right).filename().wstring();
                    const int logical = StrCmpLogicalW(leftName.c_str(), rightName.c_str());
                    return logical != 0 ? logical < 0 : _wcsicmp(left.c_str(), right.c_str()) < 0;
                });
            } catch (...) {}
            // Never capture ViewerApp in a global-pool task. Window lifetime and
            // the main-thread generation table are the only commit authority.
            if (!owner || !IsWindow(owner)) return;
            if (PostMessageW(owner, kMessageThumbnailSidebarProbeReady, 0, reinterpret_cast<LPARAM>(result.get()))) {
                result.release();
            }
        }, fasticc::TaskPriority::Background);
    }

    void HandleThumbnailSidebarProbeReady(ThumbnailSidebarProbeAsyncResult* rawResult) {
        std::unique_ptr<ThumbnailSidebarProbeAsyncResult> result(rawResult);
        if (!result) return;
        const std::wstring key = ThumbnailSidebarPathKey(result->path);
        const auto pending = thumbnailSidebarProbePending_.find(key);
        if (pending == thumbnailSidebarProbePending_.end() || pending->second != result->generation) return;
        thumbnailSidebarProbePending_.erase(pending);
        thumbnailSidebarChildrenCache_[key] = std::move(result->children);
        if (ViewportThumbnailBrowserActive()) {
            const std::size_t visibleRows = CurrentThumbnailSidebarTreeRowCapacity();
            EnsureThumbnailSidebarCurrentVisible(visibleRows ? visibleRows : 1u);
            InvalidateImageViewport();
        }
    }

    void CancelThumbnailDimensionProbes() noexcept {
        thumbnailDimensionProbeGeneration_.fetch_add(1u, std::memory_order_acq_rel);
        thumbnailDimensionProbeQueued_.clear();
        thumbnailDimensionProbeInFlight_ = false;
    }

    bool ThumbnailSortOrFilterNeedsDimensions() const noexcept {
        const auto& f = folderBrowse_.ThumbnailFilter();
        if (f.minimumWidth || f.maximumWidth || f.minimumHeight || f.maximumHeight ||
            f.minimumLongEdge || f.maximumLongEdge || f.minimumPixels || f.maximumPixels ||
            f.orientation != fasticc::ThumbnailOrientationFilter::Any || f.aspectClass != 0) {
            return true;
        }
        switch (folderBrowse_.ThumbnailSort()) {
            case fasticc::ThumbnailSortMode::PixelCountDescending:
            case fasticc::ThumbnailSortMode::PixelCountAscending:
            case fasticc::ThumbnailSortMode::WidthDescending:
            case fasticc::ThumbnailSortMode::WidthAscending:
            case fasticc::ThumbnailSortMode::HeightDescending:
            case fasticc::ThumbnailSortMode::HeightAscending:
            case fasticc::ThumbnailSortMode::AspectRatioDescending:
            case fasticc::ThumbnailSortMode::AspectRatioAscending:
                return true;
            default:
                return false;
        }
    }

    void QueueMissingThumbnailDimensionsProbe() {
        if (shuttingDown_.load(std::memory_order_acquire) || thumbnailDimensionProbeInFlight_) return;
        const bool browserActive = ViewportThumbnailBrowserActive();
        const bool needsDimensions = ThumbnailSortOrFilterNeedsDimensions();
        if (!browserActive && !needsDimensions) return;

        const auto& sourceFiles = NormalThumbnailBrowserSourceFiles();
        if (sourceFiles.empty()) return;
        const std::uint64_t prefetchEpoch = imageCache_.CurrentPrefetchEpoch();
        // The de-duplication set must have the same lifetime as the missing markers.
        // This is the existing UI probe admission state, not a second cache owner.
        if (thumbnailDimensionProbeEpoch_ != prefetchEpoch) {
            thumbnailDimensionProbeQueued_.clear();
            thumbnailDimensionProbeEpoch_ = prefetchEpoch;
        }

        struct ProbeRequest {
            std::wstring path;
            bool probeDimensions = false;
        };
        std::vector<ProbeRequest> batch;
        std::vector<LogicalPathKey> queuedKeys;
        batch.reserve(64u);
        queuedKeys.reserve(64u);
        for (const auto& path : sourceFiles) {
            if (batch.size() >= 64u) break;
            if (BrowseContentKindForPath(path) != BrowseContentKind::Image2D) continue;
            const auto meta = folderBrowse_.FindThumbnailMetadata(path);
            const bool probeDimensions = !meta || (!meta->dimensionsKnown && !meta->dimensionsProbed);
            // The browser probes source availability even when dimensions are
            // already cached. Otherwise a deleted file with a cached thumbnail
            // could keep looking valid forever and never reach the decode worker.
            if (!probeDimensions && !browserActive) continue;
            const LogicalPathKey key = LogicalCacheKey(path);
            if (key.empty() || thumbnailDimensionProbeQueued_.find(key) != thumbnailDimensionProbeQueued_.end()) continue;
            thumbnailDimensionProbeQueued_.insert(key);
            queuedKeys.push_back(key);
            // Keep the last accepted missing/present state until this worker
            // publishes a replacement. Clearing it before queue admission made
            // a rejected task briefly turn a known-missing source into a valid card.
            batch.push_back(ProbeRequest{path, probeDimensions});
        }
        if (batch.empty()) return;

        const std::uint64_t generation = thumbnailDimensionProbeGeneration_.load(std::memory_order_acquire);
        const HWND owner = hwnd_;
        if (!owner || !IsWindow(owner)) {
            for (const auto& key : queuedKeys) thumbnailDimensionProbeQueued_.erase(key);
            return;
        }
        thumbnailDimensionProbeInFlight_ = true;
        try {
            (void)fasticc::GlobalThreadPool().Submit([owner, generation, prefetchEpoch, batch = std::move(batch)]() mutable {
                const HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                const bool comInitialized = SUCCEEDED(comHr);
                IWICImagingFactory* factory = nullptr;
                (void)CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));

                auto result = std::make_unique<ThumbnailDimensionProbeAsyncResult>();
                result->generation = generation;
                result->prefetchEpoch = prefetchEpoch;
                result->entries.reserve(batch.size());
                for (auto& request : batch) {
                    if (!owner || !IsWindow(owner)) break;
                    SetLastError(ERROR_SUCCESS);
                    const DWORD attributes = GetFileAttributesW(request.path.c_str());
                    const DWORD attributesError = attributes == INVALID_FILE_ATTRIBUTES ? GetLastError() : ERROR_SUCCESS;
                    const bool sourceMissing = attributes == INVALID_FILE_ATTRIBUTES &&
                        (attributesError == ERROR_FILE_NOT_FOUND || attributesError == ERROR_PATH_NOT_FOUND);
                    std::uint32_t w = 0u, h = 0u;
                    const bool dimensionsProbed = request.probeDimensions && !sourceMissing;
                    const bool ok = dimensionsProbed && ProbeImageHeaderDimensions(factory, request.path, w, h);
                    result->entries.push_back(ThumbnailDimensionProbeAsyncResult::Entry{
                        std::move(request.path), w, h, ok, dimensionsProbed, sourceMissing});
                }
                SafeRelease(factory);
                if (comInitialized) CoUninitialize();
                if (!owner || !IsWindow(owner)) return;
                if (PostMessageW(owner, kMessageThumbnailDimensionProbeBatchReady, 0, reinterpret_cast<LPARAM>(result.get()))) {
                    result.release();
                }
            }, fasticc::TaskPriority::Background);
        } catch (...) {
            // ThreadPool::Submit throws after shutdown begins. Do not strand the
            // UI-side in-flight latch or make these paths permanently unprobeable.
            thumbnailDimensionProbeInFlight_ = false;
            for (const auto& key : queuedKeys) thumbnailDimensionProbeQueued_.erase(key);
        }
    }

    void HandleThumbnailDimensionProbeBatchReady(ThumbnailDimensionProbeAsyncResult* rawResult) {
        std::unique_ptr<ThumbnailDimensionProbeAsyncResult> result(rawResult);
        if (!result || shuttingDown_.load(std::memory_order_acquire)) return;
        if (result->generation != thumbnailDimensionProbeGeneration_.load(std::memory_order_acquire)) return;
        thumbnailDimensionProbeInFlight_ = false;
        if (result->prefetchEpoch != imageCache_.CurrentPrefetchEpoch()) {
            // This generation may still be current after a cache epoch change.
            // Never publish stale availability/dimensions or strand the new epoch.
            QueueMissingThumbnailDimensionsProbe();
            return;
        }
        bool changed = false;
        for (const auto& entry : result->entries) {
            const LogicalPathKey key = LogicalCacheKey(entry.path);
            const std::uint64_t epoch = result->prefetchEpoch;
            const bool wasMissing = imageCache_.IsPrefetchMissingForEpoch(key, epoch);
            imageCache_.SetPrefetchMissingForEpoch(key, epoch, entry.sourceMissing);
            changed = changed || wasMissing != entry.sourceMissing;
            const auto existing = folderBrowse_.FindThumbnailMetadata(entry.path);
            fasticc::ThumbnailFileMetadata meta = existing.value_or(fasticc::ThumbnailFileMetadata{});
            const bool wasKnown = meta.dimensionsKnown;
            const bool wasProbed = meta.dimensionsProbed;
            if (entry.dimensionsProbed) meta.dimensionsProbed = true;
            if (entry.dimensionsProbed && entry.valid && entry.width > 0u && entry.height > 0u) {
                if (!meta.dimensionsKnown || meta.width != entry.width || meta.height != entry.height) {
                    meta.width = entry.width;
                    meta.height = entry.height;
                    meta.dimensionsKnown = true;
                    changed = true;
                }
            } else if (entry.dimensionsProbed && !wasProbed && !wasKnown) {
                changed = true;
            }
            folderBrowse_.UpsertThumbnailMetadata(entry.path, meta);
        }
        if (changed) {
            InvalidateNormalThumbnailBrowserCandidateCache();
            if (ViewportThumbnailBrowserActive()) InvalidateImageViewport();
        }
        QueueMissingThumbnailDimensionsProbe();
    }

    void ToggleThumbnailSidebarTreeExpansion(const std::wstring& path) {
        const std::wstring key = ThumbnailSidebarPathKey(path);
        if (key.empty()) return;
        if (ThumbnailSidebarPathExpanded(path)) {
            thumbnailSidebarExpandedFolders_.erase(key);
            thumbnailSidebarCollapsedFolders_.insert(key);
        } else {
            thumbnailSidebarCollapsedFolders_.erase(key);
            thumbnailSidebarExpandedFolders_.insert(key);
            if (!ThumbnailSidebarKnownChildren(path)) QueueThumbnailSidebarProbe(path);
        }
        {
            const std::size_t visibleRows = CurrentThumbnailSidebarTreeRowCapacity();
            ClampThumbnailSidebarTreeScroll(visibleRows ? visibleRows : 1u);
        }
        InvalidateImageViewport();
    }

    std::vector<ThumbnailSidebarTreeRow> BuildThumbnailSidebarTreeRows() const {
        std::vector<ThumbnailSidebarTreeRow> rows;
        const std::wstring currentDirectory = ThumbnailCommittedDirectory();
        const auto driveRoots = ThumbnailLogicalDriveRoots();
        if (driveRoots.empty()) return rows;

        // Build the complete currently-known expanded tree first. Viewport height
        // is only a presentation concern and must never truncate sibling roots or
        // expanded descendants out of the logical model. Individual async probes
        // remain bounded by their own existing child-discovery policy.
        std::function<void(const std::wstring&, std::size_t)> appendPath;
        appendPath = [&](const std::wstring& path, std::size_t depth) {
            if (!ThumbnailSidebarFolderVisible(path)) return;
            const auto* children = ThumbnailSidebarKnownChildren(path);
            const bool expanded = ThumbnailSidebarPathExpanded(path);
            rows.push_back(ThumbnailSidebarTreeRow{
                path, depth, SamePath(path, currentDirectory), expanded,
                children == nullptr || !children->empty()});
            if (!expanded || !children) return;
            for (const auto& child : *children) appendPath(child, depth + 1u);
        };
        for (const auto& drive : driveRoots) appendPath(drive, 0u);
        return rows;
    }

    std::vector<ThumbnailSidebarTreeRow> VisibleThumbnailSidebarTreeRows(std::size_t maximumVisibleRows) const {
        const auto allRows = BuildThumbnailSidebarTreeRows();
        if (maximumVisibleRows == 0u || allRows.empty()) return {};
        const int maxOffset = std::max(0, static_cast<int>(allRows.size()) - static_cast<int>(maximumVisibleRows));
        const int offset = std::clamp(thumbnailSidebarTreeScrollRow_, 0, maxOffset);
        const std::size_t first = static_cast<std::size_t>(offset);
        const std::size_t last = std::min(allRows.size(), first + maximumVisibleRows);
        return std::vector<ThumbnailSidebarTreeRow>(allRows.begin() + static_cast<std::ptrdiff_t>(first),
            allRows.begin() + static_cast<std::ptrdiff_t>(last));
    }

    void ClampThumbnailSidebarTreeScroll(std::size_t maximumVisibleRows) {
        const auto allRows = BuildThumbnailSidebarTreeRows();
        const int maxOffset = std::max(0, static_cast<int>(allRows.size()) - static_cast<int>(maximumVisibleRows));
        thumbnailSidebarTreeScrollRow_ = std::clamp(thumbnailSidebarTreeScrollRow_, 0, maxOffset);
    }

    static int ConsumeThumbnailWheelNotches(int& remainder, int delta) noexcept {
        remainder += delta;
        const int steps = remainder / WHEEL_DELTA;
        remainder %= WHEEL_DELTA;
        return steps;
    }

    bool ScrollThumbnailSidebarTree(short delta, std::size_t maximumVisibleRows) {
        if (delta == 0 || maximumVisibleRows == 0u) return false;
        const int steps = ConsumeThumbnailWheelNotches(thumbnailSidebarWheelRemainder_, delta);
        if (steps == 0) return true;
        const auto allRows = BuildThumbnailSidebarTreeRows();
        const int maxOffset = std::max(0, static_cast<int>(allRows.size()) - static_cast<int>(maximumVisibleRows));
        const int next = std::clamp(thumbnailSidebarTreeScrollRow_ - steps, 0, maxOffset);
        if (next == thumbnailSidebarTreeScrollRow_) return true;
        thumbnailSidebarTreeScrollRow_ = next;
        InvalidateImageViewport();
        return true;
    }

    void EnsureThumbnailSidebarCurrentVisible(std::size_t maximumVisibleRows = 0u) {
        if (maximumVisibleRows == 0u) maximumVisibleRows = CurrentThumbnailSidebarTreeRowCapacity();
        if (maximumVisibleRows == 0u) return;
        const auto allRows = BuildThumbnailSidebarTreeRows();
        const auto found = std::find_if(allRows.begin(), allRows.end(), [&](const ThumbnailSidebarTreeRow& row) {
            return row.current || SamePath(row.path, ThumbnailCommittedDirectory());
        });
        if (found == allRows.end()) { ClampThumbnailSidebarTreeScroll(maximumVisibleRows); return; }
        const int index = static_cast<int>(std::distance(allRows.begin(), found));
        const int visible = static_cast<int>(maximumVisibleRows);
        if (index < thumbnailSidebarTreeScrollRow_) thumbnailSidebarTreeScrollRow_ = index;
        else if (index >= thumbnailSidebarTreeScrollRow_ + visible) thumbnailSidebarTreeScrollRow_ = index - visible + 1;
        ClampThumbnailSidebarTreeScroll(maximumVisibleRows);
    }

    void SyncThumbnailSidebarToDirectory(const std::wstring& directory, std::size_t maximumVisibleRows = 0u) {
        if (directory.empty()) return;
        RevealThumbnailSidebarBranch(directory);
        std::filesystem::path cursor(directory);
        std::vector<std::wstring> ancestors;
        while (!cursor.empty()) {
            ancestors.push_back(cursor.lexically_normal().wstring());
            const auto parent = cursor.parent_path();
            if (parent.empty() || parent == cursor) break;
            cursor = parent;
        }
        std::reverse(ancestors.begin(), ancestors.end());
        for (const auto& ancestor : ancestors) {
            if (!SamePath(ancestor, directory) && !ThumbnailSidebarKnownChildren(ancestor)) QueueThumbnailSidebarProbe(ancestor);
        }
        if (maximumVisibleRows == 0u) maximumVisibleRows = CurrentThumbnailSidebarTreeRowCapacity();
        EnsureThumbnailSidebarCurrentVisible(maximumVisibleRows);
    }

    float ThumbnailSidebarInfoCardHeightForLayout(
        const NormalThumbnailBrowserChromeLayout& chrome, bool compact, const std::wstring& infoPath) const {
        const float sidebarHeight = std::max(0.0f, chrome.sidebarContent.bottom - chrome.sidebarContent.top);
        if (compact && sidebarHeight < UiF(170.0f)) {
            return 0.0f;
        }
        if (compact && sidebarHeight < UiF(296.0f)) {
            // Lower panes in a small four-way Compare retain a readable two-line
            // source card instead of a tall thumbnail card underneath the toolbar,
            // while keeping vertical room for the folder tree above it.
            return std::clamp(sidebarHeight - UiF(172.0f), UiF(44.0f), UiF(68.0f));
        }
        const float minimum = compact ? UiF(124.0f) : UiF(126.0f);
        const float sidebarWidth = std::max(UiF(140.0f), chrome.sidebar.right - chrome.sidebar.left);
        const float horizontalInset = compact ? UiF(18.0f) : UiF(24.0f);
        const float imageWidth = compact ? UiF(54.0f) : UiF(58.0f);
        const float gap = compact ? UiF(8.0f) : UiF(10.0f);
        const float textWidth = std::max(UiF(48.0f), sidebarWidth - horizontalInset - imageWidth - gap - UiF(10.0f));
        const std::wstring filename = ThumbnailFilename(infoPath);
        const float dpiScale = static_cast<float>(currentDpi_ == 0 ? 96u : currentDpi_) / 96.0f;
        const float fontSize = (compact ? 10.5f : 11.0f) * dpiScale;
        const UINT32 lines = filename.empty() ? 1u :
            std::max<UINT32>(1u, MeasureThumbnailLabelLineCount(filename, textWidth, fontSize));
        const float filenameHeight = static_cast<float>(lines) * (compact ? UiF(15.0f) : UiF(16.0f));
        const float metadataHeight = compact ? UiF(42.0f) : UiF(34.0f);
        const bool selectedInfo = !compact && !folderBrowse_.ThumbnailFilter().similarityEnabled &&
            normalThumbnailSelection_.size() == 1u && !SamePath(infoPath, CurrentSourcePath());
        const float titleAndPadding = compact ? UiF(40.0f) : UiF(selectedInfo ? 59.0f : 43.0f);
        const float thumbnailContentHeight = compact ? UiF(72.0f) : UiF(70.0f);
        const float desired = titleAndPadding + std::max(thumbnailContentHeight, filenameHeight + metadataHeight);

        // Filename wrapping owns the card height. The only cap is the actual
        // sidebar height needed to leave a minimal navigation surface; there is
        // no fixed 124/126-DIP card height or arbitrary five-line truncation.
        const float minimumNavigationReserve = compact ? UiF(172.0f) : UiF(200.0f);
        const float maximum = std::max(minimum, sidebarHeight - minimumNavigationReserve);
        return std::clamp(desired, minimum, maximum);
    }

    std::size_t ThumbnailSidebarFavoriteRowLimitForLayout(
        const NormalThumbnailBrowserChromeLayout& chrome, bool compact, float infoCardHeight) const {
        if (ThumbnailSidebarVisibilityProgress() < 0.70f || chrome.sidebarContent.bottom <= chrome.sidebarContent.top) return 0u;
        const float row = compact ? UiF(23.0f) : UiF(26.0f);
        const float topInset = compact ? UiF(6.0f) : UiF(8.0f);
        const float sectionGap = compact ? UiF(5.0f) : UiF(8.0f);
        const float bottomInset = compact ? UiF(18.0f) : UiF(20.0f);
        constexpr std::size_t minimumTreeRows = 3u;
        const float fixed = topInset + row * 3.0f + sectionGap * 2.0f + infoCardHeight + bottomInset +
            row * static_cast<float>(minimumTreeRows);
        const float available = std::max(0.0f, (chrome.sidebarContent.bottom - chrome.sidebarContent.top) - fixed);
        const std::size_t maximumRowsPerSection = compact ? 3u : 4u;
        return std::min(maximumRowsPerSection,
            static_cast<std::size_t>(available / std::max(1.0f, row * 2.0f)));
    }

    std::size_t ThumbnailSidebarTreeRowCapacityForLayout(
        const NormalThumbnailBrowserChromeLayout& chrome, bool compact,
        std::size_t favoriteRows, std::size_t recentRows, float infoCardHeight) const {
        if (ThumbnailSidebarVisibilityProgress() < 0.70f || chrome.sidebarContent.bottom <= chrome.sidebarContent.top) return 0u;
        const float row = compact ? UiF(23.0f) : UiF(26.0f);
        const float topInset = compact ? UiF(6.0f) : UiF(8.0f);
        const float sectionGap = compact ? UiF(5.0f) : UiF(8.0f);
        const float bottomInset = infoCardHeight > 0.0f ? (compact ? UiF(14.0f) : UiF(20.0f)) : UiF(6.0f);
        const bool showFavoritesSection = !compact || favoriteRows > 0u;
        const bool showRecentSection = !compact || recentRows > 0u;
        const int headingCount = 1 + (showFavoritesSection ? 1 : 0) + (showRecentSection ? 1 : 0);
        const int gapCount = (showFavoritesSection ? 1 : 0) + (showRecentSection ? 1 : 0);
        const float fixed = topInset + row * static_cast<float>(headingCount) +
            static_cast<float>(favoriteRows + recentRows) * row + sectionGap * static_cast<float>(gapCount) +
            infoCardHeight + bottomInset;
        const float available = std::max(0.0f, (chrome.sidebarContent.bottom - chrome.sidebarContent.top) - fixed);
        return static_cast<std::size_t>(available / std::max(1.0f, row));
    }

    std::wstring ThumbnailBrowserSidebarInfoPath(int comparePane) const {
        const bool similarityOn = folderBrowse_.ThumbnailFilter().similarityEnabled;
        if (comparePane < 0) {
            if (similarityOn) return EffectiveThumbnailSimilarityReferencePath();
            if (normalThumbnailSelection_.size() == 1u) return normalThumbnailSelection_.front();
            return CurrentSourcePath();
        }
        if (similarityOn) {
            return EffectiveCompareThumbnailSimilarityReferencePath(comparePane);
        }
        std::wstring infoPath;
        if (comparePane < ComparePaneCount()) {
            const std::size_t storageIndex = CompareStorageIndexForPane(comparePane);
            if (storageIndex < compareSession_.PanePath().size()) {
                infoPath = compareSession_.PanePath()[storageIndex];
            }
        }
        if (infoPath.empty()) {
            infoPath = compareSession_.PanePath()[CompareRoleIndex(CompareRole::Original)];
        }
        return infoPath;
    }

    std::size_t ThumbnailSidebarListRowLimit() const {
        const auto chrome = BuildNormalThumbnailBrowserChromeLayout();
        const float infoCardHeight = ThumbnailSidebarInfoCardHeightForLayout(
            chrome, false, ThumbnailBrowserSidebarInfoPath(-1));
        return ThumbnailSidebarFavoriteRowLimitForLayout(chrome, false, infoCardHeight);
    }

    std::size_t CurrentThumbnailSidebarTreeRowCapacity() const {
        int comparePane = -1;
        bool compact = false;
        NormalThumbnailBrowserChromeLayout chrome{};
        if (normalThumbnailBrowserState_.visible && workspaceMode_ == WorkspaceMode::Normal) {
            chrome = BuildNormalThumbnailBrowserChromeLayout();
        } else if (workspaceMode_ == WorkspaceMode::Compare) {
            int pane = thumbnailChromeActiveComparePane_;
            if (pane < 0 || pane >= ComparePaneCount() || !ComparePaneShowsThumbnailBrowser(pane)) {
                pane = -1;
                for (int candidate = 0; candidate < ComparePaneCount(); ++candidate) {
                    if (ComparePaneShowsThumbnailBrowser(candidate)) { pane = candidate; break; }
                }
            }
            if (pane < 0 || pane >= ComparePaneCount()) return 0u;
            comparePane = pane;
            compact = true;
            chrome = BuildCompareThumbnailBrowserChromeLayout(pane);
        } else {
            return 0u;
        }
        const float infoCardHeight = ThumbnailSidebarInfoCardHeightForLayout(
            chrome, compact, ThumbnailBrowserSidebarInfoPath(comparePane));
        const auto sectionLimit = ThumbnailSidebarFavoriteRowLimitForLayout(chrome, compact, infoCardHeight);
        const auto favorites = ThumbnailSidebarFavoriteRows(sectionLimit);
        const auto recent = ThumbnailSidebarRecentRows(sectionLimit);
        return ThumbnailSidebarTreeRowCapacityForLayout(
            chrome, compact, favorites.size(), recent.size(), infoCardHeight);
    }

    std::optional<ThumbnailSidebarHit> ThumbnailSidebarHitAtPoint(int x, int y) const {
        return ThumbnailSidebarHitAtPointInLayout(
            BuildNormalThumbnailBrowserChromeLayout(), x, y, false, ThumbnailBrowserSidebarInfoPath(-1));
    }

    bool ThumbnailPointerInsideExpandedPopup() const {
        if (!thumbnailChromePointerValid_ || !AnyThumbnailPopupExpanded()) return false;
        NormalThumbnailBrowserChromeLayout chrome{};
        if (normalThumbnailBrowserState_.visible && workspaceMode_ == WorkspaceMode::Normal) {
            chrome = BuildNormalThumbnailBrowserChromeLayout();
        } else if (workspaceMode_ == WorkspaceMode::Compare && thumbnailChromeActiveComparePane_ >= 0 &&
                   thumbnailChromeActiveComparePane_ < ComparePaneCount() &&
                   ComparePaneShowsThumbnailBrowser(thumbnailChromeActiveComparePane_)) {
            chrome = BuildCompareThumbnailBrowserChromeLayout(thumbnailChromeActiveComparePane_);
        } else {
            return false;
        }
        return chrome.popupPanel.right > chrome.popupPanel.left &&
            IsPointInsideRect(chrome.popupPanel, static_cast<float>(thumbnailChromePointer_.x),
                static_cast<float>(thumbnailChromePointer_.y));
    }

    bool ThumbnailPopupHovered(const D2D1_RECT_F& rect) const noexcept {
        return thumbnailChromePointerValid_ && rect.right > rect.left && rect.bottom > rect.top &&
            IsPointInsideRect(rect, static_cast<float>(thumbnailChromePointer_.x), static_cast<float>(thumbnailChromePointer_.y));
    }

    bool ThumbnailChromeHovered(const D2D1_RECT_F& rect) const {
        if (ThumbnailPointerInsideExpandedPopup()) return false;
        return ThumbnailPopupHovered(rect);
    }

    void UpdateThumbnailChromePointer(int x, int y) {
        const bool moved = !thumbnailChromePointerValid_ || thumbnailChromePointer_.x != x || thumbnailChromePointer_.y != y;
        thumbnailChromePointer_ = POINT{x, y};
        thumbnailChromePointerValid_ = true;
        if (!ViewportThumbnailBrowserActive()) {
            thumbnailScrollbarHovered_ = false;
            thumbnailChromePointerInInteractive_ = false;
            return;
        }
        bool overInteractive = false;
        bool scrollbarHovered = false;
        const float fx = static_cast<float>(x), fy = static_cast<float>(y);
        if (workspaceMode_ == WorkspaceMode::Normal && normalThumbnailBrowserState_.visible) {
            const auto chrome = BuildNormalThumbnailBrowserChromeLayout();
            overInteractive = IsPointInsideRect(chrome.topBar, fx, fy) ||
                (ThumbnailSidebarVisibilityProgress() > 0.1f && IsPointInsideRect(chrome.sidebar, fx, fy)) ||
                IsPointInsideRect(chrome.sidebarToggle, fx, fy) ||
                (AnyThumbnailPopupExpanded() &&
                 IsPointInsideRect(chrome.popupPanel, fx, fy));
            const std::size_t totalItems = NormalThumbnailBrowserDisplayItemCount();
            if (!overInteractive && totalItems == 0u && ThumbnailEmptyFilterOrSearchActive() &&
                IsPointInsideRect(ThumbnailEmptyStateClearButtonRect(chrome.grid), fx, fy)) {
                overInteractive = true;
            }
            const auto layout = BuildNormalThumbnailBrowserLayout(chrome.grid, totalItems);
            scrollbarHovered = !ThumbnailPointerInsideExpandedPopup() &&
                ThumbnailGridScrollbarHitTest(chrome.grid, layout, x, y);
            overInteractive = overInteractive || scrollbarHovered;
        } else if (workspaceMode_ == WorkspaceMode::Compare) {
            const int pane = ComparePaneAtPoint(x, y);
            if (pane >= 0 && ComparePaneShowsThumbnailBrowser(pane)) {
                const auto chrome = BuildCompareThumbnailBrowserChromeLayout(pane);
                overInteractive = IsPointInsideRect(chrome.pickerHeader, fx, fy) ||
                    IsPointInsideRect(chrome.topBar, fx, fy) ||
                    (ThumbnailSidebarVisibilityProgress() > 0.1f && IsPointInsideRect(chrome.sidebar, fx, fy)) ||
                    IsPointInsideRect(chrome.sidebarToggle, fx, fy) ||
                    (AnyThumbnailPopupExpanded() &&
                     thumbnailChromeActiveComparePane_ == pane &&
                     IsPointInsideRect(chrome.popupPanel, fx, fy));
                const std::size_t totalItems = ThumbnailBrowserChildFolders().size() + CompareEmptyPickerCandidateIndices(pane).size();
                if (!overInteractive && totalItems == 0u && ThumbnailEmptyFilterOrSearchActive() &&
                    IsPointInsideRect(ThumbnailEmptyStateClearButtonRect(chrome.grid), fx, fy)) {
                    overInteractive = true;
                }
                const auto layout = BuildCompareEmptyPickerLayout(pane, chrome.grid, totalItems);
                scrollbarHovered = !ThumbnailPointerInsideExpandedPopup() &&
                    ThumbnailGridScrollbarHitTest(chrome.grid, layout, x, y);
                overInteractive = overInteractive || scrollbarHovered;
            }
        }
        const bool wasInteractive = thumbnailChromePointerInInteractive_;
        const bool wasScrollbarHovered = thumbnailScrollbarHovered_;
        thumbnailChromePointerInInteractive_ = overInteractive;
        thumbnailScrollbarHovered_ = scrollbarHovered;
        if (scrollbarHovered != wasScrollbarHovered || (moved && (overInteractive || wasInteractive))) {
            InvalidateImageViewport();
        }
    }

    void DrawThumbnailText(const std::wstring& text,const D2D1_RECT_F& rect,ID2D1Brush* brush,
                           DWRITE_TEXT_ALIGNMENT alignment=DWRITE_TEXT_ALIGNMENT_LEADING) {
        if (!renderTarget_ || !timelineTextFormat_ || !brush || text.empty() ||
            rect.right <= rect.left || rect.bottom <= rect.top) return;
        const auto oldAlignment = timelineTextFormat_->GetTextAlignment();
        const auto oldParagraph = timelineTextFormat_->GetParagraphAlignment();
        const auto oldWrapping = timelineTextFormat_->GetWordWrapping();
        DWRITE_TRIMMING oldTrimming{};
        IDWriteInlineObject* oldSign = nullptr;
        const bool restoreTrimming = timelineEllipsisSign_ &&
            SUCCEEDED(timelineTextFormat_->GetTrimming(&oldTrimming, &oldSign));
        timelineTextFormat_->SetTextAlignment(alignment);
        timelineTextFormat_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        timelineTextFormat_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        if (restoreTrimming) {
            const DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0u, 0u};
            timelineTextFormat_->SetTrimming(&trimming, timelineEllipsisSign_);
        }
        renderTarget_->DrawTextW(text.c_str(),static_cast<UINT32>(text.size()),timelineTextFormat_,rect,brush,D2D1_DRAW_TEXT_OPTIONS_CLIP);
        if (restoreTrimming) timelineTextFormat_->SetTrimming(&oldTrimming, oldSign);
        SafeRelease(oldSign);
        timelineTextFormat_->SetTextAlignment(oldAlignment);
        timelineTextFormat_->SetParagraphAlignment(oldParagraph);
        timelineTextFormat_->SetWordWrapping(oldWrapping);
    }

    void DrawThumbnailAddressText(const std::wstring& text, const D2D1_RECT_F& rect, ID2D1Brush* brush) {
        if (!renderTarget_ || !dwriteFactory_ || !timelineTextFormat_ || !brush || text.empty() ||
            rect.right <= rect.left || rect.bottom <= rect.top) return;
        IDWriteTextLayout* layout = nullptr;
        if (SUCCEEDED(dwriteFactory_->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()),
                timelineTextFormat_, rect.right - rect.left, rect.bottom - rect.top, &layout)) && layout) {
            layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            IDWriteInlineObject* ellipsis = nullptr;
            if (SUCCEEDED(dwriteFactory_->CreateEllipsisTrimmingSign(timelineTextFormat_, &ellipsis))) {
                const DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, L'\\', 1u};
                layout->SetTrimming(&trimming, ellipsis);
            }
            renderTarget_->DrawTextLayout(D2D1::Point2F(rect.left, rect.top), layout, brush,
                D2D1_DRAW_TEXT_OPTIONS_CLIP);
            SafeRelease(ellipsis);
        }
        SafeRelease(layout);
    }

    void DrawThumbnailInfoFilename(const std::wstring& text, const D2D1_RECT_F& rect,
                                   ID2D1Brush* brush, bool compact) {
        if (!renderTarget_ || !timelineTextFormat_ || !brush || text.empty() ||
            rect.right <= rect.left || rect.bottom <= rect.top) return;
        const float width = std::max(1.0f, rect.right - rect.left);
        const float height = std::max(1.0f, rect.bottom - rect.top);
        IDWriteTextLayout* layout = nullptr;
        if (dwriteFactory_ && SUCCEEDED(dwriteFactory_->CreateTextLayout(
                text.c_str(), static_cast<UINT32>(text.size()), timelineTextFormat_,
                width, height, &layout)) && layout) {
            layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            layout->SetWordWrapping(DWRITE_WORD_WRAPPING_CHARACTER);
            const float dpiScale = static_cast<float>(currentDpi_ == 0 ? 96u : currentDpi_) / 96.0f;
            const DWRITE_TEXT_RANGE all{0u, static_cast<UINT32>(text.size())};
            layout->SetFontSize(fasticc::UiTypography::auxiliary * dpiScale, all);
            // Both filename bands use the auxiliary font; compact cards retain
            // fewer lines rather than shrinking the text below that role.
            (void)compact;
            if (timelineEllipsisSign_) {
                const DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0u, 0u};
                layout->SetTrimming(&trimming, timelineEllipsisSign_);
            }
            renderTarget_->PushAxisAlignedClip(rect, D2D1_ANTIALIAS_MODE_ALIASED);
            ID2D1SolidColorBrush* searchHighlight = nullptr;
            const std::wstring appliedQuery = ToLower(folderBrowse_.ThumbnailFilter().filenameQuery);
            if (!appliedQuery.empty()) {
                const std::wstring lowerText = ToLower(text);
                std::size_t at = 0u;
                searchHighlight = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kBrandLightBorder, 0.96f));
                while (searchHighlight && (at = lowerText.find(appliedQuery, at)) != std::wstring::npos) {
                    UINT32 metricCount = 0u;
                    const UINT32 start = static_cast<UINT32>(at);
                    const UINT32 length = static_cast<UINT32>(appliedQuery.size());
                    layout->HitTestTextRange(start, length, rect.left, rect.top, nullptr, 0u, &metricCount);
                    if (metricCount > 0u) {
                        std::vector<DWRITE_HIT_TEST_METRICS> metrics(metricCount);
                        if (SUCCEEDED(layout->HitTestTextRange(start, length, rect.left, rect.top,
                                metrics.data(), metricCount, &metricCount))) {
                            for (UINT32 metricIndex = 0u; metricIndex < metricCount; ++metricIndex) {
                                const auto& metric = metrics[metricIndex];
                                const D2D1_RECT_F mark = D2D1::RectF(
                                    metric.left - UiF(1.0f), metric.top,
                                    metric.left + metric.width + UiF(1.0f), metric.top + metric.height);
                                renderTarget_->FillRoundedRectangle(
                                    D2D1::RoundedRect(mark, UiF(2.0f), UiF(2.0f)), searchHighlight);
                            }
                        }
                    }
                    at += std::max<std::size_t>(1u, appliedQuery.size());
                }
            }
            renderTarget_->DrawTextLayout(D2D1::Point2F(rect.left, rect.top), layout, brush,
                D2D1_DRAW_TEXT_OPTIONS_CLIP);
            renderTarget_->PopAxisAlignedClip();
            SafeRelease(searchHighlight);
            SafeRelease(layout);
            return;
        }
        SafeRelease(layout);
        DrawThumbnailText(text, rect, brush);
    }

    void DrawThumbnailSearchIcon(const D2D1_RECT_F& rect, ID2D1Brush* brush) {
        if (!renderTarget_ || !brush || rect.right <= rect.left || rect.bottom <= rect.top) return;
        const float cx = (rect.left + rect.right) * 0.5f - UiF(1.5f);
        const float cy = (rect.top + rect.bottom) * 0.5f - UiF(1.5f);
        const float radius = UiF(5.0f);
        renderTarget_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), brush, UiF(1.5f));
        renderTarget_->DrawLine(D2D1::Point2F(cx + radius * 0.72f, cy + radius * 0.72f),
            D2D1::Point2F(cx + radius + UiF(4.0f), cy + radius + UiF(4.0f)), brush, UiF(1.5f));
    }

    void DrawThumbnailSearchClearIcon(const D2D1_RECT_F& rect, ID2D1Brush* brush) {
        if (!renderTarget_ || !brush || rect.right <= rect.left || rect.bottom <= rect.top) return;
        const float radius = UiF(4.0f);
        const float cx = (rect.left + rect.right) * 0.5f;
        const float cy = (rect.top + rect.bottom) * 0.5f;
        renderTarget_->DrawLine(D2D1::Point2F(cx - radius, cy - radius),
            D2D1::Point2F(cx + radius, cy + radius), brush, UiF(1.35f));
        renderTarget_->DrawLine(D2D1::Point2F(cx + radius, cy - radius),
            D2D1::Point2F(cx - radius, cy + radius), brush, UiF(1.35f));
    }

    void DrawThumbnailSwitchTrack(const D2D1_RECT_F& rect, bool active, bool hovered, float opacity) {
        if (!renderTarget_ || rect.right <= rect.left || rect.bottom <= rect.top) return;
        const float height = std::min({UiF(18.0f), rect.bottom - rect.top, rect.right - rect.left});
        if (height <= UiF(4.0f)) return;
        const float cy = (rect.top + rect.bottom) * 0.5f;
        const float radius = height * 0.5f;
        const auto track = D2D1::RectF(rect.left, cy - radius, rect.right, cy + radius);
        using Palette = fasticc::UiPalette;
        auto* fill = GetCachedSolidColorBrush(PaletteColor(active
            ? (hovered ? Palette::kPrimarySubmitHover : Palette::kPrimarySubmit)
            : Palette::kProgressTrack, opacity));
        auto* outline = GetCachedSolidColorBrush(PaletteColor(active
            ? Palette::kPrimarySubmit : Palette::kNeutralSecondary, opacity));
        auto* knob = GetCachedSolidColorBrush(PaletteColor(Palette::kSurfaceCard, opacity));
        if (fill) renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(track, radius, radius), fill);
        if (outline) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(track, radius, radius), outline, UiF(1.0f));
        const float knobRadius = std::max(0.5f, radius - UiF(2.0f));
        const float knobX = active ? track.right - radius : track.left + radius;
        if (knob) renderTarget_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(knobX, cy), knobRadius, knobRadius), knob);
        SafeRelease(knob); SafeRelease(outline); SafeRelease(fill);
    }

    void DrawThumbnailSearchScopeSwitch(const D2D1_RECT_F& rect, bool active, float opacity,
                                        const std::wstring& preferredLabel = {}) {
        if (!renderTarget_ || rect.right <= rect.left || rect.bottom <= rect.top) return;
        const bool hovered = ThumbnailChromeHovered(rect);
        const float trackHeight = std::min(UiF(18.0f), std::max(0.0f, rect.bottom - rect.top - UiF(6.0f)));
        const float trackWidth = UiF(32.0f);
        const float cy = (rect.top + rect.bottom) * 0.5f;
        const float trackRight = rect.right - UiF(2.0f);
        const float trackLeft = std::max(rect.left, trackRight - trackWidth);
        const D2D1_RECT_F track = D2D1::RectF(trackLeft, cy - trackHeight * 0.5f,
            trackRight, cy + trackHeight * 0.5f);
        const float labelRight = trackLeft - UiF(6.0f);
        const float labelAvail = labelRight - rect.left;
        if (labelAvail > UiF(18.0f)) {
            std::wstring label = preferredLabel.empty() ? std::wstring(L"包括子目录") : preferredLabel;
            if (label == L"包括子目录" && MeasureSingleLineTextWidth(label) > labelAvail + UiF(1.0f)) {
                label = L"含子目录";
            }
            ID2D1SolidColorBrush* scopeTextBrush = GetCachedSolidColorBrush(PaletteColor(active || hovered ? fasticc::UiPalette::kTextPrimary
                : fasticc::UiPalette::kTextSecondary, opacity));
            DrawThumbnailText(label,
                D2D1::RectF(rect.left, rect.top, labelRight, rect.bottom),
                scopeTextBrush, DWRITE_TEXT_ALIGNMENT_TRAILING);
            SafeRelease(scopeTextBrush);
        }
        DrawThumbnailSwitchTrack(track, active, hovered, opacity);
    }

    ID2D1StrokeStyle* CreateRoundStrokeStyle() const {
        if (!d2dFactory_) return nullptr;
        ID2D1StrokeStyle* style = nullptr;
        const D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
            D2D1_LINE_JOIN_ROUND, 2.0f, D2D1_DASH_STYLE_SOLID, 0.0f);
        d2dFactory_->CreateStrokeStyle(props, nullptr, 0u, &style);
        return style;
    }

    void DrawThumbnailNavIconButton(const D2D1_RECT_F& rect, int kind, bool enabled, float opacity) {
        if (!renderTarget_ || rect.right <= rect.left || rect.bottom <= rect.top) return;
        const bool hovered = enabled && ThumbnailChromeHovered(rect);
        if (hovered) {
            ID2D1SolidColorBrush* surface = GetCachedSolidColorBrush(
                PaletteColor(fasticc::UiPalette::kBrandHoverFill, opacity));
            if (surface) renderTarget_->FillRoundedRectangle(
                D2D1::RoundedRect(rect, UiF(5.0f), UiF(5.0f)), surface);
            SafeRelease(surface);
        }
        ID2D1SolidColorBrush* iconBrush = GetCachedSolidColorBrush(PaletteColor(!enabled
            ? fasticc::UiPalette::kNeutralDisabled
            : (hovered ? fasticc::UiPalette::kToolAccent : fasticc::UiPalette::kNeutralIcon), opacity));
        if (!iconBrush) return;
        ID2D1StrokeStyle* roundStyle = CreateRoundStrokeStyle();
        const float cx = (rect.left + rect.right) * 0.5f;
        const float cy = (rect.top + rect.bottom) * 0.5f;
        const float minDim = std::min(rect.right - rect.left, rect.bottom - rect.top);
        const float stroke = UiF(1.95f);

        if (kind == 0 || kind == 1) {
            const float half = std::max(UiF(6.5f), minDim * 0.28f);
            const float wing = half * 0.78f;
            const float dir = (kind == 0) ? -1.0f : 1.0f;
            const float tipX = cx + dir * half;
            const float tailX = cx - dir * half;
            renderTarget_->DrawLine(D2D1::Point2F(tailX, cy),
                D2D1::Point2F(tipX - dir * UiF(0.4f), cy), iconBrush, stroke, roundStyle);
            ID2D1PathGeometry* head = nullptr;
            if (d2dFactory_ && SUCCEEDED(d2dFactory_->CreatePathGeometry(&head)) && head) {
                ID2D1GeometrySink* sink = nullptr;
                if (SUCCEEDED(head->Open(&sink)) && sink) {
                    sink->BeginFigure(D2D1::Point2F(tipX - dir * wing, cy - wing), D2D1_FIGURE_BEGIN_HOLLOW);
                    sink->AddLine(D2D1::Point2F(tipX, cy));
                    sink->AddLine(D2D1::Point2F(tipX - dir * wing, cy + wing));
                    sink->EndFigure(D2D1_FIGURE_END_OPEN);
                    sink->Close();
                    SafeRelease(sink);
                    renderTarget_->DrawGeometry(head, iconBrush, stroke, roundStyle);
                }
            } else {
                renderTarget_->DrawLine(D2D1::Point2F(tipX - dir * wing, cy - wing),
                    D2D1::Point2F(tipX, cy), iconBrush, stroke, roundStyle);
                renderTarget_->DrawLine(D2D1::Point2F(tipX, cy),
                    D2D1::Point2F(tipX - dir * wing, cy + wing), iconBrush, stroke, roundStyle);
            }
            SafeRelease(head);
        } else {
            const float r = std::max(UiF(6.2f), minDim * 0.265f);
            constexpr float kStartRad = 0.733038f; // +42 deg (bottom-right)
            constexpr float kEndRad = -0.488692f;  // -28 deg (upper-right)
            const D2D1_POINT_2F startPt = D2D1::Point2F(
                cx + r * std::cos(kStartRad), cy + r * std::sin(kStartRad));
            const D2D1_POINT_2F endPt = D2D1::Point2F(
                cx + r * std::cos(kEndRad), cy + r * std::sin(kEndRad));
            const float wing = std::max(UiF(4.2f), r * 0.62f);
            ID2D1PathGeometry* path = nullptr;
            if (d2dFactory_ && SUCCEEDED(d2dFactory_->CreatePathGeometry(&path)) && path) {
                ID2D1GeometrySink* sink = nullptr;
                if (SUCCEEDED(path->Open(&sink)) && sink) {
                    sink->BeginFigure(startPt, D2D1_FIGURE_BEGIN_HOLLOW);
                    sink->AddArc(D2D1::ArcSegment(endPt, D2D1::SizeF(r, r), 0.0f,
                        D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_LARGE));
                    sink->EndFigure(D2D1_FIGURE_END_OPEN);
                    sink->BeginFigure(D2D1::Point2F(endPt.x - wing, endPt.y - wing * 0.06f), D2D1_FIGURE_BEGIN_HOLLOW);
                    sink->AddLine(endPt);
                    sink->AddLine(D2D1::Point2F(endPt.x - wing * 0.06f, endPt.y - wing));
                    sink->EndFigure(D2D1_FIGURE_END_OPEN);
                    sink->Close();
                    SafeRelease(sink);
                    renderTarget_->DrawGeometry(path, iconBrush, stroke, roundStyle);
                }
            }
            SafeRelease(path);
        }
        SafeRelease(roundStyle);
        SafeRelease(iconBrush);
    }

    std::wstring ThumbnailCompactSortLabel(bool compact) const {
        const wchar_t* prefix = compact ? L"排序·" : L"排序 · ";
        switch (folderBrowse_.ThumbnailSort()) {
            case fasticc::ThumbnailSortMode::Explorer: return std::wstring(prefix) + L"文件夹";
            case fasticc::ThumbnailSortMode::NameAscending:
            case fasticc::ThumbnailSortMode::NameDescending: return std::wstring(prefix) + L"名称";
            case fasticc::ThumbnailSortMode::CreatedDescending:
            case fasticc::ThumbnailSortMode::CreatedAscending: return std::wstring(prefix) + L"创建";
            case fasticc::ThumbnailSortMode::ModifiedDescending:
            case fasticc::ThumbnailSortMode::ModifiedAscending: return std::wstring(prefix) + L"修改";
            case fasticc::ThumbnailSortMode::SizeDescending:
            case fasticc::ThumbnailSortMode::SizeAscending: return std::wstring(prefix) + L"大小";
            case fasticc::ThumbnailSortMode::PixelCountDescending:
            case fasticc::ThumbnailSortMode::PixelCountAscending: return std::wstring(prefix) + L"像素";
            case fasticc::ThumbnailSortMode::WidthDescending:
            case fasticc::ThumbnailSortMode::WidthAscending: return std::wstring(prefix) + L"宽";
            case fasticc::ThumbnailSortMode::HeightDescending:
            case fasticc::ThumbnailSortMode::HeightAscending: return std::wstring(prefix) + L"高";
            case fasticc::ThumbnailSortMode::ExtensionAscending:
            case fasticc::ThumbnailSortMode::ExtensionDescending: return std::wstring(prefix) + L"类型";
            case fasticc::ThumbnailSortMode::AspectRatioDescending:
            case fasticc::ThumbnailSortMode::AspectRatioAscending: return std::wstring(prefix) + L"宽高比";
        }
        return L"排序";
    }

    void DrawThumbnailDropdownButton(const D2D1_RECT_F& rect, const std::wstring& label,
                                     int iconKind, bool active, bool expanded, float radius, float opacity,
                                     bool enabled = true) {
        if (!renderTarget_ || rect.right <= rect.left || rect.bottom <= rect.top) return;
        const bool hovered = enabled && ThumbnailChromeHovered(rect);
        ID2D1SolidColorBrush* fill = GetCachedSolidColorBrush(!enabled
            ? D2D1::ColorF(0.95f, 0.96f, 0.97f, 0.72f * opacity)
            : ((active || expanded)
                ? D2D1::ColorF(
                    fasticc::UiPalette::kToolSelectedFill.Rf(),
                    fasticc::UiPalette::kToolSelectedFill.Gf(),
                    fasticc::UiPalette::kToolSelectedFill.Bf(), 0.98f * opacity)
                : (hovered
                    ? D2D1::ColorF(0.95f, 0.965f, 0.98f, 0.96f * opacity)
                    : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f * opacity))));
        ID2D1SolidColorBrush* border = GetCachedSolidColorBrush(!enabled
            ? D2D1::ColorF(0.80f, 0.84f, 0.88f, 0.55f * opacity)
            : ((active || expanded)
                ? D2D1::ColorF(
                    fasticc::UiPalette::kToolSelectedBorder.Rf(),
                    fasticc::UiPalette::kToolSelectedBorder.Gf(),
                    fasticc::UiPalette::kToolSelectedBorder.Bf(), 0.98f * opacity)
                : D2D1::ColorF(
                    fasticc::UiPalette::kControlBorder.Rf(),
                    fasticc::UiPalette::kControlBorder.Gf(),
                    fasticc::UiPalette::kControlBorder.Bf(), (hovered ? 1.0f : 0.92f) * opacity)));
        ID2D1SolidColorBrush* fg = GetCachedSolidColorBrush(!enabled
            ? D2D1::ColorF(
                fasticc::UiPalette::kTextDisabled.Rf(),
                fasticc::UiPalette::kTextDisabled.Gf(),
                fasticc::UiPalette::kTextDisabled.Bf(), 0.90f * opacity)
            : ((active || expanded)
                ? D2D1::ColorF(
                    fasticc::UiPalette::kToolSelectedText.Rf(),
                    fasticc::UiPalette::kToolSelectedText.Gf(),
                    fasticc::UiPalette::kToolSelectedText.Bf(), 0.98f * opacity)
                : D2D1::ColorF(
                    fasticc::UiPalette::kTextPrimary.Rf(),
                    fasticc::UiPalette::kTextPrimary.Gf(),
                    fasticc::UiPalette::kTextPrimary.Bf(), 0.96f * opacity)));
        ID2D1SolidColorBrush* chevronBrush = GetCachedSolidColorBrush(!enabled
            ? D2D1::ColorF(
                fasticc::UiPalette::kTextDisabled.Rf(),
                fasticc::UiPalette::kTextDisabled.Gf(),
                fasticc::UiPalette::kTextDisabled.Bf(), 0.80f * opacity)
            : ((active || expanded)
                ? D2D1::ColorF(
                    fasticc::UiPalette::kToolSelectedText.Rf(),
                    fasticc::UiPalette::kToolSelectedText.Gf(),
                    fasticc::UiPalette::kToolSelectedText.Bf(), 0.94f * opacity)
                : D2D1::ColorF(
                    fasticc::UiPalette::kTextMuted.Rf(),
                    fasticc::UiPalette::kTextMuted.Gf(),
                    fasticc::UiPalette::kTextMuted.Bf(), 0.92f * opacity)));
        if (fill) renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(rect, radius, radius), fill);
        if (border) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(rect, radius, radius), border, UiF(1.0f));

        ID2D1StrokeStyle* roundStyle = CreateRoundStrokeStyle();
        const float width = rect.right - rect.left;
        const float cy = (rect.top + rect.bottom) * 0.5f;
        float textLeft = rect.left + UiF(6.0f);
        const float textRight = rect.right - UiF(18.0f);

        if (width >= UiF(76.0f) && fg && iconKind >= 0) {
            const float iconCx = rect.left + UiF(14.0f);
            if (iconKind == 0) {
                // Funnel glyph for Filter
                const float topY = cy - UiF(4.8f);
                const float midY = cy + UiF(0.4f);
                const float botY = cy + UiF(5.0f);
                ID2D1PathGeometry* funnel = nullptr;
                if (d2dFactory_ && SUCCEEDED(d2dFactory_->CreatePathGeometry(&funnel)) && funnel) {
                    ID2D1GeometrySink* sink = nullptr;
                    if (SUCCEEDED(funnel->Open(&sink)) && sink) {
                        sink->BeginFigure(D2D1::Point2F(iconCx - UiF(5.2f), topY), D2D1_FIGURE_BEGIN_HOLLOW);
                        sink->AddLine(D2D1::Point2F(iconCx + UiF(5.2f), topY));
                        sink->AddLine(D2D1::Point2F(iconCx + UiF(1.4f), midY));
                        sink->AddLine(D2D1::Point2F(iconCx + UiF(1.4f), botY));
                        sink->AddLine(D2D1::Point2F(iconCx - UiF(1.4f), botY - UiF(1.1f)));
                        sink->AddLine(D2D1::Point2F(iconCx - UiF(1.4f), midY));
                        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                        sink->Close();
                        SafeRelease(sink);
                        renderTarget_->DrawGeometry(funnel, fg, UiF(1.3f), roundStyle);
                    }
                }
                SafeRelease(funnel);
            } else if (iconKind == 1) {
                // Graduated horizontal lines for Sort
                const float leftX = iconCx - UiF(5.0f);
                renderTarget_->DrawLine(D2D1::Point2F(leftX, cy - UiF(4.0f)),
                    D2D1::Point2F(leftX + UiF(10.0f), cy - UiF(4.0f)), fg, UiF(1.4f), roundStyle);
                renderTarget_->DrawLine(D2D1::Point2F(leftX, cy),
                    D2D1::Point2F(leftX + UiF(7.2f), cy), fg, UiF(1.4f), roundStyle);
                renderTarget_->DrawLine(D2D1::Point2F(leftX, cy + UiF(4.0f)),
                    D2D1::Point2F(leftX + UiF(4.4f), cy + UiF(4.0f)), fg, UiF(1.4f), roundStyle);
            }
            textLeft = rect.left + UiF(24.0f);
        } else if (iconKind < 0) {
            textLeft = rect.left + UiF(8.0f);
        }

        if (textRight > textLeft) {
            DrawThumbnailText(label, D2D1::RectF(textLeft, rect.top, textRight, rect.bottom),
                fg, DWRITE_TEXT_ALIGNMENT_CENTER);
        }

        if (chevronBrush) {
            const float chevCx = rect.right - UiF(11.0f);
            const float d = UiF(3.1f);
            const float direction = expanded ? -1.0f : 1.0f;
            const float edgeY = cy - d * 0.45f * direction;
            const auto point = D2D1::Point2F(chevCx, cy + d * 0.55f * direction);
            renderTarget_->DrawLine(D2D1::Point2F(chevCx - d, edgeY), point, chevronBrush, UiF(1.35f), roundStyle);
            renderTarget_->DrawLine(point, D2D1::Point2F(chevCx + d, edgeY), chevronBrush, UiF(1.35f), roundStyle);
        }

        SafeRelease(roundStyle);
        SafeRelease(chevronBrush);
        SafeRelease(fg);
        SafeRelease(border);
        SafeRelease(fill);
    }

    void DrawThumbnailSortDirectionGroup(const D2D1_RECT_F& ascRect, const D2D1_RECT_F& descRect,
                                         bool enabled, bool descending, float radius, float opacity) {
        if (!renderTarget_ || ascRect.right <= ascRect.left || descRect.right <= descRect.left) return;
        const D2D1_RECT_F groupRect = D2D1::RectF(ascRect.left, ascRect.top, descRect.right, descRect.bottom);
        ID2D1SolidColorBrush* trackBg = GetCachedSolidColorBrush(D2D1::ColorF(
            fasticc::UiPalette::kGroupBg.Rf(),
            fasticc::UiPalette::kGroupBg.Gf(),
            fasticc::UiPalette::kGroupBg.Bf(), (enabled ? 0.96f : 0.72f) * opacity));
        ID2D1SolidColorBrush* trackBorder = GetCachedSolidColorBrush(D2D1::ColorF(
            fasticc::UiPalette::kDivider.Rf(),
            fasticc::UiPalette::kDivider.Gf(),
            fasticc::UiPalette::kDivider.Bf(), (enabled ? 0.90f : 0.55f) * opacity));
        ID2D1SolidColorBrush* activeFill = GetCachedSolidColorBrush(D2D1::ColorF(
            fasticc::UiPalette::kToolSelectedFill.Rf(),
            fasticc::UiPalette::kToolSelectedFill.Gf(),
            fasticc::UiPalette::kToolSelectedFill.Bf(), 0.98f * opacity));
        ID2D1SolidColorBrush* activeBorder = GetCachedSolidColorBrush(D2D1::ColorF(
            fasticc::UiPalette::kToolSelectedBorder.Rf(),
            fasticc::UiPalette::kToolSelectedBorder.Gf(),
            fasticc::UiPalette::kToolSelectedBorder.Bf(), 0.98f * opacity));
        ID2D1SolidColorBrush* hoverFill = GetCachedSolidColorBrush(
            D2D1::ColorF(0.94f, 0.96f, 0.98f, 0.94f * opacity));
        ID2D1SolidColorBrush* accentBrush = GetCachedSolidColorBrush(D2D1::ColorF(
            fasticc::UiPalette::kToolSelectedText.Rf(),
            fasticc::UiPalette::kToolSelectedText.Gf(),
            fasticc::UiPalette::kToolSelectedText.Bf(), 0.98f * opacity));
        ID2D1SolidColorBrush* textBrush = GetCachedSolidColorBrush(D2D1::ColorF(
            fasticc::UiPalette::kTextSecondary.Rf(),
            fasticc::UiPalette::kTextSecondary.Gf(),
            fasticc::UiPalette::kTextSecondary.Bf(), 0.96f * opacity));
        ID2D1SolidColorBrush* mutedBrush = GetCachedSolidColorBrush(D2D1::ColorF(
            fasticc::UiPalette::kTextDisabled.Rf(),
            fasticc::UiPalette::kTextDisabled.Gf(),
            fasticc::UiPalette::kTextDisabled.Bf(), 0.85f * opacity));
        if (trackBg) renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(groupRect, radius, radius), trackBg);
        if (trackBorder) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(groupRect, radius, radius), trackBorder, UiF(1.0f));
        if (!enabled && trackBorder) {
            const float midX = (ascRect.right + descRect.left) * 0.5f;
            renderTarget_->DrawLine(D2D1::Point2F(midX, groupRect.top + UiF(5.0f)),
                D2D1::Point2F(midX, groupRect.bottom - UiF(5.0f)), trackBorder, UiF(1.0f));
        }

        ID2D1StrokeStyle* roundStyle = CreateRoundStrokeStyle();
        const auto drawSegment = [&](const D2D1_RECT_F& seg, bool isDesc, bool segActive) {
            const bool hovered = enabled && ThumbnailChromeHovered(seg);
            const D2D1_RECT_F pill = D2D1::RectF(seg.left + UiF(1.0f), seg.top + UiF(1.0f),
                seg.right - UiF(1.0f), seg.bottom - UiF(1.0f));
            const float pillRadius = std::max(UiF(4.0f), radius - UiF(1.0f));
            if (segActive && activeFill) {
                renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(pill, pillRadius, pillRadius), activeFill);
                if (activeBorder) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(pill, pillRadius, pillRadius), activeBorder, UiF(1.0f));
            } else if (!segActive && hovered && hoverFill) {
                renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(pill, pillRadius, pillRadius), hoverFill);
            }

            ID2D1Brush* fg = !enabled ? static_cast<ID2D1Brush*>(mutedBrush)
                : (segActive ? static_cast<ID2D1Brush*>(accentBrush) : static_cast<ID2D1Brush*>(textBrush));
            if (!fg) return;

            const float segW = seg.right - seg.left;
            const float cy = (seg.top + seg.bottom) * 0.5f;
            const wchar_t* dirLabel = isDesc ? L"倒序" : L"顺序";
            const float minLabelSegW = UiF(17.5f) + MeasureSingleLineTextWidth(dirLabel) + UiF(5.0f);
            const bool showLabel = segW >= minLabelSegW;
            const float arrowX = showLabel ? (seg.left + UiF(11.5f)) : ((seg.left + seg.right) * 0.5f);
            const float halfH = UiF(5.2f);
            const float wing = UiF(3.0f);
            const float strokeW = UiF(segActive ? 1.65f : 1.45f);
            renderTarget_->DrawLine(D2D1::Point2F(arrowX, cy - halfH),
                D2D1::Point2F(arrowX, cy + halfH), fg, strokeW, roundStyle);
            if (!isDesc) {
                renderTarget_->DrawLine(D2D1::Point2F(arrowX - wing, cy - halfH + wing),
                    D2D1::Point2F(arrowX, cy - halfH), fg, strokeW, roundStyle);
                renderTarget_->DrawLine(D2D1::Point2F(arrowX, cy - halfH),
                    D2D1::Point2F(arrowX + wing, cy - halfH + wing), fg, strokeW, roundStyle);
            } else {
                renderTarget_->DrawLine(D2D1::Point2F(arrowX - wing, cy + halfH - wing),
                    D2D1::Point2F(arrowX, cy + halfH), fg, strokeW, roundStyle);
                renderTarget_->DrawLine(D2D1::Point2F(arrowX, cy + halfH),
                    D2D1::Point2F(arrowX + wing, cy + halfH - wing), fg, strokeW, roundStyle);
            }

            if (showLabel) {
                DrawThumbnailText(isDesc ? L"倒序" : L"顺序",
                    D2D1::RectF(seg.left + UiF(17.5f), seg.top, seg.right - UiF(3.0f), seg.bottom),
                    fg, DWRITE_TEXT_ALIGNMENT_CENTER);
            }
        };

        drawSegment(ascRect, false, enabled && !descending);
        drawSegment(descRect, true, enabled && descending);

        SafeRelease(roundStyle);
        SafeRelease(mutedBrush);
        SafeRelease(textBrush);
        SafeRelease(accentBrush);
        SafeRelease(hoverFill);
        SafeRelease(activeBorder);
        SafeRelease(activeFill);
        SafeRelease(trackBorder);
        SafeRelease(trackBg);
    }

    void DrawThumbnailSizePresetGroup(const D2D1_RECT_F& largeRect, const D2D1_RECT_F& mediumRect,
                                      const D2D1_RECT_F& smallRect, float radius, float opacity) {
        if (!renderTarget_ || largeRect.right <= largeRect.left || smallRect.right <= smallRect.left) return;
        const D2D1_RECT_F groupRect = D2D1::RectF(largeRect.left, largeRect.top, smallRect.right, smallRect.bottom);
        ID2D1SolidColorBrush* trackBg = GetCachedSolidColorBrush(D2D1::ColorF(
            fasticc::UiPalette::kGroupBg.Rf(),
            fasticc::UiPalette::kGroupBg.Gf(),
            fasticc::UiPalette::kGroupBg.Bf(), 0.96f * opacity));
        ID2D1SolidColorBrush* trackBorder = GetCachedSolidColorBrush(D2D1::ColorF(
            fasticc::UiPalette::kDivider.Rf(),
            fasticc::UiPalette::kDivider.Gf(),
            fasticc::UiPalette::kDivider.Bf(), 0.90f * opacity));
        ID2D1SolidColorBrush* activeFill = GetCachedSolidColorBrush(D2D1::ColorF(
            fasticc::UiPalette::kToolSelectedFill.Rf(),
            fasticc::UiPalette::kToolSelectedFill.Gf(),
            fasticc::UiPalette::kToolSelectedFill.Bf(), 0.98f * opacity));
        ID2D1SolidColorBrush* activeBorder = GetCachedSolidColorBrush(D2D1::ColorF(
            fasticc::UiPalette::kToolSelectedBorder.Rf(),
            fasticc::UiPalette::kToolSelectedBorder.Gf(),
            fasticc::UiPalette::kToolSelectedBorder.Bf(), 0.98f * opacity));
        ID2D1SolidColorBrush* hoverFill = GetCachedSolidColorBrush(D2D1::ColorF(0.94f, 0.96f, 0.98f, 0.94f * opacity));
        ID2D1SolidColorBrush* accentBrush = GetCachedSolidColorBrush(D2D1::ColorF(
            fasticc::UiPalette::kToolSelectedText.Rf(),
            fasticc::UiPalette::kToolSelectedText.Gf(),
            fasticc::UiPalette::kToolSelectedText.Bf(), 0.98f * opacity));
        ID2D1SolidColorBrush* textBrush = GetCachedSolidColorBrush(D2D1::ColorF(
            fasticc::UiPalette::kTextSecondary.Rf(),
            fasticc::UiPalette::kTextSecondary.Gf(),
            fasticc::UiPalette::kTextSecondary.Bf(), 0.96f * opacity));
        if (trackBg) renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(groupRect, radius, radius), trackBg);
        if (trackBorder) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(groupRect, radius, radius), trackBorder, UiF(1.0f));
        const int activeMode = std::clamp(settings_.thumbnailSizeMode, 0, 2);
        const auto drawSeg = [&](const D2D1_RECT_F& seg, const wchar_t* label, bool segActive) {
            if (seg.right <= seg.left) return;
            const bool hovered = ThumbnailChromeHovered(seg);
            const D2D1_RECT_F pill = D2D1::RectF(seg.left + UiF(1.0f), seg.top + UiF(1.0f),
                seg.right - UiF(1.0f), seg.bottom - UiF(1.0f));
            const float pillRadius = std::max(UiF(4.0f), radius - UiF(1.0f));
            if (segActive && activeFill) {
                renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(pill, pillRadius, pillRadius), activeFill);
                if (activeBorder) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(pill, pillRadius, pillRadius), activeBorder, UiF(1.0f));
            } else if (!segActive && hovered && hoverFill) {
                renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(pill, pillRadius, pillRadius), hoverFill);
            }
            DrawThumbnailText(label, seg, segActive && accentBrush ? accentBrush : textBrush, DWRITE_TEXT_ALIGNMENT_CENTER);
        };
        drawSeg(largeRect, L"大", activeMode == 2);
        drawSeg(mediumRect, L"中", activeMode == 1);
        drawSeg(smallRect, L"小", activeMode == 0);
        SafeRelease(textBrush); SafeRelease(accentBrush); SafeRelease(hoverFill);
        SafeRelease(activeBorder); SafeRelease(activeFill); SafeRelease(trackBorder); SafeRelease(trackBg);
    }

    void DrawThumbnailSidebarChevron(const D2D1_RECT_F& slot, bool expanded, ID2D1Brush* brush) {
        if (!renderTarget_ || !brush) return;
        const float cx = (slot.left + slot.right) * 0.5f;
        const float cy = (slot.top + slot.bottom) * 0.5f;
        const float d = UiF(3.0f);
        if (expanded) {
            renderTarget_->DrawLine(D2D1::Point2F(cx-d, cy-d*0.45f), D2D1::Point2F(cx, cy+d*0.55f), brush, UiF(1.25f));
            renderTarget_->DrawLine(D2D1::Point2F(cx, cy+d*0.55f), D2D1::Point2F(cx+d, cy-d*0.45f), brush, UiF(1.25f));
        } else {
            renderTarget_->DrawLine(D2D1::Point2F(cx-d*0.45f, cy-d), D2D1::Point2F(cx+d*0.55f, cy), brush, UiF(1.25f));
            renderTarget_->DrawLine(D2D1::Point2F(cx+d*0.55f, cy), D2D1::Point2F(cx-d*0.45f, cy+d), brush, UiF(1.25f));
        }
    }

    void DrawThumbnailSidebarFolderIcon(const D2D1_RECT_F& slot, float opacity) {
        if (!renderTarget_) return;
        ID2D1SolidColorBrush* fill = GetCachedSolidColorBrush(D2D1::ColorF(0.93f,0.70f,0.28f,0.94f*opacity));
        ID2D1SolidColorBrush* stroke = GetCachedSolidColorBrush(D2D1::ColorF(0.74f,0.52f,0.20f,0.75f*opacity));
        const float w = std::min(UiF(16.0f), std::max(UiF(11.0f), slot.right-slot.left));
        const float h = w * 0.68f;
        const float left = slot.left + std::max(0.0f, (slot.right-slot.left-w)*0.5f);
        const float top = slot.top + std::max(0.0f, (slot.bottom-slot.top-h)*0.5f) + UiF(1.0f);
        const D2D1_RECT_F body = D2D1::RectF(left, top, left+w, top+h);
        const D2D1_RECT_F tab = D2D1::RectF(left+UiF(2.0f), top-UiF(3.0f), left+w*0.48f, top+UiF(1.0f));
        if (fill) { renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(body,UiF(2),UiF(2)),fill); renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(tab,UiF(1.5f),UiF(1.5f)),fill); }
        if (stroke) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(body,UiF(2),UiF(2)),stroke,UiF(0.8f));
        SafeRelease(stroke); SafeRelease(fill);
    }

    static bool ThumbnailFilterCommandActiveInState(UINT command, const fasticc::ThumbnailFilterState& f) noexcept {
        constexpr std::uint64_t kMB = 1024ull * 1024ull;
        switch (command) {
            case ThumbnailFilterReset: return !f.Active();
            case ThumbnailFilterTypeAll: return f.typeMask == 0u && f.extension.empty() && f.exactExtensions.empty();
            case ThumbnailFilterTypeJpg: return (f.typeMask & fasticc::kThumbnailTypeMaskJpg) != 0u || _wcsicmp(f.extension.c_str(), L".jpg") == 0;
            case ThumbnailFilterTypePng: return (f.typeMask & fasticc::kThumbnailTypeMaskPng) != 0u || _wcsicmp(f.extension.c_str(), L".png") == 0;
            case ThumbnailFilterTypeWebp: return (f.typeMask & fasticc::kThumbnailTypeMaskWebp) != 0u || _wcsicmp(f.extension.c_str(), L".webp") == 0;
            case ThumbnailFilterTypeGif: return (f.typeMask & fasticc::kThumbnailTypeMaskGif) != 0u || _wcsicmp(f.extension.c_str(), L".gif") == 0;
            case ThumbnailFilterTypeTiff: return (f.typeMask & fasticc::kThumbnailTypeMaskTiff) != 0u || _wcsicmp(f.extension.c_str(), L".tif") == 0 || _wcsicmp(f.extension.c_str(), L".tiff") == 0;
            case ThumbnailFilterTypePsd: return (f.typeMask & fasticc::kThumbnailTypeMaskPsd) != 0u || _wcsicmp(f.extension.c_str(), L".psd") == 0;
            case ThumbnailFilterTypeRaw: return (f.typeMask & fasticc::kThumbnailTypeMaskRaw) != 0u || _wcsicmp(f.extension.c_str(), L".raw") == 0;
            case ThumbnailFilterTypeHdr: return (f.typeMask & fasticc::kThumbnailTypeMaskHdr) != 0u || _wcsicmp(f.extension.c_str(), L".hdr") == 0 || _wcsicmp(f.extension.c_str(), L".exr") == 0;
            case ThumbnailFilterTypeVec: return (f.typeMask & fasticc::kThumbnailTypeMaskVec) != 0u || _wcsicmp(f.extension.c_str(), L".ai") == 0 || _wcsicmp(f.extension.c_str(), L".svg") == 0;
            case ThumbnailFilterType3d: return (f.typeMask & fasticc::kThumbnailTypeMask3d) != 0u;
            case ThumbnailFilterTypePdf: return (f.typeMask & fasticc::kThumbnailTypeMaskPdf) != 0u;
            case ThumbnailFilterCreatedAny: return f.createdWithinDays == 0 && !f.createdAfterFileTime && !f.createdBeforeFileTime;
            case ThumbnailFilterCreated1: return f.createdWithinDays == 1;
            case ThumbnailFilterCreated7: return f.createdWithinDays == 7;
            case ThumbnailFilterCreated30: return f.createdWithinDays == 30;
            case ThumbnailFilterCreated365: return f.createdWithinDays == 365;
            case ThumbnailFilterModifiedAny: return f.modifiedWithinDays == 0 && !f.modifiedAfterFileTime && !f.modifiedBeforeFileTime;
            case ThumbnailFilterModified1: return f.modifiedWithinDays == 1;
            case ThumbnailFilterModified7: return f.modifiedWithinDays == 7;
            case ThumbnailFilterModified30: return f.modifiedWithinDays == 30;
            case ThumbnailFilterModified365: return f.modifiedWithinDays == 365;
            case ThumbnailFilterSizeAny: return !f.minimumBytes && !f.maximumBytes;
            case ThumbnailFilterSizeSmall: return !f.minimumBytes && f.maximumBytes && f.maximumBytes < kMB;
            case ThumbnailFilterSizeLt1: return !f.minimumBytes && (f.maximumBytes == kMB || f.maximumBytes == kMB - 1ull);
            case ThumbnailFilterSizeMedium:
            case ThumbnailFilterSize1to10: return f.minimumBytes == kMB && f.maximumBytes == 10ull * kMB;
            case ThumbnailFilterSizeLarge: return f.minimumBytes > 10ull * kMB && !f.maximumBytes;
            case ThumbnailFilterSize10to50: return (f.minimumBytes == 10ull * kMB || f.minimumBytes == 10ull * kMB + 1ull) && f.maximumBytes == 50ull * kMB;
            case ThumbnailFilterSizeGt50: return (f.minimumBytes == 50ull * kMB || f.minimumBytes == 50ull * kMB + 1ull) && !f.maximumBytes;
            case ThumbnailFilterWidthAny: return !f.minimumWidth && !f.maximumWidth;
            case ThumbnailFilterWidth1920: return f.minimumWidth == 1920u;
            case ThumbnailFilterWidth3840: return f.minimumWidth == 3840u;
            case ThumbnailFilterHeightAny: return !f.minimumHeight && !f.maximumHeight;
            case ThumbnailFilterHeight1080: return f.minimumHeight == 1080u;
            case ThumbnailFilterHeight2160: return f.minimumHeight == 2160u;
            case ThumbnailFilterPixelsAny: return !f.minimumPixels && !f.maximumPixels;
            case ThumbnailFilterPixelsSmall: return !f.minimumPixels && f.maximumPixels == 1999999u;
            case ThumbnailFilterPixelsMedium: return f.minimumPixels == 2000000u && f.maximumPixels == 12000000u;
            case ThumbnailFilterPixelsLarge: return f.minimumPixels == 12000001u && !f.maximumPixels;
            case ThumbnailFilterResAny: return !f.minimumLongEdge && !f.maximumLongEdge && !f.minimumWidth && !f.maximumWidth && !f.minimumHeight && !f.maximumHeight && !f.minimumPixels && !f.maximumPixels;
            case ThumbnailFilterResLt05k: return !f.minimumLongEdge && f.maximumLongEdge == 511u;
            case ThumbnailFilterResLt1k: return !f.minimumLongEdge && f.maximumLongEdge == 1023u;
            case ThumbnailFilterResLt2k: return !f.minimumLongEdge && f.maximumLongEdge == 2047u;
            case ThumbnailFilterResLt4k: return !f.minimumLongEdge && f.maximumLongEdge == 3839u;
            case ThumbnailFilterResGe4k: return f.minimumLongEdge == 3840u && !f.maximumLongEdge;
            case ThumbnailFilterOrientAny: return f.orientation == fasticc::ThumbnailOrientationFilter::Any;
            case ThumbnailFilterOrientLandscape: return f.orientation == fasticc::ThumbnailOrientationFilter::Landscape;
            case ThumbnailFilterOrientPortrait: return f.orientation == fasticc::ThumbnailOrientationFilter::Portrait;
            case ThumbnailFilterOrientSquare: return f.orientation == fasticc::ThumbnailOrientationFilter::Square;
            case ThumbnailFilterRatioAny: return f.aspectClass == 0;
            case ThumbnailFilterRatio11: return f.aspectClass == 1;
            case ThumbnailFilterRatio43: return f.aspectClass == 2;
            case ThumbnailFilterRatio32: return f.aspectClass == 3;
            case ThumbnailFilterRatio169: return f.aspectClass == 4;
        }
        return false;
    }

    bool ThumbnailFilterCommandActive(UINT command) const noexcept {
        return ThumbnailFilterCommandActiveInState(command, folderBrowse_.ThumbnailFilter());
    }

    void DrawThumbnailFilterPanel(const NormalThumbnailBrowserChromeLayout& chrome, float progress) {
        DrawThumbnailFilterPanel(chrome, progress, chrome.popupCompact);
    }

    void DrawThumbnailFilterPanel(const NormalThumbnailBrowserChromeLayout& chrome, float progress, bool compact) {
        if (!normalThumbnailFilterExpanded_ || chrome.popupPanel.right <= chrome.popupPanel.left) return;
        const float maxBottom = chrome.canvas.bottom - UiF(compact ? 8.0f : 12.0f);
        const auto popup = BuildThumbnailFilterPopupLayout(
            chrome.popupPanel.left, chrome.popupPanel.top, chrome.popupPanel.right,
            maxBottom, thumbnailFilterPopupScrollOffset_, compact);

        ID2D1SolidColorBrush* bg = GetCachedSolidColorBrush(D2D1::ColorF(0.988f,0.988f,0.988f,0.996f*progress));
        ID2D1SolidColorBrush* headerBg = GetCachedSolidColorBrush(D2D1::ColorF(1.0f,1.0f,1.0f,0.996f*progress));
        ID2D1SolidColorBrush* inputBg = GetCachedSolidColorBrush(D2D1::ColorF(1.0f,1.0f,1.0f,0.99f*progress));
        ID2D1SolidColorBrush* chipBg = GetCachedSolidColorBrush(D2D1::ColorF(0.952f,0.956f,0.962f,0.96f*progress));
        ID2D1SolidColorBrush* chipBorder = GetCachedSolidColorBrush(D2D1::ColorF(0.46f,0.48f,0.52f,0.18f*progress));
        ID2D1SolidColorBrush* border = GetCachedSolidColorBrush(D2D1::ColorF(0.46f,0.46f,0.46f,0.28f*progress));
        ID2D1SolidColorBrush* hairline = GetCachedSolidColorBrush(D2D1::ColorF(0.46f,0.46f,0.46f,0.16f*progress));
        ID2D1SolidColorBrush* text = GetCachedSolidColorBrush(D2D1::ColorF(0.18f,0.18f,0.18f,0.95f*progress));
        ID2D1SolidColorBrush* muted = GetCachedSolidColorBrush(D2D1::ColorF(0.40f,0.40f,0.40f,0.82f*progress));
        ID2D1SolidColorBrush* dimText = GetCachedSolidColorBrush(D2D1::ColorF(0.48f,0.48f,0.48f,0.46f*progress));
        ID2D1SolidColorBrush* active = GetCachedSolidColorBrush(D2D1::ColorF(0.965f,0.90f,0.82f,0.98f*progress));
        ID2D1SolidColorBrush* accent = GetCachedSolidColorBrush(D2D1::ColorF(0.75f,0.47f,0.20f,0.98f*progress));
        ID2D1SolidColorBrush* accentBorder = GetCachedSolidColorBrush(D2D1::ColorF(0.75f,0.47f,0.20f,0.46f*progress));
        ID2D1SolidColorBrush* primaryFill = GetCachedSolidColorBrush(D2D1::ColorF(0.75f,0.47f,0.20f,0.98f*progress));
        ID2D1SolidColorBrush* primaryHover = GetCachedSolidColorBrush(D2D1::ColorF(0.68f,0.41f,0.16f,0.99f*progress));
        ID2D1SolidColorBrush* whiteText = GetCachedSolidColorBrush(D2D1::ColorF(1.0f,1.0f,1.0f,0.98f*progress));
        ID2D1SolidColorBrush* hover = GetCachedSolidColorBrush(D2D1::ColorF(0.91f,0.92f,0.93f,0.92f*progress));
        ID2D1StrokeStyle* dashStyle = nullptr;
        if (d2dFactory_) {
            D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties();
            props.dashStyle = D2D1_DASH_STYLE_DASH;
            d2dFactory_->CreateStrokeStyle(&props, nullptr, 0u, &dashStyle);
        }

        DrawFloatingPanelShadow(chrome.popupPanel, 12.0f, progress);
        if (bg) renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(chrome.popupPanel, UiF(12), UiF(12)), bg);

        // Header
        if (headerBg) renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(popup.headerRect, UiF(12), UiF(12)), headerBg);
        if (headerBg) {
            renderTarget_->FillRectangle(D2D1::RectF(popup.headerRect.left + UiF(1), popup.headerRect.top + UiF(14),
                popup.headerRect.right - UiF(1), popup.headerRect.bottom), headerBg);
        }
        if (hairline) {
            renderTarget_->DrawLine(D2D1::Point2F(popup.headerRect.left + UiF(1), popup.headerRect.bottom),
                D2D1::Point2F(popup.headerRect.right - UiF(1), popup.headerRect.bottom), hairline, UiF(1.0f));
        }
        DrawThumbnailText(L"筛选条件", popup.headerTitleRect, text, DWRITE_TEXT_ALIGNMENT_LEADING);
        if (popup.headerPreviewRect.right > popup.headerPreviewRect.left) {
            if (active) renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(popup.headerPreviewRect, UiF(9), UiF(9)), active);
            DrawThumbnailText(popup.previewLabel, popup.headerPreviewRect, accent ? accent : text, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        if (ThumbnailPopupHovered(popup.headerCancelRect) && hover) {
            renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(popup.headerCancelRect, UiF(5), UiF(5)), hover);
        }
        DrawThumbnailText(L"取消", popup.headerCancelRect, ThumbnailPopupHovered(popup.headerCancelRect) ? text : muted, DWRITE_TEXT_ALIGNMENT_CENTER);

        // Scrollable Body
        if (popup.scrollArea.bottom > popup.scrollArea.top) {
            renderTarget_->PushAxisAlignedClip(popup.scrollArea, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            const auto inView = [&](const D2D1_RECT_F& r) {
                return r.bottom >= popup.scrollArea.top && r.top <= popup.scrollArea.bottom;
            };
            for (const auto& line : popup.dashedLines) {
                if (line.first.y >= popup.scrollArea.top && line.first.y <= popup.scrollArea.bottom && hairline) {
                    renderTarget_->DrawLine(line.first, line.second, hairline, UiF(1.0f), dashStyle);
                }
            }
            // Input field frames (drawn before labels so MB/px suffixes render on top)
            for (const D2D1_RECT_F& box : {popup.dateStartRect, popup.dateEndRect, popup.sizeMinRect, popup.sizeMaxRect,
                                            popup.minWidthRect, popup.minHeightRect, popup.excludeInputRect}) {
                if (!inView(box)) continue;
                if (inputBg) renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(box, UiF(6), UiF(6)), inputBg);
                if (border) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(box, UiF(6), UiF(6)), border, UiF(1.0f));
            }
            for (const auto& h : popup.headings) {
                if (inView(h.rect)) DrawThumbnailText(h.label, h.rect, text);
            }
            for (const auto& l : popup.labels) {
                if (inView(l.rect)) DrawThumbnailText(l.label, l.rect, l.muted ? muted : text, l.align);
            }
            // Time mode segmented switch (创建时间 | 修改时间)
            const D2D1_RECT_F timeGroupBox = D2D1::RectF(
                popup.timeModeCreatedRect.left, popup.timeModeCreatedRect.top,
                popup.timeModeModifiedRect.right, popup.timeModeModifiedRect.bottom);
            if (inView(timeGroupBox)) {
                const bool useCreated = ThumbnailFilterDraftTimeUsesCreated();
                if (chipBg) renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(timeGroupBox, UiF(6), UiF(6)), chipBg);
                if (chipBorder) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(timeGroupBox, UiF(6), UiF(6)), chipBorder, UiF(1));
                const D2D1_RECT_F activeToggle = useCreated ? popup.timeModeCreatedRect : popup.timeModeModifiedRect;
                const D2D1_RECT_F inactiveToggle = useCreated ? popup.timeModeModifiedRect : popup.timeModeCreatedRect;
                if (headerBg) renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(
                    D2D1::RectF(activeToggle.left + UiF(1.5f), activeToggle.top + UiF(1.5f),
                        activeToggle.right - UiF(1.5f), activeToggle.bottom - UiF(1.5f)), UiF(5), UiF(5)), headerBg);
                if (ThumbnailPopupHovered(inactiveToggle) && hover) {
                    renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(inactiveToggle, UiF(5), UiF(5)), hover);
                }
                DrawThumbnailText(L"创建时间", popup.timeModeCreatedRect, useCreated && accent ? accent : muted, DWRITE_TEXT_ALIGNMENT_CENTER);
                DrawThumbnailText(L"修改时间", popup.timeModeModifiedRect, !useCreated && accent ? accent : muted, DWRITE_TEXT_ALIGNMENT_CENTER);
            }
            // Quick text links (最近一天..一年, <1MB..>50MB)
            for (const auto& q : popup.quickLinks) {
                if (!inView(q.rect)) continue;
                const bool qHover = ThumbnailPopupHovered(q.rect);
                if (q.active && active) {
                    renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(q.rect, UiF(4), UiF(4)), active);
                }
                DrawThumbnailText(q.label, q.rect, (q.active || qHover) && accent ? accent : muted, DWRITE_TEXT_ALIGNMENT_CENTER);
            }
            // Exclude keyword tags
            for (const auto& t : popup.excludeTags) {
                if (!inView(t.rect)) continue;
                const bool tHover = ThumbnailPopupHovered(t.rect);
                if (tHover && hover) renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(t.rect, UiF(11), UiF(11)), hover);
                else if (active) renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(t.rect, UiF(11), UiF(11)), active);
                if (accentBorder) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(t.rect, UiF(11), UiF(11)), accentBorder, UiF(1.0f));
                DrawThumbnailText(t.label, t.rect, accent ? accent : text, DWRITE_TEXT_ALIGNMENT_CENTER);
            }
            // Resolution + Format + Aspect Ratio chips
            for (const auto& slot : popup.chips) {
                if (!inView(slot.rect)) continue;
                const D2D1_RECT_F& r = slot.rect;
                const bool chipActive = ThumbnailFilterCommandActiveInState(slot.command, thumbnailFilterDraft_);
                const bool chipHover = ThumbnailPopupHovered(r);
                if (chipActive && active) {
                    renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(r, UiF(12), UiF(12)), active);
                    if (accentBorder) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(r, UiF(12), UiF(12)), accentBorder, UiF(1));
                } else if (chipHover && hover) {
                    renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(r, UiF(12), UiF(12)), hover);
                    if (chipBorder) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(r, UiF(12), UiF(12)), chipBorder, UiF(1));
                } else {
                    if (chipBg) renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(r, UiF(12), UiF(12)), chipBg);
                    if (chipBorder) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(r, UiF(12), UiF(12)), chipBorder, UiF(1));
                }
                ID2D1SolidColorBrush* chipTextBrush = (chipActive && accent) ? accent : (slot.available || chipHover ? text : dimText);
                DrawThumbnailText(slot.label, r, chipTextBrush, DWRITE_TEXT_ALIGNMENT_CENTER);
            }
            // Advanced exact extension toggle & drawer
            if (inView(popup.advancedExtToggleRect)) {
                const bool tHover = ThumbnailPopupHovered(popup.advancedExtToggleRect);
                DrawThumbnailText(thumbnailFilterAdvancedExtExpanded_ ? L"▾ 按具体扩展名筛选（高级）" : L"▸ 按具体扩展名筛选（高级）",
                    popup.advancedExtToggleRect, tHover && accent ? accent : muted, DWRITE_TEXT_ALIGNMENT_LEADING);
            }
            if (thumbnailFilterAdvancedExtExpanded_ && popup.advancedExtBoxRect.bottom > popup.advancedExtBoxRect.top &&
                inView(popup.advancedExtBoxRect)) {
                if (chipBg) renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(popup.advancedExtBoxRect, UiF(7), UiF(7)), chipBg);
                if (chipBorder) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(popup.advancedExtBoxRect, UiF(7), UiF(7)), chipBorder, UiF(1));
                if (popup.exactExtChips.empty()) {
                    DrawThumbnailText(L"当前目录暂无可筛选的扩展名",
                        D2D1::RectF(popup.advancedExtBoxRect.left + UiF(8.0f), popup.advancedExtBoxRect.top + UiF(6.0f),
                            popup.advancedExtBoxRect.right - UiF(8.0f), popup.advancedExtBoxRect.bottom - UiF(6.0f)),
                        muted, DWRITE_TEXT_ALIGNMENT_LEADING);
                }
                for (const auto& ex : popup.exactExtChips) {
                    if (!inView(ex.rect)) continue;
                    const bool exHover = ThumbnailPopupHovered(ex.rect);
                    if (ex.active && active) {
                        renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(ex.rect, UiF(5), UiF(5)), active);
                        if (accentBorder) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(ex.rect, UiF(5), UiF(5)), accentBorder, UiF(1));
                    } else if (exHover && hover) {
                        renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(ex.rect, UiF(5), UiF(5)), hover);
                        if (chipBorder) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(ex.rect, UiF(5), UiF(5)), chipBorder, UiF(1));
                    } else {
                        if (headerBg) renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(ex.rect, UiF(5), UiF(5)), headerBg);
                        if (chipBorder) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(ex.rect, UiF(5), UiF(5)), chipBorder, UiF(1));
                    }
                    DrawThumbnailText(ex.label, ex.rect, ex.active && accent ? accent : text, DWRITE_TEXT_ALIGNMENT_CENTER);
                }
            }
            // Orientation 4-way segmented bar
            if (!popup.orientChips.empty()) {
                const D2D1_RECT_F segBox = D2D1::RectF(
                    popup.orientChips.front().rect.left, popup.orientChips.front().rect.top,
                    popup.orientChips.back().rect.right, popup.orientChips.back().rect.bottom);
                if (inView(segBox)) {
                    if (chipBg) renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(segBox, UiF(7), UiF(7)), chipBg);
                    if (chipBorder) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(segBox, UiF(7), UiF(7)), chipBorder, UiF(1));
                    for (const auto& o : popup.orientChips) {
                        const bool oActive = ThumbnailFilterCommandActiveInState(o.command, thumbnailFilterDraft_);
                        const bool oHover = ThumbnailPopupHovered(o.rect);
                        const D2D1_RECT_F pill = D2D1::RectF(o.rect.left + UiF(1.5f), o.rect.top + UiF(1.5f),
                            o.rect.right - UiF(1.5f), o.rect.bottom - UiF(1.5f));
                        if (oActive && headerBg) {
                            renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(pill, UiF(5.5f), UiF(5.5f)), headerBg);
                            if (accentBorder) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(pill, UiF(5.5f), UiF(5.5f)), accentBorder, UiF(0.8f));
                        } else if (oHover && hover) {
                            renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(pill, UiF(5.5f), UiF(5.5f)), hover);
                        }
                        DrawThumbnailText(o.label, o.rect, oActive && accent ? accent : (oHover ? text : muted), DWRITE_TEXT_ALIGNMENT_CENTER);
                    }
                }
            }
            // Scrollbar
            if (popup.maxScroll > 0.5f && border) {
                const float trackH = popup.scrollArea.bottom - popup.scrollArea.top - UiF(8.0f);
                const float thumbH = std::max(UiF(18.0f), trackH * (trackH / std::max(1.0f, popup.contentHeight)));
                const float ratio = popup.scrollOffset / std::max(1.0f, popup.maxScroll);
                const float thumbY = popup.scrollArea.top + UiF(4.0f) + (trackH - thumbH) * ratio;
                renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(
                    D2D1::RectF(chrome.popupPanel.right - UiF(6.0f), thumbY,
                        chrome.popupPanel.right - UiF(3.0f), thumbY + thumbH),
                    UiF(1.5f), UiF(1.5f)), border);
            }
            renderTarget_->PopAxisAlignedClip();
        }

        // Fixed Footer
        if (headerBg) {
            renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(popup.footerRect, UiF(12), UiF(12)), headerBg);
            renderTarget_->FillRectangle(D2D1::RectF(popup.footerRect.left + UiF(1), popup.footerRect.top,
                popup.footerRect.right - UiF(1), popup.footerRect.top + UiF(14)), headerBg);
        }
        if (hairline) {
            renderTarget_->DrawLine(D2D1::Point2F(popup.footerRect.left + UiF(1), popup.footerRect.top),
                D2D1::Point2F(popup.footerRect.right - UiF(1), popup.footerRect.top), hairline, UiF(1.0f));
        }
        const bool draftHasActive = ThumbnailActiveFilterCountForState(thumbnailFilterDraft_) > 0;
        if (ThumbnailPopupHovered(popup.footerResetRect) && hover) {
            renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(popup.footerResetRect, UiF(7), UiF(7)), hover);
        } else if (chipBg) {
            renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(popup.footerResetRect, UiF(7), UiF(7)), chipBg);
        }
        if (border) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(popup.footerResetRect, UiF(7), UiF(7)), border, UiF(1));
        DrawThumbnailText(L"重置", popup.footerResetRect, draftHasActive ? text : muted, DWRITE_TEXT_ALIGNMENT_CENTER);

        ID2D1SolidColorBrush* applyBg = ThumbnailPopupHovered(popup.footerApplyRect) ? primaryHover : primaryFill;
        if (applyBg) renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(popup.footerApplyRect, UiF(7), UiF(7)), applyBg);
        DrawThumbnailText(popup.applyLabel, popup.footerApplyRect, whiteText ? whiteText : text, DWRITE_TEXT_ALIGNMENT_CENTER);

        if (border) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(chrome.popupPanel, UiF(12), UiF(12)), border, UiF(1));

        SafeRelease(dashStyle);
        SafeRelease(hover); SafeRelease(whiteText); SafeRelease(primaryHover); SafeRelease(primaryFill);
        SafeRelease(accentBorder); SafeRelease(accent); SafeRelease(active); SafeRelease(dimText);
        SafeRelease(muted); SafeRelease(text); SafeRelease(hairline); SafeRelease(border);
        SafeRelease(chipBorder); SafeRelease(chipBg); SafeRelease(inputBg); SafeRelease(headerBg);
        SafeRelease(bg);
    }

    bool HandleThumbnailFilterPanelClick(const NormalThumbnailBrowserChromeLayout& chrome, int x, int y, bool compact) {
        if (!normalThumbnailFilterExpanded_ || !IsPointInsideRect(chrome.popupPanel, static_cast<float>(x), static_cast<float>(y))) return false;
        const float maxBottom = chrome.canvas.bottom - UiF(compact ? 8.0f : 12.0f);
        const auto popup = BuildThumbnailFilterPopupLayout(
            chrome.popupPanel.left, chrome.popupPanel.top, chrome.popupPanel.right,
            maxBottom, thumbnailFilterPopupScrollOffset_, compact);
        const float fx = static_cast<float>(x);
        const float fy = static_cast<float>(y);

        if (IsPointInsideRect(popup.headerCancelRect, fx, fy)) {
            CloseThumbnailPopupPanels(true);
            return true;
        }
        if (IsPointInsideRect(popup.footerResetRect, fx, fy)) {
            ApplyThumbnailFilterCommandToState(ThumbnailFilterReset, thumbnailFilterDraft_, thumbnailFilterDraftTimeUseCreated_, false);
            SyncThumbnailFilterPanelControlsFromDraft();
            if (thumbnailFilterExcludeEdit_ && IsWindow(thumbnailFilterExcludeEdit_)) SetWindowTextW(thumbnailFilterExcludeEdit_, L"");
            InvalidateImageViewport();
            return true;
        }
        if (IsPointInsideRect(popup.footerApplyRect, fx, fy)) {
            CommitThumbnailFilterDraft();
            return true;
        }
        if (!IsPointInsideRect(popup.scrollArea, fx, fy)) return true;

        auto focusEdit = [&](HWND edit) {
            EnsureThumbnailFilterPanelEdits();
            LayoutThumbnailCustomFilterEdit();
            if (edit && IsWindow(edit)) SetFocus(edit);
        };
        if (IsPointInsideRect(popup.dateStartRect, fx, fy)) { focusEdit(thumbnailFilterDateStartEdit_); return true; }
        if (IsPointInsideRect(popup.dateEndRect, fx, fy)) { focusEdit(thumbnailFilterDateEndEdit_); return true; }
        if (IsPointInsideRect(popup.sizeMinRect, fx, fy)) { focusEdit(thumbnailFilterSizeMinEdit_); return true; }
        if (IsPointInsideRect(popup.sizeMaxRect, fx, fy)) { focusEdit(thumbnailFilterSizeMaxEdit_); return true; }
        if (IsPointInsideRect(popup.minWidthRect, fx, fy)) { focusEdit(thumbnailFilterMinWidthEdit_); return true; }
        if (IsPointInsideRect(popup.minHeightRect, fx, fy)) { focusEdit(thumbnailFilterMinHeightEdit_); return true; }
        if (IsPointInsideRect(popup.excludeInputRect, fx, fy)) { focusEdit(thumbnailFilterExcludeEdit_); return true; }

        if (IsPointInsideRect(popup.timeModeModifiedRect, fx, fy)) {
            ApplyThumbnailFilterCommandToState(ThumbnailFilterTimeModeModified, thumbnailFilterDraft_, thumbnailFilterDraftTimeUseCreated_, false);
            SyncThumbnailFilterPanelControlsFromDraft();
            InvalidateImageViewport();
            return true;
        }
        if (IsPointInsideRect(popup.timeModeCreatedRect, fx, fy)) {
            ApplyThumbnailFilterCommandToState(ThumbnailFilterTimeModeCreated, thumbnailFilterDraft_, thumbnailFilterDraftTimeUseCreated_, false);
            SyncThumbnailFilterPanelControlsFromDraft();
            InvalidateImageViewport();
            return true;
        }
        for (const auto& q : popup.quickLinks) {
            if (!IsPointInsideRect(q.rect, fx, fy)) continue;
            ApplyThumbnailFilterCommandToState(q.command, thumbnailFilterDraft_, thumbnailFilterDraftTimeUseCreated_, false);
            SyncThumbnailFilterPanelControlsFromDraft();
            InvalidateImageViewport();
            return true;
        }
        for (const auto& t : popup.excludeTags) {
            if (!IsPointInsideRect(t.rect, fx, fy)) continue;
            const std::size_t idx = static_cast<std::size_t>(t.extraInt);
            if (idx < thumbnailFilterDraft_.excludeKeywords.size()) {
                thumbnailFilterDraft_.excludeKeywords.erase(
                    thumbnailFilterDraft_.excludeKeywords.begin() + static_cast<std::ptrdiff_t>(idx));
                LayoutThumbnailCustomFilterEdit();
                InvalidateImageViewport();
            }
            return true;
        }
        if (IsPointInsideRect(popup.advancedExtToggleRect, fx, fy)) {
            thumbnailFilterAdvancedExtExpanded_ = !thumbnailFilterAdvancedExtExpanded_;
            LayoutThumbnailCustomFilterEdit();
            InvalidateImageViewport();
            return true;
        }
        for (const auto& ex : popup.exactExtChips) {
            if (!IsPointInsideRect(ex.rect, fx, fy)) continue;
            const auto presentExts = ThumbnailPresentExactExtensions();
            const std::size_t idx = static_cast<std::size_t>(ex.extraInt);
            if (idx < presentExts.size()) {
                const std::wstring& target = presentExts[idx];
                auto found = std::find_if(thumbnailFilterDraft_.exactExtensions.begin(),
                    thumbnailFilterDraft_.exactExtensions.end(),
                    [&](const std::wstring& item) { return _wcsicmp(item.c_str(), target.c_str()) == 0; });
                if (found != thumbnailFilterDraft_.exactExtensions.end()) {
                    thumbnailFilterDraft_.exactExtensions.erase(found);
                } else {
                    thumbnailFilterDraft_.exactExtensions.push_back(target);
                }
                LayoutThumbnailCustomFilterEdit();
                InvalidateImageViewport();
            }
            return true;
        }
        UINT command = 0u;
        for (const auto& slot : popup.chips) {
            if (IsPointInsideRect(slot.rect, fx, fy)) { command = slot.command; break; }
        }
        if (!command) {
            for (const auto& o : popup.orientChips) {
                if (IsPointInsideRect(o.rect, fx, fy)) { command = o.command; break; }
            }
        }
        if (command) {
            ApplyThumbnailFilterCommandToState(command, thumbnailFilterDraft_, thumbnailFilterDraftTimeUseCreated_, false);
            SyncThumbnailFilterPanelControlsFromDraft();
            LayoutThumbnailCustomFilterEdit();
            InvalidateImageViewport();
        }
        return true;
    }

    struct ThumbnailQuickFilterOption {
        UINT command = 0u;
        const wchar_t* label = nullptr;
    };

    void DrawThumbnailQuickFilterPanel(const NormalThumbnailBrowserChromeLayout& chrome, float progress) {
        if (thumbnailQuickFilterPopup_ == ThumbnailQuickFilterPopup::None ||
            chrome.popupPanel.right <= chrome.popupPanel.left) return;
        ID2D1SolidColorBrush* bg = GetCachedSolidColorBrush(D2D1::ColorF(0.988f,0.988f,0.988f,0.996f*progress));
        ID2D1SolidColorBrush* border = GetCachedSolidColorBrush(D2D1::ColorF(0.46f,0.46f,0.46f,0.28f*progress));
        ID2D1SolidColorBrush* hairline = GetCachedSolidColorBrush(D2D1::ColorF(0.46f,0.46f,0.46f,0.16f*progress));
        ID2D1SolidColorBrush* text = GetCachedSolidColorBrush(D2D1::ColorF(0.20f,0.20f,0.20f,0.94f*progress));
        ID2D1SolidColorBrush* muted = GetCachedSolidColorBrush(D2D1::ColorF(0.38f,0.38f,0.38f,0.80f*progress));
        ID2D1SolidColorBrush* active = GetCachedSolidColorBrush(D2D1::ColorF(0.965f,0.90f,0.82f,0.98f*progress));
        ID2D1SolidColorBrush* hover = GetCachedSolidColorBrush(D2D1::ColorF(0.91f,0.92f,0.93f,0.92f*progress));
        ID2D1SolidColorBrush* accent = GetCachedSolidColorBrush(D2D1::ColorF(0.75f,0.47f,0.20f,0.98f*progress));

        DrawFloatingPanelShadow(chrome.popupPanel, 10.0f, progress);
        if (bg) renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(chrome.popupPanel, UiF(10), UiF(10)), bg);
        if (border) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(chrome.popupPanel, UiF(10), UiF(10)), border, UiF(1));

        const float pad = UiF(8.0f);
        const float headerH = UiF(28.0f);
        const float rowH = UiF(28.0f);
        const wchar_t* heading = L"按创建时间过滤";
        const wchar_t* jumpLabel = L"自定义日期...";
        std::vector<ThumbnailQuickFilterOption> options;
        if (thumbnailQuickFilterPopup_ == ThumbnailQuickFilterPopup::Time) {
            options = {
                {ThumbnailFilterCreatedAny, L"不限时间"},
                {ThumbnailFilterCreated1, L"最近一天"},
                {ThumbnailFilterCreated7, L"最近一周"},
                {ThumbnailFilterCreated30, L"最近一月"},
                {ThumbnailFilterCreated365, L"最近一年"}
            };
        } else if (thumbnailQuickFilterPopup_ == ThumbnailQuickFilterPopup::Size) {
            heading = L"按大小过滤";
            jumpLabel = L"自定义区间...";
            options = {
                {ThumbnailFilterSizeAny, L"不限大小"},
                {ThumbnailFilterSizeLt1, L"1 MB 以下"},
                {ThumbnailFilterSize1to10, L"1 – 10 MB"},
                {ThumbnailFilterSize10to50, L"10 – 50 MB"},
                {ThumbnailFilterSizeGt50, L"50 MB 以上"}
            };
        } else {
            heading = L"按分辨率过滤";
            jumpLabel = L"自定义宽高...";
            options = {
                {ThumbnailFilterResAny, L"不限分辨率"},
                {ThumbnailFilterResLt05k, L"小于 0.5K"},
                {ThumbnailFilterResLt1k, L"小于 1K"},
                {ThumbnailFilterResLt2k, L"小于 2K"},
                {ThumbnailFilterResLt4k, L"小于 4K"},
                {ThumbnailFilterResGe4k, L"4K 及以上"}
            };
        }

        float y = chrome.popupPanel.top + UiF(6.0f);
        DrawThumbnailText(heading, D2D1::RectF(chrome.popupPanel.left + UiF(12.0f), y,
            chrome.popupPanel.right - UiF(12.0f), y + headerH), text);
        y += headerH;
        if (hairline) renderTarget_->DrawLine(D2D1::Point2F(chrome.popupPanel.left + pad, y),
            D2D1::Point2F(chrome.popupPanel.right - pad, y), hairline, UiF(1.0f));
        y += UiF(4.0f);

        for (const auto& opt : options) {
            const D2D1_RECT_F row = D2D1::RectF(chrome.popupPanel.left + pad, y, chrome.popupPanel.right - pad, y + rowH - UiF(2.0f));
            bool optActive = ThumbnailFilterCommandActive(opt.command);
            if (opt.command == ThumbnailFilterCreatedAny) {
                optActive = !ThumbnailQuickTimeActive();
            }
            if (optActive && active) {
                renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(row, UiF(6), UiF(6)), active);
            } else if (ThumbnailPopupHovered(row) && hover) {
                renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(row, UiF(6), UiF(6)), hover);
            }
            DrawThumbnailText(opt.label, D2D1::RectF(row.left + UiF(8.0f), row.top, row.right - UiF(24.0f), row.bottom),
                optActive && accent ? accent : text);
            if (optActive) {
                DrawThumbnailText(L"✓", D2D1::RectF(row.right - UiF(22.0f), row.top, row.right - UiF(6.0f), row.bottom),
                    accent ? accent : text, DWRITE_TEXT_ALIGNMENT_CENTER);
            }
            y += rowH;
        }

        if (hairline) renderTarget_->DrawLine(D2D1::Point2F(chrome.popupPanel.left + pad, y + UiF(2.0f)),
            D2D1::Point2F(chrome.popupPanel.right - pad, y + UiF(2.0f)), hairline, UiF(1.0f));
        const D2D1_RECT_F jumpRow = D2D1::RectF(chrome.popupPanel.left + pad, y + UiF(5.0f),
            chrome.popupPanel.right - pad, y + UiF(5.0f) + rowH);
        if (ThumbnailPopupHovered(jumpRow) && hover) {
            renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(jumpRow, UiF(6), UiF(6)), hover);
        }
        DrawThumbnailText(jumpLabel, D2D1::RectF(jumpRow.left + UiF(8.0f), jumpRow.top, jumpRow.right - UiF(8.0f), jumpRow.bottom),
            ThumbnailPopupHovered(jumpRow) && accent ? accent : muted);

        SafeRelease(accent); SafeRelease(hover); SafeRelease(active); SafeRelease(muted);
        SafeRelease(text); SafeRelease(hairline); SafeRelease(border); SafeRelease(bg);
    }

    bool HandleThumbnailQuickFilterPanelClick(const NormalThumbnailBrowserChromeLayout& chrome, int x, int y) {
        if (thumbnailQuickFilterPopup_ == ThumbnailQuickFilterPopup::None ||
            !IsPointInsideRect(chrome.popupPanel, static_cast<float>(x), static_cast<float>(y))) return false;
        const float pad = UiF(8.0f);
        const float headerH = UiF(28.0f);
        const float rowH = UiF(28.0f);
        std::vector<UINT> commands;
        if (thumbnailQuickFilterPopup_ == ThumbnailQuickFilterPopup::Time) {
            commands = {ThumbnailFilterCreatedAny, ThumbnailFilterCreated1, ThumbnailFilterCreated7, ThumbnailFilterCreated30, ThumbnailFilterCreated365};
        } else if (thumbnailQuickFilterPopup_ == ThumbnailQuickFilterPopup::Size) {
            commands = {ThumbnailFilterSizeAny, ThumbnailFilterSizeLt1, ThumbnailFilterSize1to10, ThumbnailFilterSize10to50, ThumbnailFilterSizeGt50};
        } else {
            commands = {ThumbnailFilterResAny, ThumbnailFilterResLt05k, ThumbnailFilterResLt1k, ThumbnailFilterResLt2k, ThumbnailFilterResLt4k, ThumbnailFilterResGe4k};
        }
        float py = chrome.popupPanel.top + UiF(6.0f) + headerH + UiF(4.0f);
        const float fx = static_cast<float>(x);
        const float fy = static_cast<float>(y);
        for (const UINT cmd : commands) {
            const D2D1_RECT_F row = D2D1::RectF(chrome.popupPanel.left + pad, py, chrome.popupPanel.right - pad, py + rowH - UiF(2.0f));
            if (IsPointInsideRect(row, fx, fy)) {
                if (cmd == ThumbnailFilterCreatedAny) {
                    auto& f = folderBrowse_.ThumbnailFilter();
                    f.createdWithinDays = f.modifiedWithinDays = 0;
                    f.createdAfterFileTime = f.createdBeforeFileTime = 0u;
                    f.modifiedAfterFileTime = f.modifiedBeforeFileTime = 0u;
                    ApplyThumbnailFilterMutation();
                } else if (cmd == ThumbnailFilterCreated1 || cmd == ThumbnailFilterCreated7 ||
                           cmd == ThumbnailFilterCreated30 || cmd == ThumbnailFilterCreated365) {
                    auto& f = folderBrowse_.ThumbnailFilter();
                    f.modifiedWithinDays = 0;
                    f.createdAfterFileTime = f.createdBeforeFileTime = 0u;
                    f.modifiedAfterFileTime = f.modifiedBeforeFileTime = 0u;
                    ApplyThumbnailFilterCommand(cmd);
                } else {
                    ApplyThumbnailFilterCommand(cmd);
                }
                CloseThumbnailPopupPanels(true);
                return true;
            }
            py += rowH;
        }
        const D2D1_RECT_F jumpRow = D2D1::RectF(chrome.popupPanel.left + pad, py + UiF(5.0f),
            chrome.popupPanel.right - pad, py + UiF(5.0f) + rowH);
        if (IsPointInsideRect(jumpRow, fx, fy)) {
            const auto fromKind = thumbnailQuickFilterPopup_;
            CloseThumbnailPopupPanels(false);
            EnsureThumbnailCustomFilterEdit();
            OpenThumbnailFilterPanelWithDraft(fromKind == ThumbnailQuickFilterPopup::Time);
            LayoutThumbnailSearchEdit();
            if (fromKind == ThumbnailQuickFilterPopup::Time && thumbnailFilterDateStartEdit_) SetFocus(thumbnailFilterDateStartEdit_);
            else if (fromKind == ThumbnailQuickFilterPopup::Size && thumbnailFilterSizeMinEdit_) SetFocus(thumbnailFilterSizeMinEdit_);
            else if (fromKind == ThumbnailQuickFilterPopup::Resolution && thumbnailFilterMinWidthEdit_) SetFocus(thumbnailFilterMinWidthEdit_);
            InvalidateImageViewport();
            return true;
        }
        return true;
    }

    struct ThumbnailSortVisualChoice {
        const wchar_t* label;
        fasticc::ThumbnailSortMode ascending;
        fasticc::ThumbnailSortMode descending;
        bool supportsDirection;
    };

    static constexpr std::array<ThumbnailSortVisualChoice,10> kThumbnailSortVisualChoices{{
        {L"文件夹顺序", fasticc::ThumbnailSortMode::Explorer, fasticc::ThumbnailSortMode::Explorer, false},
        {L"名称", fasticc::ThumbnailSortMode::NameAscending, fasticc::ThumbnailSortMode::NameDescending, true},
        {L"创建时间", fasticc::ThumbnailSortMode::CreatedAscending, fasticc::ThumbnailSortMode::CreatedDescending, true},
        {L"修改时间", fasticc::ThumbnailSortMode::ModifiedAscending, fasticc::ThumbnailSortMode::ModifiedDescending, true},
        {L"文件大小", fasticc::ThumbnailSortMode::SizeAscending, fasticc::ThumbnailSortMode::SizeDescending, true},
        {L"总像素", fasticc::ThumbnailSortMode::PixelCountAscending, fasticc::ThumbnailSortMode::PixelCountDescending, true},
        {L"宽度", fasticc::ThumbnailSortMode::WidthAscending, fasticc::ThumbnailSortMode::WidthDescending, true},
        {L"高度", fasticc::ThumbnailSortMode::HeightAscending, fasticc::ThumbnailSortMode::HeightDescending, true},
        {L"宽高比", fasticc::ThumbnailSortMode::AspectRatioAscending, fasticc::ThumbnailSortMode::AspectRatioDescending, true},
        {L"文件类型", fasticc::ThumbnailSortMode::ExtensionAscending, fasticc::ThumbnailSortMode::ExtensionDescending, true},
    }};

    std::pair<int,bool> ThumbnailSortVisualState() const noexcept {
        const auto mode=folderBrowse_.ThumbnailSort();
        for(std::size_t i=0;i<kThumbnailSortVisualChoices.size();++i){
            const auto& choice=kThumbnailSortVisualChoices[i];
            if(mode==choice.ascending) return {static_cast<int>(i),true};
            if(mode==choice.descending) return {static_cast<int>(i),false};
        }
        return {0,true};
    }

    void SetThumbnailSortModeAndRefresh(fasticc::ThumbnailSortMode mode) {
        folderBrowse_.SetThumbnailSort(mode);
        settings_.thumbnailSortMode=static_cast<int>(folderBrowse_.ThumbnailSort());
        QueueSettingsSave();
        ApplyThumbnailFilterMutationImpl(true);
    }


    void SetThumbnailSortDirection(bool descending) {
        const auto state = ThumbnailSortVisualState();
        if (state.first < 0 || static_cast<std::size_t>(state.first) >= kThumbnailSortVisualChoices.size()) return;
        const auto& choice = kThumbnailSortVisualChoices[static_cast<std::size_t>(state.first)];
        if (!choice.supportsDirection) return;
        SetThumbnailSortModeAndRefresh(descending ? choice.descending : choice.ascending);
    }

    void DrawThumbnailSortPanel(const NormalThumbnailBrowserChromeLayout& chrome,float progress) {
        if(!normalThumbnailSortExpanded_ || chrome.popupPanel.right<=chrome.popupPanel.left) return;
        ID2D1SolidColorBrush* bg=GetCachedSolidColorBrush(D2D1::ColorF(0.988f,0.988f,0.988f,0.996f*progress));
        ID2D1SolidColorBrush* border=GetCachedSolidColorBrush(D2D1::ColorF(0.46f,0.46f,0.46f,0.28f*progress));
        ID2D1SolidColorBrush* text=GetCachedSolidColorBrush(D2D1::ColorF(0.20f,0.20f,0.20f,0.94f*progress));
        ID2D1SolidColorBrush* active=GetCachedSolidColorBrush(D2D1::ColorF(0.965f,0.90f,0.82f,0.98f*progress));
        ID2D1SolidColorBrush* hover=GetCachedSolidColorBrush(D2D1::ColorF(0.91f,0.92f,0.93f,0.92f*progress));
        ID2D1SolidColorBrush* accent=GetCachedSolidColorBrush(D2D1::ColorF(0.75f,0.47f,0.20f,0.98f*progress));
        ID2D1SolidColorBrush* accentBorder=GetCachedSolidColorBrush(D2D1::ColorF(0.75f,0.47f,0.20f,0.42f*progress));
        DrawFloatingPanelShadow(chrome.popupPanel, 10.0f, progress);
        if(bg) renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(chrome.popupPanel,UiF(10),UiF(10)),bg);
        if(border) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(chrome.popupPanel,UiF(10),UiF(10)),border,UiF(1));
        const auto state=ThumbnailSortVisualState();
        const float pad=UiF(9), rowH=UiF(26);
        const D2D1_RECT_F clipRect = D2D1::RectF(chrome.popupPanel.left + UiF(2), chrome.popupPanel.top + UiF(4),
            chrome.popupPanel.right - UiF(2), std::max(chrome.popupPanel.top + UiF(4), chrome.popupPanel.bottom - UiF(4)));
        const float contentH = static_cast<float>(kThumbnailSortVisualChoices.size()) * rowH + pad * 2.0f;
        const float maxScroll = std::max(0.0f, contentH - (chrome.popupPanel.bottom - chrome.popupPanel.top));
        const float scroll = std::clamp(thumbnailSortPopupScrollOffset_, 0.0f, maxScroll);
        renderTarget_->PushAxisAlignedClip(clipRect, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        for(std::size_t i=0;i<kThumbnailSortVisualChoices.size();++i){
            const float top=chrome.popupPanel.top+pad+static_cast<float>(i)*rowH - scroll;
            const D2D1_RECT_F row=D2D1::RectF(chrome.popupPanel.left+pad,top,chrome.popupPanel.right-pad,top+rowH-UiF(1));
            if (row.bottom < clipRect.top || row.top > clipRect.bottom) continue;
            if(state.first==static_cast<int>(i) && active) {
                renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(row,UiF(5),UiF(5)),active);
                if(accentBorder) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(row,UiF(5),UiF(5)),accentBorder,UiF(1));
            }
            else if(ThumbnailPopupHovered(row)&&hover) renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(row,UiF(5),UiF(5)),hover);
            DrawThumbnailText(kThumbnailSortVisualChoices[i].label,D2D1::RectF(row.left+UiF(8),row.top,row.right-UiF(6),row.bottom),
                state.first==static_cast<int>(i)&&accent?accent:text);
        }
        renderTarget_->PopAxisAlignedClip();
        SafeRelease(accentBorder); SafeRelease(accent); SafeRelease(hover); SafeRelease(active); SafeRelease(text); SafeRelease(border); SafeRelease(bg);
    }

    bool HandleThumbnailSortPanelClick(const NormalThumbnailBrowserChromeLayout& chrome,int x,int y) {
        if(!normalThumbnailSortExpanded_ || !IsPointInsideRect(chrome.popupPanel,static_cast<float>(x),static_cast<float>(y))) return false;
        const float pad=UiF(9), rowH=UiF(26);
        const float contentH = static_cast<float>(kThumbnailSortVisualChoices.size()) * rowH + pad * 2.0f;
        const float maxScroll = std::max(0.0f, contentH - (chrome.popupPanel.bottom - chrome.popupPanel.top));
        const float scroll = std::clamp(thumbnailSortPopupScrollOffset_, 0.0f, maxScroll);
        const auto currentState = ThumbnailSortVisualState();
        const bool descending = ThumbnailSortDirectionDescending();
        for(std::size_t i=0;i<kThumbnailSortVisualChoices.size();++i){
            const float top=chrome.popupPanel.top+pad+static_cast<float>(i)*rowH - scroll;
            const D2D1_RECT_F row=D2D1::RectF(chrome.popupPanel.left+pad,top,chrome.popupPanel.right-pad,top+rowH-UiF(1));
            if(!IsPointInsideRect(row,static_cast<float>(x),static_cast<float>(y))) continue;
            const auto& choice=kThumbnailSortVisualChoices[i];
            const bool nextDescending = (currentState.first == static_cast<int>(i) && choice.supportsDirection)
                ? !descending
                : (currentState.first == 0 && choice.supportsDirection &&
                   i != 1u && i != 9u ? true : descending);
            normalThumbnailSortExpanded_ = false;
            thumbnailSortPopupScrollOffset_ = 0.0f;
            SetThumbnailSortModeAndRefresh(choice.supportsDirection && nextDescending ? choice.descending : choice.ascending);
            return true;
        }
        return true;
    }

    void DrawThumbnailBrowserChrome(
        const NormalThumbnailBrowserChromeLayout& chrome, int comparePane, float progress) {
        if (!renderTarget_ || chrome.canvas.right <= chrome.canvas.left) return;
        const bool compact = comparePane >= 0;
        const bool ownsExpandedChrome = !compact || thumbnailChromeActiveComparePane_ == comparePane;
        const bool compactChrome = compact && (chrome.canvas.right - chrome.canvas.left < UiF(520.0f));
        const float radius = UiF(compact ? 6.0f : 7.0f);
        const float sidebarProgress = ThumbnailSidebarVisibilityProgress();
        ID2D1SolidColorBrush* topBg = GetCachedSolidColorBrush(D2D1::ColorF(
            fasticc::UiPalette::kSurfacePanel.Rf(),
            fasticc::UiPalette::kSurfacePanel.Gf(),
            fasticc::UiPalette::kSurfacePanel.Bf(), 0.985f * progress));
        ID2D1SolidColorBrush* sideBg = GetCachedSolidColorBrush(D2D1::ColorF(
            fasticc::UiPalette::kSurfacePanel.Rf(),
            fasticc::UiPalette::kSurfacePanel.Gf(),
            fasticc::UiPalette::kSurfacePanel.Bf(), 0.985f * progress * std::max(0.2f, sidebarProgress)));
        ID2D1SolidColorBrush* buttonBg = GetCachedSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.95f * progress));
        ID2D1SolidColorBrush* buttonHover = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kBrandHoverFill, 0.96f * progress));
        ID2D1SolidColorBrush* buttonActive = GetCachedSolidColorBrush(D2D1::ColorF(
            fasticc::UiPalette::kToolSelectedFill.Rf(),
            fasticc::UiPalette::kToolSelectedFill.Gf(),
            fasticc::UiPalette::kToolSelectedFill.Bf(), 0.98f * progress));
        ID2D1SolidColorBrush* border = GetCachedSolidColorBrush(D2D1::ColorF(
            fasticc::UiPalette::kControlBorder.Rf(),
            fasticc::UiPalette::kControlBorder.Gf(),
            fasticc::UiPalette::kControlBorder.Bf(), 0.90f * progress));
        ID2D1SolidColorBrush* text = GetCachedSolidColorBrush(D2D1::ColorF(
            fasticc::UiPalette::kTextPrimary.Rf(),
            fasticc::UiPalette::kTextPrimary.Gf(),
            fasticc::UiPalette::kTextPrimary.Bf(), 0.96f * progress));
        ID2D1SolidColorBrush* muted = GetCachedSolidColorBrush(D2D1::ColorF(
            fasticc::UiPalette::kTextMuted.Rf(),
            fasticc::UiPalette::kTextMuted.Gf(),
            fasticc::UiPalette::kTextMuted.Bf(), 0.92f * progress));
        ID2D1SolidColorBrush* accent = GetCachedSolidColorBrush(D2D1::ColorF(
            fasticc::UiPalette::kToolSelectedText.Rf(),
            fasticc::UiPalette::kToolSelectedText.Gf(),
            fasticc::UiPalette::kToolSelectedText.Bf(), 0.98f * progress));
        ID2D1SolidColorBrush* infoBg = GetCachedSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f * progress));
        if (topBg) {
            renderTarget_->FillRectangle(chrome.topBar, topBg);
            if (compact && chrome.pickerHeader.bottom > chrome.pickerHeader.top)
                renderTarget_->FillRectangle(chrome.pickerHeader, topBg);
        }
        if (compact && chrome.pickerHeader.bottom > chrome.pickerHeader.top) {
            const D2D1_RECT_F titleRect = D2D1::RectF(
                chrome.pickerHeader.left + UiF(10.0f), chrome.pickerHeader.top,
                std::max(chrome.pickerHeader.left + UiF(12.0f), chrome.pickerCloseButton.left - UiF(8.0f)),
                chrome.pickerHeader.bottom);
            DrawThumbnailText(chrome.pickerTitle, titleRect, text);
            ID2D1Brush* closeFill = ThumbnailChromeHovered(chrome.pickerCloseButton)
                ? static_cast<ID2D1Brush*>(buttonHover) : static_cast<ID2D1Brush*>(buttonBg);
            if (closeFill) renderTarget_->FillRoundedRectangle(
                D2D1::RoundedRect(chrome.pickerCloseButton, UiF(5.0f), UiF(5.0f)), closeFill);
            if (border) renderTarget_->DrawRoundedRectangle(
                D2D1::RoundedRect(chrome.pickerCloseButton, UiF(5.0f), UiF(5.0f)), border, UiF(1.0f));
            DrawThumbnailSearchClearIcon(chrome.pickerCloseButton, muted);
        }
        if (sideBg && chrome.sidebar.right > chrome.sidebar.left) renderTarget_->FillRectangle(chrome.sidebar, sideBg);
        if (border) {
            if (compact && chrome.pickerHeader.bottom > chrome.pickerHeader.top) {
                renderTarget_->DrawLine(D2D1::Point2F(chrome.pickerHeader.left, chrome.pickerHeader.bottom - UiF(0.5f)),
                    D2D1::Point2F(chrome.pickerHeader.right, chrome.pickerHeader.bottom - UiF(0.5f)), border, UiF(1.0f));
            }
            renderTarget_->DrawLine(D2D1::Point2F(chrome.topBar.left, chrome.topBar.bottom - UiF(0.5f)),
                D2D1::Point2F(chrome.topBar.right, chrome.topBar.bottom - UiF(0.5f)), border, UiF(1.0f));
            if (chrome.sidebar.right > chrome.sidebar.left) {
                renderTarget_->DrawLine(D2D1::Point2F(chrome.sidebar.right - UiF(0.5f), chrome.sidebar.top),
                    D2D1::Point2F(chrome.sidebar.right - UiF(0.5f), chrome.sidebar.bottom), border, UiF(1.0f));
            }
        }

        DrawThumbnailNavIconButton(chrome.backButton, 0, folderBrowse_.ThumbnailCanGoBack(), progress);
        DrawThumbnailNavIconButton(chrome.forwardButton, 1, folderBrowse_.ThumbnailCanGoForward(), progress);
        DrawThumbnailNavIconButton(chrome.refreshButton, 2, true, progress);
        if (chrome.addressBar.right > chrome.addressBar.left) {
            if (buttonBg) renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(chrome.addressBar, radius, radius), buttonBg);
            if (border) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(chrome.addressBar, radius, radius), border, UiF(1));
            DrawThumbnailAddressText(ThumbnailCommittedDirectory(), D2D1::RectF(
                chrome.addressBar.left + UiF(compact ? 8.0f : 10.0f), chrome.addressBar.top,
                chrome.addressBar.right - UiF(compact ? 6.0f : 8.0f), chrome.addressBar.bottom), text);
        }
        // Search is one integrated control: the native edit occupies the left
        // content area and the magnifier is a hit target inside the same rounded box.
        if (chrome.searchField.right > chrome.searchField.left) {
            ID2D1SolidColorBrush* searchBg = GetCachedSolidColorBrush(ThumbnailSearchApplied()
                ? PaletteColor(fasticc::UiPalette::kBrandLightFill, 0.98f * progress)
                : PaletteColor(fasticc::UiPalette::kSurfaceCard, 0.98f * progress));
            if (searchBg) renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(chrome.searchField, radius, radius), searchBg);
            if (border) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(chrome.searchField, radius, radius), border, UiF(1));
            DrawThumbnailSearchScopeSwitch(chrome.searchRecursiveToggle,
                thumbnailSearchIncludeSubfoldersDraft_, progress, chrome.searchScopeLabel);
            if (!thumbnailSearchDraftQuery_.empty()) {
                if (ThumbnailChromeHovered(chrome.searchClearButton) && buttonHover)
                    renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(chrome.searchClearButton, UiF(compact ? 4.0f : 5.0f), UiF(compact ? 4.0f : 5.0f)), buttonHover);
                DrawThumbnailSearchClearIcon(chrome.searchClearButton, muted);
            }
            if (ThumbnailChromeHovered(chrome.searchButton) && buttonHover)
                renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(chrome.searchButton, UiF(compact ? 5.0f : 6.0f), UiF(compact ? 5.0f : 6.0f)), buttonHover);
            DrawThumbnailSearchIcon(chrome.searchButton, muted);
            SafeRelease(searchBg);
        }

        const int filterCount = ThumbnailActiveFilterCount();
        if (chrome.showQuickFilterPills) {
            DrawThumbnailDropdownButton(chrome.quickTimeButton,
                chrome.quickTimeLabel.empty() ? L"不限时间" : chrome.quickTimeLabel,
                -1, ThumbnailQuickTimeActive(),
                thumbnailQuickFilterPopup_ == ThumbnailQuickFilterPopup::Time && ownsExpandedChrome, radius, progress);
            DrawThumbnailDropdownButton(chrome.quickSizeButton,
                chrome.quickSizeLabel.empty() ? L"不限大小" : chrome.quickSizeLabel,
                -1, ThumbnailQuickSizeActive(),
                thumbnailQuickFilterPopup_ == ThumbnailQuickFilterPopup::Size && ownsExpandedChrome, radius, progress);
            DrawThumbnailDropdownButton(chrome.quickResButton,
                chrome.quickResLabel.empty() ? L"不限分辨率" : chrome.quickResLabel,
                -1, ThumbnailQuickResActive(),
                thumbnailQuickFilterPopup_ == ThumbnailQuickFilterPopup::Resolution && ownsExpandedChrome, radius, progress);
        }
        DrawThumbnailDropdownButton(chrome.filterButton,
            chrome.filterLabel.empty() ? (filterCount ? (compactChrome ? L"筛选·" + std::to_wstring(filterCount) : L"筛选 · " + std::to_wstring(filterCount)) : L"筛选") : chrome.filterLabel,
            0, filterCount > 0, normalThumbnailFilterExpanded_ && ownsExpandedChrome, radius, progress);
        if (filterCount > 0 && chrome.filterResetButton.right > chrome.filterResetButton.left) {
            ID2D1Brush* resetFill = ThumbnailChromeHovered(chrome.filterResetButton)
                ? static_cast<ID2D1Brush*>(buttonHover) : static_cast<ID2D1Brush*>(buttonBg);
            if (resetFill) renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(chrome.filterResetButton, radius, radius), resetFill);
            if (border) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(chrome.filterResetButton, radius, radius), border, UiF(1.0f));
            DrawThumbnailText(chrome.filterResetLabel.empty() ? L"重置" : chrome.filterResetLabel,
                chrome.filterResetButton, text, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        const bool similarityOn = folderBrowse_.ThumbnailFilter().similarityEnabled;
        DrawThumbnailDropdownButton(chrome.sortButton,
            chrome.sortLabel.empty() ? (compact ? ThumbnailCompactSortLabel(compactChrome) : ThumbnailSortLabel()) : chrome.sortLabel,
            1, !similarityOn && folderBrowse_.ThumbnailSort() != fasticc::ThumbnailSortMode::Explorer,
            normalThumbnailSortExpanded_ && ownsExpandedChrome, radius, progress, !similarityOn);
        const bool sortDirectionEnabled = !similarityOn && ThumbnailSortSupportsDirection();
        const bool sortDescending = ThumbnailSortDirectionDescending();
        DrawThumbnailSortDirectionGroup(chrome.sortAscendingButton, chrome.sortDescendingButton,
            sortDirectionEnabled, sortDescending, radius, progress);
        // Similarity is a switch, not another menu button.
        if (chrome.similarityButton.right > chrome.similarityButton.left) {
            if (ID2D1Brush* similarityFill = ThumbnailChromeHovered(chrome.similarityButton)
                    ? static_cast<ID2D1Brush*>(buttonHover) : static_cast<ID2D1Brush*>(buttonBg)) {
                renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(chrome.similarityButton, radius, radius), similarityFill);
            }
            if (border) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(chrome.similarityButton, radius, radius), border, UiF(1));
            const float simPadL = UiF(compact ? 6.0f : 8.0f);
            const float simLabelRightInset = UiF(compact ? 31.0f : 44.0f);
            const std::wstring fallbackSimLabel = compact ? (compactChrome ? L"相似" : L"相似度") : L"相似度匹配";
            DrawThumbnailText(chrome.similarityLabel.empty() ? fallbackSimLabel : chrome.similarityLabel,
                D2D1::RectF(chrome.similarityButton.left + simPadL, chrome.similarityButton.top,
                    chrome.similarityButton.right - simLabelRightInset, chrome.similarityButton.bottom),
                text, DWRITE_TEXT_ALIGNMENT_LEADING);
            const D2D1_RECT_F switchTrack = D2D1::RectF(
                chrome.similarityButton.right - UiF(compact ? 28.0f : 39.0f), chrome.similarityButton.top + UiF(6.0f),
                chrome.similarityButton.right - UiF(compact ? 4.0f : 7.0f), chrome.similarityButton.bottom - UiF(6.0f));
            DrawThumbnailSwitchTrack(switchTrack, similarityOn, ThumbnailChromeHovered(chrome.similarityButton), progress);
        }
        const bool compareReady = normalThumbnailSelection_.size() >= 2u;
        if (chrome.compareButton.right > chrome.compareButton.left) {
            ID2D1Brush* compareFill = compareReady && ThumbnailChromeHovered(chrome.compareButton)
                ? static_cast<ID2D1Brush*>(buttonHover) : static_cast<ID2D1Brush*>(buttonBg);
            if (compareFill) renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(chrome.compareButton, radius, radius), compareFill);
            if (border) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(chrome.compareButton, radius, radius), border, UiF(1.0f));
            const std::wstring fallbackCompareLabel = compact ? (compactChrome ? L"追加" : L"追加对比") : L"对比";
            DrawThumbnailText(chrome.compareLabel.empty() ? fallbackCompareLabel : chrome.compareLabel,
                chrome.compareButton, compareReady ? text : muted, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        if (chrome.collageButton.right > chrome.collageButton.left) {
            ID2D1Brush* collageFill = compareReady && ThumbnailChromeHovered(chrome.collageButton)
                ? static_cast<ID2D1Brush*>(buttonHover) : static_cast<ID2D1Brush*>(buttonBg);
            if (collageFill) renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(chrome.collageButton, radius, radius), collageFill);
            if (border) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(chrome.collageButton, radius, radius), border, UiF(1.0f));
            DrawThumbnailText(chrome.collageLabel.empty() ? L"拼合" : chrome.collageLabel,
                chrome.collageButton, compareReady ? text : muted, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        DrawThumbnailSizePresetGroup(chrome.sizeLargeButton, chrome.sizeMediumButton, chrome.sizeSmallButton,
            radius, progress);
        if (!chrome.resultCountLabel.empty() && chrome.resultCountRect.right > chrome.resultCountRect.left) {
            DrawThumbnailText(chrome.resultCountLabel, chrome.resultCountRect, muted, DWRITE_TEXT_ALIGNMENT_TRAILING);
        }

        // The sidebar handle sits at the vertical centre and follows the panel during the slide.
        const float toggleRadius = UiF(compact ? 7.0f : 8.0f);
        if (ID2D1Brush* toggleFill = ThumbnailChromeHovered(chrome.sidebarToggle)
                ? static_cast<ID2D1Brush*>(buttonHover) : static_cast<ID2D1Brush*>(buttonBg)) {
            renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(chrome.sidebarToggle, toggleRadius, toggleRadius), toggleFill);
        }
        if (border) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(chrome.sidebarToggle, toggleRadius, toggleRadius), border, UiF(1));
        DrawThumbnailText(settings_.thumbnailSidebarExpanded ? L"‹" : L"›", chrome.sidebarToggle, muted, DWRITE_TEXT_ALIGNMENT_CENTER);

        if (sidebarProgress > 0.35f && chrome.sidebar.right - chrome.sidebar.left > UiF(140.0f)) {
            const float row = UiF(compact ? 23.0f : 26.0f);
            float cursor = chrome.sidebar.top + UiF(compact ? 6.0f : 8.0f);
            const float headingPadL = UiF(compact ? 10.0f : 14.0f);
            const float headingPadR = UiF(compact ? 8.0f : 12.0f);
            const float sectionGap = UiF(compact ? 5.0f : 8.0f);
            const float rowRadius = UiF(compact ? 4.0f : 5.0f);
            const std::wstring infoPath = ThumbnailBrowserSidebarInfoPath(comparePane);
            const float infoCardHeight = ThumbnailSidebarInfoCardHeightForLayout(chrome, compact, infoPath);
            const std::size_t sectionLimit = ThumbnailSidebarFavoriteRowLimitForLayout(chrome, compact, infoCardHeight);
            const auto favorites = ThumbnailSidebarFavoriteRows(sectionLimit);
            const auto recent = ThumbnailSidebarRecentRows(sectionLimit);
            const std::size_t treeCapacity = ThumbnailSidebarTreeRowCapacityForLayout(
                chrome, compact, favorites.size(), recent.size(), infoCardHeight);
            const auto treeRows = VisibleThumbnailSidebarTreeRows(treeCapacity);

            const auto hoverRow = [&](const D2D1_RECT_F& rect) {
                if (ThumbnailChromeHovered(rect) && buttonHover)
                    renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(rect, rowRadius, rowRadius), buttonHover);
            };
            const auto drawSidebarFolderRow = [&](const std::wstring& path) {
                const D2D1_RECT_F rowRect = D2D1::RectF(
                    chrome.sidebar.left + UiF(compact ? 7.0f : 12.0f), cursor,
                    chrome.sidebar.right - UiF(compact ? 7.0f : 10.0f), cursor + row);
                const bool current = SamePath(path, ThumbnailCommittedDirectory());
                if (current && buttonActive) renderTarget_->FillRoundedRectangle(
                    D2D1::RoundedRect(rowRect, rowRadius, rowRadius), buttonActive);
                else hoverRow(rowRect);
                const D2D1_RECT_F folderSlot = D2D1::RectF(
                    rowRect.left + UiF(compact ? 4.0f : 3.0f), rowRect.top,
                    rowRect.left + UiF(compact ? 22.0f : 23.0f), rowRect.bottom);
                DrawThumbnailSidebarFolderIcon(folderSlot, progress);
                std::wstring name = std::filesystem::path(path).filename().wstring();
                if (name.empty()) name = path;
                DrawThumbnailText(name, D2D1::RectF(folderSlot.right + UiF(compact ? 3.0f : 4.0f), rowRect.top, rowRect.right - UiF(2.0f), rowRect.bottom), current && accent ? accent : text);
                cursor += row;
            };

            const bool showFavoritesSection = !compact || !favorites.empty();
            const bool showRecentSection = !compact || !recent.empty();
            if (showFavoritesSection) {
                DrawThumbnailText(L"常用文件夹", D2D1::RectF(chrome.sidebar.left + headingPadL, cursor, chrome.sidebar.right - headingPadR, cursor + row), muted);
                cursor += row;
                for (const auto& favorite : favorites) drawSidebarFolderRow(favorite);
                cursor += sectionGap;
            }
            if (showRecentSection) {
                DrawThumbnailText(L"最近文件夹", D2D1::RectF(chrome.sidebar.left + headingPadL, cursor, chrome.sidebar.right - headingPadR, cursor + row), muted);
                cursor += row;
                for (const auto& recentFolder : recent) drawSidebarFolderRow(recentFolder);
                cursor += sectionGap;
            }
            DrawThumbnailText(L"文件夹", D2D1::RectF(chrome.sidebar.left + headingPadL, cursor, chrome.sidebar.right - headingPadR, cursor + row), muted);
            cursor += row;
            for (const auto& treeRow : treeRows) {
                std::wstring name = std::filesystem::path(treeRow.path).filename().wstring();
                if (name.empty()) name = treeRow.path;
                const float indent = UiF(compact ? 10.0f : 13.0f) *
                    static_cast<float>(std::min<std::size_t>(treeRow.depth, compact ? 4u : 5u));
                const D2D1_RECT_F rowRect = D2D1::RectF(
                    chrome.sidebar.left + UiF(compact ? 7.0f : 8.0f), cursor,
                    chrome.sidebar.right - UiF(compact ? 7.0f : 10.0f), cursor + row);
                if (treeRow.current && buttonActive) renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(rowRect, rowRadius, rowRadius), buttonActive);
                else hoverRow(rowRect);
                const float contentLeft = rowRect.left + UiF(compact ? 2.0f : 5.0f) + indent;
                const D2D1_RECT_F chevron = D2D1::RectF(contentLeft, rowRect.top, contentLeft + UiF(compact ? 16.0f : 14.0f), rowRect.bottom);
                const D2D1_RECT_F folderSlot = D2D1::RectF(
                    chevron.right + UiF(compact ? 0.0f : 1.0f), rowRect.top,
                    chevron.right + UiF(compact ? 18.0f : 20.0f), rowRect.bottom);
                if (!compact && treeRow.depth > 0 && border) {
                    const float guideX = contentLeft - UiF(5.0f);
                    renderTarget_->DrawLine(D2D1::Point2F(guideX, rowRect.top), D2D1::Point2F(guideX, rowRect.bottom), border, UiF(0.8f));
                }
                if (treeRow.canExpand) DrawThumbnailSidebarChevron(chevron, treeRow.expanded, muted);
                DrawThumbnailSidebarFolderIcon(folderSlot, progress);
                DrawThumbnailText(name, D2D1::RectF(folderSlot.right + UiF(compact ? 3.0f : 4.0f), rowRect.top, rowRect.right - UiF(2.0f), rowRect.bottom),
                    treeRow.current && accent ? accent : text);
                cursor += row;
            }

            // Original/current image information stays pinned to the lower-left instead of moving with folder rows.
            const float cardHeight = infoCardHeight;
            if (cardHeight > 0.0f) {
                const float cardMargin = UiF(compact ? 9.0f : 12.0f);
                const float cardRadius = UiF(compact ? 8.0f : 9.0f);
                const D2D1_RECT_F card = D2D1::RectF(
                    chrome.sidebar.left + cardMargin, chrome.sidebarContent.bottom - cardHeight - cardMargin,
                    chrome.sidebar.right - cardMargin, chrome.sidebarContent.bottom - cardMargin);
                if (infoBg) renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(card, cardRadius, cardRadius), infoBg);
                if (border) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(card, cardRadius, cardRadius), border, UiF(1));
                std::shared_ptr<DecodedImage> preferredImage;
                if (compact && comparePane < ComparePaneCount()) {
                    const std::size_t storageIndex = CompareStorageIndexForPane(comparePane);
                    if (storageIndex < compareSession_.PaneImage().size()) preferredImage = compareSession_.PaneImage()[storageIndex];
                }
                if (compact && cardHeight < UiF(100.0f)) {
                    DrawThumbnailAddressText(ThumbnailFilename(infoPath),
                        D2D1::RectF(card.left + UiF(8), card.top + UiF(3), card.right - UiF(7), card.top + UiF(22)), text);
                    const auto dims = ThumbnailReferenceDimensions(infoPath, preferredImage);
                    std::uint64_t bytes = 0u;
                    if (const auto meta = folderBrowse_.FindThumbnailMetadata(infoPath)) bytes = meta->fileSize;
                    const std::wstring details = (dims.first && dims.second
                        ? std::to_wstring(dims.first) + L" × " + std::to_wstring(dims.second) : L"—") +
                        L" · " + (bytes ? FormatFileSize(bytes) : L"—");
                    DrawThumbnailAddressText(details,
                        D2D1::RectF(card.left + UiF(8), card.top + UiF(22), card.right - UiF(7), card.bottom - UiF(3)), muted);
                } else {
                    const float cardPad = UiF(compact ? 8.0f : 10.0f);
                    const bool selectedInfo = !compact && !similarityOn &&
                        normalThumbnailSelection_.size() == 1u &&
                        !SamePath(infoPath, CurrentSourcePath());
                    const std::wstring browsingSourcePath = CurrentSourcePath();
                    const float sourceLineHeight = selectedInfo ? UiF(16.0f) : 0.0f;
                    DrawThumbnailText(selectedInfo ? L"已选项目" : (similarityOn ? L"相似基准图" : L"原图信息"),
                        D2D1::RectF(card.left + cardPad, card.top + UiF(3), card.right - cardPad, card.top + UiF(compact ? 22.0f : 24.0f)), muted);
                    const D2D1_RECT_F imageBox = D2D1::RectF(
                        card.left + cardPad, card.top + UiF(compact ? 29.0f : 31.0f) + sourceLineHeight,
                        card.left + UiF(compact ? 62.0f : 68.0f),
                        std::min(card.bottom - UiF(compact ? 11.0f : 12.0f), card.top + UiF(compact ? 94.0f : 103.0f) + sourceLineHeight));
                    if (ID2D1Bitmap* reference = ThumbnailBitmapForPath(infoPath)) {
                        const D2D1_SIZE_U sz = reference->GetPixelSize();
                        const float aw = std::max(1.0f, imageBox.right - imageBox.left);
                        const float ah = std::max(1.0f, imageBox.bottom - imageBox.top);
                        const float fit = std::min(aw / std::max<UINT>(1u, sz.width), ah / std::max<UINT>(1u, sz.height));
                        const float dw = sz.width * fit, dh = sz.height * fit;
                        const float cx = (imageBox.left + imageBox.right) * 0.5f, cy = (imageBox.top + imageBox.bottom) * 0.5f;
                        DrawBitmapScaled(reference, D2D1::RectF(cx - dw * 0.5f, cy - dh * 0.5f, cx + dw * 0.5f, cy + dh * 0.5f),
                            progress, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
                    }
                    const float infoLeft = imageBox.right + cardPad;
                    const float filenameBottom = std::max(card.top + UiF(compact ? 62.0f : 67.0f), card.bottom - UiF(compact ? 58.0f : 50.0f));
                    DrawThumbnailInfoFilename(ThumbnailFilename(infoPath),
                        D2D1::RectF(infoLeft, card.top + UiF(compact ? 25.0f : (selectedInfo ? 44.0f : 27.0f)), card.right - UiF(compact ? 7.0f : 8.0f), filenameBottom), text, compact);
                    const auto dims = ThumbnailReferenceDimensions(infoPath, preferredImage);
                    const std::wstring dimensionText = dims.first && dims.second
                        ? std::to_wstring(dims.first) + L" × " + std::to_wstring(dims.second) : L"—";
                    std::uint64_t infoBytes = 0u;
                    if (const auto meta = folderBrowse_.FindThumbnailMetadata(infoPath)) infoBytes = meta->fileSize;
                    else if (!compact && !selectedInfo && currentSourceFileSizeKnown_) infoBytes = currentSourceFileSize_;
                    if (compact) {
                        DrawThumbnailText(dimensionText, D2D1::RectF(infoLeft, card.bottom - UiF(54), card.right - UiF(7), card.bottom - UiF(34)), text);
                        DrawThumbnailText(infoBytes ? FormatFileSize(infoBytes) : L"—", D2D1::RectF(infoLeft, card.bottom - UiF(34), card.right - UiF(7), card.bottom - UiF(14)), text);
                    } else {
                        const std::wstring detailLine = dimensionText + (infoBytes ? L"  ·  " + FormatFileSize(infoBytes) : L"");
                        if (selectedInfo) {
                            DrawThumbnailText(detailLine, D2D1::RectF(infoLeft, card.bottom - UiF(64), card.right - UiF(8), card.bottom - UiF(40)), text);
                            DrawThumbnailAddressText(L"浏览源图：" + ThumbnailFilename(browsingSourcePath),
                                D2D1::RectF(infoLeft, card.bottom - UiF(38), card.right - UiF(8), card.bottom - UiF(20)), muted);
                        } else {
                            DrawThumbnailText(detailLine, D2D1::RectF(infoLeft, card.bottom - UiF(46), card.right - UiF(8), card.bottom - UiF(22)), text);
                        }
                        if (similarityOn) {
                            const auto& source = NormalThumbnailBrowserSourceFiles();
                            const std::size_t ready = folderBrowse_.SimilarityReadyCount(source);
                            const float ratio = source.empty() ? 0.0f : std::clamp(static_cast<float>(ready) / static_cast<float>(source.size()), 0.0f, 1.0f);
                            const D2D1_RECT_F track = D2D1::RectF(infoLeft, card.bottom - UiF(13), card.right - UiF(9), card.bottom - UiF(9));
                            if (border) renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(track, UiF(2), UiF(2)), border);
                            if (accent && ratio > 0.0f) {
                                const D2D1_RECT_F fill = D2D1::RectF(track.left, track.top, track.left + (track.right - track.left) * ratio, track.bottom);
                                renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(fill, UiF(2), UiF(2)), accent);
                            }
                        }
                    }
                }
            }
        }

        if (ownsExpandedChrome) {
            DrawThumbnailFilterPanel(chrome, progress);
            DrawThumbnailQuickFilterPanel(chrome, progress);
            DrawThumbnailSortPanel(chrome, progress);
        }
        SafeRelease(infoBg); SafeRelease(accent); SafeRelease(muted); SafeRelease(text); SafeRelease(border); SafeRelease(buttonActive); SafeRelease(buttonHover); SafeRelease(buttonBg); SafeRelease(sideBg); SafeRelease(topBg);
    }

    void DrawNormalThumbnailBrowserChrome(float progress) {
        DrawThumbnailBrowserChrome(BuildNormalThumbnailBrowserChromeLayout(), -1, progress);
    }

    CompareEmptyPickerLayout BuildNormalThumbnailBrowserLayout(
        const D2D1_RECT_F& side, std::size_t candidateCount) {
        const float availableW = std::max(UiF(1.0f), side.right - side.left - UiF(36.0f));
        const ThumbnailGridStyle style = BuildAdaptiveThumbnailGridStyle(availableW, false);
        return BuildThumbnailGridLayout(
            side, candidateCount, normalThumbnailBrowserState_.scrollRow, style);
    }

    void InvalidateNormalThumbnailBrowserCandidateCache() noexcept {
        ++normalThumbnailCandidateRevision_;
        normalThumbnailBrowserCandidateIndices_.clear();
        normalThumbnailBrowserCandidateCacheDirty_ = true;
        compareEmptyPickerCandidateCacheDirty_.fill(true);
    }

    const std::vector<std::wstring>& NormalThumbnailBrowserSourceFiles() const noexcept {
        if (normalThumbnailRecursiveSearchActive_ && !folderBrowse_.ThumbnailFilter().filenameQuery.empty()) {
            return normalThumbnailRecursiveSearchFiles_;
        }
        return normalThumbnailBrowseOverrideActive_ ? normalThumbnailBrowseFiles_ : files_;
    }

    const std::vector<std::wstring>& ThumbnailBrowserChildFolders() const noexcept {
        // Search results contain files only; folders stay in the navigation tree.
        if (!folderBrowse_.ThumbnailFilter().filenameQuery.empty()) {
            static const std::vector<std::wstring> kNoSearchFolders;
            return kNoSearchFolders;
        }
        return normalThumbnailBrowseFolders_;
    }

    std::size_t NormalThumbnailBrowserDisplayItemCount() const {
        return ThumbnailBrowserChildFolders().size() + NormalThumbnailBrowserCandidateIndices().size();
    }

    std::pair<UINT, UINT> ThumbnailReferenceDimensions(const std::wstring& path,
                                                       const std::shared_ptr<DecodedImage>& preferred = {}) const {
        const auto fromImage = [](const std::shared_ptr<DecodedImage>& image) -> std::pair<UINT, UINT> {
            if (!image) return {0u, 0u};
            const UINT width = image->sourceWidth ? image->sourceWidth : image->width;
            const UINT height = image->sourceHeight ? image->sourceHeight : image->height;
            return {width, height};
        };
        if (preferred) {
            const auto dims = fromImage(preferred);
            if (dims.first && dims.second) return dims;
        }
        if (!path.empty() && currentImage_ && SamePath(path, CurrentSourcePath())) {
            const auto dims = fromImage(currentImage_);
            if (dims.first && dims.second) return dims;
        }
        if (const auto metadata = folderBrowse_.FindThumbnailMetadata(path);
            metadata && metadata->dimensionsKnown) {
            return {metadata->width, metadata->height};
        }
        return {0u, 0u};
    }

    static int ThumbnailNaturalPathCompare(const std::wstring& left, const std::wstring& right) noexcept {
        const std::wstring leftName = std::filesystem::path(left).filename().wstring();
        const std::wstring rightName = std::filesystem::path(right).filename().wstring();
        const int logical = StrCmpLogicalW(leftName.c_str(), rightName.c_str());
        return logical != 0 ? logical : _wcsicmp(left.c_str(), right.c_str());
    }

    bool ThumbnailMetadataPassesFilterState(const std::wstring& path, const fasticc::ThumbnailFilterState& filter) const {
        const std::wstring filename = ToLower(std::filesystem::path(path).filename().wstring());
        if (!filter.filenameQuery.empty() && filename.find(ToLower(filter.filenameQuery)) == std::wstring::npos) return false;
        for (const auto& kw : filter.excludeKeywords) {
            if (!kw.empty() && filename.find(ToLower(kw)) != std::wstring::npos) return false;
        }
        if (filter.typeMask != 0u) {
            const BrowseContentKind kind = BrowseContentKindForPath(path);
            const std::wstring ext = ToLower(std::filesystem::path(path).extension().wstring());
            bool matched = false;
            if ((filter.typeMask & fasticc::kThumbnailTypeMaskJpg) && fasticc::IsJpegFamilyExtension(ext)) matched = true;
            if ((filter.typeMask & fasticc::kThumbnailTypeMaskPng) && ext == L".png") matched = true;
            if ((filter.typeMask & fasticc::kThumbnailTypeMaskWebp) && ext == L".webp") matched = true;
            if ((filter.typeMask & fasticc::kThumbnailTypeMaskGif) && (ext == L".gif" || ext == L".apng")) matched = true;
            if ((filter.typeMask & fasticc::kThumbnailTypeMaskTiff) && (ext == L".tif" || ext == L".tiff")) matched = true;
            if ((filter.typeMask & fasticc::kThumbnailTypeMaskPsd) && fasticc::IsPsdExtension(ext)) matched = true;
            if ((filter.typeMask & fasticc::kThumbnailTypeMaskRaw) && IsRawExtension(path)) matched = true;
            if ((filter.typeMask & fasticc::kThumbnailTypeMaskHdr) && (ext == L".hdr" || ext == L".exr" || ext == L".pic")) matched = true;
            if ((filter.typeMask & fasticc::kThumbnailTypeMaskVec) && (ext == L".ai" || ext == L".svg")) matched = true;
            if ((filter.typeMask & fasticc::kThumbnailTypeMask3d) && kind == BrowseContentKind::Model3D) matched = true;
            if ((filter.typeMask & fasticc::kThumbnailTypeMaskPdf) && kind == BrowseContentKind::PdfDocument) matched = true;
            if (!matched) return false;
        }
        if (!filter.exactExtensions.empty()) {
            const std::wstring ext = ToLower(std::filesystem::path(path).extension().wstring());
            const bool matched = std::any_of(filter.exactExtensions.begin(), filter.exactExtensions.end(),
                [&](const std::wstring& wanted) { return _wcsicmp(ext.c_str(), wanted.c_str()) == 0; });
            if (!matched) return false;
        }
        if (!filter.extension.empty()) {
            const std::wstring extension = ToLower(std::filesystem::path(path).extension().wstring());
            const std::wstring wanted = ToLower(filter.extension);
            bool typeMatch = extension == wanted;
            if (wanted == L".jpg") typeMatch = fasticc::IsJpegFamilyExtension(extension);
            else if (wanted == L".psd") typeMatch = fasticc::IsPsdExtension(extension);
            else if (wanted == L".raw") typeMatch = IsRawExtension(path);
            if (!typeMatch) return false;
        }
        const auto metadata = folderBrowse_.FindThumbnailMetadata(path);
        if (!metadata) {
            return filter.createdWithinDays == 0 && filter.modifiedWithinDays == 0 &&
                filter.createdAfterFileTime == 0u && filter.createdBeforeFileTime == 0u &&
                filter.modifiedAfterFileTime == 0u && filter.modifiedBeforeFileTime == 0u &&
                filter.minimumBytes == 0u && filter.maximumBytes == 0u && filter.minimumWidth == 0u &&
                filter.maximumWidth == 0u && filter.minimumHeight == 0u && filter.maximumHeight == 0u &&
                filter.minimumLongEdge == 0u && filter.maximumLongEdge == 0u &&
                filter.minimumPixels == 0u && filter.maximumPixels == 0u &&
                filter.orientation == fasticc::ThumbnailOrientationFilter::Any && filter.aspectClass == 0;
        }
        const auto withinDays = [](std::uint64_t stamp, int days) {
            if (days <= 0) return true;
            if (stamp == 0u) return false;
            FILETIME nowFt{}; GetSystemTimeAsFileTime(&nowFt);
            ULARGE_INTEGER now{}; now.LowPart = nowFt.dwLowDateTime; now.HighPart = nowFt.dwHighDateTime;
            const std::uint64_t span = static_cast<std::uint64_t>(days) * 24ull * 60ull * 60ull * 10000000ull;
            return stamp <= now.QuadPart && now.QuadPart - stamp <= span;
        };
        if (!withinDays(metadata->created, filter.createdWithinDays) ||
            !withinDays(metadata->modified, filter.modifiedWithinDays)) return false;
        if (filter.createdAfterFileTime && (metadata->created == 0u || metadata->created < filter.createdAfterFileTime)) return false;
        if (filter.createdBeforeFileTime && (metadata->created == 0u || metadata->created > filter.createdBeforeFileTime)) return false;
        if (filter.modifiedAfterFileTime && (metadata->modified == 0u || metadata->modified < filter.modifiedAfterFileTime)) return false;
        if (filter.modifiedBeforeFileTime && (metadata->modified == 0u || metadata->modified > filter.modifiedBeforeFileTime)) return false;
        if (filter.minimumBytes && metadata->fileSize < filter.minimumBytes) return false;
        if (filter.maximumBytes && metadata->fileSize > filter.maximumBytes) return false;
        const bool needsDimensions = filter.minimumWidth || filter.maximumWidth || filter.minimumHeight ||
            filter.maximumHeight || filter.minimumLongEdge || filter.maximumLongEdge ||
            filter.minimumPixels || filter.maximumPixels ||
            filter.orientation != fasticc::ThumbnailOrientationFilter::Any || filter.aspectClass != 0;
        // Dimension metadata is hydrated from background header probes and the
        // thumbnail/proxy pipeline. Keep unprobed entries provisionally visible
        // until probing finishes; once probed without valid dimensions, filter out.
        if (needsDimensions && !metadata->dimensionsKnown) return !metadata->dimensionsProbed;
        if (!metadata->dimensionsKnown) return true;
        if (filter.minimumWidth && metadata->width < filter.minimumWidth) return false;
        if (filter.maximumWidth && metadata->width > filter.maximumWidth) return false;
        if (filter.minimumHeight && metadata->height < filter.minimumHeight) return false;
        if (filter.maximumHeight && metadata->height > filter.maximumHeight) return false;
        const std::uint32_t longEdge = std::max(metadata->width, metadata->height);
        if (filter.minimumLongEdge && longEdge < filter.minimumLongEdge) return false;
        if (filter.maximumLongEdge && longEdge > filter.maximumLongEdge) return false;
        const std::uint64_t pixels = static_cast<std::uint64_t>(metadata->width) * metadata->height;
        if (filter.minimumPixels && pixels < filter.minimumPixels) return false;
        if (filter.maximumPixels && pixels > filter.maximumPixels) return false;
        switch (filter.orientation) {
            case fasticc::ThumbnailOrientationFilter::Landscape: if (metadata->width <= metadata->height) return false; break;
            case fasticc::ThumbnailOrientationFilter::Portrait: if (metadata->height <= metadata->width) return false; break;
            case fasticc::ThumbnailOrientationFilter::Square: {
                const double ratio = metadata->height ? static_cast<double>(metadata->width) / metadata->height : 0.0;
                if (std::fabs(ratio - 1.0) > 0.03) return false;
                break;
            }
            default: break;
        }
        if (filter.aspectClass != 0 && metadata->height) {
            double target = 1.0;
            if (filter.aspectClass == 2) target = 4.0 / 3.0;
            else if (filter.aspectClass == 3) target = 3.0 / 2.0;
            else if (filter.aspectClass == 4) target = 16.0 / 9.0;
            const double ratio = static_cast<double>(std::max(metadata->width, metadata->height)) /
                static_cast<double>(std::max<std::uint32_t>(1u, std::min(metadata->width, metadata->height)));
            if (std::fabs(ratio - target) > 0.04) return false;
        }
        return true;
    }

    bool ThumbnailMetadataPassesFilter(const std::wstring& path) const {
        return ThumbnailMetadataPassesFilterState(path, folderBrowse_.ThumbnailFilter());
    }

    static unsigned ThumbnailPopcount64(std::uint64_t value) noexcept {
        unsigned count = 0u;
        while (value) { value &= value - 1u; ++count; }
        return count;
    }

    std::uint64_t ThumbnailSimilarityDistance(const std::wstring& path,
        const fasticc::ThumbnailSimilaritySignature& reference,
        const std::optional<fasticc::ThumbnailFileMetadata>& referenceMetadata) const {
        const auto metadata = folderBrowse_.FindThumbnailMetadata(path);
        if (!metadata) return std::numeric_limits<std::uint64_t>::max();
        const auto signature = folderBrowse_.FindSimilaritySignature(path, metadata->fileSize, metadata->modified);
        if (!signature || !signature->valid) return std::numeric_limits<std::uint64_t>::max();

        const std::uint64_t hashScore =
            static_cast<std::uint64_t>(ThumbnailPopcount64(signature->dHash ^ reference.dHash)) * 1000000ull / 64ull;

        std::uint64_t luminanceDistance = 0u;
        for (std::size_t i = 0u; i < reference.luminanceGrid.size(); ++i) {
            luminanceDistance += static_cast<std::uint64_t>(std::abs(
                static_cast<int>(signature->luminanceGrid[i]) - static_cast<int>(reference.luminanceGrid[i])));
        }
        const std::uint64_t luminanceScore = luminanceDistance * 1000000ull /
            (static_cast<std::uint64_t>(reference.luminanceGrid.size()) * 255ull);

        std::uint64_t colorDistance = 0u;
        for (std::size_t i = 0u; i < reference.colorHistogram.size(); ++i) {
            colorDistance += static_cast<std::uint64_t>(std::abs(
                static_cast<int>(signature->colorHistogram[i]) - static_cast<int>(reference.colorHistogram[i])));
        }
        // Each channel histogram sums to 65535; the maximum L1 distance per channel is 131070.
        const std::uint64_t colorScore = std::min<std::uint64_t>(1000000ull,
            colorDistance * 1000000ull / (3ull * 131070ull));

        std::uint64_t aspectScore = 0u;
        if (referenceMetadata && referenceMetadata->dimensionsKnown && metadata->dimensionsKnown &&
            referenceMetadata->width > 0u && referenceMetadata->height > 0u &&
            metadata->width > 0u && metadata->height > 0u) {
            const double referenceAspect = static_cast<double>(referenceMetadata->width) / referenceMetadata->height;
            const double candidateAspect = static_cast<double>(metadata->width) / metadata->height;
            const double logDelta = std::fabs(std::log(std::max(0.0001, candidateAspect / referenceAspect)));
            aspectScore = static_cast<std::uint64_t>(std::clamp(logDelta / std::log(2.0), 0.0, 1.0) * 1000000.0);
        }

        // dHash alone produced large tie groups on ordinary photo folders. Blend edge structure,
        // coarse luminance geometry, colour distribution and aspect ratio so a new reference
        // materially changes the ranking while keeping the signature tiny and CPU-cheap.
        return (hashScore * 35ull + luminanceScore * 35ull + colorScore * 20ull + aspectScore * 10ull) / 100ull;
    }

    void SortThumbnailBrowserCandidates(
        std::vector<std::size_t>& result,
        const std::vector<std::wstring>& sourceFiles,
        const std::wstring& similarityReferencePath) const {
        const auto ordinaryLess = [&](std::size_t a, std::size_t b) {
            const auto& left = sourceFiles[a]; const auto& right = sourceFiles[b];
            const auto sort = folderBrowse_.ThumbnailSort();
            // These orders depend only on the source sequence/names. Avoid
            // normalizing and looking up two metadata keys per comparison.
            if (sort == fasticc::ThumbnailSortMode::Explorer) return a < b;
            if (sort == fasticc::ThumbnailSortMode::NameAscending) return ThumbnailNaturalPathCompare(left, right) < 0;
            if (sort == fasticc::ThumbnailSortMode::NameDescending) return ThumbnailNaturalPathCompare(left, right) > 0;
            const auto lm = folderBrowse_.FindThumbnailMetadata(left);
            const auto rm = folderBrowse_.FindThumbnailMetadata(right);
            const auto stable = [&] { return ThumbnailNaturalPathCompare(left, right) < 0; };
            const auto compareU64 = [&](std::uint64_t lv, std::uint64_t rv, bool asc) {
                if (lv == rv) return stable(); return asc ? lv < rv : lv > rv;
            };
            switch (sort) {
                case fasticc::ThumbnailSortMode::CreatedDescending: return compareU64(lm ? lm->created : 0u, rm ? rm->created : 0u, false);
                case fasticc::ThumbnailSortMode::CreatedAscending: return compareU64(lm ? lm->created : 0u, rm ? rm->created : 0u, true);
                case fasticc::ThumbnailSortMode::ModifiedDescending: return compareU64(lm ? lm->modified : 0u, rm ? rm->modified : 0u, false);
                case fasticc::ThumbnailSortMode::ModifiedAscending: return compareU64(lm ? lm->modified : 0u, rm ? rm->modified : 0u, true);
                case fasticc::ThumbnailSortMode::SizeDescending: return compareU64(lm ? lm->fileSize : 0u, rm ? rm->fileSize : 0u, false);
                case fasticc::ThumbnailSortMode::SizeAscending: return compareU64(lm ? lm->fileSize : 0u, rm ? rm->fileSize : 0u, true);
                case fasticc::ThumbnailSortMode::PixelCountDescending:
                case fasticc::ThumbnailSortMode::PixelCountAscending: {
                    const std::uint64_t lp = lm && lm->dimensionsKnown ? static_cast<std::uint64_t>(lm->width) * lm->height : 0u;
                    const std::uint64_t rp = rm && rm->dimensionsKnown ? static_cast<std::uint64_t>(rm->width) * rm->height : 0u;
                    return compareU64(lp, rp, folderBrowse_.ThumbnailSort() == fasticc::ThumbnailSortMode::PixelCountAscending);
                }
                case fasticc::ThumbnailSortMode::WidthDescending:
                case fasticc::ThumbnailSortMode::WidthAscending:
                    return compareU64(lm ? lm->width : 0u, rm ? rm->width : 0u, folderBrowse_.ThumbnailSort() == fasticc::ThumbnailSortMode::WidthAscending);
                case fasticc::ThumbnailSortMode::HeightDescending:
                case fasticc::ThumbnailSortMode::HeightAscending:
                    return compareU64(lm ? lm->height : 0u, rm ? rm->height : 0u, folderBrowse_.ThumbnailSort() == fasticc::ThumbnailSortMode::HeightAscending);
                case fasticc::ThumbnailSortMode::ExtensionAscending:
                case fasticc::ThumbnailSortMode::ExtensionDescending: {
                    const int ext = _wcsicmp(std::filesystem::path(left).extension().c_str(), std::filesystem::path(right).extension().c_str());
                    if (ext == 0) return stable();
                    return folderBrowse_.ThumbnailSort() == fasticc::ThumbnailSortMode::ExtensionAscending ? ext < 0 : ext > 0;
                }
                case fasticc::ThumbnailSortMode::AspectRatioDescending:
                case fasticc::ThumbnailSortMode::AspectRatioAscending: {
                    const std::uint64_t lr = (lm && lm->dimensionsKnown && lm->height > 0u)
                        ? (static_cast<std::uint64_t>(lm->width) * 1000000ull / lm->height) : 0ull;
                    const std::uint64_t rr = (rm && rm->dimensionsKnown && rm->height > 0u)
                        ? (static_cast<std::uint64_t>(rm->width) * 1000000ull / rm->height) : 0ull;
                    return compareU64(lr, rr, folderBrowse_.ThumbnailSort() == fasticc::ThumbnailSortMode::AspectRatioAscending);
                }
                default: break;
            }
            return stable();
        };
        std::stable_sort(result.begin(), result.end(), ordinaryLess);
        if (folderBrowse_.ThumbnailFilter().similarityEnabled && !similarityReferencePath.empty()) {
            const auto referenceMetadata = folderBrowse_.FindThumbnailMetadata(similarityReferencePath);
            const auto referenceSignature = referenceMetadata ? folderBrowse_.FindSimilaritySignature(
                similarityReferencePath, referenceMetadata->fileSize, referenceMetadata->modified) : std::nullopt;
            if (referenceSignature && referenceSignature->valid) {
                std::stable_sort(result.begin(), result.end(),
                    [&](std::size_t a, std::size_t b) {
                        const auto ad = ThumbnailSimilarityDistance(sourceFiles[a], *referenceSignature, referenceMetadata);
                        const auto bd = ThumbnailSimilarityDistance(sourceFiles[b], *referenceSignature, referenceMetadata);
                        return ad == bd ? ordinaryLess(a, b) : ad < bd;
                    });
            }
        }
    }

    const std::vector<std::size_t>& NormalThumbnailBrowserCandidateIndices() const {
        if (!normalThumbnailBrowserCandidateCacheDirty_) return normalThumbnailBrowserCandidateIndices_;
        const auto& sourceFiles = NormalThumbnailBrowserSourceFiles();
        normalThumbnailBrowserCandidateIndices_.clear();
        normalThumbnailBrowserCandidateIndices_.reserve(sourceFiles.size());
        for (std::size_t i = 0u; i < sourceFiles.size(); ++i) {
            if (BrowseContentKindForPath(sourceFiles[i]) != BrowseContentKind::Image2D) continue;
            if (!ThumbnailMetadataPassesFilter(sourceFiles[i])) continue;
            normalThumbnailBrowserCandidateIndices_.push_back(i);
        }
        SortThumbnailBrowserCandidates(
            normalThumbnailBrowserCandidateIndices_, sourceFiles,
            EffectiveThumbnailSimilarityReferencePath());
        normalThumbnailBrowserCandidateCacheDirty_ = false;
        return normalThumbnailBrowserCandidateIndices_;
    }

    bool VisibleThumbnailPrefetchOutstanding(const std::vector<std::wstring>& paths) {
        if (paths.empty()) return false;
        const std::uint64_t epoch = imageCache_.CurrentPrefetchEpoch();
        for (const auto& path : paths) {
            const LogicalPathKey key = LogicalCacheKey(path);
            const FileIdentityRecord currentIdentity = CachedFolderIdentity(path);
            const auto gpuFound = thumbnailBitmaps_.find(key);
            if (gpuFound != thumbnailBitmaps_.end() && gpuFound->second.bitmap != nullptr &&
                SameFileIdentity(gpuFound->second.identity, currentIdentity)) {
                continue;
            }
            const bool hasCachedThumbnail =
                LookupThumbnailImage(key, currentIdentity).image != nullptr;
            if (hasCachedThumbnail) continue;
            // A real decode failure is terminal for this view epoch. Missing items
            // keep their distinct card marker but remain pending for retry, so a
            // transient identity/stat race cannot leave a permanently white cell.
            if (IsPrefetchFailedForEpochLocked(path, epoch)) continue;
            return true;
        }
        return false;
    }

    bool ThumbnailPrefetchFailedForCurrentEpoch(const std::wstring& path) {
        const std::uint64_t epoch = imageCache_.CurrentPrefetchEpoch();
        return imageCache_.IsPrefetchFailedForEpoch(LogicalCacheKey(path), epoch);
    }

    bool ThumbnailPrefetchMissingForCurrentEpoch(const std::wstring& path) {
        const std::uint64_t epoch = imageCache_.CurrentPrefetchEpoch();
        return imageCache_.IsPrefetchMissingForEpoch(LogicalCacheKey(path), epoch);
    }

    bool IsMissingThumbnailSourcePath(const std::wstring& path) const noexcept {
        if (path.empty()) return false;
        SetLastError(ERROR_SUCCESS);
        if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) return false;
        const DWORD error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
    }

    void ResetThumbnailPrefetchFailuresForNewBrowserSession() {
        // "Terminal" means terminal only for one visible browser session. A slow
        // network/removable drive can recover later; reopening F must be a real
        // retry instead of preserving an old failure marker forever.
        imageCache_.ResetVisiblePrefetchFailures();
        CancelThumbnailDimensionProbes();
    }

    void DrawThumbnailLoadFailurePlaceholder(const D2D1_RECT_F& cell, float opacity) {
        if (!renderTarget_ || !timelineTextFormat_) return;
        ID2D1SolidColorBrush* brush = GetCachedSolidColorBrush(
            PaletteColor(fasticc::UiPalette::kFeedbackError, 0.92f * opacity));
        if (!brush) return;
        const float cx = (cell.left + cell.right) * 0.5f;
        const float cy = (cell.top + cell.bottom) * 0.5f - UiF(6.0f);
        const float half = UiF(8.0f);
        renderTarget_->DrawLine(
            D2D1::Point2F(cx - half, cy - half), D2D1::Point2F(cx + half, cy + half), brush, UiF(1.5f));
        renderTarget_->DrawLine(
            D2D1::Point2F(cx + half, cy - half), D2D1::Point2F(cx - half, cy + half), brush, UiF(1.5f));
        DrawThumbnailText(L"读取失败",
            D2D1::RectF(cell.left + UiF(4.0f), cy + UiF(10.0f),
                cell.right - UiF(4.0f), cell.bottom - UiF(4.0f)), brush,
            DWRITE_TEXT_ALIGNMENT_CENTER);
        SafeRelease(brush);
    }

    void DrawThumbnailLoadingPlaceholder(const D2D1_RECT_F& cell, float opacity) {
        if (!renderTarget_ || !timelineTextFormat_ || cell.right <= cell.left || cell.bottom <= cell.top) return;
        ID2D1SolidColorBrush* brush = GetCachedSolidColorBrush(
            PaletteColor(fasticc::UiPalette::kTextMuted, 0.88f * opacity));
        if (!brush) return;
        const float cx = (cell.left + cell.right) * 0.5f;
        const float cy = (cell.top + cell.bottom) * 0.5f - UiF(5.0f);
        const float radius = UiF(1.7f);
        for (int dot = 0; dot < 3; ++dot) {
            const float x = cx + static_cast<float>(dot - 1) * UiF(7.0f);
            renderTarget_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, cy), radius, radius), brush);
        }
        DrawThumbnailText(L"加载中…",
            D2D1::RectF(cell.left + UiF(3.0f), cy + UiF(5.0f),
                cell.right - UiF(3.0f), cell.bottom - UiF(2.0f)), brush,
            DWRITE_TEXT_ALIGNMENT_CENTER);
        SafeRelease(brush);
    }

    void DrawThumbnailMissingPlaceholder(const D2D1_RECT_F& cell, float opacity) {
        if (!renderTarget_ || !timelineTextFormat_ || cell.right <= cell.left || cell.bottom <= cell.top) return;
        ID2D1SolidColorBrush* brush = GetCachedSolidColorBrush(
            PaletteColor(fasticc::UiPalette::kFeedbackError, 0.90f * opacity));
        if (!brush) return;
        const float cx = (cell.left + cell.right) * 0.5f;
        const float cy = (cell.top + cell.bottom) * 0.5f - UiF(7.0f);
        const float halfWidth = UiF(7.0f);
        const float halfHeight = UiF(9.0f);
        const D2D1_RECT_F fileRect = D2D1::RectF(
            cx - halfWidth, cy - halfHeight, cx + halfWidth, cy + halfHeight);
        renderTarget_->DrawRoundedRectangle(
            D2D1::RoundedRect(fileRect, UiF(1.5f), UiF(1.5f)), brush, UiF(1.3f));
        renderTarget_->DrawLine(
            D2D1::Point2F(cx + UiF(2.0f), cy - halfHeight),
            D2D1::Point2F(cx + UiF(2.0f), cy - UiF(4.0f)), brush, UiF(1.2f));
        renderTarget_->DrawLine(
            D2D1::Point2F(cx - UiF(3.0f), cy + UiF(1.0f)),
            D2D1::Point2F(cx + UiF(3.0f), cy + UiF(1.0f)), brush, UiF(1.2f));
        renderTarget_->DrawLine(
            D2D1::Point2F(cx - UiF(3.0f), cy + UiF(4.0f)),
            D2D1::Point2F(cx + UiF(3.0f), cy + UiF(4.0f)), brush, UiF(1.2f));
        DrawThumbnailText(L"文件缺失",
            D2D1::RectF(cell.left + UiF(4.0f), cy + halfHeight + UiF(3.0f),
                cell.right - UiF(4.0f), cell.bottom - UiF(3.0f)), brush,
            DWRITE_TEXT_ALIGNMENT_CENTER);
        SafeRelease(brush);
    }

    void DrawThumbnailMissingBadge(const D2D1_RECT_F& cell, float opacity) {
        if (!renderTarget_ || !timelineTextFormat_ ||
            cell.right - cell.left < UiF(54.0f) || cell.bottom - cell.top < UiF(34.0f)) return;
        const float width = UiF(34.0f);
        const float height = UiF(16.0f);
        const float margin = UiF(5.0f);
        const D2D1_RECT_F badge = D2D1::RectF(
            cell.right - width - margin, cell.bottom - height - margin,
            cell.right - margin, cell.bottom - margin);
        ID2D1SolidColorBrush* background = GetCachedSolidColorBrush(
            PaletteColor(fasticc::UiPalette::kSurfaceCard, 0.94f * opacity));
        ID2D1SolidColorBrush* border = GetCachedSolidColorBrush(
            PaletteColor(fasticc::UiPalette::kFeedbackError, 0.90f * opacity));
        ID2D1SolidColorBrush* text = GetCachedSolidColorBrush(
            PaletteColor(fasticc::UiPalette::kFeedbackError, opacity));
        if (background) renderTarget_->FillRoundedRectangle(
            D2D1::RoundedRect(badge, UiF(4.0f), UiF(4.0f)), background);
        if (border) renderTarget_->DrawRoundedRectangle(
            D2D1::RoundedRect(badge, UiF(4.0f), UiF(4.0f)), border, UiF(0.8f));
        if (text) DrawThumbnailText(L"缺失", badge, text, DWRITE_TEXT_ALIGNMENT_CENTER);
        SafeRelease(background);
        SafeRelease(border);
        SafeRelease(text);
    }

    void QueueNormalThumbnailBrowserPrefetch() {
        if (!normalThumbnailBrowserState_.visible || normalThumbnailBrowserState_.closing ||
            imageCache_.IsViewportPrefetchPaused()) {
            return;
        }
        if (RefreshVisibleThumbnailMetadataFromCache()) InvalidateNormalThumbnailBrowserCandidateCache();
        const D2D1_RECT_F side = NormalThumbnailBrowserGridRect();
        const auto& folders = ThumbnailBrowserChildFolders();
        const auto& candidates = NormalThumbnailBrowserCandidateIndices();
        const auto& sourceFiles = NormalThumbnailBrowserSourceFiles();
        const std::size_t totalItems = folders.size() + candidates.size();
        const CompareEmptyPickerLayout layout = BuildNormalThumbnailBrowserLayout(side, totalItems);
        const std::size_t lastItem = fasticc::CalculateVisibleThumbnailPrefetchEnd(
            totalItems, layout.firstItem, layout.visibleCapacity, layout.columns);
        const std::vector<std::wstring> paths = fasticc::CollectVisibleThumbnailPaths(
            layout.firstItem, lastItem, folders.size(), candidates.size(),
            [&](std::size_t ordinal) {
                const std::wstring& candidate = sourceFiles[candidates[ordinal]];
                return candidate;
            });
        if (!paths.empty()) EnqueuePrefetchCandidates(paths, false, kThumbnailPreviewEdge, false, true);
        normalThumbnailBrowserState_.prefetchPending = VisibleThumbnailPrefetchOutstanding(paths);
        if (normalThumbnailBrowserState_.prefetchPending) RefreshUiFeedbackTicker();
        QueueMissingThumbnailDimensionsProbe();
        if (folderBrowse_.ThumbnailFilter().similarityEnabled) QueueVisibleThumbnailSimilarityWork();
    }

    D2D1_RECT_F ComparePaneTargetDestinationRect(int pane, ID2D1Bitmap* bitmap, const D2D1_RECT_F& fallbackSide) const {
        if (pane >= 0 && pane < ComparePaneCount()) {
            const std::size_t roleIndex = CompareRoleIndex(CompareRoleAtPane(pane));
            const std::size_t index = CompareStorageIndexForPane(pane);
            const std::wstring& selectedPath = compareThumbnailBrowserStates_[roleIndex].selectedPath;
            if (compareSession_.PaneImage()[index] && compareSession_.PaneImage()[index]->width > 0 && compareSession_.PaneImage()[index]->height > 0 &&
                (selectedPath.empty() || SamePath(selectedPath, compareSession_.PanePath()[index]))) {
                return ComparePaneDestination(*compareSession_.PaneImage()[index], fallbackSide, pane);
            }
        }
        if (bitmap) {
            const float vw = std::max(1.0f, fallbackSide.right - fallbackSide.left);
            const float vh = std::max(1.0f, fallbackSide.bottom - fallbackSide.top);
            const D2D1_SIZE_U size = bitmap->GetPixelSize();
            if (size.width > 0 && size.height > 0) {
                const float scale = std::min(vw / static_cast<float>(size.width), vh / static_cast<float>(size.height));
                const float w = static_cast<float>(size.width) * scale;
                const float h = static_cast<float>(size.height) * scale;
                const float cx = (fallbackSide.left + fallbackSide.right) * 0.5f;
                const float cy = (fallbackSide.top + fallbackSide.bottom) * 0.5f;
                return D2D1::RectF(cx - w * 0.5f, cy - h * 0.5f, cx + w * 0.5f, cy + h * 0.5f);
            }
        }
        return fallbackSide;
    }

    void DrawCompareThumbnailBrowserTransitionOverlay(
        int pane, const D2D1_RECT_F& side, bool holdFinalFrame = false) {
        if (!renderTarget_ || (!holdFinalFrame && !CompareThumbnailBrowserTransitionAnimating())) return;
        const std::size_t roleIndex = CompareRoleIndex(CompareRoleAtPane(pane));
        const std::size_t index = CompareStorageIndexForPane(pane);
        const float progress = holdFinalFrame
            ? 1.0f
            : std::clamp(CompareThumbnailBrowserTransitionProgress(pane), 0.0f, 1.0f);
        const std::wstring& selectedPath = compareThumbnailBrowserStates_[roleIndex].selectedPath;
        const bool committedSelected =
            compareThumbnailBrowserStates_[roleIndex].transitionUsesCommittedBitmap &&
            !selectedPath.empty() && compareSession_.PaneBitmap()[index] &&
            !compareSession_.PanePath()[index].empty() && SamePath(selectedPath, compareSession_.PanePath()[index]);
        ID2D1Bitmap* transitionBitmap = committedSelected
            ? compareSession_.PaneBitmap()[index]
            : (!selectedPath.empty() ? CleanThumbnailTransitionProxyForPath(selectedPath) : compareSession_.PaneBitmap()[index]);
        if (!transitionBitmap) {
            ID2D1SolidColorBrush* waiting = GetCachedSolidColorBrush(D2D1::ColorF(0.93f, 0.93f, 0.93f, 1.0f));
            if (waiting) renderTarget_->FillRectangle(side, waiting);
            SafeRelease(waiting);
            return;
        }
        const D2D1_RECT_F large = ComparePaneTargetDestinationRect(pane, transitionBitmap, side);
        D2D1_RECT_F startRect = compareThumbnailBrowserStates_[roleIndex].sourceRect;
        if (startRect.right <= startRect.left || startRect.bottom <= startRect.top) {
            const float centerX = (large.left + large.right) * 0.5f;
            const float centerY = (large.top + large.bottom) * 0.5f;
            const float smallScale = 0.34f;
            startRect = D2D1::RectF(
                centerX - (large.right - large.left) * smallScale * 0.5f,
                centerY - (large.bottom - large.top) * smallScale * 0.5f,
                centerX + (large.right - large.left) * smallScale * 0.5f,
                centerY + (large.bottom - large.top) * smallScale * 0.5f);
        }
        const D2D1_RECT_F destination = LerpRect(startRect, large, progress);
        const float opacity = progress;
        const D2D1_SIZE_U sourceSize = transitionBitmap->GetPixelSize();
        const D2D1_RECT_F transitionSrc = D2D1::RectF(
            0.0f, 0.0f, static_cast<float>(sourceSize.width), static_cast<float>(sourceSize.height));
        DrawBitmapScaled(transitionBitmap, destination, opacity,
            D2D1_INTERPOLATION_MODE_LINEAR, &transitionSrc);
    }

    static bool FormatBadgeLabelEquals(const std::wstring& formatLabel, const wchar_t* value) noexcept {
        return _wcsicmp(formatLabel.c_str(), value) == 0;
    }

    static bool IsDynamicFormatBadge(const std::wstring& formatLabel) noexcept {
        return FormatBadgeLabelEquals(formatLabel, L"GIF") ||
            FormatBadgeLabelEquals(formatLabel, L"APNG") ||
            FormatBadgeLabelEquals(formatLabel, L"WEBP");
    }

    static bool IsHighDynamicFormatBadge(const std::wstring& formatLabel) noexcept {
        return FormatBadgeLabelEquals(formatLabel, L"EXR") ||
            FormatBadgeLabelEquals(formatLabel, L"HDR") ||
            FormatBadgeLabelEquals(formatLabel, L"PIC");
    }

    static bool IsModelFormatBadge(const std::wstring& formatLabel) noexcept {
        return FormatBadgeLabelEquals(formatLabel, L"FBX") ||
            FormatBadgeLabelEquals(formatLabel, L"OBJ") ||
            FormatBadgeLabelEquals(formatLabel, L"STL") ||
            FormatBadgeLabelEquals(formatLabel, L"GLB") ||
            FormatBadgeLabelEquals(formatLabel, L"GLTF") ||
            FormatBadgeLabelEquals(formatLabel, L"BLEND") ||
            FormatBadgeLabelEquals(formatLabel, L"3DS") ||
            FormatBadgeLabelEquals(formatLabel, L"DAE") ||
            FormatBadgeLabelEquals(formatLabel, L"PLY");
    }

    static D2D1_COLOR_F FormatBadgeColor(const std::wstring& formatLabel) noexcept {
        if (FormatBadgeLabelEquals(formatLabel, L"PDF")) return D2D1::ColorF(225.0f / 255.0f, 75.0f / 255.0f, 59.0f / 255.0f);
        if (IsModelFormatBadge(formatLabel)) return D2D1::ColorF(75.0f / 255.0f, 85.0f / 255.0f, 99.0f / 255.0f);
        if (IsHighDynamicFormatBadge(formatLabel)) return D2D1::ColorF(33.0f / 255.0f, 191.0f / 255.0f, 212.0f / 255.0f);
        if (IsDynamicFormatBadge(formatLabel)) return D2D1::ColorF(245.0f / 255.0f, 166.0f / 255.0f, 35.0f / 255.0f);
        return D2D1::ColorF(47.0f / 255.0f, 128.0f / 255.0f, 237.0f / 255.0f);
    }

    bool ThumbnailPixelsAlreadyContainFormatBadge(const std::wstring& path) {
        const auto bitmap = thumbnailBitmaps_.find(LogicalCacheKey(path));
        if (bitmap != thumbnailBitmaps_.end() && bitmap->second.bitmap &&
            SameFileIdentity(CachedFolderIdentity(path), bitmap->second.identity)) {
            return bitmap->second.alreadyBadged;
        }
        return LookupThumbnailImage(LogicalCacheKey(path), CachedFolderIdentity(path)).alreadyBadged;
    }

    void DrawThumbnailCellFormatBadge(const D2D1_RECT_F& cell, const std::wstring& path, float opacity = 1.0f) {
        if (!renderTarget_ || !timelineTextFormat_ || !dwriteFactory_) return;
        if (ThumbnailPixelsAlreadyContainFormatBadge(path)) return;
        std::wstring ext;
        try { ext = std::filesystem::path(path).extension().wstring(); } catch (...) {}
        if (!ext.empty() && ext.front() == L'.') ext.erase(ext.begin());
        std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t c){ return static_cast<wchar_t>(towupper(c)); });
        if (ext.empty()) ext = L"FILE";
        const std::wstring rawAlias = RawAliasForRasterPath(path);
        const bool pairedRaw = !rawAlias.empty();
        const std::wstring rawExt = pairedRaw ? DisplayRawExtensionName(rawAlias) : std::wstring{};
        const std::wstring rasterCompanion = pairedRaw ? DisplayRasterCompanionFormatName(path) : std::wstring{};
        const std::wstring badgeText = pairedRaw ? rawExt + L"\n" + rasterCompanion : ext;
        const D2D1_COLOR_F bgColor = FormatBadgeColor(pairedRaw ? rawExt : ext);
        ID2D1SolidColorBrush* bgBrush = GetCachedSolidColorBrush(
            D2D1::ColorF(bgColor.r, bgColor.g, bgColor.b, 0.95f * opacity));
        ID2D1SolidColorBrush* whiteText = GetCachedSolidColorBrush(
            D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f * opacity));

        // The badge itself was reduced to ~70% in v4.5.159, but the shared
        // 13-DIP timeline font was not. That made PNG/WEBP wrap or clip and made
        // the explicit two-line RAW badge too short. Use a dedicated 70%-scale
        // text layout, measure real glyph metrics, and allow only explicit newlines.
        const float badgeFontSize = UiF(9.0f);
        const float padX = UiF(3.5f);
        const float padY = UiF(1.2f);
        const float margin = UiF(5.0f);
        const float availableWidth = std::max(
            UiF(21.0f), (cell.right - cell.left) - margin * 2.0f);

        IDWriteTextLayout* badgeLayout = nullptr;
        const float measureWidth = std::max(UiF(64.0f), availableWidth);
        const HRESULT layoutHr = dwriteFactory_->CreateTextLayout(
            badgeText.c_str(), static_cast<UINT32>(badgeText.size()), timelineTextFormat_,
            measureWidth, UiF(64.0f), &badgeLayout);
        if (FAILED(layoutHr) || !badgeLayout) {
            SafeRelease(badgeLayout);
            SafeRelease(whiteText);
            SafeRelease(bgBrush);
            return;
        }

        const DWRITE_TEXT_RANGE allText{0u, static_cast<UINT32>(badgeText.size())};
        badgeLayout->SetFontSize(badgeFontSize, allText);
        badgeLayout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        badgeLayout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        badgeLayout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

        DWRITE_TEXT_METRICS metrics{};
        if (FAILED(badgeLayout->GetMetrics(&metrics))) {
            SafeRelease(badgeLayout);
            SafeRelease(whiteText);
            SafeRelease(bgBrush);
            return;
        }
        const float badgeWidth = std::min(
            availableWidth,
            std::max(UiF(21.0f), std::ceil(metrics.widthIncludingTrailingWhitespace + padX * 2.0f)));
        const float badgeHeight = std::max(
            UiF(11.2f), std::ceil(metrics.height + padY * 2.0f));
        const D2D1_RECT_F badgeRect = D2D1::RectF(
            cell.left + margin, cell.bottom - badgeHeight - margin,
            cell.left + margin + badgeWidth, cell.bottom - margin);

        badgeLayout->SetMaxWidth(std::max(UiF(1.0f), badgeWidth - padX * 2.0f));
        badgeLayout->SetMaxHeight(std::max(UiF(1.0f), badgeHeight - padY * 2.0f));
        if (bgBrush) {
            renderTarget_->FillRoundedRectangle(
                D2D1::RoundedRect(badgeRect, UiF(4.0f), UiF(4.0f)), bgBrush);
        }
        if (whiteText) {
            renderTarget_->DrawTextLayout(
                D2D1::Point2F(badgeRect.left + padX, badgeRect.top + padY),
                badgeLayout, whiteText, D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
        SafeRelease(badgeLayout);
        SafeRelease(whiteText);
        SafeRelease(bgBrush);
    }

    void DrawCurrentModelStaticPlaceholder() {
        if (!renderTarget_ || !modelStaticPreviewActive_ || !CurrentBrowseContentIsModel()) return;
        // When entering realtime 3D directly, keep the black backdrop drawn by
        // RequiresBlackPreviewBackdrop() so the viewport changes to black
        // immediately without flashing a gray placeholder behind the loading card.
        if (modelRealtimeActivationPending_ || startupDirectModelEntryPending_) return;
        // The loading canvas extends behind the floating toolbar, just like a
        // complete image. A Fit-safe rectangle would expose the black backdrop.
        const RECT viewport = ImageCanvasRect();
        const D2D1_RECT_F rect = D2D1::RectF(
            static_cast<float>(viewport.left), static_cast<float>(viewport.top),
            static_cast<float>(viewport.right), static_cast<float>(viewport.bottom));
        ID2D1SolidColorBrush* background = GetCachedSolidColorBrush(D2D1::ColorF(0.84f, 0.84f, 0.84f, 1.0f));
        ID2D1SolidColorBrush* text = GetCachedSolidColorBrush(D2D1::ColorF(0.34f, 0.34f, 0.34f, 0.82f));
        if (background) renderTarget_->FillRectangle(rect, background);
        if (text && timelineTextFormat_) {
            timelineTextFormat_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            timelineTextFormat_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            const wchar_t* label = L"正在生成模型预览…";
            renderTarget_->DrawTextW(label, 9u, timelineTextFormat_, rect, text,
                D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
        SafeRelease(text);
        SafeRelease(background);
    }

    std::optional<std::size_t> NormalThumbnailBrowserItemAtPoint(int x, int y) {
        if (!normalThumbnailBrowserState_.visible) return std::nullopt;
        const D2D1_RECT_F side = NormalThumbnailBrowserGridRect();
        if (!IsPointInsideRect(side, static_cast<float>(x), static_cast<float>(y))) return std::nullopt;
        const std::size_t totalItems = NormalThumbnailBrowserDisplayItemCount();
        const CompareEmptyPickerLayout layout = BuildNormalThumbnailBrowserLayout(side, totalItems);
        return fasticc::ThumbnailItemAtPoint(
            layout.firstItem, layout.visibleCapacity, totalItems,
            static_cast<float>(x), static_cast<float>(y),
            [&](std::size_t visible) { return CompareEmptyPickerCellRect(layout, visible); },
            [](const D2D1_RECT_F& r, float px, float py) { return IsPointInsideRect(r, px, py); });
    }

    bool NormalThumbnailSelectionContains(const std::wstring& path) const {
        return std::any_of(normalThumbnailSelection_.begin(), normalThumbnailSelection_.end(),
            [&](const std::wstring& selected) { return SamePath(selected, path); });
    }

    std::optional<std::wstring> NormalThumbnailBrowserImagePathForItem(std::size_t item) const {
        const auto& folders = ThumbnailBrowserChildFolders();
        if (item < folders.size()) return std::nullopt;
        const auto& candidates = NormalThumbnailBrowserCandidateIndices();
        const auto& sourceFiles = NormalThumbnailBrowserSourceFiles();
        const std::size_t ordinal = item - folders.size();
        if (ordinal >= candidates.size() || candidates[ordinal] >= sourceFiles.size()) return std::nullopt;
        return sourceFiles[candidates[ordinal]];
    }

    void SetNormalThumbnailSingleSelection(std::size_t item) {
        fasticc::ApplyThumbnailSelection(
            normalThumbnailSelection_, normalThumbnailSelectionAnchor_,
            fasticc::ThumbnailSelectionGesture::Single, item,
            [&](std::size_t i) { return NormalThumbnailBrowserImagePathForItem(i); },
            [&](const std::wstring& a, const std::wstring& b) { return SamePath(a, b); });
        InvalidateImageViewport();
    }

    void ToggleNormalThumbnailSelection(std::size_t item) {
        fasticc::ApplyThumbnailSelection(
            normalThumbnailSelection_, normalThumbnailSelectionAnchor_,
            fasticc::ThumbnailSelectionGesture::Toggle, item,
            [&](std::size_t i) { return NormalThumbnailBrowserImagePathForItem(i); },
            [&](const std::wstring& a, const std::wstring& b) { return SamePath(a, b); });
        InvalidateImageViewport();
    }

    void ExtendNormalThumbnailSelection(std::size_t item) {
        fasticc::ApplyThumbnailSelection(
            normalThumbnailSelection_, normalThumbnailSelectionAnchor_,
            fasticc::ThumbnailSelectionGesture::Extend, item,
            [&](std::size_t i) { return NormalThumbnailBrowserImagePathForItem(i); },
            [&](const std::wstring& a, const std::wstring& b) { return SamePath(a, b); });
        InvalidateImageViewport();
    }

    RECT NormalThumbnailMarqueeRect() const noexcept {
        RECT rect{};
        rect.left = std::min(normalThumbnailMarqueeStart_.x, normalThumbnailMarqueeCurrent_.x);
        rect.right = std::max(normalThumbnailMarqueeStart_.x, normalThumbnailMarqueeCurrent_.x);
        rect.top = std::min(normalThumbnailMarqueeStart_.y, normalThumbnailMarqueeCurrent_.y);
        rect.bottom = std::max(normalThumbnailMarqueeStart_.y, normalThumbnailMarqueeCurrent_.y);
        return rect;
    }

    void UpdateNormalThumbnailMarqueeSelection(int x, int y) {
        if (!normalThumbnailMarqueeActive_) return;
        normalThumbnailMarqueeCurrent_ = POINT{x, y};
        const int threshold = std::max(3, Ui(3));
        normalThumbnailMarqueeMoved_ = normalThumbnailMarqueeMoved_ ||
            std::abs(x - normalThumbnailMarqueeStart_.x) >= threshold ||
            std::abs(y - normalThumbnailMarqueeStart_.y) >= threshold;
        if (!normalThumbnailMarqueeMoved_) return;
        normalThumbnailSelection_ = normalThumbnailMarqueeBaseSelection_;
        const RECT drag = NormalThumbnailMarqueeRect();
        const D2D1_RECT_F side = NormalThumbnailBrowserGridRect();
        const auto& folders = ThumbnailBrowserChildFolders();
        const auto& candidates = NormalThumbnailBrowserCandidateIndices();
        const std::size_t totalItems = folders.size() + candidates.size();
        const CompareEmptyPickerLayout layout = BuildNormalThumbnailBrowserLayout(side, totalItems);
        const std::size_t lastItem = std::min(totalItems, layout.firstItem + layout.visibleCapacity);
        for (std::size_t item = layout.firstItem, visible = 0u; item < lastItem; ++item, ++visible) {
            const auto path = NormalThumbnailBrowserImagePathForItem(item);
            if (!path) continue;
            const D2D1_RECT_F cell = CompareEmptyPickerCellRect(layout, visible);
            const bool intersects = cell.right >= drag.left && cell.left <= drag.right &&
                cell.bottom >= drag.top && cell.top <= drag.bottom;
            if (!intersects || NormalThumbnailSelectionContains(*path)) continue;
            normalThumbnailSelection_.push_back(*path);
        }
        InvalidateImageViewport();
    }

    void BeginNormalThumbnailMarquee(int x, int y) {
        normalThumbnailMarqueeActive_ = true;
        normalThumbnailMarqueeMoved_ = false;
        compareThumbnailMarqueePane_ = -1;
        normalThumbnailMarqueeStart_ = POINT{x, y};
        normalThumbnailMarqueeCurrent_ = POINT{x, y};
        if ((GetKeyState(VK_CONTROL) & 0x8000) != 0) normalThumbnailMarqueeBaseSelection_ = normalThumbnailSelection_;
        else {
            normalThumbnailMarqueeBaseSelection_.clear();
            normalThumbnailSelection_.clear();
        }
        BeginPointerInteraction(fasticc::PointerInteractionOwner::ThumbnailMarquee);
        InvalidateImageViewport();
    }

    void EndNormalThumbnailMarquee() { EndThumbnailMarquee(); }

    ID2D1Bitmap* CleanThumbnailTransitionProxyForPath(const std::wstring& path) {
        ID2D1Bitmap* proxy = ThumbnailBitmapForPath(path);
        return proxy && !ThumbnailPixelsAlreadyContainFormatBadge(path) ? proxy : nullptr;
    }

    void OpenNormalThumbnailBrowserItem(std::size_t item) {
        const auto& folders = ThumbnailBrowserChildFolders();
        if (item < folders.size()) {
        ClearThumbnailFilenameTooltip();
            NavigateThumbnailBrowserToFolder(folders[item], true);
            return;
        }
        const auto path = NormalThumbnailBrowserImagePathForItem(item);
        if (!path) return;
        ClearThumbnailFilenameTooltip();
        const std::wstring selectedPath = *path;
        normalThumbnailBrowserState_.selectedPath = selectedPath;
        const D2D1_RECT_F side = NormalThumbnailBrowserGridRect();
        const std::size_t displayCount = folders.size() + NormalThumbnailBrowserCandidateIndices().size();
        const CompareEmptyPickerLayout layout = BuildNormalThumbnailBrowserLayout(side, displayCount);
        if (item >= layout.firstItem && item < layout.firstItem + layout.visibleCapacity) {
            normalThumbnailBrowserState_.sourceRect = ThumbnailCardImageRect(
                CompareEmptyPickerCellRect(layout, item - layout.firstItem));
        } else normalThumbnailBrowserState_.sourceRect = D2D1::RectF();
        normalThumbnailBrowserState_.visible = true;
        normalThumbnailBrowserState_.closing = true;
        CloseThumbnailPopupPanels(false);
        HideThumbnailSearchEdit();
        normalThumbnailBrowserState_.transitionUsesCommittedBitmap =
            NormalThumbnailBrowserHasSelectedPresentation();
        SafeRelease(normalThumbnailBrowserState_.frozenTransitionBitmap);
        if (!normalThumbnailBrowserState_.transitionUsesCommittedBitmap) {
            if (ID2D1Bitmap* selectedProxy = CleanThumbnailTransitionProxyForPath(selectedPath)) {
                selectedProxy->AddRef();
                normalThumbnailBrowserState_.frozenTransitionBitmap = selectedProxy;
            }
        }
        normalThumbnailBrowserState_.transitionStartedAt = UiMotionNowMs();
        normalThumbnailBrowserState_.hoverItem.reset();
        RefreshUiFeedbackTicker();
        UpdateToolbarState();
        suppressViewportDoubleClickUntil_ = GetTickCount64() + static_cast<ULONGLONG>(GetDoubleClickTime()) + 80u;
        pendingThumbnailComparePaths_.clear();
        if (LogicalCacheKey(selectedPath) != LogicalCacheKey(CurrentSourcePath())) {
            try { folderBrowse_.RecordThumbnailFolderFileOpen(std::filesystem::path(selectedPath).parent_path().wstring()); } catch (...) {}
            PersistThumbnailFolderLists();
            normalThumbnailBrowserState_.transitionInitialPathGeneration = 0u;
            if (!TryNavigateToBrowseMember(selectedPath)) {
                OpenPath(selectedPath);
                if (folderBrowse_.InitialPathResolvePending()) {
                    normalThumbnailBrowserState_.transitionInitialPathGeneration = folderBrowse_.CurrentInitialPathGeneration();
                }
            }
        }
        // Bind any asynchronous target before snapping the geometry. A different
        // logical source may still be displayed while its resolver is pending.
        if (!settings_.uiAnimations && normalThumbnailBrowserState_.closing) {
            normalThumbnailBrowserState_.transitionStartedAt = 0u;
            FinalizeNormalThumbnailBrowserCloseIfReady(false);
        }
        if (advancedPreviewHost_.AdvancedActive()) InvalidateRect(hwnd_, nullptr, FALSE);
        else InvalidateImageViewport();
    }

    void MatchSimilarToThumbnailContextTarget() {
        const std::wstring targetPath = std::exchange(thumbnailContextSimilarPath_, {});
        if (targetPath.empty()) return;
        folderBrowse_.SetThumbnailSimilarityReferencePath(targetPath);
        folderBrowse_.ThumbnailFilter().similarityEnabled = true;
        normalThumbnailSimilarityGeneration_ = folderBrowse_.AdvanceSimilarityGeneration();
        ApplyThumbnailFilterMutation();
    }

    void OpenNormalThumbnailSelectionInCompare() {
        if (normalThumbnailSelection_.size() < 2u) return;
        std::vector<std::wstring> paths = normalThumbnailSelection_;
        if (workspaceMode_ == WorkspaceMode::Normal) {
            if (!thumbnailCompareReturn_) {
                std::wstring anchorPath;
                if (normalThumbnailSelectionAnchor_) {
                    const auto candidates = ThumbnailInputCandidates();
                    if (*normalThumbnailSelectionAnchor_ < candidates.size())
                        anchorPath = candidates[*normalThumbnailSelectionAnchor_];
                }
                thumbnailCompareReturn_ = ThumbnailCompareReturnState{paths, std::move(anchorPath),
                    folderBrowse_.ThumbnailFilter(), folderBrowse_.ThumbnailSort(), ThumbnailCommittedDirectory(),
                    folderBrowse_.ThumbnailSimilarityReferencePath(), normalThumbnailBrowserState_.scrollRow,
                    thumbnailSearchIncludeSubfoldersApplied_};
            }
            const std::wstring first = paths.front();
            if (!CurrentImageActuallyDisplays(first)) {
                pendingThumbnailComparePaths_ = std::move(paths);
                normalThumbnailBrowserState_.visible = false;
                normalThumbnailBrowserState_.closing = false;
                CloseThumbnailPopupPanels(false);
                HideThumbnailSearchEdit();
                const bool firstIsLoading = LogicalCacheKey(first) == LogicalCacheKey(CurrentSourcePath()) &&
                    (imageLoad_.IsForegroundActive() || advancedPreviewBrowsePending_);
                if (!firstIsLoading) {
                    if (!TryNavigateToBrowseMember(first)) OpenPath(first);
                    else if (LogicalCacheKey(CurrentSourcePath()) != LogicalCacheKey(first)) {
                        pendingThumbnailComparePaths_.clear();
                        RestoreThumbnailCompareReturn();
                    }
                }
                return;
            }
            if (!CanStartBrowseCompare()) {
                if (IsPreviewCoreTexturePath(CurrentSourcePath())) {
                    ShowToast(kPreviewCoreTextureCompareReason);
                }
                RestoreThumbnailCompareReturn();
                return;
            }
            normalThumbnailBrowserState_.visible = false;
            normalThumbnailBrowserState_.closing = false;
            CloseThumbnailPopupPanels(false);
            HideThumbnailSearchEdit();
            if (!EnterExplicitMultiFileCompare(paths, CurrentHdrBrowse2D())) {
                RestoreThumbnailCompareReturn();
                return;
            }
            normalThumbnailSelection_.clear();
            normalThumbnailSelectionAnchor_.reset();
            return;
        }
        if (workspaceMode_ != WorkspaceMode::Compare) return;
        for (const auto& path : paths) {
            if (!SamePath(path, CurrentSourcePath()) || !CompareAnyRoleForPath(path)) {
                AppendExternalPathToCompareSession(path);
            }
        }
        normalThumbnailSelection_.clear();
        normalThumbnailSelectionAnchor_.reset();
    }

    void FinishThumbnailCompareRestore() {
        if (!pendingThumbnailCompareRestore_) return;
        auto saved = std::move(*pendingThumbnailCompareRestore_);
        pendingThumbnailCompareRestore_.reset();
        if (workspaceMode_ != WorkspaceMode::Normal || !normalThumbnailBrowserState_.visible ||
            !SamePath(saved.directory, ThumbnailCommittedDirectory())) return;
        normalThumbnailSelection_ = std::move(saved.selection);
        PruneThumbnailInputSelection();
        normalThumbnailSelectionAnchor_.reset();
        const auto candidates = ThumbnailInputCandidates();
        const auto anchor = std::find_if(candidates.begin(),candidates.end(),
            [&](const auto& path) { return !saved.anchorPath.empty() && SamePath(path,saved.anchorPath); });
        if (anchor != candidates.end()) normalThumbnailSelectionAnchor_ = static_cast<std::size_t>(anchor-candidates.begin());
        normalThumbnailBrowserState_.scrollRow = saved.scrollRow;
        normalThumbnailBrowserState_.prefetchPending = true;
        UpdateToolbarState();
        InvalidateImageViewport();
    }

    void RestoreThumbnailCompareReturn() {
        if (!thumbnailCompareReturn_) return;
        auto saved = std::move(*thumbnailCompareReturn_);
        thumbnailCompareReturn_.reset();
        const bool directoryChanged = !saved.directory.empty() && !SamePath(saved.directory, ThumbnailCommittedDirectory());
        StopThumbnailRecursiveSearch();
        normalThumbnailRecursiveSearchActive_ = false;
        normalThumbnailRecursiveSearchFiles_.clear();
        normalThumbnailRecursiveSearchSeen_.clear();
        normalThumbnailRecursiveSearchDiscoveredCount_ = 0u;
        folderBrowse_.ThumbnailFilter() = saved.filter;
        folderBrowse_.SetThumbnailSimilarityReferencePath(saved.similarityReference);
        folderBrowse_.SetThumbnailSort(saved.sort);
        thumbnailSearchIncludeSubfoldersApplied_ = thumbnailSearchIncludeSubfoldersDraft_ = saved.includeSubfolders;
        normalThumbnailScrollByDirectory_[ThumbnailDirectoryStateKey(saved.directory)] = saved.scrollRow;
        InvalidateNormalThumbnailBrowserCandidateCache();
        normalThumbnailSelection_.clear();
        normalThumbnailSelectionAnchor_.reset();
        normalThumbnailBrowserState_.visible = true;
        normalThumbnailBrowserState_.closing = false;
        normalThumbnailBrowserState_.transitionStartedAt = 0u;
        normalThumbnailBrowserState_.scrollRow = saved.scrollRow;
        normalThumbnailBrowserState_.prefetchPending = true;
        EnsureThumbnailSearchEdit();
        thumbnailSearchDraftQuery_ = folderBrowse_.ThumbnailFilter().filenameQuery;
        if (thumbnailSearchEdit_) SetWindowTextW(thumbnailSearchEdit_, thumbnailSearchDraftQuery_.c_str());
        CancelThumbnailSearchDebounce();
        // A selection belongs to the committed grid, never the old directory
        // while the next scan is running. Restore only after its final result.
        const bool recursive = saved.includeSubfolders && !saved.filter.filenameQuery.empty();
        if (directoryChanged) NavigateThumbnailBrowserToFolder(saved.directory, false);
        else if (recursive) QueueThumbnailRecursiveSearch();
        pendingThumbnailCompareRestore_ = std::move(saved);
        thumbnailCompareRestoreGeneration_ = folderBrowse_.CurrentScanGeneration();
        if ((!directoryChanged && !recursive) || !folderBrowse_.FolderScanPending()) FinishThumbnailCompareRestore();
        LayoutThumbnailSearchEdit();
        UpdateToolbarState();
        InvalidateImageViewport();
    }

    void TryResumePendingThumbnailCompareOpen() {
        if (pendingThumbnailComparePaths_.size() < 2u || workspaceMode_ != WorkspaceMode::Normal ||
            !currentImage_ || !bitmap_) return;
        if (LogicalCacheKey(pendingThumbnailComparePaths_.front()) != LogicalCacheKey(CurrentSourcePath())) {
            if (!folderBrowse_.InitialPathResolvePending()) {
                pendingThumbnailComparePaths_.clear();
                RestoreThumbnailCompareReturn();
            }
            return;
        }
        if (!CurrentImageActuallyDisplays(pendingThumbnailComparePaths_.front())) return;
        normalThumbnailSelection_ = pendingThumbnailComparePaths_;
        pendingThumbnailComparePaths_.clear();
        OpenNormalThumbnailSelectionInCompare();
    }

    bool ShowThumbnailBrowserContextMenu(int comparePane, int clientX, int clientY, int screenX, int screenY) {
        const bool compact = comparePane >= 0;
        if (compact) {
            if (workspaceMode_ != WorkspaceMode::Compare || !ComparePaneShowsThumbnailBrowser(comparePane)) return false;
        } else {
            if (!normalThumbnailBrowserState_.visible || workspaceMode_ != WorkspaceMode::Normal) return false;
        }
        const auto chrome = compact
            ? BuildCompareThumbnailBrowserChromeLayout(comparePane)
            : BuildNormalThumbnailBrowserChromeLayout();
        if (ThumbnailSidebarVisibilityProgress() > 0.90f &&
            IsPointInsideRect(chrome.sidebar, static_cast<float>(clientX), static_cast<float>(clientY))) {
            const auto hit = ThumbnailSidebarHitAtPointInLayout(
                chrome, clientX, clientY, compact, ThumbnailBrowserSidebarInfoPath(comparePane));
            if (!hit) return true;
            thumbnailSidebarContextPath_ = hit->path;
            std::vector<ContextPopupItem> items;
            if (ThumbnailFolderIsFavorite(hit->path)) items.push_back({kThumbnailContextUnpinFolder, L"从常用文件夹取消固定", true, false});
            else items.push_back({kThumbnailContextPinFolder, L"固定到常用文件夹", true, false});
            ShowRoundedContextPopup(std::move(items), screenX, screenY);
            return true;
        }
        const auto item = compact
            ? CompareThumbnailBrowserItemAtPoint(comparePane, clientX, clientY)
            : NormalThumbnailBrowserItemAtPoint(clientX, clientY);
        // Thumbnail-browser blank space intentionally has no context menu. Consume
        // WM_CONTEXTMENU so it cannot fall through to the ordinary image menu.
        if (!item) return true;
        const auto path = compact
            ? CompareThumbnailBrowserImagePathForItem(comparePane, *item)
            : NormalThumbnailBrowserImagePathForItem(*item);
        if (path) {
            if (!NormalThumbnailSelectionContains(*path)) {
                if (compact) SetCompareThumbnailSingleSelection(comparePane, *item);
                else SetNormalThumbnailSingleSelection(*item);
            }
            std::vector<ContextPopupItem> items;
            items.push_back({kThumbnailContextMatchSimilar, L"以此图匹配相似图片", true, false});
            items.push_back({kThumbnailContextCompareSelection,
                (compact || workspaceMode_ == WorkspaceMode::Compare) ? L"追加到对比模式" : L"打开到对比模式",
                normalThumbnailSelection_.size() >= 2u, false});
            if (!compact && workspaceMode_ != WorkspaceMode::Compare) {
                items.push_back({kThumbnailContextCollageSelection, L"打开到拼合图片",
                    normalThumbnailSelection_.size() >= 2u, false});
            }
            thumbnailContextSimilarPath_ = *path;
            const bool canAutoExportFormat = !path->empty() && IsAutoExportImageExtension(*path);
            if (canAutoExportFormat) {
                const bool canAutoExportNow = (!compact || !autoCompareTransferActive_) &&
                    CurrentOperationGate().CanStartAutoImageExport().allowed && !batchConversionDialogActive_;
                items.push_back({kThumbnailContextExportImage, L"导出图片", canAutoExportNow, false});
            }
            ShowRoundedContextPopup(std::move(items), screenX, screenY);
            if (canAutoExportFormat && contextPopupWindow_) {
                PendingContextExportTarget target{};
                target.path = *path;
                target.context.source = compact
                    ? AutoImageExportRequestSource::CompareThumbnailContextMenu
                    : AutoImageExportRequestSource::NormalThumbnailContextMenu;
                if (compact) {
                    target.context.comparePane = comparePane;
                    target.context.compareRole = CompareRoleAtPane(comparePane);
                }
                target.expectedCommandId = kThumbnailContextExportImage;
                target.armed = true;
                pendingContextExport_ = std::move(target);
            }
            return true;
        }
        return true;
    }

    bool ShowNormalThumbnailBrowserContextMenu(int clientX, int clientY, int screenX, int screenY) {
        return ShowThumbnailBrowserContextMenu(-1, clientX, clientY, screenX, screenY);
    }

    void UpdateNormalThumbnailBrowserHover(int x, int y) {
        if (!normalThumbnailBrowserState_.visible || normalThumbnailBrowserState_.closing) {
            if (normalThumbnailBrowserState_.hoverItem) {
                normalThumbnailBrowserState_.hoverItem.reset();
                ClearThumbnailFilenameTooltip();
                InvalidateImageViewport();
            }
            return;
        }
        const auto next = NormalThumbnailBrowserItemAtPoint(x, y);
        if (next == normalThumbnailBrowserState_.hoverItem) return;
        normalThumbnailBrowserState_.hoverItem = next;
        ClearThumbnailFilenameTooltip();
        if (next) {
            const auto& folders = ThumbnailBrowserChildFolders();
            const auto& candidates = NormalThumbnailBrowserCandidateIndices();
            const auto& sourceFiles = NormalThumbnailBrowserSourceFiles();
            const D2D1_RECT_F side = NormalThumbnailBrowserGridRect();
            const CompareEmptyPickerLayout layout = BuildNormalThumbnailBrowserLayout(side, folders.size() + candidates.size());
            if (*next >= layout.firstItem && *next < layout.firstItem + layout.visibleCapacity) {
                std::wstring tooltipPath;
                if (*next < folders.size()) tooltipPath = folders[*next];
                else {
                    const std::size_t ordinal = *next - folders.size();
                    if (ordinal < candidates.size() && candidates[ordinal] < sourceFiles.size())
                        tooltipPath = sourceFiles[candidates[ordinal]];
                }
                if (!tooltipPath.empty()) SetThumbnailFilenameTooltip(
                    tooltipPath, CompareEmptyPickerCellRect(layout, *next - layout.firstItem));
            }
        }
        InvalidateImageViewport();
    }

    void DrawThumbnailFolderGlyph(const D2D1_RECT_F& imageRect, float opacity) {
        if (!renderTarget_) return;
        ID2D1SolidColorBrush* fill = GetCachedSolidColorBrush(
            D2D1::ColorF(0.95f, 0.75f, 0.42f, 0.92f * opacity));
        ID2D1SolidColorBrush* stroke = GetCachedSolidColorBrush(
            D2D1::ColorF(0.68f, 0.45f, 0.18f, 0.92f * opacity));
        const float width = std::max(UiF(20.0f), (imageRect.right - imageRect.left) * 0.62f);
        const float height = std::max(UiF(16.0f), width * 0.62f);
        const float left = (imageRect.left + imageRect.right - width) * 0.5f;
        const float top = (imageRect.top + imageRect.bottom - height) * 0.5f + UiF(4.0f);
        const D2D1_RECT_F body = D2D1::RectF(left, top, left + width, top + height);
        const D2D1_RECT_F tab = D2D1::RectF(left + UiF(5.0f), top - UiF(7.0f),
            left + width * 0.47f, top + UiF(2.0f));
        if (fill) {
            renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(body, UiF(5.0f), UiF(5.0f)), fill);
            renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(tab, UiF(4.0f), UiF(4.0f)), fill);
        }
        if (stroke) {
            renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(body, UiF(5.0f), UiF(5.0f)), stroke, UiF(1.2f));
            renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(tab, UiF(4.0f), UiF(4.0f)), stroke, UiF(1.0f));
        }
        SafeRelease(stroke);
        SafeRelease(fill);
    }

    void DrawThumbnailBrowserGrid(const D2D1_RECT_F& backdropRect, int comparePane, float progress) {
        const bool compact = comparePane >= 0;
        const auto chrome = compact
            ? BuildCompareThumbnailBrowserChromeLayout(comparePane)
            : BuildNormalThumbnailBrowserChromeLayout();
        const D2D1_RECT_F grid = chrome.grid;
        ID2D1SolidColorBrush* backdrop = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kSurfacePanel, 0.98f * progress));
        if (backdrop) renderTarget_->FillRectangle(backdropRect, backdrop);
        SafeRelease(backdrop);

        renderTarget_->PushAxisAlignedClip(grid, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        D2D1_MATRIX_3X2_F previousTransform{};
        renderTarget_->GetTransform(&previousTransform);
        const bool animatingOpen = compact
            ? CompareThumbnailBrowserTransitionAnimating(comparePane)
            : NormalThumbnailBrowserTransitionAnimating();
        if (animatingOpen) {
            const float scale = (compact ? 0.96f : 0.94f) + (compact ? 0.04f : 0.06f) * progress;
            const D2D1_POINT_2F center = D2D1::Point2F(
                (grid.left + grid.right) * 0.5f, (grid.top + grid.bottom) * 0.5f);
            renderTarget_->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale, center) * previousTransform);
        }

        const auto& folders = ThumbnailBrowserChildFolders();
        const auto& candidates = compact
            ? CompareEmptyPickerCandidateIndices(comparePane)
            : NormalThumbnailBrowserCandidateIndices();
        const auto& sourceFiles = NormalThumbnailBrowserSourceFiles();
        const std::size_t totalItems = folders.size() + candidates.size();
        const CompareEmptyPickerLayout layout = compact
            ? BuildCompareEmptyPickerLayout(comparePane, grid, totalItems)
            : BuildNormalThumbnailBrowserLayout(grid, totalItems);
        const std::size_t roleIndex = compact ? CompareRoleIndex(CompareRoleAtPane(comparePane)) : 0u;
        const std::size_t storageIndex = compact ? CompareStorageIndexForPane(comparePane) : 0u;
        const ThumbnailBrowserState& state = compact
            ? compareThumbnailBrowserStates_[roleIndex]
            : normalThumbnailBrowserState_;
        const float cardRadius = UiF(compact ? 7.0f : 8.0f);

        ID2D1SolidColorBrush* tile = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kSurfaceCard, 0.98f * progress));
        ID2D1SolidColorBrush* placeholderFill = GetCachedSolidColorBrush(D2D1::ColorF(0.94f, 0.94f, 0.94f, 0.90f * progress));
        ID2D1SolidColorBrush* hoverShadow = GetCachedSolidColorBrush(D2D1::ColorF(0.08f, 0.10f, 0.14f, 0.10f * progress));
        ID2D1SolidColorBrush* border = GetCachedSolidColorBrush(D2D1::ColorF(
            fasticc::UiPalette::kDivider.Rf(),
            fasticc::UiPalette::kDivider.Gf(),
            fasticc::UiPalette::kDivider.Bf(), (compact ? 0.85f : 0.92f) * progress));
        ID2D1SolidColorBrush* accent = GetCachedSolidColorBrush(D2D1::ColorF(
            fasticc::UiPalette::kBrandAccent.Rf(),
            fasticc::UiPalette::kBrandAccent.Gf(),
            fasticc::UiPalette::kBrandAccent.Bf(), 1.0f * progress));
        ID2D1SolidColorBrush* currentOutline = GetCachedSolidColorBrush(D2D1::ColorF(
            fasticc::UiPalette::kBrandAccent.Rf(),
            fasticc::UiPalette::kBrandAccent.Gf(),
            fasticc::UiPalette::kBrandAccent.Bf(), 0.98f * progress));
        ID2D1SolidColorBrush* hoverOutline = GetCachedSolidColorBrush(D2D1::ColorF(
            fasticc::UiPalette::kControlBorder.Rf(),
            fasticc::UiPalette::kControlBorder.Gf(),
            fasticc::UiPalette::kControlBorder.Bf(), 0.95f * progress));
        ID2D1SolidColorBrush* browserTextBrush = GetCachedSolidColorBrush(D2D1::ColorF(
            fasticc::UiPalette::kTextPrimary.Rf(),
            fasticc::UiPalette::kTextPrimary.Gf(),
            fasticc::UiPalette::kTextPrimary.Bf(), 0.95f * progress));
        ID2D1SolidColorBrush* roleFill = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kBrandHoverFill, 0.98f * progress));
        ID2D1SolidColorBrush* roleText = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kToolSelectedText, progress));
        const std::size_t lastItem = std::min(totalItems, layout.firstItem + layout.visibleCapacity);
        for (std::size_t item = layout.firstItem, visible = 0u; item < lastItem; ++item, ++visible) {
            D2D1_RECT_F cell = CompareEmptyPickerCellRect(layout, visible);
            const bool hovered = !state.closing && state.hoverItem && *state.hoverItem == item;
            if (hovered && hoverShadow) {
                const D2D1_RECT_F shadowRect = D2D1::RectF(
                    cell.left, cell.top + UiF(1.0f), cell.right, cell.bottom + UiF(3.0f));
                renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(shadowRect, UiF(compact ? 8.0f : 9.0f), UiF(compact ? 8.0f : 9.0f)), hoverShadow);
            }
            if (tile) renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(cell, cardRadius, cardRadius), tile);
            if (border) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(cell, cardRadius, cardRadius), border, UiF(1.0f));
            if (hovered && hoverOutline) {
                renderTarget_->DrawRoundedRectangle(
                    D2D1::RoundedRect(cell, cardRadius, cardRadius), hoverOutline, UiF(compact ? 1.5f : 1.6f));
            }
            const D2D1_RECT_F imageRect = ThumbnailCardImageRect(cell);
            if (item < folders.size()) {
                DrawThumbnailFolderGlyph(imageRect, progress);
                std::wstring folderName = std::filesystem::path(folders[item]).filename().wstring();
                if (folderName.empty()) folderName = folders[item];
                DrawThumbnailCardLabel(cell, folderName, browserTextBrush);
                if (!compact && normalThumbnailFocusedItem_ && *normalThumbnailFocusedItem_ == item && currentOutline) {
                    renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(cell, cardRadius, cardRadius), currentOutline, UiF(1.5f));
                }
                continue;
            }
            const std::size_t ordinal = item - folders.size();
            if (ordinal >= candidates.size()) continue;
            const std::size_t fileIndex = candidates[ordinal];
            if (fileIndex >= sourceFiles.size()) continue;
            const std::wstring& path = sourceFiles[fileIndex];
            ID2D1Bitmap* thumb = ThumbnailBitmapForPath(path);
            const bool sourceMissing = ThumbnailPrefetchMissingForCurrentEpoch(path);
            const bool sourceFailed = !thumb && !sourceMissing && ThumbnailPrefetchFailedForCurrentEpoch(path);
            const bool sourceLoading = !thumb && !sourceMissing && !sourceFailed &&
                (state.prefetchPending || imageCache_.IsBrowsePrefetchPathInFlight(
                    LogicalCacheKey(path), imageCache_.CurrentPrefetchEpoch()));
            if (thumb) {
                const D2D1_SIZE_U size = thumb->GetPixelSize();
                const float aw = std::max(1.0f, imageRect.right - imageRect.left);
                const float ah = std::max(1.0f, imageRect.bottom - imageRect.top);
                const float scale = std::min(aw / std::max<UINT>(1u, size.width), ah / std::max<UINT>(1u, size.height));
                const float dw = size.width * scale;
                const float dh = size.height * scale;
                const float cx = (imageRect.left + imageRect.right) * 0.5f;
                const float cy = (imageRect.top + imageRect.bottom) * 0.5f;
                const bool thumbnailAnimating = NormalThumbnailBrowserTransitionAnimating() ||
                    CompareThumbnailBrowserTransitionAnimating() || thumbnailSidebarAnimationActive_ ||
                    pointerInteractionOwner_ == fasticc::PointerInteractionOwner::ThumbnailScrollbar;
                DrawBitmapScaled(thumb, D2D1::RectF(cx - dw * 0.5f, cy - dh * 0.5f, cx + dw * 0.5f, cy + dh * 0.5f),
                    progress, thumbnailAnimating ? D2D1_INTERPOLATION_MODE_LINEAR : D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
                if (sourceMissing) DrawThumbnailMissingBadge(imageRect, progress);
            } else if (sourceMissing) {
                DrawThumbnailMissingPlaceholder(imageRect, progress);
            } else if (sourceFailed) {
                DrawThumbnailLoadFailurePlaceholder(imageRect, progress);
            } else if (sourceLoading) {
                DrawThumbnailLoadingPlaceholder(imageRect, progress);
            } else if (placeholderFill) {
                renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(imageRect, UiF(5.0f), UiF(5.0f)), placeholderFill);
            }
            DrawThumbnailCellFormatBadge(imageRect, path, progress);
            // A source already in another pane is identified without tinting its pixels.
            const int otherPane = compact ? OtherComparePaneForDisplayedPath(comparePane, path) : -1;
            if (otherPane >= 0 && roleFill && roleText &&
                imageRect.right - imageRect.left >= UiF(56.0f) &&
                imageRect.bottom - imageRect.top >= UiF(45.0f)) {
                const auto roleBadge = D2D1::RectF(imageRect.left + UiF(4.0f), imageRect.top + UiF(4.0f),
                    imageRect.left + UiF(52.0f), imageRect.top + UiF(23.0f));
                renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(roleBadge, UiF(4.0f), UiF(4.0f)), roleFill);
                DrawThumbnailText(CompareRoleImageLabel(CompareRoleAtPane(otherPane)), roleBadge,
                    roleText, DWRITE_TEXT_ALIGNMENT_CENTER);
            }
            DrawThumbnailCardLabel(cell, ThumbnailFilename(path), browserTextBrush);
            if (NormalThumbnailSelectionContains(path) && accent) {
                renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(cell, cardRadius, cardRadius), accent, UiF(1.5f));
            } else if (compact
                    ? (!compareSession_.PanePath()[storageIndex].empty() && SamePath(path, compareSession_.PanePath()[storageIndex]) && currentOutline)
                    : (SamePath(path, CurrentSourcePath()) && currentOutline)) {
                renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(cell, cardRadius, cardRadius), currentOutline, UiF(1.5f));
            }
            if (!compact && normalThumbnailFocusedItem_ && *normalThumbnailFocusedItem_ == item && accent) {
                const float inset = UiF(3.0f);
                const auto focus = D2D1::RectF(cell.left + inset, cell.top + inset, cell.right - inset, cell.bottom - inset);
                if (focus.right > focus.left && focus.bottom > focus.top) {
                    renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(focus, UiF(4.0f), UiF(4.0f)), accent, UiF(1.0f));
                }
            }
        }
        if (totalItems == 0u && ThumbnailDirectoryLoading()) {
            DrawThumbnailText(L"正在读取文件夹…", grid, browserTextBrush, DWRITE_TEXT_ALIGNMENT_CENTER);
        } else if (ThumbnailSearchNoResultsReady(totalItems)) {
            DrawThumbnailText(L"当前搜索条件无匹配结果",
                D2D1::RectF(grid.left, grid.top, grid.right, std::max(grid.top + UiF(24.0f), grid.bottom - UiF(36.0f))),
                browserTextBrush, DWRITE_TEXT_ALIGNMENT_CENTER);
            DrawThumbnailEmptyStateClearButton(grid, progress);
        } else if (totalItems == 0u && ThumbnailEmptyFilterOrSearchActive()) {
            DrawThumbnailText(L"当前筛选条件无匹配结果",
                D2D1::RectF(grid.left, grid.top, grid.right, std::max(grid.top + UiF(24.0f), grid.bottom - UiF(36.0f))),
                browserTextBrush, DWRITE_TEXT_ALIGNMENT_CENTER);
            DrawThumbnailEmptyStateClearButton(grid, progress);
        } else if (compact && totalItems == 0u) {
            DrawThumbnailText(L"暂无可比较图片\n选择左侧文件夹，或将图片拖入此处",
                grid, browserTextBrush, DWRITE_TEXT_ALIGNMENT_CENTER);
        } else if (totalItems == 0u) {
            DrawThumbnailText(L"当前文件夹没有图片", grid, browserTextBrush, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        DrawThumbnailRecursiveSearchStatus(grid, progress);
        DrawThumbnailDimensionProbeStatus(grid, progress);
        const bool scrollbarActive = compact
            ? ((pointerInteractionOwner_ == fasticc::PointerInteractionOwner::ThumbnailScrollbar &&
                thumbnailScrollbarDragComparePane_ == comparePane) ||
               (thumbnailScrollbarHovered_ && ComparePaneAtPoint(thumbnailChromePointer_.x, thumbnailChromePointer_.y) == comparePane))
            : ((pointerInteractionOwner_ == fasticc::PointerInteractionOwner::ThumbnailScrollbar &&
                thumbnailScrollbarDragComparePane_ < 0) || thumbnailScrollbarHovered_);
        DrawThumbnailGridScrollbar(grid, layout, state.scrollRow, progress, scrollbarActive);
        const bool marqueeVisible = normalThumbnailMarqueeActive_ && normalThumbnailMarqueeMoved_ && accent &&
            (compact ? compareThumbnailMarqueePane_ == comparePane : compareThumbnailMarqueePane_ < 0);
        if (marqueeVisible) {
            const RECT drag = NormalThumbnailMarqueeRect();
            const D2D1_RECT_F marquee = D2D1::RectF(static_cast<float>(drag.left), static_cast<float>(drag.top),
                static_cast<float>(drag.right), static_cast<float>(drag.bottom));
            ID2D1SolidColorBrush* marqueeFill = GetCachedSolidColorBrush(D2D1::ColorF(
                fasticc::UiPalette::kBrandAccent.Rf(),
                fasticc::UiPalette::kBrandAccent.Gf(),
                fasticc::UiPalette::kBrandAccent.Bf(), 0.12f * progress));
            if (marqueeFill) renderTarget_->FillRectangle(marquee, marqueeFill);
            renderTarget_->DrawRectangle(marquee, accent, UiF(1.2f));
            SafeRelease(marqueeFill);
        }
        SafeRelease(roleText); SafeRelease(roleFill);
        SafeRelease(browserTextBrush); SafeRelease(hoverOutline); SafeRelease(currentOutline); SafeRelease(accent);
        SafeRelease(border); SafeRelease(hoverShadow); SafeRelease(placeholderFill); SafeRelease(tile);
        renderTarget_->SetTransform(previousTransform);
        renderTarget_->PopAxisAlignedClip();
        DrawThumbnailBrowserChrome(chrome, comparePane, progress);
    }

    void DrawNormalThumbnailBrowser() {
        if (!renderTarget_ || !timelineTextFormat_ || !normalThumbnailBrowserState_.visible) return;
        RECT canvas = ImageCanvasRect();
        const D2D1_RECT_F finalSide = D2D1::RectF(static_cast<float>(canvas.left), static_cast<float>(canvas.top),
            static_cast<float>(canvas.right), static_cast<float>(canvas.bottom));
        if (normalThumbnailBrowserState_.closing) {
            const bool transitionAnimating = NormalThumbnailBrowserTransitionAnimating();
            const bool selectedContentReady = NormalThumbnailBrowserSelectedContentReady();
            if (transitionAnimating || !selectedContentReady) {
                // Never expose the previous full-size source after the F close
                // animation has reached its endpoint. Hold the selected thumbnail
                // at the final geometry until the requested source can be painted.
                DrawNormalThumbnailBrowserTransitionOverlay(finalSide, !transitionAnimating);
            }
            // Paint is presentation-only. The ready/timer commit paths own state
            // finalization, so a completed grid can never schedule a second,
            // unrelated full-window repaint one or two seconds later.
            return;
        }
        float progress = 1.0f;
        if (NormalThumbnailBrowserTransitionAnimating()) {
            progress = std::clamp(NormalThumbnailBrowserTransitionProgress(), 0.0f, 1.0f);
        }
        DrawThumbnailBrowserGrid(finalSide, -1, progress);
    }

    void ApplyThumbnailSizeChange(int presetMode, int customCellDip) {
        std::size_t normalAnchorItem = 0u;
        if (normalThumbnailBrowserState_.visible) {
            const auto oldLayout = BuildNormalThumbnailBrowserLayout(
                NormalThumbnailBrowserGridRect(), NormalThumbnailBrowserDisplayItemCount());
            normalAnchorItem = oldLayout.firstItem;
        }
        std::array<std::size_t, 4> compareAnchorItems{};
        if (workspaceMode_ == WorkspaceMode::Compare) {
            for (int p = 0; p < ComparePaneCount(); ++p) {
                if (ComparePaneShowsThumbnailBrowser(p)) {
                    const auto total = ThumbnailBrowserChildFolders().size() + CompareEmptyPickerCandidateIndices(p).size();
                    const auto oldLayout = BuildCompareEmptyPickerLayout(p, CompareThumbnailBrowserGridRect(p), total);
                    compareAnchorItems[CompareRoleIndex(CompareRoleAtPane(p))] = oldLayout.firstItem;
                }
            }
        }

        settings_.thumbnailSizeMode = std::clamp(presetMode, 0, 2);
        settings_.thumbnailCustomCellDip = customCellDip > 0 ? std::clamp(customCellDip, 84, 520) : 0;
        QueueSettingsSave();

        if (normalThumbnailBrowserState_.visible) {
            normalThumbnailBrowserState_.scrollRow = 0;
            const auto newLayout = BuildNormalThumbnailBrowserLayout(
                NormalThumbnailBrowserGridRect(), NormalThumbnailBrowserDisplayItemCount());
            const int maxScroll = std::max(0, newLayout.totalRows - newLayout.visibleRows);
            normalThumbnailBrowserState_.scrollRow = std::clamp(
                static_cast<int>(normalAnchorItem / static_cast<std::size_t>(std::max(1, newLayout.columns))),
                0, maxScroll);
            normalThumbnailBrowserState_.hoverItem.reset();
            normalThumbnailBrowserState_.prefetchPending = true;
            QueueNormalThumbnailBrowserPrefetch();
        }
        if (workspaceMode_ == WorkspaceMode::Compare) {
            for (int p = 0; p < ComparePaneCount(); ++p) {
                if (!ComparePaneShowsThumbnailBrowser(p)) continue;
                const std::size_t roleIdx = CompareRoleIndex(CompareRoleAtPane(p));
                compareThumbnailBrowserStates_[roleIdx].scrollRow = 0;
                const auto total = ThumbnailBrowserChildFolders().size() + CompareEmptyPickerCandidateIndices(p).size();
                const auto newLayout = BuildCompareEmptyPickerLayout(p, CompareThumbnailBrowserGridRect(p), total);
                const int maxScroll = std::max(0, newLayout.totalRows - newLayout.visibleRows);
                compareThumbnailBrowserStates_[roleIdx].scrollRow = std::clamp(
                    static_cast<int>(compareAnchorItems[roleIdx] / static_cast<std::size_t>(std::max(1, newLayout.columns))),
                    0, maxScroll);
                compareThumbnailBrowserStates_[roleIdx].hoverItem.reset();
                compareThumbnailBrowserStates_[roleIdx].prefetchPending = true;
                QueueCompareEmptyPickerPrefetch(p);
            }
        }
        ClearThumbnailFilenameTooltip();
        InvalidateImageViewport();
    }

    bool StepThumbnailSizeByWheel(short delta, bool compareCompact, float gridWidthDip) {
        if (delta == 0) return false;
        const int steps = ConsumeThumbnailWheelNotches(thumbnailSizeWheelRemainder_, delta);
        if (steps == 0) return true;
        int currentDip = settings_.thumbnailCustomCellDip;
        if (currentDip <= 0) {
            const auto style = BuildAdaptiveThumbnailGridStyle(UiF(gridWidthDip), compareCompact);
            const float preferred = std::clamp(
                UiF(gridWidthDip) / std::max(1.0f, style.preferredDivisor),
                style.preferredMin, style.preferredMax);
            const float dpiScale = static_cast<float>(currentDpi_ == 0 ? 96u : currentDpi_) / 96.0f;
            currentDip = static_cast<int>(std::lround((preferred / std::max(0.5f, dpiScale)) / (compareCompact ? 0.80f : 1.0f)));
        }
        const int nextDip = std::clamp(currentDip + steps * 24, 84, 520);
        if (nextDip == settings_.thumbnailCustomCellDip) return true;
        ApplyThumbnailSizeChange(ClassifyThumbnailSizePresetFromDip(nextDip), nextDip);
        return true;
    }

    bool HandleThumbnailPopupWheel(const NormalThumbnailBrowserChromeLayout& chrome, short delta, bool compact) {
        const float step = (delta > 0 ? -1.0f : 1.0f) * UiF(32.0f);
        if (normalThumbnailFilterExpanded_) {
            const float maxBottom = chrome.canvas.bottom - UiF(compact ? 8.0f : 12.0f);
            const auto popup = BuildThumbnailFilterPopupLayout(
                chrome.popupPanel.left, chrome.popupPanel.top, chrome.popupPanel.right,
                maxBottom, thumbnailFilterPopupScrollOffset_, compact);
            const float next = std::clamp(popup.scrollOffset + step, 0.0f, popup.maxScroll);
            if (std::fabs(next - thumbnailFilterPopupScrollOffset_) > 0.5f) {
                thumbnailFilterPopupScrollOffset_ = next;
                LayoutThumbnailCustomFilterEdit();
                InvalidateImageViewport();
            }
            return true;
        }
        if (thumbnailQuickFilterPopup_ != ThumbnailQuickFilterPopup::None) {
            return true;
        }
        if (normalThumbnailSortExpanded_) {
            const float contentH = static_cast<float>(kThumbnailSortVisualChoices.size()) * UiF(26.0f) + UiF(18.0f);
            const float maxScroll = std::max(0.0f, contentH - (chrome.popupPanel.bottom - chrome.popupPanel.top));
            const float next = std::clamp(thumbnailSortPopupScrollOffset_ + step, 0.0f, maxScroll);
            if (std::fabs(next - thumbnailSortPopupScrollOffset_) > 0.5f) {
                thumbnailSortPopupScrollOffset_ = next;
                InvalidateImageViewport();
            }
            return true;
        }
        return false;
    }

    bool HandleThumbnailBrowserWheel(int comparePane, int x, int y, short delta, bool ctrlDown = false) {
        if (delta == 0) return false;
        const bool compact = comparePane >= 0;
        if (compact) {
            if (workspaceMode_ != WorkspaceMode::Compare || !ComparePaneShowsThumbnailBrowser(comparePane)) return false;
        } else {
            if (!normalThumbnailBrowserState_.visible || workspaceMode_ != WorkspaceMode::Normal) return false;
        }
        const auto chrome = compact
            ? BuildCompareThumbnailBrowserChromeLayout(comparePane)
            : BuildNormalThumbnailBrowserChromeLayout();
        if (AnyThumbnailPopupExpanded() &&
            (!compact || thumbnailChromeActiveComparePane_ == comparePane) &&
            chrome.popupPanel.right > chrome.popupPanel.left &&
            IsPointInsideRect(chrome.popupPanel, static_cast<float>(x), static_cast<float>(y))) {
            // The popup owns pointer/wheel input while open. Never scroll or hover the
            // thumbnail grid through a visible menu surface.
            return HandleThumbnailPopupWheel(chrome, delta, compact);
        }
        if (ThumbnailSidebarVisibilityProgress() > 0.90f &&
            IsPointInsideRect(chrome.sidebar, static_cast<float>(x), static_cast<float>(y))) {
            const std::size_t visibleRows = CurrentThumbnailSidebarTreeRowCapacity();
            return ScrollThumbnailSidebarTree(delta, visibleRows ? visibleRows : 1u);
        }
        const D2D1_RECT_F side = chrome.grid;
        if (!compact && !IsPointInsideRect(side, static_cast<float>(x), static_cast<float>(y))) return false;
        if ((ctrlDown || (GetKeyState(VK_CONTROL) & 0x8000) != 0) &&
            IsPointInsideRect(side, static_cast<float>(x), static_cast<float>(y))) {
            const float dpiScale = static_cast<float>(currentDpi_ == 0 ? 96u : currentDpi_) / 96.0f;
            const float gridWidthDip = (side.right - side.left) / std::max(0.5f, dpiScale);
            return StepThumbnailSizeByWheel(delta, compact, gridWidthDip);
        }
        const std::size_t totalItems = ThumbnailBrowserChildFolders().size() +
            (compact ? CompareEmptyPickerCandidateIndices(comparePane).size() : NormalThumbnailBrowserCandidateIndices().size());
        const CompareEmptyPickerLayout layout = compact
            ? BuildCompareEmptyPickerLayout(comparePane, side, totalItems)
            : BuildNormalThumbnailBrowserLayout(side, totalItems);
        ThumbnailBrowserState& state = compact
            ? compareThumbnailBrowserStates_[CompareRoleIndex(CompareRoleAtPane(comparePane))]
            : normalThumbnailBrowserState_;
        const int maxScroll = std::max(0, layout.totalRows - layout.visibleRows);
        const int steps = ConsumeThumbnailWheelNotches(state.scrollWheelRemainder, delta);
        if (steps == 0) return true;
        const int next = std::clamp(state.scrollRow - steps, 0, maxScroll);
        if (next != state.scrollRow) {
        ClearThumbnailFilenameTooltip();
            state.hoverItem.reset();
            state.scrollRow = next;
            state.prefetchPending = true;
            if (compact) {
                QueueCompareEmptyPickerPrefetch(comparePane);
                InvalidateComparePane(comparePane);
            } else {
                QueueNormalThumbnailBrowserPrefetch();
                InvalidateImageViewport();
            }
        }
        return true;
    }

    bool HandleNormalThumbnailBrowserWheel(int x, int y, short delta, bool ctrlDown = false) {
        return HandleThumbnailBrowserWheel(-1, x, y, delta, ctrlDown);
    }

    bool HandleThumbnailBrowserClick(int comparePane, int x, int y) {
        const bool compact = comparePane >= 0;
        if (compact) {
            if (!ComparePaneShowsThumbnailBrowser(comparePane)) return false;
            const std::size_t roleIndex = CompareRoleIndex(CompareRoleAtPane(comparePane));
            if (compareThumbnailBrowserStates_[roleIndex].closing) return true;
        } else {
            if (!normalThumbnailBrowserState_.visible || normalThumbnailBrowserState_.closing ||
                workspaceMode_ != WorkspaceMode::Normal) return false;
        }
        if (!compact && pendingThumbnailCompareRestore_) {
            ShowToast(L"正在恢复选片状态"); return true;
        }
        const int previousActivePane = thumbnailChromeActiveComparePane_;
        thumbnailChromeActiveComparePane_ = compact ? comparePane : -1;
        const auto chrome = compact
            ? BuildCompareThumbnailBrowserChromeLayout(comparePane)
            : BuildNormalThumbnailBrowserChromeLayout();
        const auto hitChrome = [&](const D2D1_RECT_F& rect) {
            return rect.right > rect.left && rect.bottom > rect.top &&
                IsPointInsideRect(rect, static_cast<float>(x), static_cast<float>(y));
        };
        if (compact && hitChrome(chrome.pickerCloseButton)) {
            suppressViewportDoubleClickUntil_ = GetTickCount64() +
                static_cast<ULONGLONG>(GetDoubleClickTime()) + 80u;
            CloseThumbnailPopupPanels(false);
            CloseCompareThumbnailBrowser(comparePane, false);
            LayoutThumbnailSearchEdit();
            return true;
        }
        const fasticc::ThumbnailChromeHitState hitState{
            !thumbnailSearchDraftQuery_.empty(),
            normalThumbnailFilterExpanded_,
            normalThumbnailSortExpanded_,
            ThumbnailSidebarVisibilityProgress() > 0.90f,
            ThumbnailActiveFilterCount() > 0,
            thumbnailQuickFilterPopup_ != ThumbnailQuickFilterPopup::None
        };
        const fasticc::ThumbnailChromeHitAction action = fasticc::HandleThumbnailChromeClick(
            chrome, static_cast<float>(x), static_cast<float>(y), hitState, hitChrome);

        if (action == fasticc::ThumbnailChromeHitAction::SidebarToggle) {
            ToggleThumbnailSidebar();
            return true;
        }
        if (action == fasticc::ThumbnailChromeHitAction::Back) {
            NavigateThumbnailBrowserHistory(false);
            return true;
        }
        if (action == fasticc::ThumbnailChromeHitAction::Forward) {
            NavigateThumbnailBrowserHistory(true);
            return true;
        }
        if (action == fasticc::ThumbnailChromeHitAction::Refresh) {
            QueueThumbnailDirectoryScan(folderBrowse_.ThumbnailDirectory(), true);
            return true;
        }
        if (action == fasticc::ThumbnailChromeHitAction::SearchClear) {
            ClearThumbnailSearchQuery();
            return true;
        }
        if (action == fasticc::ThumbnailChromeHitAction::SearchRecursiveToggle || hitChrome(chrome.searchRecursiveToggle)) {
            ToggleThumbnailSearchSubfolders();
            return true;
        }
        if (action == fasticc::ThumbnailChromeHitAction::SearchButton || hitChrome(chrome.searchButton)) {
            CloseThumbnailPopupPanels(false);
            EnsureThumbnailSearchEdit();
            CommitThumbnailSearchQuery();
            LayoutThumbnailSearchEdit();
            if (thumbnailSearchEdit_) SetFocus(thumbnailSearchEdit_);
            InvalidateImageViewport();
            return true;
        }
        if (action == fasticc::ThumbnailChromeHitAction::SearchField) {
            CloseThumbnailPopupPanels(false);
            EnsureThumbnailSearchEdit();
            LayoutThumbnailSearchEdit();
            if (thumbnailSearchEdit_) SetFocus(thumbnailSearchEdit_);
            InvalidateImageViewport();
            return true;
        }
        if (action == fasticc::ThumbnailChromeHitAction::QuickTimeButton ||
            action == fasticc::ThumbnailChromeHitAction::QuickSizeButton ||
            action == fasticc::ThumbnailChromeHitAction::QuickResButton) {
            const auto targetKind = action == fasticc::ThumbnailChromeHitAction::QuickTimeButton
                ? ThumbnailQuickFilterPopup::Time
                : (action == fasticc::ThumbnailChromeHitAction::QuickSizeButton
                    ? ThumbnailQuickFilterPopup::Size
                    : ThumbnailQuickFilterPopup::Resolution);
            const bool opening = thumbnailQuickFilterPopup_ != targetKind || (compact && previousActivePane != comparePane);
            CloseThumbnailPopupPanels(false);
            if (opening) thumbnailQuickFilterPopup_ = targetKind;
            SetFocus(hwnd_);
            LayoutThumbnailSearchEdit();
            InvalidateImageViewport();
            return true;
        }
        if (action == fasticc::ThumbnailChromeHitAction::FilterButton) {
            const bool opening = !normalThumbnailFilterExpanded_ || (compact && previousActivePane != comparePane);
            CloseThumbnailPopupPanels(false);
            if (opening) {
                EnsureThumbnailCustomFilterEdit();
                OpenThumbnailFilterPanelWithDraft(false);
            }
            SetFocus(hwnd_);
            LayoutThumbnailSearchEdit();
            InvalidateImageViewport();
            return true;
        }
        if (action == fasticc::ThumbnailChromeHitAction::FilterReset) {
            ApplyThumbnailFilterCommand(ThumbnailFilterReset);
            return true;
        }
        if (action == fasticc::ThumbnailChromeHitAction::SortButton) {
            const bool opening = !normalThumbnailSortExpanded_ || (compact && previousActivePane != comparePane);
            CloseThumbnailPopupPanels(false);
            normalThumbnailSortExpanded_ = opening;
            SetFocus(hwnd_);
            LayoutThumbnailSearchEdit();
            InvalidateImageViewport();
            return true;
        }
        if (action == fasticc::ThumbnailChromeHitAction::SortAscending) {
            if (ThumbnailSortSupportsDirection()) SetThumbnailSortDirection(false);
            return true;
        }
        if (action == fasticc::ThumbnailChromeHitAction::SortDescending) {
            if (ThumbnailSortSupportsDirection()) SetThumbnailSortDirection(true);
            return true;
        }
        if (normalThumbnailFilterExpanded_ && hitChrome(chrome.popupPanel)) {
            HandleThumbnailFilterPanelClick(chrome, x, y, compact);
            return true;
        }
        if (thumbnailQuickFilterPopup_ != ThumbnailQuickFilterPopup::None && hitChrome(chrome.popupPanel)) {
            HandleThumbnailQuickFilterPanelClick(chrome, x, y);
            return true;
        }
        if (normalThumbnailSortExpanded_ && hitChrome(chrome.popupPanel)) {
            HandleThumbnailSortPanelClick(chrome, x, y);
            return true;
        }
        if (action == fasticc::ThumbnailChromeHitAction::ClosePopups || normalThumbnailFilterExpanded_ || normalThumbnailSortExpanded_ || thumbnailQuickFilterPopup_ != ThumbnailQuickFilterPopup::None) {
            CloseThumbnailPopupPanels(true);
            return true;
        }
        if (action == fasticc::ThumbnailChromeHitAction::SimilarityToggle) {
            auto& filter = folderBrowse_.ThumbnailFilter();
            filter.similarityEnabled = !filter.similarityEnabled;
            if (!filter.similarityEnabled) {
                folderBrowse_.SetThumbnailSimilarityReferencePath({});
                normalThumbnailSimilarityGeneration_ = folderBrowse_.AdvanceSimilarityGeneration();
                normalThumbnailSimilarityRerankPending_ = false;
            }
            ApplyThumbnailFilterMutation();
            return true;
        }
        if (action == fasticc::ThumbnailChromeHitAction::CompareButton) {
            if (normalThumbnailSelection_.size() >= 2u) OpenNormalThumbnailSelectionInCompare();
            else ShowToast(L"请选择至少 2 张图片进行对比", fasticc::UiToastKind::Status);
            return true;
        }
        if (action == fasticc::ThumbnailChromeHitAction::CollageButton) {
            OpenNormalThumbnailSelectionInCollage();
            return true;
        }
        if (action == fasticc::ThumbnailChromeHitAction::SizeLarge) {
            ApplyThumbnailSizeChange(static_cast<int>(ThumbnailSizePreset::Large), 0);
            return true;
        }
        if (action == fasticc::ThumbnailChromeHitAction::SizeMedium) {
            ApplyThumbnailSizeChange(static_cast<int>(ThumbnailSizePreset::Medium), 0);
            return true;
        }
        if (action == fasticc::ThumbnailChromeHitAction::SizeSmall) {
            ApplyThumbnailSizeChange(static_cast<int>(ThumbnailSizePreset::Small), 0);
            return true;
        }
        if (action == fasticc::ThumbnailChromeHitAction::Sidebar) {
            if (const auto hit = ThumbnailSidebarHitAtPointInLayout(
                    chrome, x, y, compact, ThumbnailBrowserSidebarInfoPath(comparePane))) {
                if (hit->chevron) ToggleThumbnailSidebarTreeExpansion(hit->path);
                else if (!SamePath(hit->path, folderBrowse_.ThumbnailDirectory())) NavigateThumbnailBrowserToFolder(hit->path, true);
            }
            return true;
        }
        if (action == fasticc::ThumbnailChromeHitAction::TopBarConsumed) return true;

        const auto& folders = ThumbnailBrowserChildFolders();
        const auto& candidates = compact
            ? CompareEmptyPickerCandidateIndices(comparePane)
            : NormalThumbnailBrowserCandidateIndices();
        const D2D1_RECT_F side = chrome.grid;
        if (compact && !IsPointInsideRect(side, static_cast<float>(x), static_cast<float>(y))) return true;
        const std::size_t displayCount = folders.size() + candidates.size();
        if (displayCount == 0u && ThumbnailEmptyFilterOrSearchActive() &&
            IsPointInsideRect(ThumbnailEmptyStateClearButtonRect(side), static_cast<float>(x), static_cast<float>(y))) {
            ClearThumbnailEmptyStateFilters();
            return true;
        }
        ThumbnailBrowserState& state = compact
            ? compareThumbnailBrowserStates_[CompareRoleIndex(CompareRoleAtPane(comparePane))]
            : normalThumbnailBrowserState_;
        const CompareEmptyPickerLayout layout = compact
            ? BuildCompareEmptyPickerLayout(comparePane, side, displayCount)
            : BuildNormalThumbnailBrowserLayout(side, displayCount);
        if (SetThumbnailGridScrollFromPoint(side, layout, x, y, state.scrollRow)) {
            thumbnailScrollbarDragComparePane_ = compact ? comparePane : -1;
            thumbnailScrollbarHovered_ = true;
            BeginPointerInteraction(fasticc::PointerInteractionOwner::ThumbnailScrollbar);
            state.prefetchPending = true;
            if (compact) {
                QueueCompareEmptyPickerPrefetch(comparePane);
                InvalidateComparePane(comparePane);
            } else {
                QueueNormalThumbnailBrowserPrefetch();
                InvalidateImageViewport();
            }
            return true;
        }
        const auto hit = compact
            ? CompareThumbnailBrowserItemAtPoint(comparePane, x, y)
            : NormalThumbnailBrowserItemAtPoint(x, y);
        if (!hit) {
            if (compact) BeginCompareThumbnailMarquee(comparePane, x, y);
            else if (IsPointInsideRect(chrome.grid, static_cast<float>(x), static_cast<float>(y))) BeginNormalThumbnailMarquee(x, y);
            return true;
        }
        const std::size_t item = *hit;
        if (item < folders.size()) {
            // Explorer-like grid semantics: single click only targets the card;
            // folder navigation is owned by the existing double-click path.
        ClearThumbnailFilenameTooltip();
            if (!compact) {
                normalThumbnailFocusedItem_ = item;
                normalThumbnailSelection_.clear();
                normalThumbnailSelectionAnchor_.reset();
                InvalidateImageViewport();
            }
            return true;
        }
        ClearThumbnailFilenameTooltip();
        if (!compact) normalThumbnailFocusedItem_ = item;
        const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        if (compact) {
            if (shift) ExtendCompareThumbnailSelection(comparePane, item);
            else if (ctrl) ToggleCompareThumbnailSelection(comparePane, item);
            else SetCompareThumbnailSingleSelection(comparePane, item);
        } else {
            if (shift) ExtendNormalThumbnailSelection(item);
            else if (ctrl) ToggleNormalThumbnailSelection(item);
            else SetNormalThumbnailSingleSelection(item);
        }
        return true;
    }

    bool HandleNormalThumbnailBrowserClick(int x, int y) {
        return HandleThumbnailBrowserClick(-1, x, y);
    }

    void ToggleViewportThumbnailBrowserAtCursor(bool useActiveComparePane = false, bool closeOnly = false) {
        if (workspaceMode_ == WorkspaceMode::Normal) {
            if (folderBrowse_.DeferredFolderScanGeneration() != 0u) {
                KillTimer(hwnd_, kStartupFolderScanDelayTimerId);
                QueueDeferredFolderScanMessage();
            }
            if (files_.empty() || SequenceActive() || (closeOnly && !normalThumbnailBrowserState_.visible)) return;
            RECT canvas = ImageCanvasRect();
            const D2D1_RECT_F full = D2D1::RectF(static_cast<float>(canvas.left), static_cast<float>(canvas.top),
                static_cast<float>(canvas.right), static_cast<float>(canvas.bottom));
            if (normalThumbnailBrowserState_.visible) {
                if (normalThumbnailBrowserState_.closing) {
                    if (closeOnly) return;
                    normalThumbnailBrowserState_.selectedPath.clear();
                    normalThumbnailBrowserState_.prefetchPending = true;
                    BeginNormalThumbnailBrowserTransition(false);
                    EnsureThumbnailSearchEdit();
                    LayoutThumbnailSearchEdit();
                    QueueNormalThumbnailBrowserPrefetch();
                    return;
                }
                const auto& folders = ThumbnailBrowserChildFolders();
                const auto& candidates = NormalThumbnailBrowserCandidateIndices();
                const CompareEmptyPickerLayout layout = BuildNormalThumbnailBrowserLayout(
                    NormalThumbnailBrowserGridRect(), folders.size() + candidates.size());
                std::size_t foundOrdinal = static_cast<std::size_t>(-1);
                for (std::size_t i = 0u; i < candidates.size(); ++i) {
                    const auto& sourceFiles = NormalThumbnailBrowserSourceFiles();
                    if (candidates[i] < sourceFiles.size() && SamePath(sourceFiles[candidates[i]], CurrentSourcePath())) {
                        foundOrdinal = i;
                        break;
                    }
                }
                if (foundOrdinal != static_cast<std::size_t>(-1)) {
                    const std::size_t item = folders.size() + foundOrdinal;
                    if (item >= layout.firstItem && item < layout.firstItem + layout.visibleCapacity) {
                        normalThumbnailBrowserState_.sourceRect = ThumbnailCardImageRect(CompareEmptyPickerCellRect(layout, item - layout.firstItem));
                    } else {
                        normalThumbnailBrowserState_.sourceRect = D2D1::RectF();
                    }
                } else {
                    normalThumbnailBrowserState_.sourceRect = D2D1::RectF();
                }
                normalThumbnailBrowserState_.selectedPath = CurrentSourcePath();
                normalThumbnailBrowserState_.transitionInitialPathGeneration = 0u;
                normalThumbnailBrowserState_.visible = true;
                normalThumbnailBrowserState_.closing = true;
                CloseThumbnailPopupPanels(false);
                HideThumbnailSearchEdit();
                ClearThumbnailFilenameTooltip();
                normalThumbnailBrowserState_.transitionStartedAt = UiMotionNowMs();
                normalThumbnailBrowserState_.hoverItem.reset();
                RefreshUiFeedbackTicker();
                UpdateToolbarState();
                suppressViewportDoubleClickUntil_ = GetTickCount64() +
                    static_cast<ULONGLONG>(GetDoubleClickTime()) + 80u;
                BeginNormalThumbnailBrowserTransition(true);
                if (advancedPreviewHost_.AdvancedActive()) InvalidateRect(hwnd_, nullptr, FALSE);
                else InvalidateImageViewport();
                return;
            } else {
                thumbnailChromeActiveComparePane_ = -1;
                ResetThumbnailPrefetchFailuresForNewBrowserSession();
                PrepareThumbnailBrowserForSource(CurrentSourcePath());
                normalThumbnailBrowserState_.sourceRect = bitmap_ ? DestinationRect() :
                    D2D1::RectF((full.left+full.right)*0.5f-UiF(24.0f), (full.top+full.bottom)*0.5f-UiF(24.0f),
                        (full.left+full.right)*0.5f+UiF(24.0f), (full.top+full.bottom)*0.5f+UiF(24.0f));
                normalThumbnailBrowserState_.visible = true;
                normalThumbnailBrowserState_.closing = false;
                EnsureThumbnailSearchEdit();
                LayoutThumbnailSearchEdit();
                if (advancedPreviewHost_.AdvancedActive()) advancedPreviewHost_.HideSurface();
                normalThumbnailFocusedItem_.reset();
                const std::wstring committedDir = ThumbnailCommittedDirectory();
                if (HasSavedThumbnailScrollRow(committedDir)) {
                    const std::size_t totalItems = NormalThumbnailBrowserDisplayItemCount();
                    const auto layout = BuildNormalThumbnailBrowserLayout(NormalThumbnailBrowserGridRect(), totalItems);
                    const int maxScroll = std::max(0, layout.totalRows - layout.visibleRows);
                    normalThumbnailBrowserState_.scrollRow = std::clamp(RestoredThumbnailScrollRow(committedDir), 0, maxScroll);
                } else {
                    normalThumbnailBrowserState_.scrollRow = 0;
                    RevealCurrentPathInNormalThumbnailBrowser();
                }
                normalThumbnailBrowserState_.prefetchPending = true;
                normalThumbnailBrowserState_.selectedPath.clear();
                normalThumbnailBrowserState_.hoverItem.reset();
                BeginNormalThumbnailBrowserTransition(false);
                QueueNormalThumbnailBrowserPrefetch();
            }
            UpdateToolbarState();
            if (advancedPreviewHost_.AdvancedActive()) InvalidateRect(hwnd_, nullptr, FALSE);
            else InvalidateImageViewport();
            return;
        }
        if (workspaceMode_ == WorkspaceMode::Compare) {
            int pane = -1;
            if (useActiveComparePane) {
                pane = std::clamp(compareSession_.ActivePane(), 0, ComparePaneCount() - 1);
            } else {
                POINT point{};
                GetCursorPos(&point);
                ScreenToClient(hwnd_, &point);
                pane = ComparePaneAtPoint(point.x, point.y);
            }
            if (pane < 0 && ComparePaneCount() > 0) {
                // Keyboard F must remain deterministic even when the pointer sits
                // on the toolbar/outside the compare grid. Fall back to the pane
                // that was last active instead of silently doing nothing.
                pane = std::clamp(compareSession_.ActivePane(), 0, ComparePaneCount() - 1);
            }
            if (pane >= 0) {
                compareSession_.SetActivePane(pane);
                ToggleCompareThumbnailBrowser(pane);
            }
        }
    }

    bool ComparePaneIsEmptyReplaceable(int pane) const noexcept {
        if (workspaceMode_ != WorkspaceMode::Compare || pane < 0 || pane >= ComparePaneCount()) return false;
        const CompareRole role = CompareRoleAtPane(pane);
        if (!CanReplaceCompareRole(role)) return false;
        const std::size_t index = CompareRoleIndex(role);
        return !compareSession_.PaneImage()[index] && !compareSession_.PaneBitmap()[index] && compareSession_.PanePath()[index].empty() &&
            !compareSession_.PendingSourceByRole()[index].has_value();
    }

    NormalThumbnailBrowserChromeLayout BuildCompareThumbnailBrowserChromeLayout(int pane) const {
        const auto rects = ComparePaneRects();
        if (pane < 0 || pane >= ComparePaneCount()) return NormalThumbnailBrowserChromeLayout{};
        return BuildThumbnailBrowserChromeLayout(rects[static_cast<std::size_t>(pane)], pane);
    }

    D2D1_RECT_F CompareThumbnailBrowserGridRect(int pane) const {
        return BuildCompareThumbnailBrowserChromeLayout(pane).grid;
    }

    std::optional<ThumbnailSidebarHit> ThumbnailSidebarHitAtPointInLayout(
        const NormalThumbnailBrowserChromeLayout& chrome, int x, int y, bool compact, const std::wstring& infoPath) const {
        if (ThumbnailSidebarVisibilityProgress() < 0.90f ||
            !IsPointInsideRect(chrome.sidebar, static_cast<float>(x), static_cast<float>(y))) return std::nullopt;
        const float row = compact ? UiF(23.0f) : UiF(26.0f);
        float cursor = chrome.sidebar.top + (compact ? UiF(6.0f) : UiF(8.0f));
        const float infoCardHeight = ThumbnailSidebarInfoCardHeightForLayout(chrome, compact, infoPath);
        const std::size_t sectionLimit = ThumbnailSidebarFavoriteRowLimitForLayout(
            chrome, compact, infoCardHeight);
        const auto favorites = ThumbnailSidebarFavoriteRows(sectionLimit);
        const auto recent = ThumbnailSidebarRecentRows(sectionLimit);
        const std::size_t treeCapacity = ThumbnailSidebarTreeRowCapacityForLayout(
            chrome, compact, favorites.size(), recent.size(), infoCardHeight);
        const auto treeRows = VisibleThumbnailSidebarTreeRows(treeCapacity);
        const bool showFavoritesSection = !compact || !favorites.empty();
        const bool showRecentSection = !compact || !recent.empty();
        if (showFavoritesSection) {
            cursor += row; // Pinned folders heading
            for (const auto& path : favorites) {
                if (y >= cursor && y < cursor + row) return ThumbnailSidebarHit{path, false, true};
                cursor += row;
            }
            cursor += (compact ? UiF(5.0f) : UiF(8.0f));
        }
        if (showRecentSection) {
            cursor += row; // 最近文件夹 heading
            for (const auto& path : recent) {
                if (y >= cursor && y < cursor + row) return ThumbnailSidebarHit{path, false, false};
                cursor += row;
            }
            cursor += (compact ? UiF(5.0f) : UiF(8.0f));
        }
        cursor += row; // 文件夹 heading
        for (const auto& treeRow : treeRows) {
            if (y >= cursor && y < cursor + row) {
                const float indent = UiF(compact ? 10.0f : 13.0f) *
                    static_cast<float>(std::min<std::size_t>(treeRow.depth, compact ? 4u : 5u));
                const float chevronLeft = chrome.sidebar.left + UiF(compact ? 8.0f : 13.0f) + indent;
                const bool chevron = treeRow.canExpand &&
                    x >= static_cast<int>(std::floor(chevronLeft)) &&
                    x < static_cast<int>(std::ceil(chevronLeft + UiF(18.0f)));
                return ThumbnailSidebarHit{treeRow.path, chevron, false};
            }
            cursor += row;
        }
        return std::nullopt;
    }

    void DrawCompareThumbnailBrowserChrome(int pane, float progress) {
        DrawThumbnailBrowserChrome(BuildCompareThumbnailBrowserChromeLayout(pane), pane, progress);
    }

    const std::vector<std::size_t>& CompareEmptyPickerCandidateIndices(int pane) const {
        if (pane < 0 || pane >= 4) {
            static const std::vector<std::size_t> kEmpty;
            return kEmpty;
        }
        const std::size_t cacheIndex = static_cast<std::size_t>(pane);
        const std::wstring originalPath = compareSession_.PanePath()[CompareRoleIndex(CompareRole::Original)];
        if (!compareEmptyPickerCandidateCacheDirty_[cacheIndex] &&
            compareEmptyPickerCacheOriginalPath_[cacheIndex] == originalPath) {
            return compareEmptyPickerCandidateCache_[cacheIndex];
        }
        std::vector<std::size_t> result;
        const auto& sourceFiles = NormalThumbnailBrowserSourceFiles();
        if (sourceFiles.empty()) {
            compareEmptyPickerCacheOriginalPath_[cacheIndex] = originalPath;
            compareEmptyPickerCandidateCache_[cacheIndex] = std::move(result);
            compareEmptyPickerCandidateCacheDirty_[cacheIndex] = false;
            return compareEmptyPickerCandidateCache_[cacheIndex];
        }
        result.reserve(sourceFiles.size());
        for (std::size_t i = 0u; i < sourceFiles.size(); ++i) {
            if (!IsCompareRasterPath(sourceFiles[i])) continue;
            if (!ThumbnailMetadataPassesFilter(sourceFiles[i])) continue;
            result.push_back(i);
        }
        SortThumbnailBrowserCandidates(
            result, sourceFiles,
            (pane >= 0 && pane < ComparePaneCount()) ? EffectiveCompareThumbnailSimilarityReferencePath(pane) : std::wstring{});
        compareEmptyPickerCacheOriginalPath_[cacheIndex] = originalPath;
        compareEmptyPickerCandidateCache_[cacheIndex] = std::move(result);
        compareEmptyPickerCandidateCacheDirty_[cacheIndex] = false;
        return compareEmptyPickerCandidateCache_[cacheIndex];
    }

    CompareEmptyPickerLayout BuildCompareEmptyPickerLayout(
        int pane, const D2D1_RECT_F& side, std::size_t candidateCount) {
        const std::size_t roleIndex = CompareRoleIndex(CompareRoleAtPane(pane));
        return BuildCompareEmptyPickerLayout(side, candidateCount, compareThumbnailBrowserStates_[roleIndex].scrollRow);
    }

    CompareEmptyPickerLayout BuildCompareEmptyPickerLayout(
        const D2D1_RECT_F& side, std::size_t candidateCount, int& scrollRow) const {
        const float availableW = std::max(UiF(1.0f), side.right - side.left - UiF(24.0f));
        const ThumbnailGridStyle style = BuildAdaptiveThumbnailGridStyle(availableW, true);
        return BuildThumbnailGridLayout(side, candidateCount, scrollRow, style);
    }

    D2D1_RECT_F CompareEmptyPickerCellRect(
        const CompareEmptyPickerLayout& layout, std::size_t visibleOrdinal) const noexcept {
        const int col = static_cast<int>(visibleOrdinal % static_cast<std::size_t>(layout.columns));
        const int row = static_cast<int>(visibleOrdinal / static_cast<std::size_t>(layout.columns));
        const float left = layout.content.left + col * (layout.cell + layout.gap);
        const float top = layout.content.top + row * (layout.cellHeight + layout.gap);
        return D2D1::RectF(left, top, left + layout.cell, top + layout.cellHeight);
    }

    void ResetCompareEmptyPickerState() noexcept {
        for (auto& state : compareThumbnailBrowserStates_) state.scrollRow = 0;
        for (auto& state : compareThumbnailBrowserStates_) state.prefetchPending = true;
        for (auto& state : compareThumbnailBrowserStates_) state.visible = false;
        for (auto& state : compareThumbnailBrowserStates_) state.closing = false;
        for (auto& state : compareThumbnailBrowserStates_) state.suppressAutomaticEmptyPicker = false;
        for (auto& state : compareThumbnailBrowserStates_) state.transitionStartedAt = 0u;
        for (auto& state : compareThumbnailBrowserStates_) state.hoverItem.reset();
        for (auto& state : compareThumbnailBrowserStates_) state.selectedPath.clear();
        for (auto& state : compareThumbnailBrowserStates_) state.sourceRect = D2D1_RECT_F{};
    }

    void QueueCompareEmptyPickerPrefetch(int pane) {
        if (!ComparePaneShowsThumbnailBrowser(pane) || imageCache_.IsViewportPrefetchPaused()) return;
        const auto& folders = ThumbnailBrowserChildFolders();
        const auto& sourceFiles = NormalThumbnailBrowserSourceFiles();
        const auto candidates = CompareEmptyPickerCandidateIndices(pane);
        const D2D1_RECT_F grid = CompareThumbnailBrowserGridRect(pane);
        const std::size_t totalItems = folders.size() + candidates.size();
        const CompareEmptyPickerLayout layout = BuildCompareEmptyPickerLayout(
            pane, grid, totalItems);
        const std::size_t lastItem = fasticc::CalculateVisibleThumbnailPrefetchEnd(
            totalItems, layout.firstItem, layout.visibleCapacity, layout.columns);
        const std::vector<std::wstring> paths = fasticc::CollectVisibleThumbnailPaths(
            layout.firstItem, lastItem, folders.size(), candidates.size(),
            [&](std::size_t ordinal) {
                const std::wstring& candidate = sourceFiles[candidates[ordinal]];
                return candidate;
            });
        if (!paths.empty()) {
            // This grid is visible foreground UI, not speculative browsing. Drop
            // stale pending folder work and let the spare raster lanes fill the
            // visible cells in parallel. Foreground image loads still pause all
            // prefetch workers, so this cannot compete with a pane replacement.
            EnqueuePrefetchCandidates(paths, false, kThumbnailPreviewEdge, false, true);
        }
        compareThumbnailBrowserStates_[CompareRoleIndex(CompareRoleAtPane(pane))].prefetchPending =
            VisibleThumbnailPrefetchOutstanding(paths);
        if (compareThumbnailBrowserStates_[CompareRoleIndex(CompareRoleAtPane(pane))].prefetchPending) {
            RefreshUiFeedbackTicker();
        }
        QueueMissingThumbnailDimensionsProbe();
        if (folderBrowse_.ThumbnailFilter().similarityEnabled) QueueCompareThumbnailSimilarityWork(pane);
    }

    std::optional<std::size_t> CompareThumbnailBrowserItemAtPoint(int pane, int x, int y) {
        if (pane < 0 || pane >= ComparePaneCount() || !ComparePaneShowsThumbnailBrowser(pane)) return std::nullopt;
        const auto& folders = ThumbnailBrowserChildFolders();
        const auto candidates = CompareEmptyPickerCandidateIndices(pane);
        const D2D1_RECT_F side = CompareThumbnailBrowserGridRect(pane);
        const std::size_t totalItems = folders.size() + candidates.size();
        const CompareEmptyPickerLayout layout = BuildCompareEmptyPickerLayout(pane, side, totalItems);
        return fasticc::ThumbnailItemAtPoint(
            layout.firstItem, layout.visibleCapacity, totalItems,
            static_cast<float>(x), static_cast<float>(y),
            [&](std::size_t visible) { return CompareEmptyPickerCellRect(layout, visible); },
            [](const D2D1_RECT_F& r, float px, float py) { return IsPointInsideRect(r, px, py); });
    }

    std::optional<std::wstring> CompareThumbnailBrowserImagePathForItem(int pane, std::size_t item) const {
        const auto& folders = ThumbnailBrowserChildFolders();
        if (item < folders.size()) return std::nullopt;
        const auto candidates = CompareEmptyPickerCandidateIndices(pane);
        const auto& sourceFiles = NormalThumbnailBrowserSourceFiles();
        const std::size_t ordinal = item - folders.size();
        if (ordinal >= candidates.size() || candidates[ordinal] >= sourceFiles.size()) return std::nullopt;
        return sourceFiles[candidates[ordinal]];
    }

    void SetCompareThumbnailSingleSelection(int pane, std::size_t item) {
        fasticc::ApplyThumbnailSelection(
            normalThumbnailSelection_, normalThumbnailSelectionAnchor_,
            fasticc::ThumbnailSelectionGesture::Single, item,
            [&](std::size_t i) { return CompareThumbnailBrowserImagePathForItem(pane, i); },
            [&](const std::wstring& a, const std::wstring& b) { return SamePath(a, b); });
        InvalidateImageViewport();
    }

    void ToggleCompareThumbnailSelection(int pane, std::size_t item) {
        fasticc::ApplyThumbnailSelection(
            normalThumbnailSelection_, normalThumbnailSelectionAnchor_,
            fasticc::ThumbnailSelectionGesture::Toggle, item,
            [&](std::size_t i) { return CompareThumbnailBrowserImagePathForItem(pane, i); },
            [&](const std::wstring& a, const std::wstring& b) { return SamePath(a, b); });
        InvalidateImageViewport();
    }

    void ExtendCompareThumbnailSelection(int pane, std::size_t item) {
        fasticc::ApplyThumbnailSelection(
            normalThumbnailSelection_, normalThumbnailSelectionAnchor_,
            fasticc::ThumbnailSelectionGesture::Extend, item,
            [&](std::size_t i) { return CompareThumbnailBrowserImagePathForItem(pane, i); },
            [&](const std::wstring& a, const std::wstring& b) { return SamePath(a, b); });
        InvalidateImageViewport();
    }

    void BeginCompareThumbnailMarquee(int pane, int x, int y) {
        normalThumbnailMarqueeActive_ = true;
        normalThumbnailMarqueeMoved_ = false;
        compareThumbnailMarqueePane_ = pane;
        normalThumbnailMarqueeStart_ = POINT{x, y};
        normalThumbnailMarqueeCurrent_ = POINT{x, y};
        if ((GetKeyState(VK_CONTROL) & 0x8000) != 0) normalThumbnailMarqueeBaseSelection_ = normalThumbnailSelection_;
        else { normalThumbnailMarqueeBaseSelection_.clear(); normalThumbnailSelection_.clear(); }
        BeginPointerInteraction(fasticc::PointerInteractionOwner::ThumbnailMarquee);
        InvalidateImageViewport();
    }

    void UpdateCompareThumbnailMarqueeSelection(int x, int y) {
        const int pane = compareThumbnailMarqueePane_;
        if (!normalThumbnailMarqueeActive_ || pane < 0 || !ComparePaneShowsThumbnailBrowser(pane)) return;
        normalThumbnailMarqueeCurrent_ = POINT{x, y};
        const int threshold = std::max(3, Ui(3));
        normalThumbnailMarqueeMoved_ = normalThumbnailMarqueeMoved_ ||
            std::abs(x-normalThumbnailMarqueeStart_.x)>=threshold || std::abs(y-normalThumbnailMarqueeStart_.y)>=threshold;
        if (!normalThumbnailMarqueeMoved_) return;
        normalThumbnailSelection_ = normalThumbnailMarqueeBaseSelection_;
        const RECT drag = NormalThumbnailMarqueeRect();
        const auto& folders = ThumbnailBrowserChildFolders();
        const auto candidates = CompareEmptyPickerCandidateIndices(pane);
        const D2D1_RECT_F side = CompareThumbnailBrowserGridRect(pane);
        const std::size_t totalItems = folders.size()+candidates.size();
        const CompareEmptyPickerLayout layout = BuildCompareEmptyPickerLayout(pane,side,totalItems);
        const std::size_t lastItem=std::min(totalItems,layout.firstItem+layout.visibleCapacity);
        for(std::size_t item=layout.firstItem,visible=0u;item<lastItem;++item,++visible){
            const auto path=CompareThumbnailBrowserImagePathForItem(pane,item); if(!path) continue;
            const D2D1_RECT_F cell=CompareEmptyPickerCellRect(layout,visible);
            const bool intersects=cell.right>=drag.left&&cell.left<=drag.right&&cell.bottom>=drag.top&&cell.top<=drag.bottom;
            if(!intersects||NormalThumbnailSelectionContains(*path)) continue;
            normalThumbnailSelection_.push_back(*path);
        }
        InvalidateImageViewport();
    }

    void EndThumbnailMarquee() {
        if (!normalThumbnailMarqueeActive_) return;
        normalThumbnailMarqueeActive_ = false;
        compareThumbnailMarqueePane_ = -1;
        normalThumbnailMarqueeBaseSelection_.clear();
        if (GetCapture() == hwnd_) ReleaseCapture();
        InvalidateImageViewport();
    }

    bool ShowCompareThumbnailBrowserContextMenu(int pane, int clientX, int clientY, int screenX, int screenY) {
        return ShowThumbnailBrowserContextMenu(pane, clientX, clientY, screenX, screenY);
    }

    void UpdateCompareThumbnailBrowserHover(int x, int y) {
        if (workspaceMode_ != WorkspaceMode::Compare) return;
        const int pane = ComparePaneAtPoint(x, y);
        bool tooltipUpdated = false;
        for (int p = 0; p < ComparePaneCount(); ++p) {
            const std::size_t roleIndex = CompareRoleIndex(CompareRoleAtPane(p));
            if (p == pane && ComparePaneShowsThumbnailBrowser(p) &&
                !compareThumbnailBrowserStates_[roleIndex].closing) {
                const auto next = CompareThumbnailBrowserItemAtPoint(p, x, y);
                if (next != compareThumbnailBrowserStates_[roleIndex].hoverItem) {
                    compareThumbnailBrowserStates_[roleIndex].hoverItem = next;
        ClearThumbnailFilenameTooltip();
                    if (next) {
                        const auto& folders = ThumbnailBrowserChildFolders();
                        const auto& sourceFiles = NormalThumbnailBrowserSourceFiles();
                        const auto candidates = CompareEmptyPickerCandidateIndices(p);
                        const D2D1_RECT_F grid = CompareThumbnailBrowserGridRect(p);
                        const CompareEmptyPickerLayout layout = BuildCompareEmptyPickerLayout(
                            p, grid, folders.size() + candidates.size());
                        if (*next >= layout.firstItem && *next < layout.firstItem + layout.visibleCapacity) {
                            std::wstring tooltipPath;
                            if (*next < folders.size()) tooltipPath = folders[*next];
                            else {
                                const std::size_t ordinal = *next - folders.size();
                                if (ordinal < candidates.size() && candidates[ordinal] < sourceFiles.size())
                                    tooltipPath = sourceFiles[candidates[ordinal]];
                            }
                            if (!tooltipPath.empty()) {
                                SetThumbnailFilenameTooltip(tooltipPath,
                                    CompareEmptyPickerCellRect(layout, *next - layout.firstItem));
                                tooltipUpdated = true;
                            }
                        }
                    }
                    InvalidateComparePane(p);
                } else if (next) {
                    tooltipUpdated = true;
                }
            } else if (compareThumbnailBrowserStates_[roleIndex].hoverItem) {
                compareThumbnailBrowserStates_[roleIndex].hoverItem.reset();
                InvalidateComparePane(p);
            }
        }
        if (!tooltipUpdated && compareHudFilenameHoveredPane_ < 0) {
            ClearThumbnailFilenameTooltip();
        }
    }

    void DrawCompareEmptyPicker(int pane, const D2D1_RECT_F& side) {
        if (!renderTarget_ || !timelineTextFormat_ || !ComparePaneShowsThumbnailBrowser(pane)) return;
        const std::size_t roleIndex = CompareRoleIndex(CompareRoleAtPane(pane));
        if (compareThumbnailBrowserStates_[roleIndex].closing) {
            const bool transitionAnimating = CompareThumbnailBrowserTransitionAnimating(pane);
            const bool selectedContentReady = CompareThumbnailBrowserSelectedContentReady(pane);
            if (transitionAnimating || !selectedContentReady) {
                DrawCompareThumbnailBrowserTransitionOverlay(pane, side, !transitionAnimating);
            }
            return;
        }
        float progress = 1.0f;
        if (CompareThumbnailBrowserTransitionAnimating(pane)) {
            progress = std::clamp(CompareThumbnailBrowserTransitionProgress(pane), 0.0f, 1.0f);
        }
        DrawThumbnailBrowserGrid(side, pane, progress);
    }

    std::optional<std::wstring> OpenCompareThumbnailBrowserItem(int pane, std::size_t item) {
        if (!ComparePaneShowsThumbnailBrowser(pane)) return std::nullopt;
        const auto& folders = ThumbnailBrowserChildFolders();
        if (item < folders.size()) {
            NavigateThumbnailBrowserToFolder(folders[item], true);
            return std::nullopt;
        }
        const auto selectedPath = CompareThumbnailBrowserImagePathForItem(pane, item);
        if (!selectedPath) return std::nullopt;
        const std::size_t roleIndex = CompareRoleIndex(CompareRoleAtPane(pane));
        const D2D1_RECT_F side = CompareThumbnailBrowserGridRect(pane);
        const auto candidates = CompareEmptyPickerCandidateIndices(pane);
        const CompareEmptyPickerLayout layout = BuildCompareEmptyPickerLayout(pane,side,folders.size()+candidates.size());
        compareThumbnailBrowserStates_[roleIndex].selectedPath = *selectedPath;
        if (item >= layout.firstItem && item < layout.firstItem + layout.visibleCapacity) {
            compareThumbnailBrowserStates_[roleIndex].sourceRect = ThumbnailCardImageRect(
                CompareEmptyPickerCellRect(layout,item-layout.firstItem));
        } else compareThumbnailBrowserStates_[roleIndex].sourceRect = D2D1_RECT_F{};
        compareThumbnailBrowserStates_[roleIndex].visible = true;
        compareThumbnailBrowserStates_[roleIndex].closing = true;
        compareThumbnailBrowserStates_[roleIndex].transitionStartedAt = UiMotionNowMs();
        compareThumbnailBrowserStates_[roleIndex].hoverItem.reset();
        RefreshUiFeedbackTicker();
        UpdateToolbarState();
        suppressViewportDoubleClickUntil_ = GetTickCount64() + static_cast<ULONGLONG>(GetDoubleClickTime()) + 80u;
        return selectedPath;
    }

    bool HitCompareEmptyPicker(int pane, int x, int y, std::wstring& selectedPath) {
        selectedPath.clear();
        return HandleThumbnailBrowserClick(pane, x, y);
    }

    bool HandleCompareEmptyPickerWheel(int x, int y, short delta, bool ctrlDown = false) {
        if (workspaceMode_ != WorkspaceMode::Compare || delta == 0) return false;
        const int pane = ComparePaneAtPoint(x, y);
        return pane >= 0 && HandleThumbnailBrowserWheel(pane, x, y, delta, ctrlDown);
    }

    bool CompareDrawIntersectsPaint(const D2D1_RECT_F& image, const D2D1_RECT_F& clip,
        const RECT& paint) const noexcept {
        return std::max({image.left, clip.left, static_cast<float>(paint.left)}) <
                std::min({image.right, clip.right, static_cast<float>(paint.right)}) &&
            std::max({image.top, clip.top, static_cast<float>(paint.top)}) <
                std::min({image.bottom, clip.bottom, static_cast<float>(paint.bottom)});
    }

    bool CompareCandidateStripVisible() const noexcept {
        return workspaceMode_ == WorkspaceMode::Compare && compareCandidateStripOpen_;
    }

    struct CompareCandidateStripLayout {
        bool collapsed = false;
        D2D1_RECT_F expandPill{};
        D2D1_RECT_F expandChevron{};
        D2D1_RECT_F panel{};
        D2D1_RECT_F collageButton{};
        D2D1_RECT_F collapseButton{};
        D2D1_RECT_F clearButton{};
        std::vector<D2D1_RECT_F> cells;
        std::size_t firstIndex = 0u;
        std::size_t totalCount = 0u;
    };

    void QueueCompareCandidateStripPrefetch() {
        if (!CompareCandidateStripVisible() || compareCandidateStripCollapsed_ ||
            imageCache_.IsViewportPrefetchPaused()) return;
        const auto candidates = compareSession_.VisibleCandidates();
        if (candidates.empty()) return;
        const auto layout = BuildCompareCandidateStripLayout();
        std::vector<std::wstring> batch;
        batch.reserve(std::min<std::size_t>(24u, candidates.size()));
        const std::size_t start = std::min(layout.firstIndex, candidates.size());
        const std::size_t end = std::min(candidates.size(), start + 24u);
        for (std::size_t i = start; i < end; ++i) {
            if (BrowseContentKindForPath(candidates[i]) == BrowseContentKind::Image2D) {
                batch.push_back(candidates[i]);
            }
        }
        if (batch.empty()) return;
        SetThumbnailCacheTarget(std::max<std::size_t>(128u, batch.size() + 48u));
        EnqueuePrefetchCandidates(batch, false, kThumbnailPreviewEdge, false, true);
    }

    void AutoSyncCompareCandidateStripOnEntry() {
        if (workspaceMode_ != WorkspaceMode::Compare) return;
        if (compareSession_.VisibleCandidates().size() > static_cast<std::size_t>(ComparePaneCount())) {
            compareCandidateStripOpen_ = true;
            compareCandidateStripCollapsed_ = false;
            QueueCompareCandidateStripPrefetch();
        }
    }

    void ClearCompareCandidateStripState() {
        compareCandidateStripOpen_ = false;
        compareCandidateStripCollapsed_ = false;
        compareCandidateStripScrollIndex_ = 0u;
        compareCandidateStripHoverIndex_.reset();
        compareCandidateStripCollapseHovered_ = false;
        compareCandidateStripClearHovered_ = false;
        compareCandidateStripCollageHovered_ = false;
        compareCandidateStripPressedIndex_.reset();
        compareCandidateStripPressedControl_ = 0;
        compareCandidateStripDragging_ = false;
        compareCandidateStripPressMoved_ = false;
        compareCandidateStripDropPane_ = -1;
        compareCandidateStripDropCellIndex_.reset();
        compareCandidateStripContextPath_.clear();
    }

    void ToggleCompareCandidateStrip() {
        if (workspaceMode_ != WorkspaceMode::Compare || autoCompareTransferActive_) return;
        compareCandidateStripOpen_ = !compareCandidateStripOpen_;
        if (compareCandidateStripOpen_) {
            compareCandidateStripCollapsed_ = false;
            for (int pane = 0; pane < ComparePaneCount(); ++pane) {
                const std::size_t index = CompareStorageIndexForPane(pane);
                if (compareSession_.PaneSourceKind()[index] == ImageLoadSourceKind::File &&
                    !compareSession_.PanePath()[index].empty()) {
                    compareSession_.RestoreOrAppendCandidate(compareSession_.PanePath()[index]);
                }
            }
            QueueCompareCandidateStripPrefetch();
        }
        UpdateToolbarState();
        LayoutToolbarButtons();
        InvalidateImageViewport();
    }

    void AddPathToCompareCandidateStrip(const std::wstring& path) {
        if (path.empty() || workspaceMode_ != WorkspaceMode::Compare) return;
        if (BrowseContentKindForPath(path) != BrowseContentKind::Image2D) {
            ShowToast(L"对比临时区仅支持 2D 图片");
            return;
        }
        if (!compareSession_.RestoreOrAppendCandidate(path)) {
            ShowToast(L"对比临时区已达上限（最多 64 张）");
            return;
        }
        compareCandidateStripOpen_ = true;
        compareCandidateStripCollapsed_ = false;
        QueueCompareCandidateStripPrefetch();
        UpdateToolbarState();
        LayoutToolbarButtons();
        InvalidateImageViewport();
        ShowActionToast(L"已加入对比临时区");
    }

    void RemovePathFromCompareCandidateStrip(const std::wstring& path) {
        if (path.empty()) return;
        compareSession_.RemoveCandidate(path);
        const std::size_t remaining = compareSession_.VisibleCandidates().size();
        if (compareCandidateStripScrollIndex_ >= remaining && remaining > 0u) {
            compareCandidateStripScrollIndex_ = remaining - 1u;
        } else if (remaining == 0u) {
            compareCandidateStripScrollIndex_ = 0u;
        }
        compareCandidateStripHoverIndex_.reset();
        UpdateToolbarState();
        LayoutToolbarButtons();
        InvalidateImageViewport();
    }

    CompareCandidateStripLayout BuildCompareCandidateStripLayout() const {
        CompareCandidateStripLayout layout;
        if (!CompareCandidateStripVisible() || !hwnd_) return layout;
        const RECT viewport = OverlaySafeViewportRect();
        const float availableWidth = static_cast<float>(std::max<LONG>(1, viewport.right - viewport.left));
        const float centerX = static_cast<float>(viewport.left + viewport.right) * 0.5f;
        const D2D1_RECT_F toolbarBase = ToolbarPanelBaseRect();
        const float bottom = (toolbarBase.bottom > toolbarBase.top)
            ? (toolbarBase.top - UiF(8.0f))
            : (static_cast<float>(viewport.bottom) - UiF(10.0f));
        const auto candidates = compareSession_.VisibleCandidates();
        layout.totalCount = candidates.size();

        if (compareCandidateStripCollapsed_) {
            layout.collapsed = true;
            const float pillW = UiF(126.0f);
            const float pillH = UiF(24.0f);
            layout.expandPill = D2D1::RectF(
                centerX - pillW * 0.5f, std::max(static_cast<float>(viewport.top) + UiF(8.0f), bottom - pillH),
                centerX + pillW * 0.5f, bottom);
            layout.expandChevron = D2D1::RectF(
                layout.expandPill.right - UiF(22.0f), layout.expandPill.top + UiF(4.0f),
                layout.expandPill.right - UiF(6.0f), layout.expandPill.bottom - UiF(4.0f));
            return layout;
        }

        const float cellSize = UiF(62.0f);
        const float gap = UiF(6.0f);
        const float leftPad = UiF(10.0f);
        const float collageW = std::max(UiF(76.0f),
            std::ceil(MeasureSingleLineTextWidth(L"拼合")) + UiF(32.0f));
        const float collageH = UiF(32.0f);
        const float actionGap = UiF(8.0f);
        const float railGap = UiF(8.0f);
        const float railW = UiF(28.0f);
        const float rightPad = UiF(8.0f);
        const float height = UiF(78.0f);
        const float maximumWidth = std::max(UiF(180.0f), availableWidth - UiF(32.0f));
        const float cellsBudget = std::max(
            cellSize, maximumWidth - leftPad - collageW - actionGap - railGap - railW - rightPad);
        const std::size_t maxSlots = std::min<std::size_t>(24u, std::max<std::size_t>(
            1u, static_cast<std::size_t>(std::floor((cellsBudget + gap) / (cellSize + gap)))));
        const std::size_t visibleCount = layout.totalCount == 0u ? 0u : std::min(layout.totalCount, maxSlots);
        layout.firstIndex = layout.totalCount > visibleCount
            ? std::min(compareCandidateStripScrollIndex_, layout.totalCount - visibleCount) : 0u;
        const float cellsWidth = visibleCount == 0u
            ? UiF(210.0f)
            : cellSize * static_cast<float>(visibleCount) + gap * static_cast<float>(visibleCount - 1u);
        const float desiredWidth = leftPad + collageW + actionGap + cellsWidth + railGap + railW + rightPad;
        const float width = std::min(desiredWidth, maximumWidth);
        const float top = std::max(static_cast<float>(viewport.top) + UiF(10.0f), bottom - height);
        layout.panel = D2D1::RectF(centerX - width * 0.5f, top, centerX + width * 0.5f, bottom);

        const float btnSize = UiF(24.0f);
        const float btnLeft = layout.panel.right - rightPad - railW + (railW - btnSize) * 0.5f;
        layout.collapseButton = D2D1::RectF(btnLeft, layout.panel.top + UiF(10.0f), btnLeft + btnSize, layout.panel.top + UiF(10.0f) + btnSize);
        layout.clearButton = D2D1::RectF(btnLeft, layout.panel.bottom - UiF(10.0f) - btnSize, btnLeft + btnSize, layout.panel.bottom - UiF(10.0f));

        const float collageLeft = layout.panel.left + leftPad;
        const float collageRight = std::min(layout.panel.right - rightPad - railW - railGap, collageLeft + collageW);
        const float collageTop = layout.panel.top + (height - collageH) * 0.5f;
        layout.collageButton = D2D1::RectF(collageLeft, collageTop, std::max(collageLeft, collageRight), collageTop + collageH);

        const float cellTop = layout.panel.top + (height - cellSize) * 0.5f;
        float x = layout.collageButton.right + actionGap;
        layout.cells.reserve(visibleCount);
        for (std::size_t slot = 0u; slot < visibleCount; ++slot) {
            layout.cells.push_back(D2D1::RectF(x, cellTop, x + cellSize, cellTop + cellSize));
            x += cellSize + gap;
        }
        return layout;
    }

    void InvalidateCompareCandidateStripVisuals() {
        if (!hwnd_ || !CompareCandidateStripVisible()) return;
        const CompareCandidateStripLayout layout = BuildCompareCandidateStripLayout();
        const D2D1_RECT_F area = layout.collapsed ? layout.expandPill : layout.panel;
        if (area.right <= area.left || area.bottom <= area.top) return;
        const float pad = UiF(8.0f);
        RECT dirty{
            static_cast<LONG>(std::floor(area.left - pad)),
            static_cast<LONG>(std::floor(area.top - pad)),
            static_cast<LONG>(std::ceil(area.right + pad)),
            static_cast<LONG>(std::ceil(area.bottom + pad))};
        if (usingFlipModelPipeline_) {
            RedrawWindow(hwnd_, &dirty, nullptr, RDW_INVALIDATE | RDW_NOCHILDREN);
        } else {
            InvalidateRect(hwnd_, &dirty, FALSE);
        }
    }

    bool CompareCandidateStripContainsPoint(int x, int y) const {
        if (!CompareCandidateStripVisible()) return false;
        const CompareCandidateStripLayout layout = BuildCompareCandidateStripLayout();
        const D2D1_RECT_F area = layout.collapsed ? layout.expandPill : layout.panel;
        return area.right > area.left && area.bottom > area.top &&
            IsPointInsideRect(area, static_cast<float>(x), static_cast<float>(y));
    }

    int CompareCandidateStripVisiblePaneForPath(const std::wstring& path) const {
        if (path.empty()) return -1;
        for (int pane = 0; pane < ComparePaneCount(); ++pane) {
            const std::size_t idx = CompareStorageIndexForPane(pane);
            if (const auto& pending = compareSession_.PendingSourceByRole()[idx]) {
                if (pending->kind == ImageLoadSourceKind::File && !pending->path.empty() &&
                    SamePath(pending->path, path)) {
                    return pane;
                }
                continue;
            }
            if (compareSession_.PaneSourceKind()[idx] == ImageLoadSourceKind::File &&
                SamePath(compareSession_.PanePath()[idx], path)) {
                return pane;
            }
        }
        return -1;
    }

    bool SwapComparePanesContent(int firstPane, int secondPane) {
        if (workspaceMode_ != WorkspaceMode::Compare || autoCompareTransferActive_ ||
            firstPane < 0 || firstPane >= ComparePaneCount() ||
            secondPane < 0 || secondPane >= ComparePaneCount() ||
            firstPane == secondPane) {
            return false;
        }
        const CompareRole firstRole = CompareRoleAtPane(firstPane);
        const CompareRole secondRole = CompareRoleAtPane(secondPane);
        if (firstRole == secondRole) return false;
        if (dirty_ && (firstRole == CompareRole::Original || secondRole == CompareRole::Original)) {
            ShowCenteredMessageBox(hwnd_,
                L"当前原图有未保存的修改。请先退出对比，保存或放弃当前修改后，再替换原图。",
                L"Qiewer", MB_OK | MB_ICONWARNING);
            return false;
        }
        const std::size_t firstIndex = CompareRoleIndex(firstRole);
        const std::size_t secondIndex = CompareRoleIndex(secondRole);
        const auto firstPending = compareSession_.PendingSourceByRole()[firstIndex];
        const auto firstReason = compareSession_.PendingReasonByRole()[firstIndex];
        const auto secondPending = compareSession_.PendingSourceByRole()[secondIndex];
        const auto secondReason = compareSession_.PendingReasonByRole()[secondIndex];

        CancelCompareDetailUpgradesForInteraction();
        CancelCompareShootingInfoRead(firstIndex);
        CancelCompareShootingInfoRead(secondIndex);
        SwapCompareRoleContentForPromotion(firstRole, secondRole);
        std::swap(compareInfoExpanded_[firstIndex], compareInfoExpanded_[secondIndex]);
        std::swap(compareInfoExpandedPath_[firstIndex], compareInfoExpandedPath_[secondIndex]);
        compareEmptyPickerCandidateCacheDirty_.fill(true);

        if (secondPending && secondPending->Valid()) {
            StartCompareLoadForRole(*secondPending, firstRole, secondReason);
        }
        if (firstPending && firstPending->Valid()) {
            StartCompareLoadForRole(*firstPending, secondRole, firstReason);
        }

        if (firstRole == CompareRole::Original || secondRole == CompareRole::Original) {
            const std::size_t originalIndex = CompareRoleIndex(CompareRole::Original);
            if (compareSession_.PaneSourceKind()[originalIndex] == ImageLoadSourceKind::File &&
                !compareSession_.PanePath()[originalIndex].empty()) {
                for (std::size_t i = 0u; i < files_.size(); ++i) {
                    if (SamePath(files_[i], compareSession_.PanePath()[originalIndex])) {
                        currentIndex_ = i;
                        break;
                    }
                }
            }
        }

        MaybeUpgradeComparePane(firstPane);
        MaybeUpgradeComparePane(secondPane);
        RefreshCompareInspectionStateAfterMutation();
        LayoutThumbnailSearchEdit();
        UpdateToolbarState();
        UpdateTitle();
        InvalidateVisibleComparePanes();
        if (CompareCandidateStripVisible() && !compareCandidateStripCollapsed_) {
            InvalidateCompareCandidateStripVisuals();
        }
        return true;
    }

    bool SwapCompareCandidateStripCells(std::size_t firstIndex, std::size_t secondIndex) {
        if (workspaceMode_ != WorkspaceMode::Compare || autoCompareTransferActive_ ||
            firstIndex == secondIndex) {
            return false;
        }
        const auto candidates = compareSession_.VisibleCandidates();
        if (firstIndex >= candidates.size() || secondIndex >= candidates.size()) return false;
        const std::wstring firstPath = candidates[firstIndex];
        const std::wstring secondPath = candidates[secondIndex];
        if (SamePath(firstPath, secondPath)) return false;

        const int firstPane = CompareCandidateStripVisiblePaneForPath(firstPath);
        const int secondPane = CompareCandidateStripVisiblePaneForPath(secondPath);
        if (firstPane >= 0 && secondPane >= 0 && firstPane != secondPane) {
            if (!SwapComparePanesContent(firstPane, secondPane)) return false;
            compareSession_.SwapCandidates(firstPath, secondPath);
            InvalidateCompareCandidateStripVisuals();
            return true;
        }
        if (!compareSession_.SwapCandidates(firstPath, secondPath)) return false;
        if (firstPane >= 0 && secondPane < 0) {
            StartCompareLoad(secondPath, firstPane, CompareLoadReason::Drop);
        } else if (secondPane >= 0 && firstPane < 0) {
            StartCompareLoad(firstPath, secondPane, CompareLoadReason::Drop);
        } else {
            InvalidateCompareCandidateStripVisuals();
        }
        return true;
    }

    bool UpdateCompareCandidateStripHover(int x, int y) {
        if (!CompareCandidateStripVisible()) {
            const bool had = compareCandidateStripHoverIndex_.has_value() ||
                compareCandidateStripCollapseHovered_ || compareCandidateStripClearHovered_ ||
                compareCandidateStripCollageHovered_;
            compareCandidateStripHoverIndex_.reset();
            compareCandidateStripCollapseHovered_ = false;
            compareCandidateStripClearHovered_ = false;
            compareCandidateStripCollageHovered_ = false;
            return had;
        }
        const CompareCandidateStripLayout layout = BuildCompareCandidateStripLayout();
        std::optional<std::size_t> nextHover;
        bool nextCollapseHover = false;
        bool nextClearHover = false;
        bool nextCollageHover = false;
        const float fx = static_cast<float>(x);
        const float fy = static_cast<float>(y);
        if (layout.collapsed) {
            nextCollapseHover = IsPointInsideRect(layout.expandPill, fx, fy);
        } else if (IsPointInsideRect(layout.panel, fx, fy)) {
            nextCollapseHover = IsPointInsideRect(layout.collapseButton, fx, fy);
            nextClearHover = IsPointInsideRect(layout.clearButton, fx, fy);
            nextCollageHover = !autoCompareTransferActive_ && HasCollageEligibleCompareItems() &&
                IsPointInsideRect(layout.collageButton, fx, fy);
            for (std::size_t slot = 0u; slot < layout.cells.size(); ++slot) {
                if (IsPointInsideRect(layout.cells[slot], fx, fy)) {
                    nextHover = layout.firstIndex + slot;
                    break;
                }
            }
        }
        const bool changed = nextHover != compareCandidateStripHoverIndex_ ||
            nextCollapseHover != compareCandidateStripCollapseHovered_ ||
            nextClearHover != compareCandidateStripClearHovered_ ||
            nextCollageHover != compareCandidateStripCollageHovered_;
        compareCandidateStripHoverIndex_ = nextHover;
        compareCandidateStripCollapseHovered_ = nextCollapseHover;
        compareCandidateStripClearHovered_ = nextClearHover;
        compareCandidateStripCollageHovered_ = nextCollageHover;
        if (changed) InvalidateImageViewport();
        return IsPointInsideRect(layout.collapsed ? layout.expandPill : layout.panel, fx, fy);
    }

    bool HandleCompareCandidateStripLeftButtonDown(int x, int y) {
        if (!CompareCandidateStripVisible()) return false;
        const CompareCandidateStripLayout layout = BuildCompareCandidateStripLayout();
        const float fx = static_cast<float>(x);
        const float fy = static_cast<float>(y);
        if (layout.collapsed) {
            if (!IsPointInsideRect(layout.expandPill, fx, fy)) return false;
            compareCandidateStripPressedControl_ = 1;
            compareCandidateStripPressedIndex_.reset();
            compareCandidateStripPointer_ = POINT{x, y};
            BeginPointerInteraction(fasticc::PointerInteractionOwner::CompareCandidateStrip);
            return true;
        }
        if (!IsPointInsideRect(layout.panel, fx, fy)) return false;
        if (IsPointInsideRect(layout.collapseButton, fx, fy)) {
            compareCandidateStripPressedControl_ = 1;
            compareCandidateStripPressedIndex_.reset();
            compareCandidateStripPointer_ = POINT{x, y};
            BeginPointerInteraction(fasticc::PointerInteractionOwner::CompareCandidateStrip);
            return true;
        }
        if (IsPointInsideRect(layout.clearButton, fx, fy)) {
            compareCandidateStripPressedControl_ = 2;
            compareCandidateStripPressedIndex_.reset();
            compareCandidateStripPointer_ = POINT{x, y};
            BeginPointerInteraction(fasticc::PointerInteractionOwner::CompareCandidateStrip);
            return true;
        }
        if (IsPointInsideRect(layout.collageButton, fx, fy)) {
            if (!autoCompareTransferActive_ && HasCollageEligibleCompareItems()) {
                compareCandidateStripPressedControl_ = 3;
                compareCandidateStripPressedIndex_.reset();
                compareCandidateStripPointer_ = POINT{x, y};
                BeginPointerInteraction(fasticc::PointerInteractionOwner::CompareCandidateStrip);
                InvalidateImageViewport();
            }
            return true;
        }
        for (std::size_t slot = 0u; slot < layout.cells.size(); ++slot) {
            if (IsPointInsideRect(layout.cells[slot], fx, fy)) {
                compareCandidateStripPressedControl_ = 0;
                compareCandidateStripPressedIndex_ = layout.firstIndex + slot;
                compareCandidateStripPressStart_ = POINT{x, y};
                compareCandidateStripPointer_ = POINT{x, y};
                compareCandidateStripDragging_ = false;
                compareCandidateStripPressMoved_ = false;
                compareCandidateStripDropPane_ = -1;
                compareCandidateStripDropCellIndex_.reset();
                BeginPointerInteraction(fasticc::PointerInteractionOwner::CompareCandidateStrip);
                return true;
            }
        }
        return true;
    }

    void HandleCompareCandidateStripMouseMove(int x, int y) {
        compareCandidateStripPointer_ = POINT{x, y};
        if (compareCandidateStripPressedIndex_) {
            const int threshold = std::max(4, Ui(4));
            if (!compareCandidateStripPressMoved_ &&
                (std::abs(x - compareCandidateStripPressStart_.x) >= threshold ||
                 std::abs(y - compareCandidateStripPressStart_.y) >= threshold)) {
                compareCandidateStripPressMoved_ = true;
                compareCandidateStripDragging_ = true;
            }
            if (compareCandidateStripDragging_) {
                compareCandidateStripDropCellIndex_.reset();
                compareCandidateStripDropPane_ = -1;
                const CompareCandidateStripLayout layout = BuildCompareCandidateStripLayout();
                const float fx = static_cast<float>(x);
                const float fy = static_cast<float>(y);
                for (std::size_t slot = 0u; slot < layout.cells.size(); ++slot) {
                    if (IsPointInsideRect(layout.cells[slot], fx, fy)) {
                        const std::size_t targetIndex = layout.firstIndex + slot;
                        if (targetIndex != *compareCandidateStripPressedIndex_) {
                            compareCandidateStripDropCellIndex_ = targetIndex;
                        }
                        break;
                    }
                }
                if (!compareCandidateStripDropCellIndex_ && !CompareCandidateStripContainsPoint(x, y)) {
                    const auto candidates = compareSession_.VisibleCandidates();
                    if (*compareCandidateStripPressedIndex_ < candidates.size()) {
                        const std::wstring& srcPath = candidates[*compareCandidateStripPressedIndex_];
                        const bool alreadyVisible = CompareCandidateStripVisiblePaneForPath(srcPath) >= 0;
                        CompareDropTarget target = ResolveCompareDropTarget(POINT{x, y}, !alreadyVisible);
                        if (target.kind == CompareDropTargetKind::CandidateStrip) target = {};
                        SetCompareDropPreviewTarget(target);
                        compareCandidateStripDropPane_ = target.kind == CompareDropTargetKind::ReplacePane
                            ? target.replacePane : -1;
                    } else {
                        SetCompareDropPreviewTarget({});
                    }
                } else {
                    SetCompareDropPreviewTarget({});
                }
            }
            InvalidateImageViewport();
        }
    }

    int RawComparePaneAtPoint(int x, int y) const {
        if (!IsCompareVisualMode()) return -1;
        const auto rects = ComparePaneRects();
        for (int pane = 0; pane < ComparePaneCount(); ++pane) {
            if (IsPointInsideRect(rects[static_cast<std::size_t>(pane)],
                    static_cast<float>(x), static_cast<float>(y))) {
                return pane;
            }
        }
        return -1;
    }

    void HandleCompareCandidateStripLeftButtonUp(int x, int y) {
        const int control = compareCandidateStripPressedControl_;
        const auto pressedIndex = compareCandidateStripPressedIndex_;
        const bool wasDragging = compareCandidateStripDragging_;
        const CompareCandidateStripLayout layout = BuildCompareCandidateStripLayout();
        const float fx = static_cast<float>(x);
        const float fy = static_cast<float>(y);
        std::optional<std::size_t> dropCellIndex;
        if (wasDragging && pressedIndex && !layout.collapsed) {
            for (std::size_t slot = 0u; slot < layout.cells.size(); ++slot) {
                if (IsPointInsideRect(layout.cells[slot], fx, fy)) {
                    const std::size_t candidateIndex = layout.firstIndex + slot;
                    if (candidateIndex != *pressedIndex) {
                        dropCellIndex = candidateIndex;
                    }
                    break;
                }
            }
        }
        CompareDropTarget dropTarget;
        bool alreadyVisible = false;
        std::wstring dragSrcPath;
        if (wasDragging && pressedIndex && !dropCellIndex && !CompareCandidateStripContainsPoint(x, y)) {
            const auto candidates = compareSession_.VisibleCandidates();
            if (*pressedIndex < candidates.size()) {
                dragSrcPath = candidates[*pressedIndex];
                alreadyVisible = CompareCandidateStripVisiblePaneForPath(dragSrcPath) >= 0;
                dropTarget = ResolveCompareDropTarget(POINT{x, y}, !alreadyVisible);
                if (dropTarget.kind == CompareDropTargetKind::CandidateStrip) dropTarget = {};
            }
        }
        SetCompareDropPreviewTarget({});
        compareCandidateStripPressedControl_ = 0;
        compareCandidateStripPressedIndex_.reset();
        compareCandidateStripDragging_ = false;
        compareCandidateStripPressMoved_ = false;
        compareCandidateStripDropPane_ = -1;
        compareCandidateStripDropCellIndex_.reset();
        if (control == 1) {
            const bool hit = layout.collapsed
                ? IsPointInsideRect(layout.expandPill, fx, fy)
                : IsPointInsideRect(layout.collapseButton, fx, fy);
            if (hit) {
                compareCandidateStripCollapsed_ = !compareCandidateStripCollapsed_;
                if (!compareCandidateStripCollapsed_) QueueCompareCandidateStripPrefetch();
                UpdateToolbarState();
                InvalidateImageViewport();
            }
            return;
        }
        if (control == 2) {
            if (!layout.collapsed && IsPointInsideRect(layout.clearButton, fx, fy)) {
                compareCandidateStripOpen_ = false;
                compareCandidateStripCollapsed_ = false;
                UpdateToolbarState();
                LayoutToolbarButtons();
                InvalidateImageViewport();
            }
            return;
        }
        if (control == 3) {
            if (!layout.collapsed && IsPointInsideRect(layout.collageButton, fx, fy) &&
                !autoCompareTransferActive_ && HasCollageEligibleCompareItems()) {
                EnterCollageModeFromCompare();
            } else {
                InvalidateImageViewport();
            }
            return;
        }
        if (wasDragging && pressedIndex && dropCellIndex) {
            SwapCompareCandidateStripCells(*pressedIndex, *dropCellIndex);
        } else if (!wasDragging && pressedIndex &&
                   compareSession_.Layout() == CompareLayout::SingleFlip) {
            const auto candidates = compareSession_.VisibleCandidates();
            if (*pressedIndex < candidates.size()) {
                const auto flipItems = BuildCompareSingleFlipItems();
                for (std::size_t idx = 0u; idx < flipItems.size(); ++idx) {
                    if (!flipItems[idx].path.empty() && SamePath(flipItems[idx].path, candidates[*pressedIndex])) {
                        SelectCompareSingleFlipItem(idx, flipItems);
                        break;
                    }
                }
            }
        } else if (wasDragging && pressedIndex && !dragSrcPath.empty() &&
                   dropTarget.kind == CompareDropTargetKind::ExpandEdge && !alreadyVisible) {
            CommitCompareEdgeExpandDrop(dragSrcPath, dropTarget);
        } else if (wasDragging && pressedIndex && !dragSrcPath.empty() &&
                   dropTarget.kind == CompareDropTargetKind::ReplacePane &&
                   dropTarget.replacePane >= 0 && dropTarget.replacePane < ComparePaneCount()) {
            const int dropPane = dropTarget.replacePane;
            const int srcPane = CompareCandidateStripVisiblePaneForPath(dragSrcPath);
            const std::size_t dstStorage = CompareStorageIndexForPane(dropPane);
            const std::wstring dstPath = compareSession_.PaneSourceKind()[dstStorage] == ImageLoadSourceKind::File
                ? compareSession_.PanePath()[dstStorage] : std::wstring{};
            if (srcPane >= 0 && srcPane != dropPane) {
                if (SwapComparePanesContent(srcPane, dropPane) && !dstPath.empty()) {
                    compareSession_.SwapCandidates(dragSrcPath, dstPath);
                }
            } else if (srcPane != dropPane) {
                if (!dstPath.empty()) compareSession_.SwapCandidates(dragSrcPath, dstPath);
                StartCompareLoad(dragSrcPath, dropPane, CompareLoadReason::Drop);
            }
        }
        InvalidateImageViewport();
    }

    bool HandleCompareCandidateStripDoubleClick(int x, int y) {
        if (!CompareCandidateStripVisible()) return false;
        const CompareCandidateStripLayout layout = BuildCompareCandidateStripLayout();
        if (layout.collapsed) {
            if (!IsPointInsideRect(layout.expandPill, static_cast<float>(x), static_cast<float>(y))) return false;
            compareCandidateStripCollapsed_ = false;
            QueueCompareCandidateStripPrefetch();
            UpdateToolbarState();
            InvalidateImageViewport();
            return true;
        }
        if (!IsPointInsideRect(layout.panel, static_cast<float>(x), static_cast<float>(y))) return false;
        const auto candidates = compareSession_.VisibleCandidates();
        for (std::size_t slot = 0u; slot < layout.cells.size(); ++slot) {
            if (IsPointInsideRect(layout.cells[slot], static_cast<float>(x), static_cast<float>(y))) {
                const std::size_t idx = layout.firstIndex + slot;
                if (idx < candidates.size() && ComparePaneCount() > 0) {
                    if (compareSession_.Layout() == CompareLayout::SingleFlip) {
                        const auto flipItems = BuildCompareSingleFlipItems();
                        for (std::size_t itemIdx = 0u; itemIdx < flipItems.size(); ++itemIdx) {
                            if (!flipItems[itemIdx].path.empty() && SamePath(flipItems[itemIdx].path, candidates[idx])) {
                                SelectCompareSingleFlipItem(itemIdx, flipItems);
                                break;
                            }
                        }
                    } else {
                        const int activePane = std::clamp(compareSession_.ActivePane(), 0, ComparePaneCount() - 1);
                        StartCompareLoad(candidates[idx], activePane, CompareLoadReason::Drop);
                    }
                }
                return true;
            }
        }
        return true;
    }

    bool HandleCompareCandidateStripWheel(int x, int y, short delta) {
        if (!CompareCandidateStripVisible()) return false;
        const CompareCandidateStripLayout layout = BuildCompareCandidateStripLayout();
        if (layout.collapsed || !IsPointInsideRect(layout.panel, static_cast<float>(x), static_cast<float>(y))) {
            return IsPointInsideRect(layout.expandPill, static_cast<float>(x), static_cast<float>(y));
        }
        const std::size_t visibleCount = layout.cells.size();
        if (visibleCount == 0u || layout.totalCount <= visibleCount) return true;
        const std::size_t maxStart = layout.totalCount - visibleCount;
        int steps = delta / WHEEL_DELTA;
        if (steps == 0) steps = delta > 0 ? 1 : -1;
        const long long next = static_cast<long long>(layout.firstIndex) - static_cast<long long>(steps);
        compareCandidateStripScrollIndex_ = static_cast<std::size_t>(std::clamp<long long>(
            next, 0ll, static_cast<long long>(maxStart)));
        compareCandidateStripHoverIndex_.reset();
        QueueCompareCandidateStripPrefetch();
        InvalidateImageViewport();
        return true;
    }

    bool ShowCompareCandidateStripContextMenu(int clientX, int clientY, int screenX, int screenY) {
        if (!CompareCandidateStripVisible()) return false;
        const CompareCandidateStripLayout layout = BuildCompareCandidateStripLayout();
        const float fx = static_cast<float>(clientX);
        const float fy = static_cast<float>(clientY);
        if (layout.collapsed) {
            return IsPointInsideRect(layout.expandPill, fx, fy);
        }
        if (!IsPointInsideRect(layout.panel, fx, fy)) return false;
        const auto candidates = compareSession_.VisibleCandidates();
        for (std::size_t slot = 0u; slot < layout.cells.size(); ++slot) {
            if (!IsPointInsideRect(layout.cells[slot], fx, fy)) continue;
            const std::size_t idx = layout.firstIndex + slot;
            if (idx >= candidates.size()) return true;
            const std::wstring targetPath = candidates[idx];
            std::vector<ContextPopupItem> items;
            items.push_back({kCompareCandidateStripFillActive, L"填入当前窗格", true, false});
            items.push_back({kCompareCandidateStripReveal, L"打开文件所在位置", true, false});
            items.push_back({0u, L"", false, true});
            items.push_back({kCompareCandidateStripRemove, L"移出对比临时区", true, false});
            ShowRoundedContextPopup(std::move(items), screenX, screenY, false, false, true);
            if (contextPopupWindow_) {
                compareCandidateStripContextPath_ = targetPath;
            }
            return true;
        }
        return true;
    }

    ID2D1Bitmap* CompareCandidateStripBitmapForPath(const std::wstring& path) {
        if (path.empty()) return nullptr;
        const LogicalPathKey pathKey = LogicalCacheKey(path);
        const FileIdentityRecord folderIdentity = CachedFolderIdentity(path);
        for (std::size_t idx = 0u; idx < fasticc::CompareSessionRuntime::kPaneCount; ++idx) {
            if (compareSession_.PaneSourceKind()[idx] != ImageLoadSourceKind::File) continue;
            ID2D1Bitmap* paneBmp = compareSession_.PaneBitmap()[idx];
            if (!paneBmp) continue;
            const D2D1_SIZE_U px = paneBmp->GetPixelSize();
            if (px.width == 0u || px.height == 0u) continue;
            if (LogicalCacheKey(compareSession_.PanePath()[idx]) != pathKey) continue;
            const FileIdentityRecord& paneIdentity = compareSession_.PaneIdentity()[idx];
            if (!folderIdentity.valid || (paneIdentity.valid && SameFileIdentity(folderIdentity, paneIdentity))) {
                return paneBmp;
            }
        }
        return ThumbnailBitmapForPath(path);
    }

    void DrawCompareCandidateStripCollageButton(
        const D2D1_RECT_F& rect, bool enabled, bool hovered, bool pressed) {
        if (!renderTarget_ || rect.right <= rect.left || rect.bottom <= rect.top) return;
        const D2D1_COLOR_F backgroundColor = !enabled
            ? PaletteColor(fasticc::UiPalette::kQuietControlFill, 0.82f)
            : (pressed
                ? PaletteColor(fasticc::UiPalette::kBrandPressedFill, 0.98f)
                : (hovered
                    ? PaletteColor(fasticc::UiPalette::kBrandHoverFill, 0.98f)
                    : PaletteColor(fasticc::UiPalette::kBrandLightFill, 0.96f)));
        const D2D1_COLOR_F borderColor = enabled
            ? PaletteColor(fasticc::UiPalette::kBrandLightBorder, 0.98f)
            : PaletteColor(fasticc::UiPalette::kDivider, 0.82f);
        const D2D1_COLOR_F foregroundColor = !enabled
            ? PaletteColor(fasticc::UiPalette::kTextDisabled, 0.96f)
            : PaletteColor(pressed ? fasticc::UiPalette::kPrimarySubmit : fasticc::UiPalette::kBrandLightText, 0.98f);
        ID2D1SolidColorBrush* background = GetCachedSolidColorBrush(backgroundColor);
        ID2D1SolidColorBrush* border = GetCachedSolidColorBrush(borderColor);
        ID2D1SolidColorBrush* foreground = GetCachedSolidColorBrush(foregroundColor);
        const auto rounded = D2D1::RoundedRect(rect, UiF(7.0f), UiF(7.0f));
        if (background) renderTarget_->FillRoundedRectangle(rounded, background);
        if (border) renderTarget_->DrawRoundedRectangle(rounded, border, UiF(1.0f));
        if (foreground) {
            const float iconExtent = UiF(15.0f);
            const float labelWidth = std::ceil(MeasureSingleLineTextWidth(L"拼合")) + UiF(2.0f);
            const float gap = UiF(5.0f);
            const float contentWidth = iconExtent + gap + labelWidth;
            const float contentLeft = (rect.left + rect.right - contentWidth) * 0.5f;
            const float centerY = (rect.top + rect.bottom) * 0.5f;
            const D2D1_RECT_F iconRect = D2D1::RectF(
                contentLeft, centerY - iconExtent * 0.5f,
                contentLeft + iconExtent, centerY + iconExtent * 0.5f);
            const D2D1_RECT_F labelRect = D2D1::RectF(
                iconRect.right + gap, rect.top + UiF(2.0f),
                iconRect.right + gap + labelWidth, rect.bottom - UiF(2.0f));
            DrawD2dLucideIcon(iconRect, qiewer::lucide::Icon::Grid2x2,
                foreground, qiewer::lucide::kToolbarStrokeWidth);
            DrawThumbnailText(L"拼合", labelRect, foreground, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        SafeRelease(foreground);
        SafeRelease(border);
        SafeRelease(background);
    }

    void DrawCompareCandidateStripDropHighlight(const CompareCandidateStripLayout& layout) {
        if (!renderTarget_ || workspaceMode_ != WorkspaceMode::Compare ||
            compareDropPreviewTarget_.kind != CompareDropTargetKind::CandidateStrip) {
            return;
        }
        const D2D1_RECT_F area = layout.collapsed ? layout.expandPill : layout.panel;
        if (area.right <= area.left || area.bottom <= area.top) return;
        const float radius = UiF(layout.collapsed ? 8.0f : 12.0f);
        ID2D1SolidColorBrush* fill = GetCachedSolidColorBrush(D2D1::ColorF(
            kDropReplacePureOrangeColor.r, kDropReplacePureOrangeColor.g, kDropReplacePureOrangeColor.b, 0.20f));
        ID2D1SolidColorBrush* stroke = GetCachedSolidColorBrush(D2D1::ColorF(
            kDropReplacePureOrangeColor.r, kDropReplacePureOrangeColor.g, kDropReplacePureOrangeColor.b, 0.94f));
        if (fill) renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(area, radius, radius), fill);
        if (stroke) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(area, radius, radius), stroke, UiF(2.0f));
        SafeRelease(stroke);
        SafeRelease(fill);
    }

    void DrawCompareCandidateStrip() {
        if (!CompareCandidateStripVisible() || !renderTarget_) return;
        const CompareCandidateStripLayout layout = BuildCompareCandidateStripLayout();

        if (layout.collapsed) {
            if (layout.expandPill.right <= layout.expandPill.left) return;
            ID2D1SolidColorBrush* fill = GetCachedSolidColorBrush(compareCandidateStripCollapseHovered_
                ? D2D1::ColorF(0.94f, 0.92f, 0.89f, 0.98f)
                : PaletteColor(fasticc::UiPalette::kSurfaceCard, 0.96f));
            ID2D1SolidColorBrush* outline = GetCachedSolidColorBrush(compareCandidateStripCollapseHovered_
                ? PaletteColor(fasticc::UiPalette::kBrandAccent, 0.88f)
                : D2D1::ColorF(0.78f, 0.78f, 0.80f, 0.78f));
            ID2D1SolidColorBrush* text = GetCachedSolidColorBrush(D2D1::ColorF(0.18f, 0.18f, 0.18f, 0.95f));
            const auto rounded = D2D1::RoundedRect(layout.expandPill, UiF(8.0f), UiF(8.0f));
            if (fill) renderTarget_->FillRoundedRectangle(rounded, fill);
            if (outline) renderTarget_->DrawRoundedRectangle(rounded, outline, UiF(1.0f));
            if (text && imageInfoTextFormat_) {
                const std::wstring label = L"候选 " + std::to_wstring(layout.totalCount);
                D2D1_RECT_F labelRect = layout.expandPill;
                labelRect.right = layout.expandChevron.left - UiF(2.0f);
                imageInfoTextFormat_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                imageInfoTextFormat_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                imageInfoTextFormat_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                renderTarget_->DrawTextW(label.c_str(), static_cast<UINT32>(label.size()),
                    imageInfoTextFormat_, labelRect, text, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                DrawD2dLucideIcon(layout.expandChevron, qiewer::lucide::Icon::ChevronUp,
                    text, qiewer::lucide::kToolbarStrokeWidth);
            }
            SafeRelease(text);
            SafeRelease(outline);
            SafeRelease(fill);
            DrawCompareCandidateStripDropHighlight(layout);
            return;
        }
        if (layout.panel.right <= layout.panel.left) return;

        DrawWarmThumbnailPanelChrome(layout.panel);
        const auto candidates = compareSession_.VisibleCandidates();
        ID2D1SolidColorBrush* cellBrush = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kSurfacePanel, 0.96f));
        ID2D1SolidColorBrush* borderBrush = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kDivider, 0.70f));
        ID2D1SolidColorBrush* activeBrush = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kBrandAccent, 1.0f));
        ID2D1SolidColorBrush* hoverBrush = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kPrimarySubmit, 0.84f));
        ID2D1SolidColorBrush* mutedBrush = GetCachedSolidColorBrush(D2D1::ColorF(0.36f, 0.36f, 0.38f, 0.92f));
        ID2D1SolidColorBrush* badgeBg = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kSurfaceCard, 0.96f));
        ID2D1SolidColorBrush* badgeText = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kTextPrimary));

        if (candidates.empty() && mutedBrush && imageInfoTextFormat_) {
            const std::wstring hint = L"拖入图片或右键窗格加入对比临时区";
            imageInfoTextFormat_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            imageInfoTextFormat_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            imageInfoTextFormat_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            D2D1_RECT_F hintRect = layout.panel;
            hintRect.left = layout.collageButton.right + UiF(6.0f);
            hintRect.right = layout.collapseButton.left - UiF(6.0f);
            if (hintRect.right > hintRect.left) {
                renderTarget_->DrawTextW(hint.c_str(), static_cast<UINT32>(hint.size()),
                    imageInfoTextFormat_, hintRect, mutedBrush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
        } else {
            for (std::size_t slot = 0u; slot < layout.cells.size(); ++slot) {
                const std::size_t index = layout.firstIndex + slot;
                if (index >= candidates.size()) break;
                const std::wstring& path = candidates[index];
                const D2D1_RECT_F& cell = layout.cells[slot];
                const bool isDragSource = compareCandidateStripDragging_ && compareCandidateStripPressedIndex_ &&
                    *compareCandidateStripPressedIndex_ == index;
                const bool isDropTarget = compareCandidateStripDragging_ && compareCandidateStripDropCellIndex_ &&
                    *compareCandidateStripDropCellIndex_ == index;
                if (cellBrush) renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(cell, UiF(7.0f), UiF(7.0f)), cellBrush);
                ID2D1Bitmap* thumb = CompareCandidateStripBitmapForPath(path);
                const std::uint64_t prefetchEpoch = imageCache_.CurrentPrefetchEpoch();
                const bool sourceMissing = ThumbnailPrefetchMissingForCurrentEpoch(path);
                const bool sourceFailed = !thumb && !sourceMissing && ThumbnailPrefetchFailedForCurrentEpoch(path);
                const bool sourceLoading = !thumb && !sourceMissing && !sourceFailed &&
                    imageCache_.IsBrowsePrefetchPathInFlight(LogicalCacheKey(path), prefetchEpoch);
                if (thumb) {
                    const D2D1_SIZE_F size = thumb->GetSize();
                    const float inner = std::max(UiF(14.0f), cell.right - cell.left - UiF(6.0f));
                    const float scale = std::min(inner / std::max(1.0f, size.width), inner / std::max(1.0f, size.height));
                    const float dw = size.width * scale;
                    const float dh = size.height * scale;
                    const float cx = (cell.left + cell.right) * 0.5f;
                    const float cy = (cell.top + cell.bottom) * 0.5f;
                    DrawBitmapScaled(thumb,
                        D2D1::RectF(cx - dw * 0.5f, cy - dh * 0.5f, cx + dw * 0.5f, cy + dh * 0.5f),
                        isDragSource ? 0.45f : 1.0f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
                    if (sourceMissing) DrawThumbnailMissingBadge(cell, 1.0f);
                } else if (sourceMissing) {
                    DrawThumbnailMissingPlaceholder(cell, 1.0f);
                } else if (sourceFailed) {
                    DrawThumbnailLoadFailurePlaceholder(cell, 1.0f);
                } else if (sourceLoading) {
                    DrawThumbnailLoadingPlaceholder(cell, 1.0f);
                }
                if (isDropTarget) {
                    ID2D1SolidColorBrush* dropFill = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kBrandAccent, 0.22f));
                    if (dropFill) {
                        renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(cell, UiF(7.0f), UiF(7.0f)), dropFill);
                        SafeRelease(dropFill);
                    }
                }
                const int visiblePane = CompareCandidateStripVisiblePaneForPath(path);
                ID2D1SolidColorBrush* outline = (isDropTarget || visiblePane >= 0) ? activeBrush : borderBrush;
                if (outline) renderTarget_->DrawRoundedRectangle(
                    D2D1::RoundedRect(cell, UiF(7.0f), UiF(7.0f)), outline,
                    isDropTarget ? UiF(2.5f) : (visiblePane >= 0 ? UiF(2.2f) : UiF(1.0f)));
                if (!isDropTarget && compareCandidateStripHoverIndex_ && *compareCandidateStripHoverIndex_ == index && hoverBrush) {
                    renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(cell, UiF(7.0f), UiF(7.0f)), hoverBrush, UiF(1.5f));
                }
                if (visiblePane >= 0 && badgeBg && badgeText && imageInfoTextFormat_) {
                    std::wstring paneLabel;
                    for (int pane = 0; pane < ComparePaneCount(); ++pane) {
                        const auto roleIndex = CompareStorageIndexForPane(pane);
                        if (compareSession_.PaneSourceKind()[roleIndex] == ImageLoadSourceKind::File &&
                            SamePath(compareSession_.PanePath()[roleIndex], path)) {
                            paneLabel += ComparePaneRoleBadge(CompareRoleAtPane(pane));
                        }
                    }
                    if (paneLabel.empty()) paneLabel = ComparePaneRoleBadge(CompareRoleAtPane(visiblePane));
                    const D2D1_RECT_F badgeRect = D2D1::RectF(
                        cell.left + UiF(4.0f), cell.top + UiF(4.0f),
                        std::min(cell.right - UiF(2.0f), cell.left + UiF(12.0f + 10.0f * static_cast<float>(paneLabel.size()))),
                        cell.top + UiF(20.0f));
                    renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(badgeRect, UiF(4.0f), UiF(4.0f)), badgeBg);
                    imageInfoTextFormat_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                    imageInfoTextFormat_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                    imageInfoTextFormat_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                    renderTarget_->DrawTextW(paneLabel.c_str(), static_cast<UINT32>(paneLabel.size()),
                        imageInfoTextFormat_, badgeRect, badgeText, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                }
            }
        }

        const bool collageEnabled = !autoCompareTransferActive_ && HasCollageEligibleCompareItems();
        const bool collagePressed = collageEnabled && compareCandidateStripPressedControl_ == 3;
        const bool collageHovered = collageEnabled && compareCandidateStripCollageHovered_;
        DrawCompareCandidateStripCollageButton(
            layout.collageButton, collageEnabled, collageHovered, collagePressed);

        const auto drawControlButton = [&](const D2D1_RECT_F& rect, bool hovered, bool collapseIcon) {
            ID2D1SolidColorBrush* bg = GetCachedSolidColorBrush(hovered
                ? PaletteColor(fasticc::UiPalette::kBrandHoverFill, 0.96f)
                : PaletteColor(fasticc::UiPalette::kSurfacePanel, 0.92f));
            if (bg) renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(rect, UiF(6.0f), UiF(6.0f)), bg);
            if (borderBrush) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(rect, UiF(6.0f), UiF(6.0f)), borderBrush, UiF(1.0f));
            SafeRelease(bg);
            if (mutedBrush) {
                const float iconExtent = UiF(14.0f);
                const float cx = (rect.left + rect.right) * 0.5f;
                const float cy = (rect.top + rect.bottom) * 0.5f;
                const D2D1_RECT_F iconRect = D2D1::RectF(
                    cx - iconExtent * 0.5f, cy - iconExtent * 0.5f,
                    cx + iconExtent * 0.5f, cy + iconExtent * 0.5f);
                DrawD2dLucideIcon(iconRect,
                    collapseIcon ? qiewer::lucide::Icon::ChevronDown : qiewer::lucide::Icon::X,
                    mutedBrush, qiewer::lucide::kToolbarStrokeWidth);
            }
        };
        drawControlButton(layout.collapseButton, compareCandidateStripCollapseHovered_, true);
        drawControlButton(layout.clearButton, compareCandidateStripClearHovered_, false);
        DrawCompareCandidateStripDropHighlight(layout);

        if (compareCandidateStripDragging_ && compareCandidateStripPressedIndex_ &&
            *compareCandidateStripPressedIndex_ < candidates.size()) {
            if (ID2D1Bitmap* ghost = CompareCandidateStripBitmapForPath(candidates[*compareCandidateStripPressedIndex_])) {
                const float ghostHalf = UiF(32.0f);
                const D2D1_RECT_F ghostRect = D2D1::RectF(
                    compareCandidateStripPointer_.x - ghostHalf,
                    compareCandidateStripPointer_.y - ghostHalf,
                    compareCandidateStripPointer_.x + ghostHalf,
                    compareCandidateStripPointer_.y + ghostHalf);
                const auto pixels = ghost->GetPixelSize();
                DrawBitmapScaled(ghost, fasticc::FitCenteredOverlay(ghostRect,
                    static_cast<float>(pixels.width), static_cast<float>(pixels.height)),
                    0.85f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
            }
        }

        SafeRelease(badgeText);
        SafeRelease(badgeBg);
        SafeRelease(mutedBrush);
        SafeRelease(hoverBrush);
        SafeRelease(activeBrush);
        SafeRelease(borderBrush);
        SafeRelease(cellBrush);
    }

    void DrawCompareView() {
        if (!renderTarget_ || !IsCompareVisualMode()) return;
        EnsureCompareAnimationTicker();
        compareFormatBadgeRects_ = {};
        compareInfoHitRects_ = {};
        if (workspaceMode_ == WorkspaceMode::Compare && compareCurtainActive_ &&
            DrawCompareCurtainView(comparePaintRect_)) return;
        const auto rects = ComparePaneRects();
        const bool useDropPreviewRects = workspaceMode_ == WorkspaceMode::Compare &&
            (compareDropPreviewTarget_.kind == CompareDropTargetKind::ExpandEdge ||
             compareDropPreviewAnimating_);
        ID2D1SolidColorBrush* hintBrush = GetCachedSolidColorBrush(D2D1::ColorF(0.35f, 0.35f, 0.35f));
        ID2D1SolidColorBrush* divider = GetCachedSolidColorBrush(D2D1::ColorF(0.20f, 0.20f, 0.20f, 0.34f));
        for (int pane = 0; pane < ComparePaneCount(); ++pane) {
            const std::size_t index = CompareStorageIndexForPane(pane);
            auto& image = compareSession_.PaneImage()[index];
            auto*& bitmap = compareSession_.PaneBitmap()[index];
            const bool showDifference = IsCompareVisualMode() &&
                compareDifferencePreviewActive_ && compareDifferenceImage_[index] != nullptr;
            auto& differenceImage = compareDifferenceImage_[index];
            auto*& differenceBitmap = compareDifferenceBitmap_[index];
            const CompareRole visualRole = workspaceMode_ == WorkspaceMode::Compare
                ? CompareRoleAtPane(pane) : (pane == 0 ? CompareRole::Original : CompareRole::Compare1);
            const D2D1_RECT_F finalSide = useDropPreviewRects
                ? CurrentCompareDropPreviewPaneRect(pane)
                : rects[static_cast<std::size_t>(pane)];
            D2D1_RECT_F side = IsCompareVisualMode()
                ? CurrentCompareVisualSide(finalSide, visualRole) : finalSide;
            const bool waitForOriginalEnter = workspaceMode_ == WorkspaceMode::CompressionCompare &&
                pane == 1 && compareEnterVisualActive_;
            if (workspaceMode_ == WorkspaceMode::CompressionCompare && pane == 1 && !waitForOriginalEnter) {
                side = CompressionResultVisualSide(finalSide);
            }
            const std::shared_ptr<DecodedImage>& drawImage = showDifference ? differenceImage : image;
            ID2D1Bitmap* proofBitmap = !showDifference && workspaceMode_ == WorkspaceMode::Compare
                ? CompareCmykProofBitmap(index) : nullptr;
            ID2D1Bitmap* drawBitmap = proofBitmap ? proofBitmap : (showDifference ? differenceBitmap : bitmap);
            // Compression reserves the right pane at command time. Until an
            // encoded preview has committed (and the left move has completed),
            // it must stay genuinely empty rather than looking like a failed
            // image load or a premature result card.
            const bool compressionRightReserved = workspaceMode_ == WorkspaceMode::CompressionCompare && pane == 1;
            const bool suppressCompressionRightChrome = compressionRightReserved &&
                (waitForOriginalEnter || !drawImage || !drawBitmap);
            const std::wstring pendingPath = compareSession_.PendingSourceByRole()[index]
                ? compareSession_.PendingSourceByRole()[index]->path : compareSession_.PendingPathByPane()[index];
            D2D1_RECT_F drawClip = side;
            if (workspaceMode_ == WorkspaceMode::Compare && visualRole == CompareRole::Original &&
                compareEnterVisualActive_) {
                // The moving original can occupy the complete client canvas.
                // The toolbar-safe viewport would cut off its bottom until the
                // entry animation ends, even though the toolbar is an overlay.
                const RECT canvas = ImageCanvasRect();
                drawClip = D2D1::RectF(static_cast<float>(canvas.left), static_cast<float>(canvas.top),
                    static_cast<float>(canvas.right), static_cast<float>(canvas.bottom));
            }
            renderTarget_->PushAxisAlignedClip(drawClip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            if (workspaceMode_ == WorkspaceMode::Compare && ComparePaneShowsThumbnailBrowser(pane)) {
                DrawCompareEmptyPicker(pane, side);
            } else if (workspaceMode_ == WorkspaceMode::Compare && CompareFamilyLookupPendingForPane(pane)) {
                // A same-family/version lookup is already running. Do not flash the
                // thumbnail picker for a pane that may be populated a moment later.
                if (hintBrush && timelineTextFormat_) {
                    const std::wstring hint = L"正在查找版本…";
                    renderTarget_->DrawTextW(hint.c_str(), static_cast<UINT32>(hint.size()), timelineTextFormat_,
                        D2D1::RectF(side.left + UiF(12.0f), (side.top + side.bottom) * 0.5f - UiF(28.0f),
                            side.right - UiF(12.0f), (side.top + side.bottom) * 0.5f + UiF(28.0f)), hintBrush);
                }
            } else if (drawImage && drawBitmap && !waitForOriginalEnter) {
                const bool useTiledPresentation = !showDifference && !proofBitmap &&
                    compareTiledPresentation_[index].Matches(drawImage.get());
                D2D1_RECT_F destination = ComparePaneDestination(*drawImage, side, pane);
                if (workspaceMode_ == WorkspaceMode::Compare && visualRole == CompareRole::Original &&
                    compareEnterVisualActive_) {
                    destination = CompareEnterOriginalDestination(destination);
                }
                const D2D1_SIZE_U drawSize = useTiledPresentation
                    ? D2D1::SizeU(compareTiledPresentation_[index].width, compareTiledPresentation_[index].height)
                    : drawBitmap->GetPixelSize();
                const D2D1_INTERPOLATION_MODE interpolation = ResolveD2dInterpolation(
                    drawSize.width, drawSize.height, destination,
                    showDifference || drawImage->displayProxy,
                    IsInteractivePresentation() || compareEnterVisualActive_);
                // Pane replacement never moves or fades the photo. Directional
                // browsing feedback is rendered only as the orange metadata band,
                // matching normal single-image navigation.
                float paneOpacity = CompareEnterVisualOpacity(visualRole);
                if (workspaceMode_ == WorkspaceMode::CompressionCompare && pane == 1) {
                    paneOpacity *= CompressionResultVisualOpacity();
                }
                if (edgeCompareCommitFadeActive_ && workspaceMode_ == WorkspaceMode::Compare &&
                    CompareRoleAtPane(pane) == edgeCompareCommitFadeRole_) {
                    paneOpacity *= EdgeCompareCommitFadeOpacity();
                }
                if (useTiledPresentation) {
                    DrawTiledD2dPresentation(
                        compareTiledPresentation_[index], destination, paneOpacity, interpolation);
                } else {
                    DrawBitmapScaled(drawBitmap, destination, paneOpacity, interpolation);
                }
                if (!showDifference && !proofBitmap && paneOpacity > 0.0f &&
                    (workspaceMode_ == WorkspaceMode::Compare ||
                        (workspaceMode_ == WorkspaceMode::CompressionCompare && pane == 1)) &&
                    CompareDrawIntersectsPaint(destination, drawClip, comparePaintRect_))
                    comparePaintedRoles_ |= 1u << index;
                if (!showDifference && compareNavigationDrawMetricPending_[index] && compareNavigationInputQpc_[index] != 0) {
                    const std::int64_t drawnAt = fasticc::QueryPerformanceTicks();
                    if (drawnAt >= compareNavigationInputQpc_[index]) {
                        fasticc::PerformanceMetrics::Global().RecordTicks(
                            fasticc::PerformanceStage::CompareNavigationDisplayLatency,
                            drawnAt - compareNavigationInputQpc_[index]);
                    }
                    compareNavigationInputQpc_[index] = 0;
                    compareNavigationDrawMetricPending_[index] = false;
                }
            } else if (!suppressCompressionRightChrome && !pendingPath.empty()) {
                // Do not enlarge the small thumbnail to pane size. That created an
                // obvious low-resolution frame followed by a hard flash when the
                // real compare preview committed.
                if (hintBrush && timelineTextFormat_) {
                    const std::wstring hint = L"正在加载…";
                    renderTarget_->DrawTextW(hint.c_str(), static_cast<UINT32>(hint.size()), timelineTextFormat_,
                        D2D1::RectF(side.left + UiF(12.0f), (side.top + side.bottom) * 0.5f - UiF(28.0f),
                            side.right - UiF(12.0f), (side.top + side.bottom) * 0.5f + UiF(28.0f)), hintBrush);
                }
            } else if (!suppressCompressionRightChrome && hintBrush && timelineTextFormat_) {
                const std::wstring hint = L"等待图片";
                renderTarget_->DrawTextW(hint.c_str(), static_cast<UINT32>(hint.size()), timelineTextFormat_,
                    D2D1::RectF(side.left + UiF(12.0f), (side.top + side.bottom) * 0.5f - UiF(28.0f), side.right - UiF(12.0f),
                        (side.top + side.bottom) * 0.5f + UiF(28.0f)), hintBrush);
            }
            if (timelineTextFormat_ && !suppressCompressionRightChrome &&
                !(workspaceMode_ == WorkspaceMode::Compare && ComparePaneShowsThumbnailBrowser(pane))) {
                std::wstring role;
                if (workspaceMode_ == WorkspaceMode::Compare) {
                    const std::wstring paneName = CompareRoleImageLabel(visualRole);
                    const std::wstring suffix = CompareRuleSuffixForFilename(compareSession_.PanePath()[index]);
                    role = suffix.empty() ? paneName : paneName + L"_" + suffix;
                    if (compareSession_.Layout() == CompareLayout::SingleFlip) {
                        const auto flipItems = BuildCompareSingleFlipItems();
                        if (!flipItems.empty()) {
                            const std::size_t flipPos = ResolveCompareSingleFlipCurrentIndex(flipItems);
                            role += L" · " + std::to_wstring(flipPos + 1u) + L"/" + std::to_wstring(flipItems.size());
                        }
                    }
                } else {
                    role = pane == 0 ? L"原图" : L"压缩结果";
                }
                const bool compressionResult = workspaceMode_ == WorkspaceMode::CompressionCompare && pane == 1;
                const bool activeComparePane = workspaceMode_ == WorkspaceMode::Compare &&
                    compareSession_.ActivePane() == pane;
                ID2D1SolidColorBrush* roleBg = GetCachedSolidColorBrush(compressionResult || activeComparePane
                    ? PaletteColor(fasticc::UiPalette::kBrandLightFill, 0.98f)
                    : PaletteColor(fasticc::UiPalette::kSurfaceCard, 0.98f));
                ID2D1SolidColorBrush* roleText = GetCachedSolidColorBrush(compressionResult || activeComparePane
                    ? PaletteColor(fasticc::UiPalette::kBrandLightText, 1.0f)
                    : PaletteColor(fasticc::UiPalette::kTextPrimary, 1.0f));
                const float minimumRoleWidth = workspaceMode_ == WorkspaceMode::Compare ? UiF(44.0f) : UiF(64.0f);
                const float maximumRoleWidth = std::max(minimumRoleWidth,
                    side.right - side.left - UiF(20.0f));
                const float roleWidth = std::min(maximumRoleWidth,
                    std::max(minimumRoleWidth,
                        std::ceil(MeasureSingleLineTextWidth(role)) + UiF(18.0f)));
                const float roleTop = side.top + UiF(10.0f);
                const D2D1_RECT_F roleBox = D2D1::RectF(side.left + UiF(10.0f), roleTop,
                    side.left + UiF(10.0f) + roleWidth, roleTop + UiF(24.0f));
                if (roleBg) renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(roleBox, UiF(5.0f), UiF(5.0f)), roleBg);
                if (roleText) {
                    timelineTextFormat_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                    timelineTextFormat_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                    renderTarget_->DrawTextW(role.c_str(), static_cast<UINT32>(role.size()), timelineTextFormat_, roleBox, roleText, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                }
                SafeRelease(roleText);
                SafeRelease(roleBg);
                DrawComparePaneInfo(pane, side, roleBox);
            }
            renderTarget_->PopAxisAlignedClip();
        }
        if (divider && ComparePaneCount() > 1) {
            for (int a = 0; a < ComparePaneCount(); ++a) {
                D2D1_RECT_F ra = useDropPreviewRects
                    ? CurrentCompareDropPreviewPaneRect(a)
                    : rects[static_cast<std::size_t>(a)];
                if (IsCompareVisualMode()) {
                    ra = CurrentCompareVisualSide(ra, CompareRoleAtPane(a));
                    if (workspaceMode_ == WorkspaceMode::CompressionCompare && a == 1 && !compareEnterVisualActive_) {
                        ra = CompressionResultVisualSide(rects[static_cast<std::size_t>(a)]);
                    }
                }
                renderTarget_->DrawRectangle(ra, divider, UiF(1.0f));
            }
        }
        if (workspaceMode_ == WorkspaceMode::Compare && !compareEnterVisualActive_ && !useDropPreviewRects &&
            compareSession_.ActivePane() >= 0 && compareSession_.ActivePane() < ComparePaneCount()) {
            const int pane = compareSession_.ActivePane();
            auto activeRect = CurrentCompareVisualSide(rects[static_cast<std::size_t>(pane)], CompareRoleAtPane(pane));
            const float inset = UiF(1.0f);
            activeRect.left += inset; activeRect.top += inset;
            activeRect.right -= inset; activeRect.bottom -= inset;
            auto* activeBorder = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kPrimarySubmit));
            if (activeBorder && activeRect.right > activeRect.left && activeRect.bottom > activeRect.top)
                renderTarget_->DrawRectangle(activeRect, activeBorder, UiF(1.0f));
            SafeRelease(activeBorder);
        }
        if (workspaceMode_ == WorkspaceMode::Compare && compareDropFeedbackPane_ >= 0 &&
            compareDropFeedbackPane_ < ComparePaneCount()) {
            ID2D1SolidColorBrush* accent = GetCachedSolidColorBrush(
                D2D1::ColorF(0.75f, 0.49f, 0.24f, 1.0f));
            if (accent) {
                accent->SetOpacity(CompareDropFeedbackOpacity());
                D2D1_RECT_F feedback = rects[static_cast<std::size_t>(compareDropFeedbackPane_)];
                feedback.left += UiF(2.0f);
                feedback.top += UiF(2.0f);
                feedback.right -= UiF(2.0f);
                feedback.bottom -= UiF(2.0f);
                renderTarget_->DrawRectangle(feedback, accent, UiF(3.0f));
                accent->SetOpacity(1.0f);
            }
            SafeRelease(accent);
        }
        DrawCompareDropPreview(renderTarget_);
        DrawCompressionSummary();
        SafeRelease(divider);
        SafeRelease(hintBrush);
    }

    bool EnsureChromaCheckerBrush() {
        if (chromaCheckerBrush_) return true;
        if (!renderTarget_) return false;
        constexpr UINT kCell = 12u;
        constexpr UINT kTile = kCell * 2u;
        std::vector<BYTE> pixels(static_cast<std::size_t>(kTile) * kTile * 4u);
        for (UINT y = 0; y < kTile; ++y) {
            for (UINT x = 0; x < kTile; ++x) {
                const bool dark = ((x / kCell) + (y / kCell)) % 2u != 0u;
                const BYTE v = dark ? 199u : 245u;
                const std::size_t offset = (static_cast<std::size_t>(y) * kTile + x) * 4u;
                pixels[offset + 0u] = v;
                pixels[offset + 1u] = v;
                pixels[offset + 2u] = v;
                pixels[offset + 3u] = 255u;
            }
        }
        const D2D1_BITMAP_PROPERTIES properties = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        if (FAILED(renderTarget_->CreateBitmap(
                D2D1::SizeU(kTile, kTile), pixels.data(), kTile * 4u, properties, &chromaCheckerBitmap_)) ||
            !chromaCheckerBitmap_) return false;
        const D2D1_BITMAP_BRUSH_PROPERTIES brushProperties = D2D1::BitmapBrushProperties(
            D2D1_EXTEND_MODE_WRAP, D2D1_EXTEND_MODE_WRAP, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
        if (FAILED(renderTarget_->CreateBitmapBrush(
                chromaCheckerBitmap_, brushProperties, D2D1::BrushProperties(), &chromaCheckerBrush_)) ||
            !chromaCheckerBrush_) {
            SafeRelease(chromaCheckerBitmap_);
            return false;
        }
        return true;
    }

    fasticc::MatteBackgroundState EffectiveChromaMatte() const noexcept {
        if (chromaPickerPreviewActive_) {
            return fasticc::MatteBackgroundState{true, chromaPickerPreviewRgb_};
        }
        return CurrentEditSessionState().matte;
    }

    void DrawTransparencyCheckerboard(const D2D1_RECT_F& destination) {
        if (!renderTarget_) return;
        renderTarget_->PushAxisAlignedClip(destination, D2D1_ANTIALIAS_MODE_ALIASED);
        if (EnsureChromaCheckerBrush()) {
            chromaCheckerBrush_->SetTransform(D2D1::Matrix3x2F::Translation(destination.left, destination.top));
            renderTarget_->FillRectangle(destination, chromaCheckerBrush_);
            chromaCheckerBrush_->SetTransform(D2D1::Matrix3x2F::Identity());
        } else {
            ID2D1SolidColorBrush* brush = GetCachedSolidColorBrush(D2D1::ColorF(0.96f, 0.96f, 0.96f));
            if (brush) renderTarget_->FillRectangle(destination, brush);
            SafeRelease(brush);
        }
        renderTarget_->PopAxisAlignedClip();
    }

    void DrawChromaPreviewBackground(const D2D1_RECT_F& destination) {
        if (!renderTarget_ || !IsChromaMode()) return;
        const fasticc::MatteBackgroundState matte = EffectiveChromaMatte();
        renderTarget_->PushAxisAlignedClip(destination, D2D1_ANTIALIAS_MODE_ALIASED);
        ID2D1SolidColorBrush* brush = nullptr;
        if (!matte.enabled) {
            if (EnsureChromaCheckerBrush()) {
                renderTarget_->FillRectangle(destination, chromaCheckerBrush_);
            } else {
                brush = GetCachedSolidColorBrush(D2D1::ColorF(0.96f, 0.96f, 0.96f));
                if (brush) renderTarget_->FillRectangle(destination, brush);
                SafeRelease(brush);
            }
        } else {
            const D2D1_COLOR_F color = D2D1::ColorF(
                static_cast<float>((matte.rgb >> 16) & 0xffu) / 255.0f,
                static_cast<float>((matte.rgb >> 8) & 0xffu) / 255.0f,
                static_cast<float>(matte.rgb & 0xffu) / 255.0f);
            renderTarget_->CreateSolidColorBrush(MapColorForTarget(color), &brush);
            if (brush) renderTarget_->FillRectangle(destination, brush);
            SafeRelease(brush);
        }
        renderTarget_->PopAxisAlignedClip();
    }
    static std::wstring FormatFileSize(std::uint64_t bytes) {
        return fasticc::FormatDisplayFileSize(bytes);
    }

    static std::wstring FormatFileSizeWithUnknown(std::uint64_t bytes, bool known) {
        return known ? FormatFileSize(bytes) : L"—";
    }

    static std::wstring FormatAspectRatio(UINT width, UINT height) {
        return fasticc::FormatDisplayAspectRatio(width, height);
    }

    static std::wstring FormatModifiedTimeWithUnknown(const FILETIME& utc, bool known, bool fullDate = false) {
        if (!known || (utc.dwLowDateTime == 0u && utc.dwHighDateTime == 0u)) return L"—";
        FILETIME local{};
        SYSTEMTIME value{};
        if (!FileTimeToLocalFileTime(&utc, &local) || !FileTimeToSystemTime(&local, &value)) {
            return L"—";
        }
        wchar_t text[32]{};
        if (fullDate) {
            swprintf_s(text, L"%04u-%02u-%02u %02u:%02u",
                value.wYear, value.wMonth, value.wDay, value.wHour, value.wMinute);
        } else {
            swprintf_s(text, L"%02u/%02u/%02u-%02u-%02u",
                value.wYear % 100u, value.wMonth, value.wDay, value.wHour, value.wMinute);
        }
        return text;
    }


    static std::wstring DisplayFormatName(const std::wstring& path) {
        const std::wstring ext = ToLower(std::filesystem::path(path).extension().wstring());
        if (fasticc::IsJpegFamilyExtension(ext)) return L"JPEG";
        if (ext == L".png") return L"PNG";
        if (ext == L".tif" || ext == L".tiff") return L"TIFF";
        if (ext == L".bmp" || ext == L".dib" || ext == L".rle") return L"BMP";
        if (ext == L".webp") return L"WebP";
        if (ext == L".psd" || ext == L".psb") return L"PSD";
        if (ext == L".ai") return L"AI";
        if (IsRawExtension(path)) return L"RAW";
        if (!ext.empty()) {
            std::wstring name = ext[0] == L'.' ? ext.substr(1) : ext;
            std::transform(name.begin(), name.end(), name.begin(), [](wchar_t ch) { return static_cast<wchar_t>(towupper(ch)); });
            return name;
        }
        return {};
    }

    static std::wstring DisplayRawExtensionName(const std::wstring& path) {
        std::wstring extension = std::filesystem::path(path).extension().wstring();
        if (!extension.empty() && extension.front() == L'.') extension.erase(extension.begin());
        if (extension.empty()) return L"RAW";
        std::transform(extension.begin(), extension.end(), extension.begin(),
            [](wchar_t ch) { return static_cast<wchar_t>(towupper(ch)); });
        return extension;
    }

    static std::wstring DisplayRasterCompanionFormatName(const std::wstring& path) {
        const std::wstring extension = ToLower(std::filesystem::path(path).extension().wstring());
        // Use the file-level JPG wording in the browse HUD and companion badges.
        if (extension == L".jpg" || extension == L".jpeg") return L"JPG";
        return DisplayFormatName(path);
    }

    static std::wstring FormatBadgeLabelWithColorMode(const std::wstring& baseFormat, bool isCmyk) {
        if (baseFormat.empty()) return baseFormat;
        return baseFormat + (isCmyk ? L" \u00B7 CMYK" : L" \u00B7 RGB");
    }

    bool CurrentImageEffectiveCmyk() const {
        if (editWorkspaceRuntime_.Session().Active() &&
            SamePath(editWorkspaceRuntime_.SourcePath(), CurrentSourcePath())) {
            const auto& state = CurrentEditSessionState();
            if (state.convertToCmyk) return true;
            if (state.convertToRgb) return false;
            if (const auto original = editWorkspaceRuntime_.OriginalPreview()) {
                return original->sourceCmyk;
            }
        }
        return currentImage_ && currentImage_->sourceCmyk;
    }

    std::wstring RawAliasForRasterPath(const std::wstring& rasterPath) const {
        if (settings_.rawJpegGroupBrowse && workspaceMode_ == WorkspaceMode::Normal) return {};
        if (rasterPath.empty()) return {};
        const std::filesystem::path raster(rasterPath);
        const std::wstring extension = ToLower(raster.extension().wstring());
        if (extension != L".jpg" && extension != L".jpeg" && extension != L".png" &&
            extension != L".webp") return {};
        const auto matchesRaster = [&rasterPath](const std::wstring& rawPath) {
            if (!IsRawExtension(rawPath)) return false;
            const std::filesystem::path raw(rawPath);
            const std::filesystem::path raster(rasterPath);
            return ToLower(raw.parent_path().lexically_normal().wstring()) ==
                    ToLower(raster.parent_path().lexically_normal().wstring()) &&
                ToLower(raw.stem().wstring()) == ToLower(raster.stem().wstring());
        };
        if (matchesRaster(currentRawAliasPath_)) return currentRawAliasPath_;
        for (const auto& asset : photoAssets_) {
            if (SamePath(asset.displayPath, rasterPath) && matchesRaster(asset.rawPath)) {
                return asset.rawPath;
            }
        }
        return {};
    }

    void RefreshCurrentImageFileInfo(const FileIdentityRecord* knownIdentity = nullptr) {
        currentSourceFileSize_ = 0u;
        currentSourceFileSizeKnown_ = false;
        currentSourceLastWrite_ = {};
        currentSourceCreationTime_ = {};
        currentSourceLastWriteKnown_ = false;
        currentSourceInfoPath_.clear();
        const std::wstring path = CurrentSourcePath();
        if (path.empty()) return;

        FileIdentityRecord identity;
        if (knownIdentity && knownIdentity->valid) {
            identity = *knownIdentity;
        } else if (displayedSourceIdentity_.valid &&
                   SamePath(displayedSourceIdentityPath_, path)) {
            // Detail/proxy swaps for the same visible file must not re-enter the
            // filesystem from the UI thread. The first successful load already
            // established this identity.
            identity = displayedSourceIdentity_;
        } else {
            // Folder scan metadata is also memory-only and covers ordinary browse
            // navigation/sequence frames without a per-frame stat call.
            identity = CachedFolderIdentity(path);
            // This function is called from paint/load commit paths. If the scan/load
            // worker has not published identity yet, leave the size unknown for this
            // frame rather than synchronously touching slow removable/network storage.
        }
        if (!identity.valid) return;
        currentSourceInfoPath_ = path;
        currentSourceFileSize_ = identity.fileSize;
        currentSourceFileSizeKnown_ = true;
        currentSourceLastWrite_ = identity.lastWrite;
        currentSourceCreationTime_ = identity.creationTime;
        currentSourceLastWriteKnown_ = true;
    }

    struct ShootingInfoRead {
        std::wstring path;
        FileIdentityRecord identity;
        std::uint64_t loadGeneration = 0u;
        std::atomic_bool cancelled{false};
        std::atomic_bool finished{false};
        std::wstring text;
        qiewer::raw::RawOrientedDimensions rawDimensions{};
    };

    static std::wstring ReadJpegShootingInfo(const std::wstring& path) {
        struct ComApartment {
            HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            ~ComApartment() { if (SUCCEEDED(result)) CoUninitialize(); }
        } com;
        if (FAILED(com.result)) return {};
        Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
        Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
        Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
        Microsoft::WRL::ComPtr<IWICMetadataQueryReader> reader;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr,
                CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) ||
            FAILED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                WICDecodeMetadataCacheOnDemand, &decoder)) ||
            FAILED(decoder->GetFrame(0, &frame))) return {};
        GUID container{};
        if (FAILED(decoder->GetContainerFormat(&container)) || !IsEqualGUID(container, GUID_ContainerFormatJpeg))
            return {};
        if (FAILED(frame->GetMetadataQueryReader(&reader)) || !reader) return fasticc::FormatShootingMetadata({});
        const auto text = [&](const wchar_t* query) {
            PROPVARIANT value{};
            std::wstring result;
            if (SUCCEEDED(reader->GetMetadataByName(query, &value))) {
                if (value.vt == VT_LPSTR && value.pszVal) result = fasticc::ShootingMetadataText(
                    std::string_view(value.pszVal, strnlen_s(value.pszVal, 96)));
                if (value.vt == VT_LPWSTR && value.pwszVal) result = fasticc::ShootingMetadataText(
                    std::wstring_view(value.pwszVal, wcsnlen_s(value.pwszVal, 96)));
            }
            PropVariantClear(&value);
            return result;
        };
        const auto number = [&](const wchar_t* query) {
            PROPVARIANT value{};
            double result = 0.0;
            if (SUCCEEDED(reader->GetMetadataByName(query, &value))) {
                if (value.vt == VT_UI2) result = value.uiVal;
                if (value.vt == VT_UI4) result = value.ulVal;
                if (value.vt == VT_UI8 && value.uhVal.HighPart != 0u)
                    result = static_cast<double>(value.uhVal.LowPart) / value.uhVal.HighPart;
            }
            PropVariantClear(&value);
            return result;
        };
        const auto make = text(L"/app1/ifd/{ushort=271}");
        const auto model = text(L"/app1/ifd/{ushort=272}");
        fasticc::ShootingMetadata metadata{
            fasticc::ShootingCameraName(make, model), text(L"/app1/ifd/exif/{ushort=42036}"),
            number(L"/app1/ifd/exif/{ushort=37386}"), number(L"/app1/ifd/exif/{ushort=33437}"),
            number(L"/app1/ifd/exif/{ushort=33434}"), number(L"/app1/ifd/exif/{ushort=34855}")};
        if (metadata.iso == 0.0) metadata.iso = number(L"/app1/ifd/exif/{ushort=34867}");
        return fasticc::FormatShootingMetadata(metadata);
    }

    bool CurrentFileDetailsHidden() const noexcept {
        return editWorkspaceRuntime_.Active() ? !editFileDetailsVisible_ : fileDetailsHidden_;
    }

    bool ShootingInfoSourceCurrent(const ShootingInfoRead& read) const {
        return !shuttingDown_.load() && currentImageInfoExpanded_ && !CurrentFileDetailsHidden() &&
            currentImageMatchesSource_ && !navigationAwaitingNewFrame_ &&
            ActiveWorkspaceSurface() == WorkspaceSurface::Image && !editWorkspaceRuntime_.Active() &&
            read.loadGeneration == imageLoad_.CurrentGeneration() &&
            SamePath(read.path, currentImageInfoExpandedPath_) && SamePath(read.path, CurrentSourcePath()) &&
            SamePath(read.path, displayedSourceIdentityPath_) &&
            SameFileIdentity(read.identity, displayedSourceIdentity_);
    }

    void CancelShootingInfoRead() {
        if (shootingInfoRead_) shootingInfoRead_->cancelled.store(true, std::memory_order_relaxed);
        if (!shootingInfoReadPending_) shootingInfoRead_.reset();
    }

    bool QueueShootingInfoWorker(
        std::shared_ptr<ShootingInfoRead>& slot,
        bool& pendingFlag,
        std::wstring path,
        FileIdentityRecord identity,
        std::uint64_t generation,
        const std::function<bool(const ShootingInfoRead&)>& stillCurrent) {
        if (!identity.valid || path.empty()) return false;
        try {
            auto read = std::make_shared<ShootingInfoRead>();
            read->path = std::move(path);
            read->identity = identity;
            read->loadGeneration = generation;
            const bool raw = IsRawExtension(read->path);
            if ((!raw && !fasticc::IsJpegFamilyExtension(read->path)) || !stillCurrent(*read) ||
                !ArmOwnerCompletionTimer()) return false;
            ReapAuxiliaryThreads();
            auxiliaryThreads_.emplace_back([read, raw] {
                fasticc::PrepareCurrentThreadCrashDiagnostics();
                fasticc::ScopedTaskPriority priority(fasticc::TaskPriority::Background);
                try {
                    const auto cancelled = [&] { return read->cancelled.load(std::memory_order_relaxed); };
                    if (!cancelled() && SameFileIdentity(read->identity, QueryFileIdentity(read->path, false))) {
                        qiewer::raw::RawOrientedDimensions geometry{};
                        auto text = raw ? fasticc::ReadRawShootingMetadataIsolated(read->path, cancelled, &geometry)
                                        : ReadJpegShootingInfo(read->path);
                        if (!cancelled() && SameFileIdentity(read->identity, QueryFileIdentity(read->path, false))) {
                            read->text = std::move(text);
                            read->rawDimensions = geometry;
                        }
                    }
                } catch (...) {}
                read->finished.store(true, std::memory_order_release);
            });
            slot = std::move(read);
            pendingFlag = true;
            return true;
        } catch (...) {
            return false;
        }
    }

    void StartShootingInfoRead() {
        if (shootingInfoRead_ && !ShootingInfoSourceCurrent(*shootingInfoRead_)) CancelShootingInfoRead();
        if (shootingInfoRead_ || !displayedSourceIdentity_.valid) return;
        QueueShootingInfoWorker(shootingInfoRead_, shootingInfoReadPending_,
            displayedSourceIdentityPath_, displayedSourceIdentity_, imageLoad_.CurrentGeneration(),
            [this](const ShootingInfoRead& read) { return ShootingInfoSourceCurrent(read); });
    }

    bool CompareShootingInfoSourceCurrent(std::size_t index, const ShootingInfoRead& read) const {
        if (shuttingDown_.load() || index >= 4u || !compareInfoExpanded_[index] || fileDetailsHidden_ ||
            workspaceMode_ != WorkspaceMode::Compare || !compareSession_.PaneImage()[index] ||
            compareSession_.PaneSourceKind()[index] != ImageLoadSourceKind::File) return false;
        const std::wstring& panePath = compareSession_.PanePath()[index];
        return !panePath.empty() && SamePath(read.path, compareInfoExpandedPath_[index]) &&
            SamePath(read.path, panePath) &&
            SameFileIdentity(read.identity, compareSession_.PaneIdentity()[index]);
    }

    void CancelCompareShootingInfoRead(std::size_t index) {
        if (index >= 4u) return;
        if (compareShootingInfoReads_[index]) {
            compareShootingInfoReads_[index]->cancelled.store(true, std::memory_order_relaxed);
        }
        if (!compareShootingInfoPending_[index]) compareShootingInfoReads_[index].reset();
    }

    void CancelAllCompareShootingInfoReads() {
        for (std::size_t index = 0u; index < 4u; ++index) CancelCompareShootingInfoRead(index);
    }

    void StartCompareShootingInfoRead(std::size_t index) {
        if (index >= 4u) return;
        if (compareShootingInfoReads_[index] && !CompareShootingInfoSourceCurrent(index, *compareShootingInfoReads_[index])) {
            CancelCompareShootingInfoRead(index);
        }
        if (compareShootingInfoReads_[index] || !compareSession_.PaneIdentity()[index].valid) return;
        QueueShootingInfoWorker(compareShootingInfoReads_[index], compareShootingInfoPending_[index],
            compareSession_.PanePath()[index], compareSession_.PaneIdentity()[index], 0u,
            [this, index](const ShootingInfoRead& read) { return CompareShootingInfoSourceCurrent(index, read); });
    }

    void MaintainCompareShootingInfoReads() {
        for (std::size_t index = 0u; index < 4u; ++index) {
            if (!compareShootingInfoPending_[index]) continue;
            const auto read = compareShootingInfoReads_[index];
            if (!CompareShootingInfoSourceCurrent(index, *read)) read->cancelled.store(true, std::memory_order_relaxed);
            if (!read->finished.load(std::memory_order_acquire)) continue;
            compareShootingInfoPending_[index] = false;
            if (read->cancelled.load(std::memory_order_relaxed)) {
                compareShootingInfoReads_[index].reset();
                StartCompareShootingInfoRead(index);
            }
            const int pane = ComparePaneForRole(static_cast<CompareRole>(index));
            if (pane >= 0) InvalidateComparePane(pane);
        }
    }

    bool RawStatusReadCurrent(const ShootingInfoRead& read) const {
        return !shuttingDown_.load() && workspaceMode_==WorkspaceMode::Normal && !editWorkspaceRuntime_.Active() &&
            currentImage_ && (currentImage_->fromRawPreview || currentImage_->displayProxy || currentImage_->firstFrameOnly || currentImage_->progressiveDraft) &&
            read.loadGeneration==imageLoad_.CurrentGeneration() && SamePath(read.path,CurrentSourcePath()) &&
            SamePath(read.path,displayedSourceIdentityPath_) && SameFileIdentity(read.identity,displayedSourceIdentity_);
    }
    void StartRawStatusRead() {
        if (rawStatusRead_ || !displayedSourceIdentity_.valid || !currentImage_ || !IsRawExtension(CurrentSourcePath())) return;
        QueueShootingInfoWorker(rawStatusRead_,rawStatusReadPending_,displayedSourceIdentityPath_,displayedSourceIdentity_,
            imageLoad_.CurrentGeneration(),[this](const ShootingInfoRead& read){return RawStatusReadCurrent(read);});
    }
    void MaintainRawStatusRead() {
        if (!rawStatusRead_) return;
        const auto read=rawStatusRead_;
        if (!RawStatusReadCurrent(*read)) read->cancelled.store(true,std::memory_order_relaxed);
        if (rawStatusReadPending_ && !read->finished.load(std::memory_order_acquire)) return;
        if (rawStatusReadPending_) {
            rawStatusReadPending_=false;
            if (!read->cancelled.load(std::memory_order_relaxed)) InvalidateImageViewport();
        }
        if (read->cancelled.load(std::memory_order_relaxed)) { rawStatusRead_.reset(); StartRawStatusRead(); }
    }
    void MaintainShootingInfoRead() {
        MaintainCompareShootingInfoReads();
        if (!shootingInfoReadPending_) return;
        const auto read = shootingInfoRead_;
        if (!ShootingInfoSourceCurrent(*read)) read->cancelled.store(true, std::memory_order_relaxed);
        if (!read->finished.load(std::memory_order_acquire)) return;
        shootingInfoReadPending_ = false;
        if (read->cancelled.load(std::memory_order_relaxed)) {
            shootingInfoRead_.reset();
            StartShootingInfoRead();
        } else if (ControlledGuiValidationMode() && fasticc::VerboseDiagnosticsEnabled()) {
            fasticc::AppendDiagnosticLogVerbose(L"SHOOTING_INFO", L"path=" + read->path + L" text=" + read->text);
        }
        InvalidateCurrentImageInfoArea();
    }

    static bool HasRecordedShootingInfoText(std::wstring_view text) noexcept {
        return !text.empty() && text != L"此文件未记录拍摄参数" && text != L"无法读取拍摄参数";
    }

    std::wstring_view CurrentShootingInfoTextFromSlot(
        const std::shared_ptr<ShootingInfoRead>& slot,
        bool pending,
        bool current,
        bool allowPendingPlaceholder = false) const {
        if (!slot || !current || slot->cancelled.load(std::memory_order_relaxed)) return {};
        if (pending) {
            return allowPendingPlaceholder
                ? std::wstring_view(L"正在读取拍摄参数…")
                : std::wstring_view{};
        }
        return HasRecordedShootingInfoText(slot->text)
            ? std::wstring_view(slot->text) : std::wstring_view{};
    }

    std::wstring_view CurrentShootingInfoText() const {
        return CurrentShootingInfoTextFromSlot(shootingInfoRead_, shootingInfoReadPending_,
            shootingInfoRead_ && ShootingInfoSourceCurrent(*shootingInfoRead_),
            IsRawExtension(CurrentSourcePath()));
    }

    std::wstring_view CurrentCompareShootingInfoText(std::size_t index) const {
        if (index >= 4u) return {};
        return CurrentShootingInfoTextFromSlot(compareShootingInfoReads_[index], compareShootingInfoPending_[index],
            compareShootingInfoReads_[index] && CompareShootingInfoSourceCurrent(index, *compareShootingInfoReads_[index]),
            IsRawExtension(compareSession_.PanePath()[index]));
    }

    float ComparePaneInfoExpansionProgress(std::size_t index) const noexcept {
        if (index >= 4u) return 0.0f;
        const float target = compareInfoExpanded_[index] ? 1.0f : 0.0f;
        if (!settings_.uiAnimations || !compareInfoExpansionAnimating_[index] ||
            compareInfoExpansionStartedAt_[index] == 0u) return target;
        const float t = std::clamp(
            static_cast<float>(UiMotionNowMs() - compareInfoExpansionStartedAt_[index]) /
                static_cast<float>(kImageInfoExpansionDurationMs),
            0.0f, 1.0f);
        return compareInfoExpansionFrom_[index] +
            (target - compareInfoExpansionFrom_[index]) * EaseOutCubic(t);
    }

    int ComparePaneInfoContainsPoint(int x, int y) const {
        if (workspaceMode_ != WorkspaceMode::Compare || fileDetailsHidden_ || compareCurtainActive_ ||
            compareDifferencePreviewActive_ || colorSamplerActive_ || ocrBoxSelectionActive_ ||
            RunningImagePanelContainsPoint(x, y) || TemporaryGroupPanelContainsPoint(x, y) ||
            CompareCandidateStripContainsPoint(x, y) || ToolbarPanelContainsPoint(x, y)) return -1;
        const int pane = ComparePaneAtPoint(x, y);
        if (pane < 0 || ComparePaneShowsThumbnailBrowser(pane)) return -1;
        const std::size_t index = CompareStorageIndexForPane(pane);
        if (!compareSession_.PaneImage()[index]) return -1;
        const auto hit = [&](const D2D1_RECT_F& rect) {
            return rect.right > rect.left && rect.bottom > rect.top &&
                IsPointInsideRect(rect, static_cast<float>(x), static_cast<float>(y));
        };
        return (hit(compareInfoHitRects_[index]) || hit(compareFormatBadgeRects_[index])) ? pane : -1;
    }

    bool HandleComparePaneInfoClick(int x, int y) {
        if (HandleCompareFormatClick(x, y)) return true;
        const int pane = ComparePaneInfoContainsPoint(x, y);
        if (pane < 0) return false;
        const std::size_t index = CompareStorageIndexForPane(pane);
        compareSession_.SetActivePane(pane);
        const float current = ComparePaneInfoExpansionProgress(index);
        compareInfoExpanded_[index] = !compareInfoExpanded_[index];
        if (compareInfoExpandedPath_[index].empty()) {
            const auto& path = compareSession_.PanePath()[index];
            compareInfoExpandedPath_[index] = !path.empty() ? path : CompareSourceDisplayName(index);
        }
        compareInfoExpansionFrom_[index] = current;
        compareInfoExpansionStartedAt_[index] = settings_.uiAnimations ? UiMotionNowMs() : 0u;
        compareInfoExpansionAnimating_[index] = settings_.uiAnimations;
        if (compareInfoExpanded_[index]) StartCompareShootingInfoRead(index);
        else CancelCompareShootingInfoRead(index);
        RefreshUiFeedbackTicker();
        InvalidateComparePane(pane);
        return true;
    }

    std::wstring CurrentImageInfoExpansionKey() const {
        const std::wstring path = CurrentSourcePath();
        return path.empty() ? transientSourceDisplayName_ : path;
    }

    float CurrentImageInfoExpansionProgress() const noexcept {
        const float target = currentImageInfoExpanded_ ? 1.0f : 0.0f;
        if (!settings_.uiAnimations || !currentImageInfoExpansionAnimating_ ||
            currentImageInfoExpansionStartedAt_ == 0u) return target;
        const float t = std::clamp(
            static_cast<float>(UiMotionNowMs() - currentImageInfoExpansionStartedAt_) /
                static_cast<float>(kImageInfoExpansionDurationMs),
            0.0f, 1.0f);
        return currentImageInfoExpansionFrom_ +
            (target - currentImageInfoExpansionFrom_) * EaseOutCubic(t);
    }

    bool CurrentImageInfoContainsPoint(int x, int y) const {
        if (CurrentFileDetailsHidden() || workspaceMode_ != WorkspaceMode::Normal || IsCompareVisualMode() ||
            SequenceActive() || IsChromaMode() ||
            (pdfRuntime_.DocumentActive() && pdfRuntime_.PageSelectionActive()) ||
            colorSamplerActive_ || ocrBoxSelectionActive_ ||
            normalThumbnailBrowserState_.visible || RunningImagePanelContainsPoint(x, y) ||
            TemporaryGroupPanelContainsPoint(x, y) ||
            (editWorkspaceRuntime_.Active() ? EditorChromeContainsPoint(x, y) : ToolbarPanelContainsPoint(x, y))) {
            return false;
        }
        const auto hit = [&](const D2D1_RECT_F& rect) {
            return rect.right > rect.left && rect.bottom > rect.top &&
                IsPointInsideRect(rect, static_cast<float>(x), static_cast<float>(y));
        };
        if (pdfRuntime_.DocumentActive()) {
            return hit(currentImageFormatBadgeRect_);
        }
        return hit(currentImageInfoHitRect_) || hit(currentImageFormatBadgeRect_);
    }

    bool HandleCurrentImageInfoClick(int x, int y) {
        if (!CurrentImageInfoContainsPoint(x, y)) return false;
        if (pdfRuntime_.DocumentActive()) {
            if (IsPointInsideRect(currentImageFormatBadgeRect_, static_cast<float>(x), static_cast<float>(y)) &&
                CanConvertPdfImageColorFromBadge()) {
                TogglePdfImageColorMode();
            }
            return true;
        }
        if (IsPointInsideRect(currentImageFormatBadgeRect_, static_cast<float>(x), static_cast<float>(y))) {
            if (fasticc::VerboseDiagnosticsEnabled()) {
                fasticc::AppendDiagnosticLogVerbose(L"RAW_PAIR_BUTTON",
                    L"hit=1 enabled=" + std::to_wstring(CanSwitchRawJpegGroupMember() ? 1 : 0) +
                    L" path=" + CurrentSourcePath());
            }
            if (CanSwitchRawJpegGroupMember()) {
                SwitchRawJpegGroupMember();
                return true;
            }
            if (CanSwitchCmykProof()) {
                SwitchCmykProof();
                return true;
            }
            if (CanToggleImageColorModeFromBadge()) {
                ToggleCurrentImageColorMode();
                return true;
            }
            return true;
        }
        if (CurrentBrowseContentIsModel() || !currentImage_) return true;
        const float current = CurrentImageInfoExpansionProgress();
        currentImageInfoExpanded_ = !currentImageInfoExpanded_;
        currentImageInfoExpandedPath_ = CurrentImageInfoExpansionKey();
        currentImageInfoExpansionFrom_ = current;
        currentImageInfoExpansionStartedAt_ = settings_.uiAnimations ? UiMotionNowMs() : 0u;
        currentImageInfoExpansionAnimating_ = settings_.uiAnimations;
        if (currentImageInfoExpanded_) StartShootingInfoRead();
        else CancelShootingInfoRead();
        RefreshUiFeedbackTicker();
        InvalidateCurrentImageInfoArea();
        return true;
    }

    bool NormalViewLockPillContainsPoint(int x, int y) const {
        if (!normalViewLockActive_ || workspaceMode_ != WorkspaceMode::Normal || IsCompareVisualMode() ||
            SequenceActive() || IsChromaMode() || pdfRuntime_.DocumentActive() ||
            editWorkspaceRuntime_.Active() || IsCropMode() || CurrentBrowseContentIsModel() ||
            colorSamplerActive_ || ocrBoxSelectionActive_ ||
            normalThumbnailBrowserState_.visible || RunningImagePanelContainsPoint(x, y) ||
            TemporaryGroupPanelContainsPoint(x, y) || ToolbarPanelContainsPoint(x, y)) {
            return false;
        }
        return normalViewLockPillRect_.right > normalViewLockPillRect_.left &&
            normalViewLockPillRect_.bottom > normalViewLockPillRect_.top &&
            IsPointInsideRect(normalViewLockPillRect_, static_cast<float>(x), static_cast<float>(y));
    }

    bool HandleNormalViewLockPillClick(int x, int y) {
        if (!NormalViewLockPillContainsPoint(x, y)) return false;
        ToggleNormalViewLock();
        return true;
    }

    void DrawD2dLucideIcon(
        const D2D1_RECT_F& rect,
        qiewer::lucide::Icon icon,
        ID2D1Brush* brush,
        float strokeWidth = qiewer::lucide::kDefaultStrokeWidth) {
        if (!renderTarget_ || !d2dFactory_ || !brush) return;
        const qiewer::lucide::Path path = qiewer::lucide::GetPath(icon);
        const float size = std::min(rect.right - rect.left, rect.bottom - rect.top);
        if (size <= 0.0f || !path.commands) return;
        const float scale = size / 24.0f;
        const float left = (rect.left + rect.right - size) * 0.5f;
        const float top = (rect.top + rect.bottom - size) * 0.5f;
        const auto pt = [&](float x, float y) {
            return D2D1::Point2F(left + x * scale, top + y * scale);
        };
        ID2D1PathGeometry* geometry = nullptr;
        ID2D1GeometrySink* sink = nullptr;
        ID2D1StrokeStyle* strokeStyle = nullptr;
        if (FAILED(d2dFactory_->CreatePathGeometry(&geometry)) || !geometry) {
            SafeRelease(geometry);
            return;
        }
        if (SUCCEEDED(geometry->Open(&sink)) && sink) {
            bool figureOpen = false;
            for (unsigned i = 0u; i < path.count; ++i) {
                const qiewer::lucide::Command& c = path.commands[i];
                switch (c.op) {
                    case qiewer::lucide::Op::Move:
                        if (figureOpen) sink->EndFigure(D2D1_FIGURE_END_OPEN);
                        sink->BeginFigure(pt(c.p[0], c.p[1]), D2D1_FIGURE_BEGIN_HOLLOW);
                        figureOpen = true;
                        break;
                    case qiewer::lucide::Op::Line:
                        if (figureOpen) sink->AddLine(pt(c.p[0], c.p[1]));
                        break;
                    case qiewer::lucide::Op::Cubic:
                        if (figureOpen) {
                            sink->AddBezier(D2D1::BezierSegment(
                                pt(c.p[0], c.p[1]), pt(c.p[2], c.p[3]), pt(c.p[4], c.p[5])));
                        }
                        break;
                    case qiewer::lucide::Op::Close:
                        if (figureOpen) {
                            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                            figureOpen = false;
                        }
                        break;
                }
            }
            if (figureOpen) sink->EndFigure(D2D1_FIGURE_END_OPEN);
            if (SUCCEEDED(sink->Close())) {
                d2dFactory_->CreateStrokeStyle(
                    D2D1::StrokeStyleProperties(
                        D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                        D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND),
                    nullptr, 0u, &strokeStyle);
                renderTarget_->DrawGeometry(
                    geometry, brush, std::max(1.0f, strokeWidth * scale), strokeStyle);
            }
        }
        SafeRelease(strokeStyle);
        SafeRelease(sink);
        SafeRelease(geometry);
    }

    void DrawZoomScalePill(
        const D2D1_RECT_F& pillRect,
        IDWriteTextLayout* textLayout,
        float measuredTextWidth,
        float measuredTextHeight,
        bool locked,
        bool hovered,
        float opacity) {
        if (!renderTarget_ || !textLayout || opacity <= 0.001f ||
            pillRect.right <= pillRect.left || pillRect.bottom <= pillRect.top) return;
        const auto backgroundColor = hovered
            ? fasticc::UiPalette::kBrandHoverFill : fasticc::UiPalette::kSurfaceCard;
        const auto borderColor = hovered
            ? fasticc::UiPalette::kBrandLightBorder : fasticc::UiPalette::kControlBorder;
        const auto textColor = hovered
            ? fasticc::UiPalette::kBrandLightText : fasticc::UiPalette::kTextPrimary;
        auto* background = GetCachedSolidColorBrush(PaletteColor(backgroundColor, 0.96f * opacity));
        auto* border = GetCachedSolidColorBrush(PaletteColor(borderColor, 0.88f * opacity));
        auto* foreground = GetCachedSolidColorBrush(PaletteColor(textColor, opacity));
        const auto rounded = D2D1::RoundedRect(pillRect, UiF(6.0f), UiF(6.0f));
        if (background) renderTarget_->FillRoundedRectangle(rounded, background);
        if (border) renderTarget_->DrawRoundedRectangle(rounded, border, UiF(1.0f));
        if (foreground) {
            const float horizontalPadding = UiF(7.0f);
            const float iconSize = UiF(11.5f);
            const float iconGap = UiF(4.5f);
            const float textX = pillRect.left + horizontalPadding;
            const float textY = pillRect.top + std::max(0.0f,
                (pillRect.bottom - pillRect.top - measuredTextHeight) * 0.5f);
            renderTarget_->DrawTextLayout(D2D1::Point2F(textX, textY), textLayout,
                foreground, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            const float iconLeft = textX + measuredTextWidth + iconGap;
            const float iconTop = pillRect.top + (pillRect.bottom - pillRect.top - iconSize) * 0.5f;
            const D2D1_RECT_F iconRect = D2D1::RectF(
                iconLeft, iconTop, iconLeft + iconSize, iconTop + iconSize);
            DrawD2dLucideIcon(iconRect, locked ? qiewer::lucide::Icon::LockKeyhole
                : qiewer::lucide::Icon::LockKeyholeOpen, foreground, qiewer::lucide::kToolbarStrokeWidth);
        }
        SafeRelease(foreground);
        SafeRelease(border);
        SafeRelease(background);
    }

    void DrawCompareZoomScalePill(int pane, const D2D1_RECT_F& side, const D2D1_RECT_F& roleBox) {
        if (pane < 0 || pane >= ComparePaneCount() || !renderTarget_ ||
            !imageInfoTextFormat_ || !dwriteFactory_) return;
        const std::size_t index = CompareStorageIndexForPane(pane);
        const auto& image = compareSession_.PaneImage()[index];
        if (!image || image->width == 0u || image->height == 0u) return;
        const float fitScale = ComparePaneFitScale(pane);
        const float proxyScale = ComparePaneActualProxyScale(pane);
        const float displayScale = std::clamp(
            fitScale * compareSession_.ZoomFactor()[index] / std::max(0.0001f, proxyScale), 0.01f, 64.0f);
        const int percent = std::max(1, static_cast<int>(std::lround(displayScale * 100.0f)));
        const std::wstring label = std::to_wstring(percent) + L"%";
        IDWriteTextLayout* textLayout = nullptr;
        float measuredTextWidth = 0.0f;
        float measuredTextHeight = 0.0f;
        if (FAILED(dwriteFactory_->CreateTextLayout(label.c_str(), static_cast<UINT32>(label.size()),
                imageInfoTextFormat_, UiF(120.0f), UiF(30.0f), &textLayout)) || !textLayout) return;
        textLayout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        textLayout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        textLayout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        DWRITE_TEXT_METRICS metrics{};
        if (SUCCEEDED(textLayout->GetMetrics(&metrics))) {
            measuredTextWidth = std::max(metrics.width, metrics.widthIncludingTrailingWhitespace);
            measuredTextHeight = metrics.height;
        }
        const float horizontalPadding = UiF(7.0f);
        const float verticalPadding = UiF(3.0f);
        const float iconSize = UiF(11.5f);
        const float iconGap = UiF(4.5f);
        const float height = std::max(UiF(21.0f), measuredTextHeight + verticalPadding * 2.0f);
        const float width = horizontalPadding * 2.0f + measuredTextWidth + iconGap + iconSize;
        const float margin = UiF(10.0f);
        if (side.right - side.left < width + margin * 2.0f ||
            side.bottom - side.top < height + margin * 2.0f) {
            SafeRelease(textLayout);
            return;
        }
        const D2D1_RECT_F desired = D2D1::RectF(
            side.left + margin, side.bottom - height - margin,
            side.left + margin + width, side.bottom - margin);
        D2D1_RECT_F candidateStrip{};
        if (workspaceMode_ == WorkspaceMode::Compare && CompareCandidateStripVisible()) {
            const auto strip = BuildCompareCandidateStripLayout();
            candidateStrip = strip.collapsed ? strip.expandPill : strip.panel;
        }
        const std::array<D2D1_RECT_F, 8> obstacles{{
            ToolbarPanelBaseRect(), candidateStrip, TemporaryGroupVisualArea(),
            BuildRunningImagePanelLayout().panel, compareInfoHitRects_[index],
            compareFormatBadgeRects_[index], roleBox, compareHudFilenameRects_[index]}};
        const D2D1_RECT_F placed = fasticc::PlaceOverlay(desired, side, obstacles, UiF(7.0f));
        DrawZoomScalePill(placed, textLayout, measuredTextWidth, measuredTextHeight,
            compareSession_.SyncOperations(), false, 0.98f);
        SafeRelease(textLayout);
    }

    void DrawImageFormatBadge(const D2D1_RECT_F& rect, IDWriteTextLayout* layout,
                              bool switchable, bool hovered, float opacity) {
        hovered = switchable && hovered;
        auto* background = GetCachedSolidColorBrushWithOpacity(
            hovered ? D2D1::ColorF(0.81f, 0.87f, 0.92f) : D2D1::ColorF(0.91f, 0.92f, 0.93f), opacity);
        const auto rounded = D2D1::RoundedRect(rect, UiF(5.0f), UiF(5.0f));
        if (background) renderTarget_->FillRoundedRectangle(rounded, background);
        SafeRelease(background);
        if (switchable) {
            auto* outline = GetCachedSolidColorBrushWithOpacity(
                D2D1::ColorF(0.15f, 0.24f, 0.34f), opacity * (hovered ? 1.0f : 0.72f));
            if (outline) renderTarget_->DrawRoundedRectangle(rounded, outline, UiF(1.0f));
            SafeRelease(outline);
        }
        if (layout) {
            auto* text = GetCachedSolidColorBrushWithOpacity(D2D1::ColorF(0.15f, 0.20f, 0.25f), opacity);
            layout->SetMaxWidth(rect.right - rect.left);
            layout->SetMaxHeight(rect.bottom - rect.top);
            layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            if (text) renderTarget_->DrawTextLayout(D2D1::Point2F(rect.left, rect.top),
                layout, text, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            SafeRelease(text);
        }
    }

    void DrawNavigationMetadataBand(const D2D1_RECT_F& backgroundRect) {
        if (!renderTarget_ || !navigationProcessFeedbackActive_ ||
            backgroundRect.right <= backgroundRect.left || backgroundRect.bottom <= backgroundRect.top) return;
        const float lifetimeOpacity = NavigationMetadataBandOpacity();
        if (lifetimeOpacity <= 0.001f) return;

        const float expansion = NavigationMetadataBandExpansion();
        const float boxWidth = std::max(1.0f, backgroundRect.right - backgroundRect.left);
        const float boxHeight = std::max(1.0f, backgroundRect.bottom - backgroundRect.top);
        const float widthRatio = 0.26f + 0.30f * expansion;
        const float bandWidth = std::max(UiF(24.0f), boxWidth * widthRatio);
        const ULONGLONG now = UiMotionNowMs();
        const ULONGLONG motionElapsed = now >= navigationProcessFeedbackStartedAt_
            ? now - navigationProcessFeedbackStartedAt_ : 0u;
        const float travelMs = NavigationMetadataBandTravelMs(navigationProcessPersistentRibbon_);
        float phase = 0.0f;
        if (navigationProcessPersistentRibbon_) {
            if (navigationProcessPersistentReleasedAt_ == 0u) {
                navigationRibbonPhase_ = fasticc::AdvanceNavigationRibbonPhase(
                    navigationRibbonPhase_, now, travelMs);
            }
            phase = static_cast<float>(navigationRibbonPhase_.phase);
        } else {
            phase = fasticc::CalculateNavigationRibbonOneShotPhase(motionElapsed, travelMs);
        }
        const float directionalPhase = fasticc::ApplyNavigationRibbonDirection(
            phase, navigationProcessDirection_);

        const float startCenter = backgroundRect.left - bandWidth * 0.50f;
        const float endCenter = backgroundRect.right + bandWidth * 0.50f;
        const float center = startCenter + (endCenter - startCenter) * directionalPhase;

        ID2D1SolidColorBrush* orange = GetCachedSolidColorBrush(
            D2D1::ColorF(1.0f, 0.36f, 0.0f, 1.0f));
        if (!orange) return;

        ID2D1RoundedRectangleGeometry* maskGeometry = nullptr;
        const float pillRadius = std::min(UiF(5.0f), boxHeight * 0.46f);
        if (d2dFactory_) {
            d2dFactory_->CreateRoundedRectangleGeometry(
                D2D1::RoundedRect(backgroundRect, pillRadius, pillRadius), &maskGeometry);
        }
        if (maskGeometry) {
            if (!metadataHudLayer_) renderTarget_->CreateLayer(nullptr, &metadataHudLayer_);
            if (metadataHudLayer_) renderTarget_->PushLayer(
                D2D1::LayerParameters(backgroundRect, maskGeometry, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE),
                metadataHudLayer_);
            else renderTarget_->PushAxisAlignedClip(backgroundRect, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        } else {
            renderTarget_->PushAxisAlignedClip(backgroundRect, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        }

        // Soft horizontal shoulders, saturated opaque centre. The colour fills the
        // pill height, so the old 1px pale rim no longer reads as a white outline.
        constexpr int kFeatherLayers = 8;
        for (int layer = 0; layer < kFeatherLayers; ++layer) {
            const float u = static_cast<float>(layer) / static_cast<float>(kFeatherLayers - 1);
            const float scale = 1.0f - u * 0.38f;
            const float halfWidth = bandWidth * scale * 0.5f;
            const D2D1_RECT_F r = D2D1::RectF(
                center - halfWidth, backgroundRect.top,
                center + halfWidth, backgroundRect.bottom);
            if (r.right <= backgroundRect.left || r.left >= backgroundRect.right) continue;
            // Only the feather shoulders are translucent. The actual coloured
            // centre below is fully opaque, matching the saturated orange sample.
            const float alpha = lifetimeOpacity * (0.06f + 0.36f * u * u);
            orange->SetOpacity(std::clamp(alpha, 0.0f, 1.0f));
            renderTarget_->FillRectangle(r, orange);
        }
        // During the final release fade keep the coloured pixels fully opaque;
        // shrink the opaque core instead of lowering its alpha.
        const float coreHalf = bandWidth * 0.32f * std::clamp(lifetimeOpacity, 0.0f, 1.0f);
        const D2D1_RECT_F core = D2D1::RectF(
            center - coreHalf, backgroundRect.top,
            center + coreHalf, backgroundRect.bottom);
        if (core.right > backgroundRect.left && core.left < backgroundRect.right) {
            orange->SetOpacity(1.0f);
            renderTarget_->FillRectangle(core, orange);
        }
        orange->SetOpacity(1.0f);

        if (maskGeometry && metadataHudLayer_) renderTarget_->PopLayer();
        else renderTarget_->PopAxisAlignedClip();
        SafeRelease(maskGeometry);
        SafeRelease(orange);
    }

    struct FileInfoCardSpec {
        D2D1_RECT_F bounds{};
        std::wstring summaryText;
        std::wstring detailText;
        std::array<DWRITE_TEXT_RANGE, 5> detailLabelRanges{};
        std::size_t detailLabelCount = 0u;
        std::wstring formatLabel;
        bool cmykProofVisible = false;
        bool formatButtonEnabled = false;
        bool formatHovered = false;
        float opacity = 1.0f;
        float expansionProgress = 0.0f;
        bool shootingSection = false;
        std::wstring_view shootingText;
        bool modelActive = false;
        bool navigationHudActive = false;
        bool clearPersistentOverlays = true;
        bool anchorTopRight = false;
    };

    static void AppendFileInfoDetailRow(
        FileInfoCardSpec& spec,
        std::wstring_view label,
        const std::wstring& value) {
        if (spec.detailLabelCount >= spec.detailLabelRanges.size()) return;
        if (!spec.detailText.empty()) spec.detailText += L'\n';
        spec.detailLabelRanges[spec.detailLabelCount++] = {
            static_cast<UINT32>(spec.detailText.size()),
            static_cast<UINT32>(label.size())};
        spec.detailText += label;
        spec.detailText += L'\t';
        spec.detailText += value;
    }

    void DrawFileInfoCard(
        const FileInfoCardSpec& spec,
        D2D1_RECT_F* outInfoHitRect,
        D2D1_RECT_F* outFormatBadgeRect) {
        if (outInfoHitRect) *outInfoHitRect = D2D1::RectF();
        if (outFormatBadgeRect) *outFormatBadgeRect = D2D1::RectF();
        if (!renderTarget_ || !imageInfoTextFormat_ || spec.opacity <= 0.001f) return;

        const bool showShootingSection = spec.shootingSection && !spec.shootingText.empty();
        const float margin = UiF(10.0f);
        const float horizontalPadding = UiF((showShootingSection && spec.expansionProgress > 0.001f) ? 10.0f : 6.0f);
        const float verticalPadding = UiF(3.0f);
        const float formatGap = UiF(4.0f);
        const float formatHorizontalPadding = UiF(8.0f);
        const float availableWidth = (spec.bounds.right - spec.bounds.left) - margin * 2.0f;
        if (availableWidth < UiF(32.0f) || spec.bounds.bottom - spec.bounds.top < margin * 2.0f + UiF(21.0f)) return;

        const bool hasFormatLabel = !spec.formatLabel.empty();
        const bool badgeOnly = hasFormatLabel && spec.summaryText.empty() &&
            spec.detailText.empty() && !showShootingSection;
        const std::wstring badgeText = (spec.cmykProofVisible && spec.formatLabel.find(L"CMYK") == std::wstring::npos
            ? std::wstring(L"CMYK")
            : spec.formatLabel) +
            (spec.formatButtonEnabled ? L"  ⇄" : L"");
        float measuredFormatWidth = 0.0f;
        float measuredFormatHeight = 0.0f;
        IDWriteTextLayout* badgeLayout = nullptr;
        if (dwriteFactory_ && hasFormatLabel && SUCCEEDED(dwriteFactory_->CreateTextLayout(
                badgeText.c_str(), static_cast<UINT32>(badgeText.size()), imageInfoTextFormat_,
                UiF(170.0f), UiF(30.0f),
                &badgeLayout)) && badgeLayout) {
            badgeLayout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            DWRITE_TEXT_METRICS formatMetrics{};
            if (SUCCEEDED(badgeLayout->GetMetrics(&formatMetrics))) {
                measuredFormatWidth = std::max(formatMetrics.width, formatMetrics.widthIncludingTrailingWhitespace);
                measuredFormatHeight = formatMetrics.height;
            }
        }
        const float activeFormatGap = (hasFormatLabel && !badgeOnly) ? formatGap : 0.0f;
        // Keep both hit targets within their own pane, even when it is narrow.
        const float badgeBudget = badgeOnly ? availableWidth : std::max(UiF(1.0f),
            availableWidth - activeFormatGap - std::min(UiF(72.0f), availableWidth * 0.5f));
        const float formatBadgeWidth = hasFormatLabel ? std::min(badgeBudget, std::clamp(
            measuredFormatWidth + formatHorizontalPadding * 2.0f, UiF(38.0f),
            spec.formatButtonEnabled ? UiF(156.0f) : UiF(132.0f))) : 0.0f;
        const float maximumTextWidth = std::min(UiF(spec.modelActive ? 460.0f : 360.0f), std::max(UiF(1.0f),
            availableWidth - formatBadgeWidth - activeFormatGap - horizontalPadding * 2.0f));
        const DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0u, 0u};
        if (badgeLayout && imageInfoEllipsisSign_) badgeLayout->SetTrimming(&trimming, imageInfoEllipsisSign_);

        IDWriteTextLayout* layout = nullptr;
        DWRITE_TEXT_METRICS metrics{};
        if (!badgeOnly && dwriteFactory_ && !spec.summaryText.empty() && SUCCEEDED(dwriteFactory_->CreateTextLayout(
                spec.summaryText.c_str(), static_cast<UINT32>(spec.summaryText.size()), imageInfoTextFormat_,
                maximumTextWidth, UiF(42.0f), &layout)) && layout) {
            layout->SetTextAlignment((showShootingSection && spec.expansionProgress > 0.001f)
                ? DWRITE_TEXT_ALIGNMENT_LEADING
                : spec.modelActive ? DWRITE_TEXT_ALIGNMENT_LEADING
                : hasFormatLabel ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_CENTER);
            layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            if (imageInfoEllipsisSign_) layout->SetTrimming(&trimming, imageInfoEllipsisSign_);
            layout->GetMetrics(&metrics);
        }
        const float layoutMeasuredWidth = layout
            ? std::min(maximumTextWidth, std::max(metrics.width, metrics.widthIncludingTrailingWhitespace))
            : 0.0f;
        const float measuredHeight = layout ? metrics.height : UiF(15.0f);
        const float baseMinBoxWidth = hasFormatLabel ? UiF(spec.modelActive ? 108.0f : 166.0f) : UiF(60.0f);
        const float maximumBoxWidth = std::min(UiF(spec.modelActive ? 474.0f : 374.0f),
            std::max(0.0f, availableWidth - formatBadgeWidth - activeFormatGap));
        const float minBoxWidth = std::min(baseMinBoxWidth, maximumBoxWidth);
        const float collapsedBoxWidth = badgeOnly ? 0.0f : std::clamp(
            layoutMeasuredWidth + horizontalPadding * 2.0f,
            minBoxWidth, maximumBoxWidth);
        const float expandedBoxWidth = showShootingSection
            ? std::clamp(UiF(322.0f), collapsedBoxWidth, maximumBoxWidth)
            : collapsedBoxWidth;
        const float widthProgress = showShootingSection
            ? std::min(1.0f, spec.expansionProgress * 1.35f)
            : spec.expansionProgress;
        const float boxWidth = badgeOnly ? 0.0f
            : (collapsedBoxWidth + (expandedBoxWidth - collapsedBoxWidth) * widthProgress);
        if (layout) {
            layout->SetMaxWidth(std::max(UiF(1.0f), boxWidth - horizontalPadding * 2.0f));
            layout->SetMaxHeight(std::max(UiF(1.0f), measuredHeight));
        }
        const float footerHeight = std::min(spec.bounds.bottom - spec.bounds.top - margin * 2.0f,
            std::max(std::max(UiF(21.0f), measuredHeight + verticalPadding * 2.0f),
                measuredFormatHeight + verticalPadding * 2.0f));
        const float shootingExpansion = showShootingSection ? spec.expansionProgress : 0.0f;
        const float sectionGap = UiF(7.0f);
        const float shootingContentHeight = UiF(48.0f);
        const float shootingHeight = (shootingContentHeight + sectionGap * 2.0f) * shootingExpansion;

        const float totalWidth = boxWidth + activeFormatGap + formatBadgeWidth;
        D2D1_RECT_F combinedRect{};
        if (spec.anchorTopRight) {
            combinedRect = D2D1::RectF(
                std::max(spec.bounds.left + margin, spec.bounds.right - totalWidth - margin),
                spec.bounds.top + margin,
                spec.bounds.right - margin,
                std::min(spec.bounds.bottom - margin, spec.bounds.top + margin + footerHeight));
        } else {
            combinedRect = D2D1::RectF(
                std::max(spec.bounds.left + margin, spec.bounds.right - totalWidth - margin),
                std::max(spec.bounds.top + margin, spec.bounds.bottom - footerHeight - margin),
                spec.bounds.right - margin,
                spec.bounds.bottom - margin);
            combinedRect.left = std::max(spec.bounds.left + margin, combinedRect.right - totalWidth);
        }
        D2D1_RECT_F formatBadgeRect = spec.anchorTopRight
            ? D2D1::RectF(
                combinedRect.right - formatBadgeWidth, combinedRect.top,
                combinedRect.right, combinedRect.top + footerHeight)
            : D2D1::RectF(
                combinedRect.right - formatBadgeWidth, combinedRect.bottom - footerHeight,
                combinedRect.right, combinedRect.bottom);
        D2D1_RECT_F summaryRect = hasFormatLabel ? D2D1::RectF(
            combinedRect.left, combinedRect.top,
            formatBadgeRect.left - activeFormatGap, combinedRect.bottom) : combinedRect;
        D2D1_RECT_F backgroundRect = summaryRect;
        IDWriteTextLayout* detailLayout = nullptr;
        const float detailInsetX = UiF(9.0f);
        const float detailInsetY = UiF(6.0f);
        if (dwriteFactory_ && !spec.detailText.empty() && SUCCEEDED(dwriteFactory_->CreateTextLayout(
                spec.detailText.c_str(), static_cast<UINT32>(spec.detailText.size()), imageInfoTextFormat_,
                std::max(UiF(1.0f), boxWidth - detailInsetX * 2.0f),
                UiF(110.0f), &detailLayout)) && detailLayout) {
            detailLayout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            detailLayout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            detailLayout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            if (imageInfoEllipsisSign_) detailLayout->SetTrimming(&trimming, imageInfoEllipsisSign_);
            detailLayout->SetFontSize(UiF(fasticc::UiTypography::auxiliary), {0u, static_cast<UINT32>(spec.detailText.size())});
            detailLayout->SetIncrementalTabStop(UiF(53.0f));
            detailLayout->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, UiF(18.0f), UiF(13.0f));
            DWRITE_TEXT_METRICS detailMetrics{};
            if (SUCCEEDED(detailLayout->GetMetrics(&detailMetrics))) {
                detailLayout->SetMaxHeight(detailMetrics.height);
                const float extraHeight = std::max(0.0f, detailMetrics.height + detailInsetY * 2.0f - footerHeight);
                if (spec.anchorTopRight) {
                    backgroundRect.bottom = std::min(spec.bounds.bottom - margin,
                        summaryRect.bottom + extraHeight * spec.expansionProgress);
                } else {
                    backgroundRect.top = std::max(spec.bounds.top + margin,
                        summaryRect.top - extraHeight * spec.expansionProgress);
                }
            } else {
                SafeRelease(detailLayout);
            }
        }
        float detailAnchorEdge = spec.anchorTopRight ? backgroundRect.bottom : backgroundRect.top;
        if (spec.anchorTopRight) {
            backgroundRect.bottom = std::min(spec.bounds.bottom - margin, detailAnchorEdge + shootingHeight);
        } else {
            backgroundRect.top = std::max(spec.bounds.top + margin, detailAnchorEdge - shootingHeight);
        }
        // Relocate the final expanded geometry as one unit so paint and hit
        // rectangles keep the same anchor relative to each other.
        if (spec.clearPersistentOverlays) {
            D2D1_RECT_F occupied = badgeOnly ? formatBadgeRect : backgroundRect;
            if (hasFormatLabel && !badgeOnly) {
                occupied.left = std::min(occupied.left, formatBadgeRect.left);
                occupied.top = std::min(occupied.top, formatBadgeRect.top);
                occupied.right = std::max(occupied.right, formatBadgeRect.right);
                occupied.bottom = std::max(occupied.bottom, formatBadgeRect.bottom);
            }
            // The lock pill is painted immediately before this card. Include the
            // already-published metadata/lock rectangles so narrow windows move
            // the complete HUD as one unit instead of letting the two overlays
            // overlap while each remains individually in bounds.
            const auto relocated = KeepMetadataHudClearOfPersistentOverlays(occupied, spec.bounds, true);
            if (!fasticc::SameOverlayExtent(occupied, relocated)) {
                // The HUD consists of several independently hit-tested rectangles.
                // Suppress optional metadata in a too-small pane rather than
                // painting/clicking stale rectangles outside its safe bounds.
                SafeRelease(detailLayout);
                SafeRelease(layout);
                SafeRelease(badgeLayout);
                return;
            }
            const float dx = relocated.left - occupied.left;
            const float dy = relocated.top - occupied.top;
            auto shift = [dx, dy](D2D1_RECT_F& r) {
                r.left += dx; r.right += dx; r.top += dy; r.bottom += dy;
            };
            shift(backgroundRect);
            shift(summaryRect);
            shift(formatBadgeRect);
            detailAnchorEdge += dy;
        }
        if (outInfoHitRect) *outInfoHitRect = badgeOnly ? D2D1::RectF() : backgroundRect;
        if (outFormatBadgeRect) *outFormatBadgeRect = hasFormatLabel ? formatBadgeRect : D2D1::RectF();

        ID2D1SolidColorBrush* background = badgeOnly ? nullptr : GetCachedSolidColorBrush(
            PaletteColor(fasticc::UiPalette::kSurfaceCard, 0.97f * spec.opacity));
        ID2D1SolidColorBrush* border = badgeOnly ? nullptr : GetCachedSolidColorBrush(
            PaletteColor(fasticc::UiPalette::kControlBorder, 0.82f * spec.opacity));
        ID2D1SolidColorBrush* textBrush = badgeOnly ? nullptr : GetCachedSolidColorBrush(
            PaletteColor(fasticc::UiPalette::kTextPrimary, spec.opacity));
        const auto cardRounded = D2D1::RoundedRect(backgroundRect, UiF(6.0f), UiF(6.0f));
        if (!badgeOnly && background) renderTarget_->FillRoundedRectangle(cardRounded, background);
        if (!badgeOnly && border) renderTarget_->DrawRoundedRectangle(cardRounded, border, UiF(1.0f));
        if (!badgeOnly && spec.navigationHudActive) DrawNavigationMetadataBand(backgroundRect);
        const float contentLeft = backgroundRect.left + horizontalPadding;
        const float shootingSpan = spec.anchorTopRight
            ? (backgroundRect.bottom - detailAnchorEdge)
            : (detailAnchorEdge - backgroundRect.top);
        if (shootingSpan > sectionGap * 2.0f && textBrush && dwriteFactory_) {
            Microsoft::WRL::ComPtr<IDWriteTextLayout> shootingLayout;
            if (!spec.shootingText.empty() && SUCCEEDED(dwriteFactory_->CreateTextLayout(spec.shootingText.data(),
                    static_cast<UINT32>(spec.shootingText.size()), imageInfoTextFormat_,
                    std::max(UiF(1.0f), boxWidth - horizontalPadding * 2.0f), shootingContentHeight, &shootingLayout))) {
                shootingLayout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                shootingLayout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
                shootingLayout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                DWRITE_TRIMMING shootingTrimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0u, 0u};
                if (imageInfoEllipsisSign_)
                    shootingLayout->SetTrimming(&shootingTrimming, imageInfoEllipsisSign_);
                const auto cameraLineEnd = spec.shootingText.find(L'\n');
                if (cameraLineEnd != std::wstring_view::npos) {
                    shootingLayout->SetFontWeight(DWRITE_FONT_WEIGHT_NORMAL,
                        DWRITE_TEXT_RANGE{0u, static_cast<UINT32>(cameraLineEnd)});
                }
                const float textTop = spec.anchorTopRight
                    ? (detailAnchorEdge + sectionGap)
                    : (backgroundRect.top + sectionGap);
                const float textBottom = spec.anchorTopRight
                    ? (backgroundRect.bottom - sectionGap)
                    : (detailAnchorEdge - sectionGap);
                renderTarget_->PushAxisAlignedClip(D2D1::RectF(contentLeft, textTop,
                    backgroundRect.right - horizontalPadding, textBottom), D2D1_ANTIALIAS_MODE_ALIASED);
                renderTarget_->DrawTextLayout(D2D1::Point2F(contentLeft, textTop),
                    shootingLayout.Get(), textBrush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                renderTarget_->PopAxisAlignedClip();
            }
            auto* divider = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kDivider, 0.82f * spec.opacity));
            if (divider) renderTarget_->DrawLine(D2D1::Point2F(contentLeft, detailAnchorEdge),
                D2D1::Point2F(backgroundRect.right - horizontalPadding, detailAnchorEdge), divider, UiF(1.0f));
            SafeRelease(divider);
        }
        if (textBrush && detailLayout) {
            ID2D1SolidColorBrush* detailLabelBrush = GetCachedSolidColorBrush(
                PaletteColor(fasticc::UiPalette::kTextSecondary, spec.opacity));
            if (detailLabelBrush) {
                for (std::size_t i = 0; i < spec.detailLabelCount; ++i) {
                    detailLayout->SetDrawingEffect(detailLabelBrush, spec.detailLabelRanges[i]);
                }
            }
            const D2D1_RECT_F detailClip = spec.anchorTopRight
                ? D2D1::RectF(backgroundRect.left, backgroundRect.top,
                    backgroundRect.right, std::min(backgroundRect.bottom, detailAnchorEdge))
                : backgroundRect;
            const float detailDrawY = spec.anchorTopRight
                ? (backgroundRect.top + detailInsetY)
                : (backgroundRect.bottom - detailInsetY - detailLayout->GetMaxHeight());
            renderTarget_->PushAxisAlignedClip(detailClip, D2D1_ANTIALIAS_MODE_ALIASED);
            renderTarget_->DrawTextLayout(D2D1::Point2F(backgroundRect.left + detailInsetX, detailDrawY),
                detailLayout, textBrush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            renderTarget_->PopAxisAlignedClip();
            SafeRelease(detailLabelBrush);
        } else if (textBrush && layout) {
            const D2D1_POINT_2F origin = D2D1::Point2F(
                summaryRect.left + horizontalPadding,
                summaryRect.top + std::max(0.0f, (footerHeight - measuredHeight) * 0.5f));
            renderTarget_->PushAxisAlignedClip(summaryRect, D2D1_ANTIALIAS_MODE_ALIASED);
            renderTarget_->DrawTextLayout(origin, layout, textBrush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            renderTarget_->PopAxisAlignedClip();
        }
        if (hasFormatLabel) DrawImageFormatBadge(formatBadgeRect, badgeLayout, spec.formatButtonEnabled,
            spec.formatHovered, spec.opacity);
        SafeRelease(badgeLayout);
        SafeRelease(textBrush);
        SafeRelease(border);
        SafeRelease(background);
        SafeRelease(detailLayout);
        SafeRelease(layout);
    }

    void DrawNormalViewLockPill() {
        normalViewLockPillRect_ = D2D1::RectF();
        if (!normalViewLockActive_ || !renderTarget_ || !imageInfoTextFormat_ || !dwriteFactory_) return;
        if (workspaceMode_ != WorkspaceMode::Normal || IsCompareVisualMode() ||
            SequenceActive() || IsChromaMode() || pdfRuntime_.DocumentActive() ||
            editWorkspaceRuntime_.Active() || IsCropMode() || CurrentBrowseContentIsModel()) {
            return;
        }
        float pillOpacity = 1.0f;
        if (normalThumbnailBrowserState_.visible) {
            if (!normalThumbnailBrowserState_.closing) {
                if (normalThumbnailBrowserState_.transitionStartedAt != 0u) {
                    const ULONGLONG elapsed = UiMotionNowMs() - normalThumbnailBrowserState_.transitionStartedAt;
                    pillOpacity = elapsed < kThumbnailInfoFadeDurationMs
                        ? 1.0f - EaseOutCubic(static_cast<float>(elapsed) / static_cast<float>(kThumbnailInfoFadeDurationMs))
                        : 0.0f;
                } else {
                    pillOpacity = 0.0f;
                }
            } else {
                if (normalThumbnailBrowserState_.transitionStartedAt != 0u) {
                    const ULONGLONG elapsed = UiMotionNowMs() - normalThumbnailBrowserState_.transitionStartedAt;
                    pillOpacity = elapsed < kThumbnailInfoFadeDurationMs
                        ? EaseOutCubic(static_cast<float>(elapsed) / static_cast<float>(kThumbnailInfoFadeDurationMs))
                        : 1.0f;
                } else {
                    pillOpacity = 1.0f;
                }
            }
        }
        if (pillOpacity <= 0.001f) return;
        const bool retainedDuringNavigation = navigationProcessFeedbackActive_ && !lastMetadataHudText_.empty();
        if (!currentImage_ && !CurrentHdrBrowse2D() && !retainedDuringNavigation) return;

        float displayScale = normalViewLockedDisplayScale_;
        if (!normalViewLockSuspendedByFastBrowse_ && !deferredBrowseViewReset_ &&
            !currentPresentationIsFastFeedback_ && !CurrentSourceUsesEmbeddedAnimation() &&
            (CurrentHdrBrowse2D() || currentImageMatchesSource_)) {
            TryComputeCurrentNormalDisplayScale(displayScale);
        }
        const int percent = std::max(1, static_cast<int>(std::lround(displayScale * 100.0f)));
        const std::wstring text = std::to_wstring(percent) + L"%";

        IDWriteTextLayout* textLayout = nullptr;
        float measuredTextWidth = 0.0f;
        float measuredTextHeight = 0.0f;
        if (SUCCEEDED(dwriteFactory_->CreateTextLayout(
                text.c_str(), static_cast<UINT32>(text.size()), imageInfoTextFormat_,
                UiF(120.0f), UiF(30.0f), &textLayout)) && textLayout) {
            textLayout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            textLayout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            textLayout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            DWRITE_TEXT_METRICS metrics{};
            if (SUCCEEDED(textLayout->GetMetrics(&metrics))) {
                measuredTextWidth = std::max(metrics.width, metrics.widthIncludingTrailingWhitespace);
                measuredTextHeight = metrics.height;
            }
            textLayout->SetMaxWidth(std::max(UiF(1.0f), measuredTextWidth + UiF(1.0f)));
            textLayout->SetMaxHeight(std::max(UiF(1.0f), measuredTextHeight + UiF(1.0f)));
        }
        if (!textLayout) return;

        const float margin = UiF(10.0f);
        const float horizontalPadding = UiF(7.0f);
        const float verticalPadding = UiF(3.0f);
        const float iconSize = UiF(11.5f);
        const float iconGap = UiF(4.5f);
        const float footerHeight = std::max(UiF(21.0f), measuredTextHeight + verticalPadding * 2.0f);
        const float pillWidth = horizontalPadding * 2.0f + measuredTextWidth + iconGap + iconSize;

        RECT viewport{};
        GetClientRect(hwnd_, &viewport);
        const D2D1_RECT_F bounds = D2D1::RectF(
            static_cast<float>(viewport.left), static_cast<float>(viewport.top),
            static_cast<float>(viewport.right), static_cast<float>(viewport.bottom));
        D2D1_RECT_F pillRect = D2D1::RectF(
            bounds.left + margin,
            std::max(bounds.top + margin, bounds.bottom - footerHeight - margin),
            bounds.left + margin + pillWidth,
            bounds.bottom - margin);
        const auto requestedPill = pillRect;
        pillRect = KeepMetadataHudClearOfPersistentOverlays(pillRect, bounds);
        if (!fasticc::SameOverlayExtent(requestedPill, pillRect)) {
            SafeRelease(textLayout);
            return;
        }
        normalViewLockPillRect_ = pillRect;

        DrawZoomScalePill(pillRect, textLayout, measuredTextWidth, measuredTextHeight,
            true, normalViewLockPillHovered_, pillOpacity);
        SafeRelease(textLayout);
    }

    void DrawCurrentImageInfo(const D2D1_RECT_F&) {
        const bool hdrBrowse = CurrentHdrBrowse2D();
        std::optional<fasticc::ScopedPerformanceStage> infoTiming;
        if (UiResourceProfilingEnabled()) infoTiming.emplace(fasticc::PerformanceStage::UiImageInfo);
        currentImageInfoHitRect_ = D2D1::RectF();
        currentImageFormatBadgeRect_ = D2D1::RectF();
        const bool modelActive = CurrentBrowseContentIsModel() &&
            advancedPreviewHost_.ActiveMode() == qiewer::preview::AdvancedPreviewMode::Model3D;
        if (CurrentFileDetailsHidden()) { SyncAdvancedPreviewToolbarOcclusion(); return; }
        if (!renderTarget_ || !imageInfoTextFormat_ ||
            workspaceMode_ != WorkspaceMode::Normal || IsCompareVisualMode() ||
            SequenceActive() || IsChromaMode() ||
            (pdfRuntime_.DocumentActive() && pdfRuntime_.PageSelectionActive())) { SyncAdvancedPreviewToolbarOcclusion(); return; }
        float infoOpacity = 1.0f;
        if (normalThumbnailBrowserState_.visible) {
            if (!normalThumbnailBrowserState_.closing) {
                if (normalThumbnailBrowserState_.transitionStartedAt != 0u) {
                    const ULONGLONG elapsed = UiMotionNowMs() - normalThumbnailBrowserState_.transitionStartedAt;
                    infoOpacity = elapsed < kThumbnailInfoFadeDurationMs
                        ? 1.0f - EaseOutCubic(static_cast<float>(elapsed) / static_cast<float>(kThumbnailInfoFadeDurationMs))
                        : 0.0f;
                } else {
                    infoOpacity = 0.0f;
                }
            } else {
                if (normalThumbnailBrowserState_.transitionStartedAt != 0u) {
                    const ULONGLONG elapsed = UiMotionNowMs() - normalThumbnailBrowserState_.transitionStartedAt;
                    infoOpacity = elapsed < kThumbnailInfoFadeDurationMs
                        ? EaseOutCubic(static_cast<float>(elapsed) / static_cast<float>(kThumbnailInfoFadeDurationMs))
                        : 1.0f;
                } else {
                    infoOpacity = 1.0f;
                }
            }
        }
        if (infoOpacity <= 0.001f) { SyncAdvancedPreviewToolbarOcclusion(); return; }
        const bool retainedDuringNavigation = navigationProcessFeedbackActive_ && !lastMetadataHudText_.empty();
        if (!modelActive && !currentImage_ && !hdrBrowse && !retainedDuringNavigation) { SyncAdvancedPreviewToolbarOcclusion(); return; }

        const std::wstring path = CurrentSourcePath();
        const bool transientSource = path.empty() && !transientSourceDisplayName_.empty();
        const bool quickEditMatchesSource = editWorkspaceRuntime_.Session().Active() &&
            SamePath(editWorkspaceRuntime_.SourcePath(), path);
        const bool sourceMatchesImage = transientSource || hdrBrowse ||
            pdfRuntime_.DocumentActive() || editWorkspaceRuntime_.Active() ||
            ((currentImageMatchesSource_ || dirty_ || quickEditMatchesSource ||
              editWorkspaceRuntime_.RecipeSourceImage()) &&
             SamePath(path, currentSourceInfoPath_));
        std::wstring text;
        FileInfoCardSpec cardSpec{};
        std::wstring formatLabel;
        if (modelActive) {
            const auto info = advancedPreviewHost_.CurrentModelInfo();
            wchar_t focal[32]{};
            swprintf_s(focal, L"%.1f mm", static_cast<double>(info.focalLengthMm));
            text = std::wstring(L"焦距 ") + focal;
            const auto appendFaces = [&](std::uint64_t count, const wchar_t* label) {
                if (count != 0u) text += L"  ·  " + std::to_wstring(count) + label;
            };
            appendFaces(info.sourceFaces.triangles, L" 三角面");
            appendFaces(info.sourceFaces.quads, L" 四边面");
            appendFaces(info.sourceFaces.ngons, L" 多边面");
            text += L"  ·  " + FormatFileSizeWithUnknown(info.sourceBytes, info.sourceBytes != 0u);
            formatLabel = DisplayFormatName(path);
        } else if (sourceMatchesImage && (currentImage_ || hdrBrowse)) {
            if (!transientSource && !SamePath(path, currentSourceInfoPath_)) {
                RefreshCurrentImageFileInfo();
            }
            if (pdfRuntime_.DocumentActive() && pdfRuntime_.PageIndex() < pdfRuntime_.Document().pages.size()) {
                formatLabel = PdfFormatBadgeLabel();
                text.clear();
                lastMetadataHudText_.clear();
                lastMetadataHudFormat_ = formatLabel;
            } else {
            auto outputDimensions = hdrBrowse
                ? std::pair<UINT, UINT>{static_cast<UINT>(previewBrowseSourceSize_.cx),
                    static_cast<UINT>(previewBrowseSourceSize_.cy)}
                : ResolveDisplayedOutputDimensions();
            if (!hdrBrowse && currentImage_ && HasExtension(path, {L".svg"}) &&
                std::max(currentImage_->width, currentImage_->height) >
                    std::max(outputDimensions.first, outputDimensions.second)) {
                outputDimensions = {currentImage_->width, currentImage_->height};
            }
            const UINT width = outputDimensions.first;
            const UINT height = outputDimensions.second;
            if (width == 0u || height == 0u) { SyncAdvancedPreviewToolbarOcclusion(); return; }

            const std::uint64_t fileBytes = transientSource
                ? transientSourceFileSize_ : currentSourceFileSize_;
            const bool fileSizeKnown = transientSource
                ? transientSourceFileSizeKnown_ : currentSourceFileSizeKnown_;
            if (transientSource) {
                formatLabel = L"图片";
            } else {
                formatLabel = DisplayRasterCompanionFormatName(path);
            }
            if (formatLabel.empty()) formatLabel = L"图片";
            if (!hdrBrowse && currentImage_) {
                const bool badgeShowsCmyk = CanSwitchCmykProof()
                    ? (CmykProofBitmap() != nullptr)
                    : CurrentImageEffectiveCmyk();
                formatLabel = FormatBadgeLabelWithColorMode(formatLabel, badgeShowsCmyk);
            }
            const std::wstring expansionKey = CurrentImageInfoExpansionKey();
            if (currentImageInfoExpandedPath_ != expansionKey) {
                CancelShootingInfoRead();
                currentImageInfoExpanded_ = false;
                currentImageInfoExpansionAnimating_ = false;
                currentImageInfoExpansionStartedAt_ = 0u;
                currentImageInfoExpansionFrom_ = 0.0f;
                currentImageInfoExpandedPath_ = expansionKey;
            }
            const std::wstring dimensions = std::to_wstring(width) + L" × " + std::to_wstring(height);
            const std::wstring fileSize = FormatFileSizeWithUnknown(fileBytes, fileSizeKnown);
            text = dimensions + L" — " + fileSize;
            cardSpec.expansionProgress = CurrentImageInfoExpansionProgress();
            cardSpec.shootingSection = !transientSource &&
                (currentImageMatchesSource_ || quickEditMatchesSource) &&
                (IsRawExtension(path) || fasticc::IsJpegFamilyExtension(path));
            if (cardSpec.expansionProgress > 0.001f) {
                AppendFileInfoDetailRow(cardSpec, L"尺寸", dimensions);
                AppendFileInfoDetailRow(cardSpec, L"文件大小", fileSize);
                AppendFileInfoDetailRow(cardSpec, L"宽高比", FormatAspectRatio(width, height));
                if (!transientSource) {
                    AppendFileInfoDetailRow(cardSpec, L"创建时间", FormatModifiedTimeWithUnknown(currentSourceCreationTime_, true, true));
                    AppendFileInfoDetailRow(cardSpec, L"修改时间", FormatModifiedTimeWithUnknown(currentSourceLastWrite_, currentSourceLastWriteKnown_, true));
                }
            }
            lastMetadataHudText_ = text;
            lastMetadataHudFormat_ = formatLabel;
            }
        } else if (retainedDuringNavigation) {
            // Keep the small metadata pill spatially stable while the next image is
            // still decoding. The previous metadata is preferable to flashing the
            // HUD off exactly when its background is carrying navigation feedback.
            text = lastMetadataHudText_;
            formatLabel = lastMetadataHudFormat_;
        } else {
            SyncAdvancedPreviewToolbarOcclusion();
            return;
        }

        RECT viewport{};
        GetClientRect(hwnd_, &viewport);
        viewport.top = std::min<LONG>(viewport.bottom, CustomTitleBarHeightPx());
        if (FullEditorVisible()) {
            const auto safe = CurrentEditorShellLayout().safeCanvas;
            if (safe.right > safe.left && safe.bottom > safe.top) {
                viewport.left = static_cast<LONG>(std::floor(safe.left));
                viewport.top = static_cast<LONG>(std::floor(safe.top));
                viewport.right = static_cast<LONG>(std::ceil(safe.right));
                viewport.bottom = static_cast<LONG>(std::ceil(safe.bottom));
            }
        }
        cardSpec.bounds = D2D1::RectF(
            static_cast<float>(viewport.left), static_cast<float>(viewport.top),
            static_cast<float>(viewport.right), static_cast<float>(viewport.bottom));
        cardSpec.summaryText = std::move(text);
        cardSpec.formatLabel = std::move(formatLabel);
        cardSpec.cmykProofVisible = CmykProofBitmap() != nullptr;
        cardSpec.formatButtonEnabled = CanSwitchImageFormatBadge();
        cardSpec.formatHovered = rawJpegFormatButtonHovered_;
        cardSpec.opacity = infoOpacity;
        cardSpec.shootingText = (cardSpec.shootingSection && cardSpec.expansionProgress > 0.001f)
            ? CurrentShootingInfoText() : std::wstring_view{};
        cardSpec.modelActive = modelActive;
        cardSpec.navigationHudActive = navigationProcessFeedbackActive_;
        cardSpec.clearPersistentOverlays = !FullEditorVisible();
        DrawFileInfoCard(cardSpec, &currentImageInfoHitRect_, &currentImageFormatBadgeRect_);
        SyncAdvancedPreviewToolbarOcclusion();
    }

    void Paint() {
        fasticc::ScopedPerformanceStage paintTiming(fasticc::PerformanceStage::UiPaint);
        inPaint_ = true;
        struct InPaintScope {
            bool& flag;
            ~InPaintScope() noexcept { flag = false; }
        } inPaintScope{inPaint_};
        comparePaintedRoles_ = 0u;
        thumbnailBitmapCreatesThisPaint_ = 0u;
        thumbnailBitmapUploadPaintActive_ = true;
        struct ThumbnailPaintScope {
            bool& active;
            ~ThumbnailPaintScope() { active = false; }
        } thumbnailPaintScope{thumbnailBitmapUploadPaintActive_};
        // Promote the native update region too, before BeginPaint validates it;
        // extending only the D2D clip cannot repair displaced child footprints.
        if (!usingFlipModelPipeline_ && EditorInspectorSurfaceVisible()) InvalidateRect(hwnd_, nullptr, FALSE);
        PAINTSTRUCT paint{};
        BeginPaint(hwnd_, &paint);
        if (editorLayoutRedrawBarrierActive_) {
            // A Full Editor layout transaction is in progress: native children are
            // hidden/moved/shown one by one. Never present that half-laid-out frame;
            // ScopedEditorLayoutRedraw re-invalidates and paints once at commit.
            EndPaint(hwnd_, &paint);
            return;
        }
        const bool fullPresentationPaint = forceFullPresentationPaint_;
        RECT effectivePaint = paint.rcPaint;
        // Full Editor mixes native moving fields/trackbars/scrollbars with the
        // retained D2D parent. Flip-Model SwapChain discards backbuffers on present,
        // so compose the complete client in Flip-Model mode too.
        if (fullPresentationPaint || EditorInspectorSurfaceVisible() || usingFlipModelPipeline_) {
            GetClientRect(hwnd_, &effectivePaint);
        }
        const bool lightweightLiveResizePaint = windowMoveSizeActive_ && liveWindowResizeActive_;
        if (windowMoveSizeActive_ && !lightweightLiveResizePaint) {
            // Pure title-bar move: client geometry is unchanged, so DWM can carry
            // the existing surface without any application paint work.
            EndPaint(hwnd_, &paint);
            return;
        }

        const int titleBarH = CustomTitleBarHeightPx();
        const bool titleBarDirty = titleBarH > 0 &&
            (fullPresentationPaint || IsRectEmpty(&paint.rcPaint) || paint.rcPaint.top < titleBarH);
        bool titleBarPainted = false;
        if (usingFlipModelPipeline_ && titleBarDirty) {
            SyncD2dCanvasRegion();
            PaintCustomTitleBar(paint.hdc);
            titleBarPainted = true;
            if (!fullPresentationPaint && !IsRectEmpty(&paint.rcPaint) && paint.rcPaint.bottom <= titleBarH) {
                EndPaint(hwnd_, &paint);
                return;
            }
        }

        HRESULT hr = EnsureRenderTarget();
        if (SUCCEEDED(hr)) {
            editorChromeGdiPaintedThisFrame_ = false;
            if (usingFlipModelPipeline_) {
                if (!titleBarPainted) SyncD2dCanvasRegion();
                const bool gdiEditorChrome = EditorInspectorSurfaceVisible() && editWorkspacePresentationReady_ &&
                    !toolbarSuppressedForLiveWindowResize_ && !lightweightLiveResizePaint;
                if (gdiEditorChrome) {
                    const RECT chromeDirty = (fullPresentationPaint || IsRectEmpty(&paint.rcPaint))
                        ? effectivePaint : paint.rcPaint;
                    editorChromeGdiPaintedThisFrame_ = PaintEditorWorkspaceChromeToGdi(paint.hdc, chromeDirty);
                    if (editorChromeGdiPaintedThisFrame_ && !fullPresentationPaint && !IsRectEmpty(&paint.rcPaint)) {
                        RECT client{};
                        GetClientRect(hwnd_, &client);
                        const RECT safeRc = EditorShellPixelRect(
                            CurrentEditorShellLayout().safeCanvas,
                            std::max<LONG>(1, client.right - client.left),
                            std::max<LONG>(1, client.bottom - client.top));
                        RECT canvasHit{};
                        if (!IntersectRect(&canvasHit, &paint.rcPaint, &safeRc)) {
                            RefreshUiFeedbackTicker();
                            EndPaint(hwnd_, &paint);
                            return;
                        }
                    }
                }
                if (d2dFrameLatencyWaitable_ && !lightweightLiveResizePaint &&
                    !editorImmediatePresentRequested_ &&
                    IsWindowVisible(hwnd_) && !IsIconic(hwnd_)) {
                    WaitForSingleObjectEx(d2dFrameLatencyWaitable_, 16u, FALSE);
                }
            }
            bool drewCurrentBitmap = false;
            renderTarget_->BeginDraw();
            renderTarget_->SetTransform(D2D1::Matrix3x2F::Identity());
            const D2D1_RECT_F paintRect = D2D1::RectF(
                static_cast<float>(effectivePaint.left),
                static_cast<float>(effectivePaint.top),
                static_cast<float>(effectivePaint.right),
                static_cast<float>(effectivePaint.bottom));
            renderTarget_->PushAxisAlignedClip(
                paintRect, D2D1_ANTIALIAS_MODE_ALIASED);
            const bool previewBackdropBlack = RequiresBlackPreviewBackdrop() &&
                !normalThumbnailBrowserState_.visible && !NormalThumbnailBrowserTransitionAnimating();
            const int backdropState = previewBackdropBlack ? 1 : 0;
            if (fasticc::VerboseDiagnosticsEnabled() && backdropState != lastLoggedBackdropState_) {
                lastLoggedBackdropState_ = backdropState;
                const bool normal2D = workspaceMode_ == WorkspaceMode::Normal &&
                    !CurrentFileUsesStandaloneViewer() && !pdfRuntime_.DocumentActive();
                fasticc::AppendDiagnosticLogVerbose(
                    L"RENDER_BG",
                    L"clear=" + std::wstring(previewBackdropBlack ? L"black" : L"gray") +
                    L" normal2D=" + std::to_wstring(normal2D ? 1 : 0) +
                    L" previewSurface=" + std::to_wstring(PreviewSurfacePresentationActiveOrPending() ? 1 : 0) +
                    L" advanced=" + std::to_wstring(advancedPreviewHost_.AdvancedActive() ? 1 : 0) +
                    L" browse2D=" + std::to_wstring(advancedPreviewHost_.Browse2DActive() ? 1 : 0) +
                    L" modelStatic=" + std::to_wstring(modelStaticPreviewActive_ ? 1 : 0) +
                    L" pending=" + std::to_wstring(advancedPreviewActivationPending_ ? 1 : 0) +
                    L" source=" + CurrentSourcePath());
            }
            if (previewBackdropBlack) {
                // Advanced and passive Preview2D share one D3D child. Establish the
                // same black parent backdrop before an async commit can show that
                // child, so the rounded toolbar hole never exposes a gray/black
                // mode mismatch for even one presentation frame.
                ID2D1SolidColorBrush* advancedBackdrop = GetCachedSolidColorBrush(
                    D2D1::ColorF(0.0f, 0.0f, 0.0f));
                if (advancedBackdrop) {
                    renderTarget_->FillRectangle(paintRect, advancedBackdrop);
                    SafeRelease(advancedBackdrop);
                }
            } else {
                ID2D1SolidColorBrush* paintBackground = GetCachedSolidColorBrush(
                    D2D1::ColorF(qiewer::preview::kFlatCanvasGray, qiewer::preview::kFlatCanvasGray,
                        qiewer::preview::kFlatCanvasGray));
                if (paintBackground) {
                    renderTarget_->FillRectangle(paintRect, paintBackground);
                    SafeRelease(paintBackground);
                }
                const float deleteFlash = DeleteBackgroundFlashIntensity();
                if (deleteFlash > 0.001f) {
                    ID2D1SolidColorBrush* flashBrush = GetCachedSolidColorBrush(
                        D2D1::ColorF(1.0f, 0.46f, 0.08f, 1.0f));
                    if (flashBrush) {
                        flashBrush->SetOpacity(0.58f * deleteFlash);
                        renderTarget_->FillRectangle(paintRect, flashBrush);
                        flashBrush->SetOpacity(1.0f);
                        SafeRelease(flashBrush);
                    }
                }
            }

            if (IsCompareVisualMode()) {
                comparePaintRect_ = effectivePaint;
                DrawCompareView();
                DrawCompareCandidateStrip();
            } else if (IsCollageMode()) {
                DrawCollageWorkspace();
            } else if (pdfRuntime_.DocumentActive() && pdfRuntime_.PageSelectionActive()) {
                DrawPdfPageSelection();
            } else if (pdfRuntime_.DocumentActive() && bitmap_ && currentImage_ &&
                (pdfRuntime_.Spread() || PdfContinuousView())) {
                DrawPdfReadingPages();
            } else if (workspaceMode_ == WorkspaceMode::Normal && normalThumbnailBrowserState_.visible) {
                DrawNormalThumbnailBrowser();
            } else if (workspaceMode_ == WorkspaceMode::Normal && modelStaticPreviewActive_ && !bitmap_) {
                DrawCurrentModelStaticPlaceholder();
            } else if (advancedPreviewHost_.AdvancedActive() && !advancedPreviewHost_.Browse2DActive()) {
                // D3D11 interactive advanced preview (Model3D/PBR/HDR360) owns the
                // viewport; keep the parent backdrop clean behind translucent HUD
                // cutouts instead of painting the underlying 2D bitmap or thumbnail.
            } else if (bitmap_) {
                const bool clipToOcrImagePane = ocrOverlay_.UsesSplitWorkspace() && !normalRectVisualActive_;
                if (clipToOcrImagePane) {
                    const RECT ocrPane = OcrWorkspaceImageViewportRect();
                    renderTarget_->PushAxisAlignedClip(
                        D2D1::RectF(
                            static_cast<float>(ocrPane.left),
                            static_cast<float>(ocrPane.top),
                            static_cast<float>(ocrPane.right),
                            static_cast<float>(ocrPane.bottom)),
                        D2D1_ANTIALIAS_MODE_ALIASED);
                }
                const bool edgeDropPreview = workspaceMode_ == WorkspaceMode::Normal &&
                    (edgeCompareDragTracking_ || edgeCompareGestureTracking_ || edgeComparePreviewAnimating_);
                D2D1_RECT_F destination = edgeDropPreview
                    ? EdgeComparePreviewDestination() : DestinationRect();
                if (!edgeDropPreview && !IsChromaMode() && !IsCropMode() && !IsSplitMode() && !IsRedactMode()) {
                    destination = CurrentNormalRectVisual(destination);
                }
                const bool showEditDifference = editWorkspaceRuntime_.Active() &&
                    editDifferencePreviewActive_ && editDifferenceBitmap_;
                const bool showEditOriginal = editWorkspaceRuntime_.Active() &&
                    !showEditDifference && editEffectsHidden_ && editOriginalInspectBitmap_;
                const bool editInspectionPresentation = showEditDifference || showEditOriginal;
                if (IsChromaMode() && !editInspectionPresentation) DrawChromaPreviewBackground(destination);
                ID2D1Bitmap* proofBitmap = CmykProofBitmap();
                ID2D1Bitmap* displayBitmap = showEditDifference
                    ? editDifferenceBitmap_
                    : (showEditOriginal
                        ? editOriginalInspectBitmap_
                        : ((IsChromaMode() && chromaPreviewBitmap_)
                            ? chromaPreviewBitmap_
                            : (proofBitmap ? proofBitmap : bitmap_)));
                if (showEditOriginal && editWorkspaceRuntime_.OriginalPreview()) {
                    destination = DestinationRectForInspectionImage(
                        editWorkspaceRuntime_.OriginalPreview()->width,
                        editWorkspaceRuntime_.OriginalPreview()->height);
                } else if (showEditDifference && editDifferenceImage_) {
                    destination = DestinationRectForInspectionImage(
                        editDifferenceImage_->width, editDifferenceImage_->height);
                }
                const bool useTiledPresentation = displayBitmap == bitmap_ &&
                    normalTiledPresentation_.Matches(currentImage_.get());
                const D2D1_SIZE_U sourceSize = useTiledPresentation
                    ? D2D1::SizeU(normalTiledPresentation_.width, normalTiledPresentation_.height)
                    : displayBitmap->GetPixelSize();
                const bool cropCanvasRotated = !editInspectionPresentation &&
                    (IsCropMode() || ConfirmedCropAwaitingPreview()) &&
                    cropHasSelection_ && std::fabs(cropRotationDegrees_) > 0.001f;
                const bool isProxyImage = displayBitmap == bitmap_
                    ? (IsChromaMode() || !currentImage_ || currentImage_->displayProxy)
                    : true;
                const auto canvasScrub = displayBitmap == bitmap_ && !editInspectionPresentation
                    ? CurrentCanvasScrubProjection() : std::nullopt;
                const bool interactive = IsInteractivePresentation() || canvasScrub.has_value() ||
                    edgeDropPreview ||
                    (deleteVisualState_ == DeleteVisualState::ExitAnimating && deleteVisualMotion_.start != 0u);
                const D2D1_INTERPOLATION_MODE interpolation = ResolveD2dInterpolation(
                    sourceSize.width, sourceSize.height, destination,
                    isProxyImage, interactive, cropCanvasRotated);
                float drawOpacity = 1.0f;
                if (deleteVisualState_ == DeleteVisualState::ExitAnimating && deleteVisualBitmap_ &&
                    deleteVisualMotion_.start != 0u && displayBitmap == bitmap_ &&
                    workspaceMode_ == WorkspaceMode::Normal && !editInspectionPresentation &&
                    !IsChromaMode() && !IsCropMode() && !IsSplitMode() && !IsRedactMode()) {
                    const float p = deleteVisualMotion_.Progress(UiMotionNowMs());
                    const float incomingScale = 0.90f + 0.10f * p;
                    const float cx = (destination.left + destination.right) * 0.5f;
                    const float cy = (destination.top + destination.bottom) * 0.5f;
                    const float halfW = (destination.right - destination.left) * 0.5f * incomingScale;
                    const float halfH = (destination.bottom - destination.top) * 0.5f * incomingScale;
                    destination = D2D1::RectF(cx - halfW, cy - halfH, cx + halfW, cy + halfH);
                    drawOpacity = 0.35f + 0.65f * p;
                }
                D2D1_MATRIX_3X2_F previousTransform{};
                renderTarget_->GetTransform(&previousTransform);
                const float rotationAngle = (!IsChromaMode() && !IsCropMode() && !IsSplitMode())
                    ? RotationVisualAngle() : 0.0f;
                const bool flipAnimating = !IsChromaMode() && !IsCropMode() && !IsSplitMode() &&
                    flipVisualActive_;
                if (cropCanvasRotated) {
                    const D2D1_RECT_F cropScreen = CropRectToScreen();
                    const D2D1_POINT_2F cropCenter = D2D1::Point2F(
                        (cropScreen.left + cropScreen.right) * 0.5f,
                        (cropScreen.top + cropScreen.bottom) * 0.5f);
                    renderTarget_->SetTransform(
                        D2D1::Matrix3x2F::Rotation(-cropRotationDegrees_, cropCenter) * previousTransform);
                } else if (std::fabs(rotationAngle) > 0.01f || flipAnimating) {
                    const D2D1_POINT_2F center = D2D1::Point2F(
                        (destination.left + destination.right) * 0.5f,
                        (destination.top + destination.bottom) * 0.5f);
                    D2D1_MATRIX_3X2_F visualTransform = D2D1::Matrix3x2F::Identity();
                    if (flipAnimating) {
                        const float scale = FlipVisualScale();
                        visualTransform = D2D1::Matrix3x2F::Scale(
                            flipVisualHorizontal_ ? scale : 1.0f,
                            flipVisualHorizontal_ ? 1.0f : scale, center);
                    }
                    if (std::fabs(rotationAngle) > 0.01f) {
                        visualTransform = visualTransform * D2D1::Matrix3x2F::Rotation(rotationAngle, center);
                    }
                    renderTarget_->SetTransform(visualTransform * previousTransform);
                }
                const auto original = editWorkspaceRuntime_.OriginalPreview();
                const bool drawRegion = !canvasScrub && displayBitmap == bitmap_ && editRegionBitmap_ && !editInspectionPresentation &&
                    !cropCanvasRotated && !fitMode_ && original && original->width && original->height &&
                    SamePreviewDestination(editRegionDestination_, DestinationRect());
                const auto drawBase = [&] {
                    drewCurrentBitmap = displayBitmap == bitmap_ && drawOpacity > 0.0f;
                    if (canvasScrub) {
                        const auto& p = *canvasScrub;
                        const auto project = [&](const D2D1_RECT_F& logical) {
                            const float sx = (destination.right - destination.left) / p.width;
                            const float sy = (destination.bottom - destination.top) / p.height;
                            return D2D1::RectF(destination.left + logical.left * sx, destination.top + logical.top * sy,
                                destination.left + logical.right * sx, destination.top + logical.bottom * sy);
                        };
                        const auto fill = [&](const D2D1_RECT_F& rect, std::uint32_t rgb) {
                            auto* brush = GetCachedSolidColorBrush(D2D1::ColorF(rgb));
                            if (brush) renderTarget_->FillRectangle(rect, brush);
                            SafeRelease(brush);
                        };
                        if (p.expandBackground) fill(destination, p.expandRgb);
                        if (p.resizeBackground) fill(project(p.resizeCanvas), p.resizeRgb);
                        const auto content = project(p.image);
                        const float sx = (content.right - content.left) / (p.source.right - p.source.left);
                        const float sy = (content.bottom - content.top) / (p.source.bottom - p.source.top);
                        const auto full = D2D1::RectF(content.left - p.source.left * sx, content.top - p.source.top * sy,
                            content.left + (1.0f - p.source.left) * sx, content.top + (1.0f - p.source.top) * sy);
                        renderTarget_->PushAxisAlignedClip(content, D2D1_ANTIALIAS_MODE_ALIASED);
                        if (useTiledPresentation) DrawTiledD2dPresentation(normalTiledPresentation_, full, drawOpacity,
                            D2D1_INTERPOLATION_MODE_LINEAR);
                        else DrawBitmapScaled(displayBitmap, full, drawOpacity, D2D1_INTERPOLATION_MODE_LINEAR);
                        renderTarget_->PopAxisAlignedClip();
                    } else if (useTiledPresentation) DrawTiledD2dPresentation(
                        normalTiledPresentation_, destination, drawOpacity, interpolation);
                    else {
                        const D2D1_RECT_F srcRect = D2D1::RectF(
                            0.0f, 0.0f, static_cast<float>(sourceSize.width), static_cast<float>(sourceSize.height));
                        DrawBitmapScaled(displayBitmap, destination, drawOpacity, interpolation, &srcRect);
                    }
                };
                if (drawRegion) {
                    const float sx = (destination.right - destination.left) / original->width;
                    const float sy = (destination.bottom - destination.top) / original->height;
                    const auto region = D2D1::RectF(destination.left + editRegionSource_.x * sx,
                        destination.top + editRegionSource_.y * sy,
                        destination.left + (editRegionSource_.x + editRegionSource_.width) * sx,
                        destination.top + (editRegionSource_.y + editRegionSource_.height) * sy);
                    // Exclude old translucent pixels instead of composing alpha twice.
                    const D2D1_RECT_F strips[] = {
                        D2D1::RectF(destination.left, destination.top, destination.right, region.top),
                        D2D1::RectF(destination.left, region.bottom, destination.right, destination.bottom),
                        D2D1::RectF(destination.left, region.top, region.left, region.bottom),
                        D2D1::RectF(region.right, region.top, destination.right, region.bottom)};
                    for (const auto& strip : strips) if (strip.right > strip.left && strip.bottom > strip.top) {
                        renderTarget_->PushAxisAlignedClip(strip, D2D1_ANTIALIAS_MODE_ALIASED);
                        drawBase();
                        renderTarget_->PopAxisAlignedClip();
                    }
                    DrawBitmapScaled(editRegionBitmap_, region, drawOpacity, interpolation);
                } else {
                    drawBase();
                    if (pdfRuntime_.DocumentActive() && !pdfRuntime_.PageSelectionActive() &&
                        displayBitmap == bitmap_ && !editInspectionPresentation && !cropCanvasRotated) {
                        DrawPdfRegionOverlay(destination);
                    }
                }
                DrawEditorClippingOverlay(destination);
                if (cropCanvasRotated || std::fabs(rotationAngle) > 0.01f || flipAnimating) {
                    renderTarget_->SetTransform(previousTransform);
                }
                if (!editInspectionPresentation && (CropOverlayInteractive() || ConfirmedCropAwaitingPreview()))
                    DrawCropOverlay(destination);
                if (!editInspectionPresentation && IsSplitMode()) DrawSplitOverlay(destination);
                if (!editInspectionPresentation && IsRedactMode()) DrawRedactOverlay();
                if (clipToOcrImagePane) renderTarget_->PopAxisAlignedClip();
            } else if (workspaceMode_ == WorkspaceMode::Normal && !files_.empty() && currentIndex_ < files_.size()) {
                if (HasCurrentDecodeFailure()) {
                    const RECT canvas = ImageCanvasRect();
                    const float left = static_cast<float>(canvas.left);
                    const float right = static_cast<float>(canvas.right);
                    const float midY = static_cast<float>(canvas.top + canvas.bottom) * 0.5f;
                    const float width = std::max(1.0f, right - left);
                    IDWriteTextFormat* primaryFormat = editorInspectorTitleFormat_
                        ? editorInspectorTitleFormat_ : timelineTextFormat_;
                    IDWriteTextFormat* secondaryFormat = timelineTextFormat_;
                    ID2D1SolidColorBrush* primaryBrush = GetCachedSolidColorBrush(
                        previewBackdropBlack
                            ? D2D1::ColorF(0.92f, 0.92f, 0.94f, 0.95f)
                            : D2D1::ColorF(0.14f, 0.14f, 0.16f, 0.95f));
                    ID2D1SolidColorBrush* secondaryBrush = GetCachedSolidColorBrush(
                        previewBackdropBlack
                            ? D2D1::ColorF(0.70f, 0.72f, 0.76f, 0.90f)
                            : D2D1::ColorF(0.32f, 0.34f, 0.38f, 0.90f));
                    if (primaryFormat && primaryBrush) {
                        const DWRITE_TEXT_ALIGNMENT savedAlign = primaryFormat->GetTextAlignment();
                        const DWRITE_PARAGRAPH_ALIGNMENT savedPara = primaryFormat->GetParagraphAlignment();
                        primaryFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                        primaryFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                        const D2D1_RECT_F msgRect = D2D1::RectF(left + 24.0f, midY - 34.0f,
                            left + width - 24.0f, midY + 4.0f);
                        renderTarget_->DrawTextW(
                            decodeFailureMessage_.c_str(),
                            static_cast<UINT32>(decodeFailureMessage_.size()),
                            primaryFormat, msgRect, primaryBrush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                        primaryFormat->SetTextAlignment(savedAlign);
                        primaryFormat->SetParagraphAlignment(savedPara);
                    }
                    const std::wstring fileName = std::filesystem::path(decodeFailurePath_).filename().wstring();
                    if (!fileName.empty() && secondaryFormat && secondaryBrush) {
                        const DWRITE_TEXT_ALIGNMENT savedAlign = secondaryFormat->GetTextAlignment();
                        const DWRITE_PARAGRAPH_ALIGNMENT savedPara = secondaryFormat->GetParagraphAlignment();
                        secondaryFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                        secondaryFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                        const D2D1_RECT_F nameRect = D2D1::RectF(left + 24.0f, midY + 6.0f,
                            left + width - 24.0f, midY + 34.0f);
                        renderTarget_->DrawTextW(
                            fileName.c_str(), static_cast<UINT32>(fileName.size()),
                            secondaryFormat, nameRect, secondaryBrush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                        secondaryFormat->SetTextAlignment(savedAlign);
                        secondaryFormat->SetParagraphAlignment(savedPara);
                    }
                    SafeRelease(secondaryBrush);
                    SafeRelease(primaryBrush);
                } else {
                    ID2D1Bitmap* thumb = CleanThumbnailTransitionProxyForPath(files_[currentIndex_]);
                    if (thumb) {
                        const D2D1_SIZE_U size = thumb->GetPixelSize();
                        const RECT canvas = ImageFitViewportRect();
                        const float cw = static_cast<float>(canvas.right - canvas.left);
                        const float ch = static_cast<float>(canvas.bottom - canvas.top);
                        const float scale = std::min(cw / std::max<UINT>(1u, size.width), ch / std::max<UINT>(1u, size.height));
                        const float dw = size.width * scale;
                        const float dh = size.height * scale;
                        const float cx = static_cast<float>(canvas.left + canvas.right) * 0.5f;
                        const float cy = static_cast<float>(canvas.top + canvas.bottom) * 0.5f;
                        const D2D1_RECT_F destination = D2D1::RectF(cx - dw * 0.5f, cy - dh * 0.5f, cx + dw * 0.5f, cy + dh * 0.5f);
                        DrawBitmapScaled(thumb, destination, 1.0f, D2D1_INTERPOLATION_MODE_LINEAR);
                    }
                }
            }
            DrawDeleteFeedbackOverlay();
            if (pdfRuntime_.DocumentActive() && !pdfRuntime_.PageSelectionActive()) {
                const bool clipHighlightsToOcrPane = ocrOverlay_.UsesSplitWorkspace() && !normalRectVisualActive_;
                if (clipHighlightsToOcrPane) {
                    const RECT ocrPane = OcrWorkspaceImageViewportRect();
                    renderTarget_->PushAxisAlignedClip(
                        D2D1::RectF(
                            static_cast<float>(ocrPane.left),
                            static_cast<float>(ocrPane.top),
                            static_cast<float>(ocrPane.right),
                            static_cast<float>(ocrPane.bottom)),
                        D2D1_ANTIALIAS_MODE_ALIASED);
                }
                DrawPdfSearchHighlights();
                if (clipHighlightsToOcrPane) renderTarget_->PopAxisAlignedClip();
            }
            if (ocrOverlay_.UsesSplitWorkspace()) DrawOcrSplitDivider();
            const bool previewGesture = !lightweightLiveResizePaint &&
                (temporaryGroupRightTracking_ || edgeCompareDragTracking_ || edgeComparePreviewAnimating_ ||
                    (rightLoopSelectionVeilActive_ && CurrentHdrBrowse2D())) && CurrentStaticPreview2D();
            if (!lightweightLiveResizePaint) {
                // Text layout, thumbnail promotion, toolbar/HUD geometry and overlay
                // bookkeeping are useful at rest but expensive at border-drag rate.
                // During live sizing paint only the image workspace; the complete UI
                // is laid out and invalidated once on WM_EXITSIZEMOVE.
                DrawEdgeCompareDropPreview(renderTarget_);
                if (!previewGesture) DrawRightLoopSelectionVeil(renderTarget_);
                if (ocrBoxSelectionActive_ && ocrBoxDragging_) DrawOcrSelectionOverlay();

                // Persistent overlays retain their paint order; metadata tries to
                // relocate its complete rectangle within the available viewport.
                std::array<D2D1_RECT_F, 8> transientRects{};
                DrawPdfScrollIndicator();
                if (!pdfRuntime_.PageSelectionActive()) {
                    DrawNormalViewLockPill();
                    DrawCurrentImageInfo(D2D1::RectF());
                    transientRects[0] = DrawRawPreviewStatus();
                }
                DrawTemporaryGroup();
                DrawTemporaryGroupAnimation();
                DrawRunningImagePanel();
                if (!previewGesture) {
                    DrawGestureTrail(renderTarget_);
                    transientRects[1] = DrawRightMouseGestureHint(renderTarget_);
                }
                transientRects[2] = DrawQuickCropModeHint();
                transientRects[3] = DrawEditorEffectsHiddenPill(transientRects[2]);
                DrawColorSamplerOverlay();
                if (colorSamplerActive_) {
                    if (workspaceMode_ == WorkspaceMode::Compare) {
                        for (int pane = 0; pane < ComparePaneCount(); ++pane) {
                            const auto& reading = compareColorSamplerReadings_[CompareStorageIndexForPane(pane)];
                            if (reading.valid) transientRects[4 + static_cast<std::size_t>(pane)] = reading.overlayRect;
                        }
                    } else if (colorSamplerReading_.valid) {
                        transientRects[4] = colorSamplerReading_.overlayRect;
                    }
                }
                DrawToolbarBackground();
                DrawPdfWorkspaceChrome();
                DrawEditorWorkspaceChrome();
                DrawEditorInspectionOverlay();
                const auto statusRect = DrawCenteredStatusOverlay(transientRects);
                const auto toastRect = DrawToastOverlay(statusRect, transientRects);
                RecordFeedbackPaintRect(rawStatusPaintRect_, transientRects[0]);
                RecordFeedbackPaintRect(gestureHintPaintRect_, transientRects[1]);
                RecordFeedbackPaintRect(centeredStatusPaintRect_, statusRect);
                RecordFeedbackPaintRect(toastPaintRect_, toastRect, settings_.uiAnimations && toastActive_);
                DrawModeGuidanceOverlay();
                DrawOnboardingTipOverlay();
                DrawSequenceTimeline();
            }
            renderTarget_->PopAxisAlignedClip();
            if (fasticc::VerboseDiagnosticsEnabled() && (firstDrawPending_ || fullPresentationPaint)) {
                fasticc::AppendDiagnosticLogVerbose(
                    L"PRESENT_PAINT",
                    L"presentation=" + std::to_wstring(presentationSerial_) +
                    L" expected=" + std::to_wstring(firstDrawPresentationSerial_) +
                    L" full=" + std::to_wstring(fullPresentationPaint ? 1 : 0) +
                    L" rc=" + std::to_wstring(effectivePaint.left) + L"," +
                        std::to_wstring(effectivePaint.top) + L"," +
                        std::to_wstring(effectivePaint.right) + L"," +
                        std::to_wstring(effectivePaint.bottom) +
                    L" bitmap=" + std::to_wstring(reinterpret_cast<std::uintptr_t>(bitmap_)) +
                    L" source=" + displayedSourceIdentityPath_);
            }
            hr = renderTarget_->EndDraw();
            if (SUCCEEDED(hr) && usingFlipModelPipeline_ && d2dSwapChain_) {
                EnsureD2dCanvasBottomZOrder();
                DXGI_PRESENT_PARAMETERS presentParams{};
                const UINT syncInterval = (lightweightLiveResizePaint || editorImmediatePresentRequested_) ? 0u : 1u;
                hr = d2dSwapChain_->Present1(syncInterval, 0u, &presentParams);
                if (hr == DXGI_STATUS_OCCLUDED) {
                    hr = S_OK;
                } else if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
                    hr = D2DERR_RECREATE_TARGET;
                }
            }
            if (SUCCEEDED(hr) &&
                advancedPreviewHost_.ActiveMode() == qiewer::preview::AdvancedPreviewMode::Model3D &&
                modeGuidancePopupOpen_ &&
                modeGuidancePopupRect_.right > modeGuidancePopupRect_.left) {
                SyncAdvancedPreviewToolbarOcclusion();
            }
            if (SUCCEEDED(hr) && comparePaintedRoles_ && fasticc::VerboseDiagnosticsEnabled()) {
                for (std::size_t index = 0; index < compareSession_.PaneImage().size(); ++index) {
                    if (!(comparePaintedRoles_ & (1u << index))) continue;
                    const auto& image = compareSession_.PaneImage()[index];
                    if (!image) continue;
                    const int pane = ComparePaneForRole(static_cast<CompareRole>(index));
                    D2D1_RECT_F side{};
                    D2D1_RECT_F destination{};
                    if (pane >= 0 && pane < ComparePaneCount()) {
                        const auto paneRects = ComparePaneRects();
                        side = paneRects[static_cast<std::size_t>(pane)];
                        destination = ComparePaneDestination(*image, side, pane);
                    }
                    fasticc::AppendDiagnosticLogVerbose(
                        workspaceMode_ == WorkspaceMode::CompressionCompare
                            ? L"COMPRESSION_PAINT" : L"COMPARE_PAINT",
                        L"role=" + std::to_wstring(index) + L" qpc=" +
                            std::to_wstring(fasticc::QueryPerformanceTicks()) +
                            L" native=" + std::to_wstring(!image->displayProxy && !image->fromRawPreview) +
                            L" pane=" + std::to_wstring(pane) +
                            L" size=" + std::to_wstring(image->width) + L"x" + std::to_wstring(image->height) +
                            L" sourceSize=" + std::to_wstring(image->sourceWidth) + L"x" +
                                std::to_wstring(image->sourceHeight) +
                            L" zoom=" + std::to_wstring(compareSession_.ZoomFactor()[index]) +
                            L" center=" + std::to_wstring(compareSession_.CenterU()[index]) + L"," +
                                std::to_wstring(compareSession_.CenterV()[index]) +
                            L" side=" + std::to_wstring(side.left) + L"," + std::to_wstring(side.top) + L"," +
                                std::to_wstring(side.right) + L"," + std::to_wstring(side.bottom) +
                            L" dest=" + std::to_wstring(destination.left) + L"," +
                                std::to_wstring(destination.top) + L"," + std::to_wstring(destination.right) +
                                L"," + std::to_wstring(destination.bottom) +
                            L" path=" + compareSession_.PanePath()[index]);
                }
            }
            if (SUCCEEDED(hr) && (CurrentHdrBrowse2D() || previewGesture || previewGestureOverlay_ ||
                    (advancedPreviewHost_.Browse2DActive() && (edgeComparePreviewAnimating_ ||
                        edgeComparePreviewStartedAt_ != 0u)))) {
                PresentPreviewGestureVisuals(previewGesture);
            }
            if (SUCCEEDED(hr) && navigationVisualAckPending_ &&
                navigationInputStartedAt_ != 0u) {
                navigationVisualAckPending_ = false;
                RecordNavigationSlaMetric(
                    fasticc::PerformanceStage::NavigationVisualAck,
                    navigationVisualAckMetricRecorded_);
                fasticc::AppendDiagnosticLog(
                    L"NAV_VISUAL_ACK",
                    L"serial=" + std::to_wstring(navigationActiveSerial_) +
                    L" generation=" + std::to_wstring(imageLoad_.CurrentGeneration()) +
                    L" qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
                    L" elapsedMs=" + std::to_wstring(NavigationInputElapsedMs()) +
                    L" awaitingTarget=" + std::to_wstring(navigationAwaitingNewFrame_ ? 1 : 0) +
                    L" path=" + CurrentSourcePath());
            }
            const bool targetRasterPainted = CurrentRasterMatchesNavigationTarget();
            if (SUCCEEDED(hr) && navigationTargetVisualAckPending_ && navigationInputStartedAt_ != 0u && targetRasterPainted) {
                navigationTargetVisualAckPending_ = false;
                const wchar_t* targetVisualSource = currentImage_->firstFrameOnly ? L"raster-first-frame" : currentImage_->fromRawPreview
                    ? L"raw-preview"
                    : (currentImage_->fromPsdPreview ? L"psd-preview" : L"raster");
                fasticc::AppendDiagnosticLog(L"NAV_TARGET_VISUAL_ACK",
                    L"serial=" + std::to_wstring(navigationActiveSerial_) +
                    L" qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
                    L" source=" + std::wstring(targetVisualSource) +
                    L" generation=" + std::to_wstring(imageLoad_.CurrentGeneration()) +
                    L" elapsedMs=" + std::to_wstring(NavigationInputElapsedMs()) +
                    L" path=" + displayedSourceIdentityPath_);
            }
            if (SUCCEEDED(hr) && fullPresentationPaint) {
                fullyPaintedPresentationSerial_ = presentationSerial_;
                forceFullPresentationPaint_ = false;
                if (BrowseDiagEnabled() && currentImage_ &&
                    presentationSerial_ != diagLastPaintedPresentationSerial_ &&
                    (targetRasterPainted || (currentImage_->progressiveDraft &&
                        !displayedSourceIdentityPath_.empty() &&
                        SamePath(displayedSourceIdentityPath_, CurrentSourcePath())))) {
                    diagLastPaintedPresentationSerial_ = presentationSerial_;
                    fasticc::AppendDiagnosticLog(L"NAV_DIAG",
                        L"event=paint_commit qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
                        L" serial=" + std::to_wstring(navigationActiveSerial_) +
                        L" gen=" + std::to_wstring(imageLoad_.CurrentGeneration()) +
                        L" pres=" + std::to_wstring(presentationSerial_) +
                        L" viewportReady=" + std::to_wstring(RasterReadyForViewport(currentImage_) ? 1 : 0) +
                        L" firstFrame=" + std::to_wstring(currentImage_->firstFrameOnly ? 1 : 0) +
                        L" draft=" + std::to_wstring(currentImage_->progressiveDraft ? 1 : 0) +
                        L" proxy=" + std::to_wstring(currentImage_->displayProxy ? 1 : 0) +
                        L" rawPrev=" + std::to_wstring(currentImage_->fromRawPreview ? 1 : 0) +
                        L" psdPrev=" + std::to_wstring(currentImage_->fromPsdPreview ? 1 : 0) +
                        L" w=" + std::to_wstring(currentImage_->width) +
                        L" h=" + std::to_wstring(currentImage_->height) +
                        L" srcW=" + std::to_wstring(currentImage_->sourceWidth) +
                        L" srcH=" + std::to_wstring(currentImage_->sourceHeight) +
                        L" path=" + displayedSourceIdentityPath_);
                }
                if (drewCurrentBitmap && !retirePreviewSurfaceAfterRasterPaint_) {
                    std::lock_guard<std::mutex> lock(embeddedThumbnailPresentationMutex_);
                    auto& thumbnail = embeddedThumbnailPresentation_;
                    if (thumbnail.presentation == presentationSerial_ &&
                        thumbnail.generation == imageLoad_.CurrentGeneration() &&
                        thumbnail.contentRevision == contentMutationRevision_) {
                        if (!thumbnail.painted && fitMode_ && !FullResolutionCommitInteractionActive()) {
                            embeddedThumbnailStableView_ = CaptureStableFullResolutionViewSnapshot();
                            embeddedThumbnailStableViewSince_ = GetTickCount64();
                        }
                        thumbnail.painted = true;
                    }
                }
            }
            if (SUCCEEDED(hr) && fasticc::VerboseDiagnosticsEnabled()) {
                const RECT viewport = ImagePresentationInvalidationRect();
                if (effectivePaint.left <= viewport.left && effectivePaint.top <= viewport.top &&
                    effectivePaint.right >= viewport.right && effectivePaint.bottom >= viewport.bottom)
                    TraceBrowseView(L"BROWSE_VIEW_PAINT");
            }
            if (SUCCEEDED(hr) && editWorkspaceRuntime_.Active() && currentImage_ && bitmap_ &&
                fasticc::VerboseDiagnosticsEnabled()) {
                const RECT viewport = ImagePresentationInvalidationRect();
                const bool viewportPainted = effectivePaint.left <= viewport.left &&
                    effectivePaint.top <= viewport.top && effectivePaint.right >= viewport.right &&
                    effectivePaint.bottom >= viewport.bottom;
                if (viewportPainted) {
                    const auto paintedImage = editRegionBitmap_ && !fitMode_ && !editEffectsHidden_ &&
                        !editDifferencePreviewActive_ && SamePreviewDestination(editRegionDestination_, DestinationRect())
                        ? editRegionImage_ : currentImage_;
                    fasticc::AppendDiagnosticLogVerbose(L"EDIT_PREVIEW_PAINT",
                        L"qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
                        L" image=" + std::to_wstring(reinterpret_cast<std::uintptr_t>(paintedImage.get())) +
                        L" originalInspection=" + std::to_wstring(editEffectsHidden_ ? 1 : 0) +
                        L" difference=" + std::to_wstring(editDifferencePreviewActive_ && editDifferenceBitmap_ ? 1 : 0));
                }
            }
            if (SUCCEEDED(hr) && retirePreviewSurfaceAfterRasterPaint_ &&
                fullyPaintedPresentationSerial_ == presentationSerial_) {
                retirePreviewSurfaceAfterRasterPaint_ = false;
                previewSurfaceRasterHandoffPending_ = false;
                advancedPreviewHost_.HideSurface();
                advancedPreviewHost_.SetParentOverlayOcclusions({});
                fasticc::AppendDiagnosticLogVerbose(
                    L"PRESENTATION_BOUNDARY",
                    L"owner=qiewer-raster action=retire-previewcore-after-enddraw presentation=" +
                        std::to_wstring(presentationSerial_) +
                    L" path=" + CurrentSourcePath());
            }
            const bool expectedPresentationFullyPainted = firstDrawPresentationSerial_ == 0u ||
                fullyPaintedPresentationSerial_ == firstDrawPresentationSerial_;
            if (SUCCEEDED(hr) && firstDrawPending_ && currentImage_ && expectedPresentationFullyPainted) {
                const std::int64_t now = fasticc::QueryPerformanceTicks();
                if (pdfRuntime_.DocumentActive() && !pdfRuntime_.PageSelectionActive() && bitmap_ &&
                    fasticc::VerboseDiagnosticsEnabled()) {
                    const RECT viewport = ImagePresentationInvalidationRect();
                    const bool viewportPainted = effectivePaint.left <= viewport.left &&
                        effectivePaint.top <= viewport.top && effectivePaint.right >= viewport.right &&
                        effectivePaint.bottom >= viewport.bottom;
                    fasticc::AppendDiagnosticLogVerbose(L"PDF_PAGE_PAINT",
                        L"pageZero=" + std::to_wstring(pdfRuntime_.PageIndex()) +
                        L" generation=" + std::to_wstring(pdfRuntime_.Generation()) +
                        L" width=" + std::to_wstring(currentImage_->width) +
                        L" height=" + std::to_wstring(currentImage_->height) +
                        L" bitmap=" + std::to_wstring(reinterpret_cast<std::uintptr_t>(bitmap_)) +
                        L" image=" + std::to_wstring(reinterpret_cast<std::uintptr_t>(currentImage_.get())) +
                        L" viewport=" + std::to_wstring(viewportPainted ? 1 : 0) +
                        L" qpc=" + std::to_wstring(now));
                }
                if (imageReadyQpc_ != 0 && now >= imageReadyQpc_) {
                    fasticc::PerformanceMetrics::Global().RecordTicks(
                        fasticc::PerformanceStage::FirstDraw, now - imageReadyQpc_);
                }
                if (targetRasterPainted && navigationInputQpc_ != 0 && now >= navigationInputQpc_) {
                    fasticc::PerformanceMetrics::Global().RecordTicks(
                        fasticc::PerformanceStage::NavigationDisplayLatency,
                        now - navigationInputQpc_);
                    navigationInputQpc_ = 0;
                }
                if (!startupInitialImageRecorded_ && gProcessStartQpc != 0 && now >= gProcessStartQpc) {
                    fasticc::PerformanceMetrics::Global().RecordTicks(
                        fasticc::PerformanceStage::StartupInitialImage, now - gProcessStartQpc);
                    startupInitialImageRecorded_ = true;
                }
                if (targetRasterPainted) navigationPresentedSerial_ = navigationActiveSerial_;
                if (targetRasterPainted && fasticc::VerboseDiagnosticsEnabled()) {
                    fasticc::AppendDiagnosticLogVerbose(
                        L"NAV_PAINT",
                        L"serial=" + std::to_wstring(navigationPresentedSerial_) +
                        L" generation=" + std::to_wstring(imageLoad_.CurrentGeneration()) +
                        L" qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
                        L" presentation=" + std::to_wstring(fullyPaintedPresentationSerial_) +
                        L" elapsedMs=" + std::to_wstring(NavigationInputElapsedMs()) +
                        L" path=" + displayedSourceIdentityPath_);
                }
                if (targetRasterPainted) navigationInputStartedAt_ = 0u;
                firstDrawPending_ = false;
                firstDrawPresentationSerial_ = 0u;
                if (RunningImagePanelEligible())
                    PostMessageW(HWND_BROADCAST, RunningImageWindowsChangedMessage(), 0u, 0);
            }
            if (hr == D2DERR_RECREATE_TARGET) {
                StopTemporaryGroupAnimation();
                StopTemporaryGroupGapAnimation();
                ResetTemporaryGroupPointerState(false);
                DiscardDeviceResources(false);
                PostMessageW(hwnd_, kMessageReloadBitmap, 0, 0);
            }
        }

        if (titleBarDirty && !titleBarPainted) {
            PaintCustomTitleBar(paint.hdc);
        }

        if (!lightweightLiveResizePaint) RefreshUiFeedbackTicker();
        EndPaint(hwnd_, &paint);
        if (onboardingTipToolbarRevealPending_) {
            onboardingTipToolbarRevealPending_ = false;
            inPaint_ = false;
            toolbarContentTransitionPhase_ = ToolbarContentTransitionPhase::None;
            toolbarContentCollapseGeometryLocked_ = false;
            SetToolbarAutoHideStateImmediate(false, false);
            if (onboardingTipActive_) onboardingTipOverlaySyncPending_ = true;
        }
        if (onboardingTipEditSyncPending_) {
            onboardingTipEditSyncPending_ = false;
            inPaint_ = false;
            if (onboardingTipActive_ && onboardingTipBit_ == fasticc::OnboardingTipBit::EditWorkspace) {
                SyncOnboardingEditToolForStep();
                InvalidateImageViewport();
            }
        }
        if (onboardingTipOverlaySyncPending_ || !onboardingTipActive_) {
            onboardingTipOverlaySyncPending_ = false;
            inPaint_ = false;
            if (onboardingTipActive_) SyncOnboardingTipOverlayWindow();
            else HideOnboardingTipOverlay();
        }
    }

    void DrawSharedPanelChrome(
        const D2D1_RECT_F& rect,
        fasticc::UiPanelChromeVariant variant) {
        if (!renderTarget_ || rect.right <= rect.left || rect.bottom <= rect.top) return;
        const auto style = fasticc::PanelChromeStyle(variant);
        ID2D1SolidColorBrush* background = GetCachedSolidColorBrush(
            D2D1::ColorF(style.backgroundGray, style.backgroundGray, style.backgroundGray, style.backgroundAlpha));
        ID2D1SolidColorBrush* border = style.drawBorder ? GetCachedSolidColorBrush(
            D2D1::ColorF(style.borderGray, style.borderGray, style.borderGray, style.borderAlpha)) : nullptr;
        const auto rounded = D2D1::RoundedRect(rect, UiF(style.radiusDip), UiF(style.radiusDip));
        if (background) renderTarget_->FillRoundedRectangle(rounded, background);
        if (border) renderTarget_->DrawRoundedRectangle(rounded, border, UiF(style.borderWidthDip));
        SafeRelease(border);
        SafeRelease(background);
    }

    void ReleaseEditorChromeBitmapOnly() noexcept {
        if (editorChromeMemDc_ && editorChromeOldBmp_) {
            SelectObject(editorChromeMemDc_, editorChromeOldBmp_);
            editorChromeOldBmp_ = nullptr;
        }
        if (editorChromeDib_) {
            DeleteObject(editorChromeDib_);
            editorChromeDib_ = nullptr;
        }
        if (editorChromeMemDc_) {
            DeleteDC(editorChromeMemDc_);
            editorChromeMemDc_ = nullptr;
        }
        editorChromeDibSize_ = {};
    }

    void ReleaseEditorChromeDcResources() noexcept {
        ReleaseEditorChromeBitmapOnly();
        SafeRelease(editorChromeDcTarget_);
    }

    bool EnsureEditorChromeDcTarget(int width, int height) {
        if (!d2dFactory_ || !hwnd_ || width <= 0 || height <= 0) return false;
        if (!editorChromeDcTarget_) {
            // The dock is painted on an opaque frame, then copied 1:1 with
            // BitBlt/SRCCOPY. It is never alpha-composited over the canvas.
            // Allow ClearType here, not on the premultiplied swap chain/HUD.
            const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
                D2D1_RENDER_TARGET_TYPE_DEFAULT,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
                96.0f, 96.0f,
                D2D1_RENDER_TARGET_USAGE_NONE,
                D2D1_FEATURE_LEVEL_DEFAULT);
            if (FAILED(d2dFactory_->CreateDCRenderTarget(&props, &editorChromeDcTarget_)) ||
                !editorChromeDcTarget_) {
                return false;
            }
            editorChromeDcTarget_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
        }
        if (!editorChromeMemDc_ || !editorChromeDib_ ||
            editorChromeDibSize_.cx < width || editorChromeDibSize_.cy < height) {
            const int allocW = std::max<int>(width, static_cast<int>(editorChromeDibSize_.cx));
            const int allocH = std::max<int>(height, static_cast<int>(editorChromeDibSize_.cy));
            ReleaseEditorChromeBitmapOnly();
            HDC windowDc = GetDC(hwnd_);
            if (!windowDc) return false;
            editorChromeMemDc_ = CreateCompatibleDC(windowDc);
            BITMAPINFO bmi{};
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = allocW;
            bmi.bmiHeader.biHeight = -allocH;
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;
            void* bits = nullptr;
            editorChromeDib_ = CreateDIBSection(windowDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
            ReleaseDC(hwnd_, windowDc);
            if (!editorChromeMemDc_ || !editorChromeDib_) {
                ReleaseEditorChromeBitmapOnly();
                return false;
            }
            editorChromeOldBmp_ = SelectObject(editorChromeMemDc_, editorChromeDib_);
            editorChromeDibSize_ = {allocW, allocH};
        }
        return true;
    }

    bool PaintEditorWorkspaceChromeToGdi(HDC targetDc, const RECT& dirtyRect) {
        if (!targetDc || !hwnd_ || !EditorInspectorSurfaceVisible() || !editWorkspacePresentationReady_ ||
            toolbarSuppressedForLiveWindowResize_) {
            return false;
        }
        RECT client{};
        if (!GetClientRect(hwnd_, &client)) return false;
        const LONG clientW = std::max<LONG>(1, client.right - client.left);
        const LONG clientH = std::max<LONG>(1, client.bottom - client.top);
        const auto shell = CurrentEditorShellLayout();

        const D2D1_RECT_F historyPanel = EditorHistoryPanelRect();
        if (timelineTextFormat_ && historyPanel.right > historyPanel.left &&
            historyPanel.bottom > historyPanel.top) {
            const auto history = editWorkspaceRuntime_.Session().History();
            FollowEditorHistoryTailIfAdded(history.empty() ? 0u : history.back().historyNodeId,
                history.size(), historyPanel);
        }

        const RECT dockRects[3] = {
            EditorShellPixelRect(shell.rail, clientW, clientH),
            EditorShellPixelRect(shell.inspector, clientW, clientH),
            EditorShellPixelRect(shell.bottom, clientW, clientH)
        };

        const int savedDc = SaveDC(targetDc);
        const HWND advancedSurface = advancedPreviewHost_.SurfaceWindow();
        for (HWND child = GetWindow(hwnd_, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
            if (child == d2dCanvasHwnd_ || child == advancedSurface) continue;
            if (!IsWindowVisible(child)) continue;
            RECT childRc{};
            if (!GetWindowRect(child, &childRc)) continue;
            MapWindowPoints(nullptr, hwnd_, reinterpret_cast<POINT*>(&childRc), 2);
            if (childRc.right > childRc.left && childRc.bottom > childRc.top) {
                ExcludeClipRect(targetDc, childRc.left, childRc.top, childRc.right, childRc.bottom);
            }
        }

        auto acquireDcBrush = [this](const D2D1_COLOR_F& color) -> ID2D1SolidColorBrush* {
            ID2D1SolidColorBrush* brush = nullptr;
            if (editorChromeDcTarget_) editorChromeDcTarget_->CreateSolidColorBrush(color, &brush);
            return brush;
        };

        bool ok = true;
        for (const RECT& dockRc : dockRects) {
            RECT hit{};
            if (!IntersectRect(&hit, &dockRc, &dirtyRect)) continue;
            const int w = hit.right - hit.left;
            const int h = hit.bottom - hit.top;
            if (w <= 0 || h <= 0) continue;
            if (!EnsureEditorChromeDcTarget(w, h)) {
                ok = false;
                break;
            }
            RECT bindRect{0, 0, w, h};
            if (FAILED(editorChromeDcTarget_->BindDC(editorChromeMemDc_, &bindRect))) {
                ok = false;
                break;
            }
            editorChromeDcTarget_->BeginDraw();
            editorChromeDcTarget_->SetTransform(D2D1::Matrix3x2F::Translation(
                -static_cast<float>(hit.left), -static_cast<float>(hit.top)));
            DrawEditorWorkspaceChromeImpl(*editorChromeDcTarget_, acquireDcBrush, false);
            const HRESULT endHr = editorChromeDcTarget_->EndDraw();
            if (SUCCEEDED(endHr)) {
                BitBlt(targetDc, hit.left, hit.top, w, h, editorChromeMemDc_, 0, 0, SRCCOPY);
            } else {
                if (endHr == D2DERR_RECREATE_TARGET) ReleaseEditorChromeDcResources();
                ok = false;
                break;
            }
        }

        if (savedDc != 0) RestoreDC(targetDc, savedDc);
        return ok;
    }

    void DrawEditorWorkspaceChrome() {
        if (!renderTarget_ || !EditorInspectorSurfaceVisible() || !editWorkspacePresentationReady_ ||
            toolbarSuppressedForLiveWindowResize_) return;
        if (usingFlipModelPipeline_ && editorChromeGdiPaintedThisFrame_) return;
        DrawEditorWorkspaceChromeImpl(*renderTarget_,
            [this](const D2D1_COLOR_F& color) { return GetCachedSolidColorBrush(color); }, true);
    }

    void DrawEditorWorkspaceChromeImpl(
        ID2D1RenderTarget& target,
        const std::function<ID2D1SolidColorBrush*(const D2D1_COLOR_F&)>& acquireBrush,
        bool updateHistoryTail) {
        const auto shell = CurrentEditorShellLayout();
        // One continuous frame around the image opening, with no floating
        // surfaces, outer margins or individual rounded panel corners.
        ID2D1SolidColorBrush* frameBrush = acquireBrush(PaletteColor(fasticc::UiPalette::kSurfacePanel));
        ID2D1SolidColorBrush* edgeBrush = acquireBrush(PaletteColor(fasticc::UiPalette::kShellBorder));
        if (frameBrush) {
            for (const auto& side : {shell.rail, shell.inspector, shell.bottom})
                target.FillRectangle(EditorRect(side), frameBrush);
        }
        const auto opening = EditorRect(shell.safeCanvas);
        if (edgeBrush) {
            const float leftEdge = std::max(shell.rail.left, opening.left - 0.5f);
            const float rightEdge = std::min(shell.inspector.right, opening.right + 0.5f);
            target.DrawLine(D2D1::Point2F(leftEdge, opening.top), D2D1::Point2F(leftEdge, opening.bottom), edgeBrush);
            target.DrawLine(D2D1::Point2F(rightEdge, opening.top), D2D1::Point2F(rightEdge, opening.bottom), edgeBrush);
        }
        SafeRelease(edgeBrush);
        SafeRelease(frameBrush);
        if (timelineTextFormat_) {
            const auto inspector = EditorRect(shell.inspector);
            const wchar_t* title = L"工具参数";
            switch (editActiveTool_) {
                case fasticc::EditTool::AutoOptimize: title = L"自动优化"; break;
                case fasticc::EditTool::ColorAdjustment: title = L"颜色调整"; break;
                case fasticc::EditTool::CropTransform: title = QuickResizeInspectorVisible() ? L"快速缩放变换" : L"裁剪与变换"; break;
                case fasticc::EditTool::Mask: title = L"抠像"; break;
                case fasticc::EditTool::Annotation: title = L"批注打码"; break;
                default: break;
            }
            ID2D1SolidColorBrush* headerBg = acquireBrush(PaletteColor(fasticc::UiPalette::kSurfaceCard));
            ID2D1SolidColorBrush* headerDivider = acquireBrush(PaletteColor(fasticc::UiPalette::kDivider));
            ID2D1SolidColorBrush* accentPill = acquireBrush(D2D1::ColorF(
                fasticc::UiPalette::kBrandAccent.Rf(),
                fasticc::UiPalette::kBrandAccent.Gf(),
                fasticc::UiPalette::kBrandAccent.Bf()));
            ID2D1SolidColorBrush* textBrush = acquireBrush(D2D1::ColorF(
                fasticc::UiPalette::kTextPrimary.Rf(),
                fasticc::UiPalette::kTextPrimary.Gf(),
                fasticc::UiPalette::kTextPrimary.Bf()));
            const auto alignment = timelineTextFormat_->GetTextAlignment();
            const auto paragraph = timelineTextFormat_->GetParagraphAlignment();
            timelineTextFormat_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            timelineTextFormat_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            if (headerBg) {
                target.FillRectangle(
                    D2D1::RectF(inspector.left, inspector.top, inspector.right, inspector.top + UiF(40.0f)), headerBg);
            }
            if (headerDivider) {
                target.DrawLine(
                    D2D1::Point2F(inspector.left, inspector.top + UiF(40.0f)),
                    D2D1::Point2F(inspector.right, inspector.top + UiF(40.0f)), headerDivider, 1.0f);
            }
            if (accentPill) {
                const auto pillR = D2D1::RoundedRect(
                    D2D1::RectF(inspector.left + UiF(14.0f), inspector.top + UiF(13.0f), inspector.left + UiF(18.0f), inspector.top + UiF(27.0f)),
                    UiF(2.0f), UiF(2.0f));
                target.FillRoundedRectangle(pillR, accentPill);
            }
            if (textBrush) {
                const float titleRight = (FullEditorVisible() && editorInspectorVisible_ ? (inspector.right - UiF(74.0f)) : (inspector.right - UiF(14.0f)));
                IDWriteTextFormat* titleFormat = editorInspectorTitleFormat_ ? editorInspectorTitleFormat_ : timelineTextFormat_;
                IDWriteTextFormat* hintFormat = editorInspectorHintFormat_ ? editorInspectorHintFormat_ : timelineTextFormat_;
                target.DrawTextW(title, static_cast<UINT32>(wcslen(title)), titleFormat,
                    D2D1::RectF(inspector.left + UiF(25.0f), inspector.top, titleRight, inspector.top + UiF(40.0f)), textBrush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                if (editActiveTool_ == fasticc::EditTool::None || !editorInspectorVisible_) {
                    const wchar_t* hint = L"选择左侧工具以显示参数";
                    auto* hintBrush = acquireBrush(PaletteColor(fasticc::UiPalette::kTextSecondary));
                    target.DrawTextW(hint, static_cast<UINT32>(wcslen(hint)), hintFormat,
                        D2D1::RectF(inspector.left + UiF(14.0f), inspector.top + UiF(54.0f), inspector.right - UiF(14.0f), inspector.top + UiF(90.0f)),
                        hintBrush ? hintBrush : textBrush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    SafeRelease(hintBrush);
                }
            }
            SafeRelease(accentPill);
            SafeRelease(headerDivider);
            SafeRelease(headerBg);

            if (editorInspectorVisible_ && editActiveTool_ != fasticc::EditTool::None) {
                const auto layout = CurrentEditorInspectorLayout(shell);
                IDWriteTextFormat* hintFormat = editorInspectorHintFormat_ ? editorInspectorHintFormat_ : timelineTextFormat_;
                fasticc::DrawEditorInspectorCards(target, *timelineTextFormat_, *hintFormat,
                    layout, UiF(8.0f), editorCardResetFeedback_, acquireBrush);

            }

            timelineTextFormat_->SetTextAlignment(alignment);
            timelineTextFormat_->SetParagraphAlignment(paragraph);
            SafeRelease(textBrush);
        }
        if (QuickResizeInspectorVisible()) return;
        const D2D1_RECT_F panel = EditorHistoryPanelRect();
        const auto header = EditorRect(shell.historyHeader);
        const auto divider = EditorRect(shell.historyDivider);

        // Modern subtle divider with centered pill drag handle
        ID2D1SolidColorBrush* divLineBrush = acquireBrush(editHistoryDividerHovered_
            ? PaletteColor(fasticc::UiPalette::kBrandLightBorder)
            : PaletteColor(fasticc::UiPalette::kDivider));
        ID2D1SolidColorBrush* divHandleBrush = acquireBrush(editHistoryDividerHovered_
            ? PaletteColor(fasticc::UiPalette::kBrandAccent)
            : PaletteColor(fasticc::UiPalette::kControlBorder));
        if (divLineBrush) {
            target.DrawLine(
                D2D1::Point2F(divider.left + UiF(8.0f), divider.top + UiF(2.0f)),
                D2D1::Point2F(divider.right - UiF(8.0f), divider.top + UiF(2.0f)), divLineBrush, 1.0f);
        }
        if (divHandleBrush) {
            const float handleW = UiF(32.0f);
            const float handleH = UiF(3.0f);
            const float handleX = (divider.left + divider.right - handleW) * 0.5f;
            const float handleY = divider.top + UiF(1.0f);
            target.FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(handleX, handleY, handleX + handleW, handleY + handleH), UiF(1.5f), UiF(1.5f)),
                divHandleBrush);
        }
        SafeRelease(divHandleBrush);
        SafeRelease(divLineBrush);

        // History header: clean card container matching inspector cards
        if (header.right > header.left && header.bottom > header.top) {
            const float headerLeft = header.left + UiF(14.0f);
            const float headerRight = std::max(headerLeft, header.right - UiF(kEditorScrollbarReserveDip));
            const D2D1_RECT_F headerBox = D2D1::RectF(headerLeft, header.top + UiF(2.0f),
                headerRight, header.bottom - UiF(2.0f));
            ID2D1SolidColorBrush* headerBg = acquireBrush(editHistoryHeaderHovered_
                ? PaletteColor(fasticc::UiPalette::kBrandHoverFill)
                : PaletteColor(fasticc::UiPalette::kSurfaceCard));
            ID2D1SolidColorBrush* headerBorder = acquireBrush(editHistoryHeaderHovered_
                ? PaletteColor(fasticc::UiPalette::kBrandLightBorder)
                : PaletteColor(fasticc::UiPalette::kDivider));
            ID2D1SolidColorBrush* headerTitleBrush = acquireBrush(PaletteColor(fasticc::UiPalette::kTextPrimary));
            ID2D1SolidColorBrush* headerAccent = acquireBrush(PaletteColor(fasticc::UiPalette::kBrandAccent));
            ID2D1SolidColorBrush* headerMuted = acquireBrush(PaletteColor(fasticc::UiPalette::kNeutralIcon));

            const auto roundedHeader = D2D1::RoundedRect(headerBox, UiF(8.0f), UiF(8.0f));
            if (headerBg) target.FillRoundedRectangle(roundedHeader, headerBg);
            if (headerBorder) target.DrawRoundedRectangle(roundedHeader, headerBorder, 1.0f);

            // Left vertical accent pill
            if (headerAccent) {
                const auto pill = D2D1::RoundedRect(
                    D2D1::RectF(headerBox.left + UiF(8.0f), headerBox.top + UiF(7.0f),
                        headerBox.left + UiF(11.0f), headerBox.bottom - UiF(7.0f)),
                    UiF(1.5f), UiF(1.5f));
                target.FillRoundedRectangle(pill, headerAccent);
            }

            if (timelineTextFormat_ && headerTitleBrush) {
                const auto prevAlign = timelineTextFormat_->GetTextAlignment();
                const auto prevPara = timelineTextFormat_->GetParagraphAlignment();
                timelineTextFormat_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                timelineTextFormat_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

                const wchar_t* titleStr = L"历史记录";
                target.DrawTextW(titleStr, static_cast<UINT32>(wcslen(titleStr)), timelineTextFormat_,
                    D2D1::RectF(headerBox.left + UiF(18.0f), headerBox.top, headerBox.right - UiF(40.0f), headerBox.bottom),
                    headerTitleBrush, D2D1_DRAW_TEXT_OPTIONS_CLIP);

                // Right disclosure indicator
                if (headerMuted && headerBox.right - headerBox.left >= UiF(40.0f) &&
                    headerBox.bottom - headerBox.top >= UiF(12.0f)) {
                    const float cx = headerBox.right - UiF(20.0f);
                    const float cy = (headerBox.top + headerBox.bottom) * 0.5f;
                    const float d = UiF(3.5f);
                    if (editorHistoryVisible_) {
                        target.DrawLine(D2D1::Point2F(cx - d, cy - d * 0.5f),
                            D2D1::Point2F(cx, cy + d * 0.5f), headerMuted, UiF(1.5f));
                        target.DrawLine(D2D1::Point2F(cx, cy + d * 0.5f),
                            D2D1::Point2F(cx + d, cy - d * 0.5f), headerMuted, UiF(1.5f));
                    } else {
                        target.DrawLine(D2D1::Point2F(cx - d * 0.5f, cy - d),
                            D2D1::Point2F(cx + d * 0.5f, cy), headerMuted, UiF(1.5f));
                        target.DrawLine(D2D1::Point2F(cx + d * 0.5f, cy),
                            D2D1::Point2F(cx - d * 0.5f, cy + d), headerMuted, UiF(1.5f));
                    }
                }

                timelineTextFormat_->SetTextAlignment(prevAlign);
                timelineTextFormat_->SetParagraphAlignment(prevPara);
            }

            SafeRelease(headerMuted);
            SafeRelease(headerAccent);
            SafeRelease(headerTitleBrush);
            SafeRelease(headerBorder);
            SafeRelease(headerBg);
        }

        if (!timelineTextFormat_ || panel.right <= panel.left || panel.bottom <= panel.top) return;

        const auto history = editWorkspaceRuntime_.Session().History();
        if (updateHistoryTail) {
            FollowEditorHistoryTailIfAdded(history.empty() ? 0u : history.back().historyNodeId,
                history.size(), panel);
        }
        editHistoryScrollOffset_ = std::clamp(editHistoryScrollOffset_, 0.0f,
            EditHistoryMaximumScroll(panel, history.size()));

        const float listLeft = panel.left + UiF(14.0f);
        const float listRight = std::max(listLeft, panel.right - UiF(kEditorScrollbarReserveDip));
        const D2D1_RECT_F listBox = D2D1::RectF(listLeft, panel.top + UiF(2.0f),
            listRight, panel.bottom - UiF(4.0f));

        // Draw outer card container for history list
        ID2D1SolidColorBrush* cardBg = acquireBrush(PaletteColor(fasticc::UiPalette::kSurfaceCard));
        ID2D1SolidColorBrush* cardBorder = acquireBrush(PaletteColor(fasticc::UiPalette::kDivider));
        if (cardBg) target.FillRoundedRectangle(D2D1::RoundedRect(listBox, UiF(8.0f), UiF(8.0f)), cardBg);
        if (cardBorder) target.DrawRoundedRectangle(D2D1::RoundedRect(listBox, UiF(8.0f), UiF(8.0f)), cardBorder, 1.0f);
        SafeRelease(cardBorder);
        SafeRelease(cardBg);

        ID2D1SolidColorBrush* titleBrush = acquireBrush(PaletteColor(fasticc::UiPalette::kTextPrimary));
        ID2D1SolidColorBrush* futureBrush = acquireBrush(PaletteColor(fasticc::UiPalette::kTextSecondary));
        ID2D1SolidColorBrush* activeBgBrush = acquireBrush(PaletteColor(fasticc::UiPalette::kBrandLightFill));
        ID2D1SolidColorBrush* activeBorderBrush = acquireBrush(PaletteColor(fasticc::UiPalette::kBrandLightBorder));
        ID2D1SolidColorBrush* activePillBrush = acquireBrush(PaletteColor(fasticc::UiPalette::kBrandAccent));
        ID2D1SolidColorBrush* activeTextBrush = acquireBrush(PaletteColor(fasticc::UiPalette::kBrandLightText));
        ID2D1SolidColorBrush* hoverBgBrush = acquireBrush(PaletteColor(fasticc::UiPalette::kBrandHoverFill));
        ID2D1SolidColorBrush* dotBrush = acquireBrush(PaletteColor(fasticc::UiPalette::kControlBorder));

        const DWRITE_TEXT_ALIGNMENT oldAlignment = timelineTextFormat_->GetTextAlignment();
        const DWRITE_PARAGRAPH_ALIGNMENT oldParagraph = timelineTextFormat_->GetParagraphAlignment();
        timelineTextFormat_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        timelineTextFormat_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

        // Clip items strictly within the inner bounds of listBox
        const D2D1_RECT_F innerClip = D2D1::RectF(listBox.left + UiF(2.0f), listBox.top + UiF(2.0f),
            listBox.right - UiF(2.0f), listBox.bottom - UiF(2.0f));
        target.PushAxisAlignedClip(innerClip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

        const std::size_t current = editWorkspaceRuntime_.Session().CurrentHistoryIndex();
        for (std::size_t i = 0u; i < history.size(); ++i) {
            const float top = listBox.top + UiF(4.0f) + static_cast<float>(i) * UiF(30.0f) - editHistoryScrollOffset_;
            const D2D1_RECT_F row = D2D1::RectF(listBox.left + UiF(4.0f), top, listBox.right - UiF(4.0f), top + UiF(26.0f));
            if (row.bottom < innerClip.top || row.top > innerClip.bottom) continue;

            const bool isCurrent = (i == current);
            const bool isFuture = (i > current);
            const bool isHovered = (static_cast<int>(i) == editHistoryHoverIndex_);

            if (isCurrent) {
                if (activeBgBrush) {
                    target.FillRoundedRectangle(D2D1::RoundedRect(row, UiF(6.0f), UiF(6.0f)), activeBgBrush);
                }
                if (activeBorderBrush) {
                    target.DrawRoundedRectangle(D2D1::RoundedRect(row, UiF(6.0f), UiF(6.0f)), activeBorderBrush, 1.0f);
                }
            } else {
                if (isHovered && hoverBgBrush) {
                    target.FillRoundedRectangle(D2D1::RoundedRect(row, UiF(6.0f), UiF(6.0f)), hoverBgBrush);
                }
                if (dotBrush) {
                    // Small indicator bullet for non-current entries
                    const float dotY = (row.top + row.bottom) * 0.5f;
                    const float dotX = row.left + UiF(8.0f);
                    target.FillEllipse(D2D1::Ellipse(D2D1::Point2F(dotX, dotY), UiF(2.0f), UiF(2.0f)), dotBrush);
                }
            }

            const std::wstring label = (history[i].label.empty() ? L"编辑操作" : history[i].label);
            ID2D1Brush* brush = isCurrent ? (activeTextBrush ? activeTextBrush : titleBrush) :
                                (isHovered || !isFuture ? titleBrush : futureBrush);
            if (brush) {
                const float textLeft = row.left + (isCurrent ? UiF(14.0f) : UiF(16.0f));
                const D2D1_RECT_F textRect = D2D1::RectF(textLeft, row.top, row.right - UiF(6.0f), row.bottom);
                IDWriteTextLayout* labelLayout = nullptr;
                if (dwriteFactory_ && textRect.right > textRect.left &&
                    SUCCEEDED(dwriteFactory_->CreateTextLayout(label.c_str(), static_cast<UINT32>(label.size()),
                        timelineTextFormat_, textRect.right - textRect.left, textRect.bottom - textRect.top,
                        &labelLayout)) && labelLayout) {
                    labelLayout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                    labelLayout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                    if (timelineEllipsisSign_) {
                        const DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0u, 0u};
                        labelLayout->SetTrimming(&trimming, timelineEllipsisSign_);
                    }
                    target.DrawTextLayout(D2D1::Point2F(textRect.left, textRect.top), labelLayout,
                        brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                } else if (textRect.right > textRect.left) {
                    target.DrawTextW(label.c_str(), static_cast<UINT32>(label.size()), timelineTextFormat_,
                        textRect, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                }
                SafeRelease(labelLayout);
            }
        }

        target.PopAxisAlignedClip();
        timelineTextFormat_->SetTextAlignment(oldAlignment);
        timelineTextFormat_->SetParagraphAlignment(oldParagraph);

        SafeRelease(dotBrush);
        SafeRelease(hoverBgBrush);
        SafeRelease(activeTextBrush);
        SafeRelease(activePillBrush);
        SafeRelease(activeBorderBrush);
        SafeRelease(activeBgBrush);
        SafeRelease(futureBrush);
        SafeRelease(titleBrush);
    }

    void DrawToolbarSnapshotBitmap(ID2D1Bitmap* snapshot, const D2D1_RECT_F& panel) {
        if (!renderTarget_ || !snapshot || panel.right <= panel.left || panel.bottom <= panel.top) return;
        const D2D1_SIZE_U snapSize = snapshot->GetPixelSize();
        const float targetW = panel.right - panel.left;
        const float targetH = panel.bottom - panel.top;
        const bool isOneToOne = std::fabs(targetW - static_cast<float>(snapSize.width)) < 0.75f &&
            std::fabs(targetH - static_cast<float>(snapSize.height)) < 0.75f;
        const D2D1_RECT_F drawRect = isOneToOne
            ? D2D1::RectF(
                std::round(panel.left),
                std::round(panel.top),
                std::round(panel.left) + static_cast<float>(snapSize.width),
                std::round(panel.top) + static_cast<float>(snapSize.height))
            : panel;
        const D2D1_INTERPOLATION_MODE interpolation = isOneToOne
            ? D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR
            : D2D1_INTERPOLATION_MODE_LINEAR;
        const D2D1_ROUNDED_RECT roundedRect = D2D1::RoundedRect(
            drawRect,
            UiF(static_cast<float>(kToolbarPanelRadius)),
            UiF(static_cast<float>(kToolbarPanelRadius)));
        ID2D1RoundedRectangleGeometry* roundedGeometry = nullptr;
        if (d2dFactory_ && SUCCEEDED(d2dFactory_->CreateRoundedRectangleGeometry(roundedRect, &roundedGeometry)) && roundedGeometry) {
            if (!toolbarLayer_) renderTarget_->CreateLayer(nullptr, &toolbarLayer_);
            if (toolbarLayer_) {
                renderTarget_->PushLayer(
                    D2D1::LayerParameters(drawRect, roundedGeometry, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE),
                    toolbarLayer_);
                DrawBitmapScaled(snapshot, drawRect, 1.0f, interpolation);
                renderTarget_->PopLayer();
            } else {
                renderTarget_->PushAxisAlignedClip(drawRect, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                DrawBitmapScaled(snapshot, drawRect, 1.0f, interpolation);
                renderTarget_->PopAxisAlignedClip();
            }
            SafeRelease(roundedGeometry);
        } else {
            renderTarget_->PushAxisAlignedClip(drawRect, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            DrawBitmapScaled(snapshot, drawRect, 1.0f, interpolation);
            renderTarget_->PopAxisAlignedClip();
        }
    }

    bool ToolbarChildClientRect(HWND control, RECT* out,
        const std::vector<HWND>* snapshotControls = nullptr) const noexcept {
        if (!control || !out || !hwnd_ || !IsWindow(control)) return false;
        if (snapshotControls) {
            if (std::find(snapshotControls->begin(), snapshotControls->end(), control) == snapshotControls->end()) return false;
        } else if (!IsWindowVisible(control)) {
            return false;
        }
        if (!GetWindowRect(control, out)) return false;
        MapWindowPoints(nullptr, hwnd_, reinterpret_cast<POINT*>(out), 2);
        return out->right > out->left && out->bottom > out->top;
    }

    template<class PaintBoxFn, class PaintDividerFn>
    void VisitToolbarDecorations(
        const fasticc::ToolbarPresentationSpec& spec,
        PaintBoxFn&& paintBox,
        PaintDividerFn&& paintDivider,
        const std::vector<HWND>* snapshotControls = nullptr) const {
        const auto computeGroup = [&](std::initializer_list<HWND> controls, int padX, int padY, RECT* out) {
            bool any = false;
            RECT bounds{};
            for (HWND c : controls) {
                RECT r{};
                if (!ToolbarChildClientRect(c, &r)) continue;
                if (!any) { bounds = r; any = true; }
                else {
                    bounds.left = std::min(bounds.left, r.left);
                    bounds.top = std::min(bounds.top, r.top);
                    bounds.right = std::max(bounds.right, r.right);
                    bounds.bottom = std::max(bounds.bottom, r.bottom);
                }
            }
            if (!any) return false;
            bounds.left -= padX;
            bounds.top -= padY;
            bounds.right += padX;
            bounds.bottom += padY;
            *out = bounds;
            return true;
        };
        const int segPad = Ui(3);
        const int editPad = Ui(2);
        const HWND focused = GetFocus();
        const auto paintGroupDivider = [&](const RECT& leftRc, const RECT& rightRc, int divH, int minGapPx) {
            if (rightRc.left <= leftRc.right + minGapPx) return;
            if (std::abs((leftRc.top + leftRc.bottom) - (rightRc.top + rightRc.bottom)) > Ui(6)) return;
            const int divW = std::max(1, Ui(1));
            const int divX = (leftRc.right + rightRc.left - divW) / 2;
            const int cy = (leftRc.top + leftRc.bottom + rightRc.top + rightRc.bottom) / 4;
            paintDivider(RECT{divX, cy - divH / 2, divX + divW, cy - divH / 2 + divH});
        };
        const auto paintDividerBetweenControls = [&](HWND leftControl, HWND rightControl,
                int divH = -1, int minGapPx = -1) {
            RECT leftRc{}, rightRc{};
            if (ToolbarChildClientRect(leftControl, &leftRc, snapshotControls) &&
                ToolbarChildClientRect(rightControl, &rightRc, snapshotControls)) {
                paintGroupDivider(leftRc, rightRc,
                    divH > 0 ? divH : Ui(18),
                    minGapPx >= 0 ? minGapPx : Ui(4));
            }
        };
        if (spec.mode == fasticc::ToolbarLayoutMode::Collage) {
            RECT modeBox{};
            if (computeGroup({collageSmartButton_, collageGridButton_, collageLongButton_, collageWideButton_},
                    segPad, segPad, &modeBox)) {
                paintBox(modeBox, UiF(7.0f), qiewer::editorshell::kGroupBg, false, 0);
            }
            RECT outBox{};
            if (computeGroup({collageOutputWidthEdit_, collageOutputHeightEdit_}, editPad, editPad, &outBox)) {
                const bool boxFocused = focused && (focused == collageOutputWidthEdit_ || focused == collageOutputHeightEdit_);
                paintBox(outBox, UiF(6.0f), RGB(255, 255, 255), true,
                    boxFocused ? qiewer::editorshell::kToolAccent : qiewer::editorshell::kControlBorder);
            }
            if (collageSession_.Style().kind == fasticc::CollageLayoutKind::Grid) {
                RECT gridBox{};
                if (computeGroup({collageRowsEdit_, collageColsEdit_}, editPad, editPad, &gridBox)) {
                    const bool boxFocused = focused && (focused == collageRowsEdit_ || focused == collageColsEdit_);
                    paintBox(gridBox, UiF(6.0f), RGB(255, 255, 255), true,
                        boxFocused ? qiewer::editorshell::kToolAccent : qiewer::editorshell::kControlBorder);
                }
            }
            paintDividerBetweenControls(collageBackgroundButton_, collageUndoButton_, Ui(20), Ui(2));
        } else if (spec.mode == fasticc::ToolbarLayoutMode::Split) {
            RECT modeBox{};
            if (computeGroup({splitLongButton_, splitWideButton_, splitGridButton_}, segPad, segPad, &modeBox)) {
                paintBox(modeBox, UiF(7.0f), qiewer::editorshell::kGroupBg, false, 0);
            }
            RECT dimBox{};
            const bool hasDimBox = computeGroup({splitRowsEdit_, splitColsEdit_}, editPad, editPad, &dimBox);
            if (hasDimBox) {
                const bool boxFocused = focused && (focused == splitRowsEdit_ || focused == splitColsEdit_);
                paintBox(dimBox, UiF(6.0f), RGB(255, 255, 255), true,
                    boxFocused ? qiewer::editorshell::kToolAccent : qiewer::editorshell::kControlBorder);
            }
            RECT actionRc{};
            if (hasDimBox &&
                (ToolbarChildClientRect(splitRedetectButton_, &actionRc) ||
                 ToolbarChildClientRect(splitUndoButton_, &actionRc))) {
                paintGroupDivider(dimBox, actionRc, Ui(18), Ui(4));
            }
        } else if (spec.mode == fasticc::ToolbarLayoutMode::Normal) {
            paintDividerBetweenControls(settingsButton_, sequenceButton_, Ui(18), Ui(1));
            paintDividerBetweenControls(saveButton_, buttons_[0], Ui(18), Ui(1));
            paintDividerBetweenControls(buttons_[1], buttons_[2], Ui(18), Ui(1));
            paintDividerBetweenControls(buttons_[3], operationsButton_, Ui(18), Ui(1));
        } else if (spec.mode == fasticc::ToolbarLayoutMode::Compare) {
            RECT layoutBox{};
            if (computeGroup({compareLayoutTwoVerticalButton_, compareLayoutTwoHorizontalButton_,
                    compareLayoutThreeColumnsButton_, compareLayoutFourGridButton_}, segPad, segPad, &layoutBox)) {
                paintBox(layoutBox, UiF(7.0f), qiewer::editorshell::kGroupBg, false, 0);
            }
            paintDividerBetweenControls(compareExitButton_, compareLayoutSingleFlipButton_);
            paintDividerBetweenControls(compareLayoutFourGridButton_, compareSyncButton_);
            paintDividerBetweenControls(compareFollowButton_, thumbnailListButton_);
        } else if (spec.mode == fasticc::ToolbarLayoutMode::PdfReading) {
            paintDividerBetweenControls(pdfZoomRatioButton_, pdfSpreadButton_);
            paintDividerBetweenControls(pdfSearchButton_, pdfOcrButton_);
        } else if (spec.mode == fasticc::ToolbarLayoutMode::PdfPageSelection) {
            paintDividerBetweenControls(pdfSelectionCancelButton_, pdfSelectionExportAllButton_);
            paintDividerBetweenControls(pdfSelectionExportSelectedButton_, pdfSendPhotoshopButton_);
        } else if (spec.mode == fasticc::ToolbarLayoutMode::Sequence) {
            paintDividerBetweenControls(openButton_, buttons_[0]);
            paintDividerBetweenControls(buttons_[1], frameEdit_);
        } else if (spec.mode == fasticc::ToolbarLayoutMode::Chroma) {
            paintDividerBetweenControls(chromaExitButton_, chromaGlobalButton_);
            paintDividerBetweenControls(chromaSubtractButton_, chromaCancelSampleButton_);
        } else if (spec.mode == fasticc::ToolbarLayoutMode::Compression) {
            paintDividerBetweenControls(compressionCopyButton_, compressionCancelButton_);
        } else if (spec.mode == fasticc::ToolbarLayoutMode::Redact) {
            paintDividerBetweenControls(redactExitButton_, redactFillButton_);
            RECT leftRc{}, confirmRc{};
            if ((ToolbarChildClientRect(redactEraserSizeEdit_, &leftRc) ||
                 ToolbarChildClientRect(redactBrushButton_, &leftRc)) &&
                ToolbarChildClientRect(redactConfirmButton_, &confirmRc)) {
                paintGroupDivider(leftRc, confirmRc, Ui(18), Ui(4));
            }
        } else if (spec.mode == fasticc::ToolbarLayoutMode::Crop) {
            paintDividerBetweenControls(customCropCancelButton_, cropAspectButton_);
            paintDividerBetweenControls(cropPixelHeightEdit_, customCropConfirmButton_);
        } else if (spec.mode == fasticc::ToolbarLayoutMode::AdvancedPreview) {
            paintDividerBetweenControls(GetDlgItem(hwnd_, kButtonPreviewOpen), GetDlgItem(hwnd_, kButtonPrevious));
            paintDividerBetweenControls(GetDlgItem(hwnd_, kButtonNext), GetDlgItem(hwnd_, kButtonPreviewFit));
            paintDividerBetweenControls(GetDlgItem(hwnd_, kButtonPreviewReset), GetDlgItem(hwnd_, kButtonPreviewEnvironment));
            paintDividerBetweenControls(GetDlgItem(hwnd_, kButtonPreviewEnvironment), GetDlgItem(hwnd_, kButtonPreviewWireframe));
        }
    }

    void DrawToolbarDecorationsToGdi(HDC dc, int panelLeft, int panelTop,
        const std::vector<HWND>& controls) {
        if (!dc) return;
        const auto spec = BuildToolbarPresentationSpec();
        VisitToolbarDecorations(
            spec,
            [&](const RECT& clientRc, float radiusPx, COLORREF fill, bool drawBorder, COLORREF border) {
                RECT rc{
                    clientRc.left - panelLeft, clientRc.top - panelTop,
                    clientRc.right - panelLeft, clientRc.bottom - panelTop};
                roundRectSurfaceCache_.Paint(
                    dc, rc, radiusPx, qiewer::editorshell::kPanelColor,
                    true, fill, drawBorder, border, std::max(1.0f, UiF(1.0f)));
            },
            [&](const RECT& divClientRc) {
                RECT rc{
                    divClientRc.left - panelLeft, divClientRc.top - panelTop,
                    divClientRc.right - panelLeft, divClientRc.bottom - panelTop};
                HBRUSH brush = CreateSolidBrush(qiewer::editorshell::kDividerColor);
                FillRect(dc, &rc, brush);
                DeleteObject(brush);
            }, spec.mode == fasticc::ToolbarLayoutMode::Normal ? &controls : nullptr);
    }

    void DrawToolbarDecorationsD2D(const fasticc::ToolbarPresentationSpec& spec) {
        if (!renderTarget_) return;
        VisitToolbarDecorations(
            spec,
            [&](const RECT& clientRc, float radiusPx, COLORREF fill, bool drawBorder, COLORREF border) {
                const D2D1_RECT_F r = D2D1::RectF(
                    static_cast<float>(clientRc.left), static_cast<float>(clientRc.top),
                    static_cast<float>(clientRc.right), static_cast<float>(clientRc.bottom));
                const auto rr = D2D1::RoundedRect(r, radiusPx, radiusPx);
                ID2D1SolidColorBrush* fillBrush = GetCachedSolidColorBrush(D2D1::ColorF(
                    static_cast<float>(GetRValue(fill)) / 255.0f,
                    static_cast<float>(GetGValue(fill)) / 255.0f,
                    static_cast<float>(GetBValue(fill)) / 255.0f));
                if (fillBrush) {
                    renderTarget_->FillRoundedRectangle(rr, fillBrush);
                    SafeRelease(fillBrush);
                }
                if (drawBorder) {
                    ID2D1SolidColorBrush* borderBrush = GetCachedSolidColorBrush(D2D1::ColorF(
                        static_cast<float>(GetRValue(border)) / 255.0f,
                        static_cast<float>(GetGValue(border)) / 255.0f,
                        static_cast<float>(GetBValue(border)) / 255.0f));
                    if (borderBrush) {
                        renderTarget_->DrawRoundedRectangle(rr, borderBrush, std::max(1.0f, UiF(1.0f)));
                        SafeRelease(borderBrush);
                    }
                }
            },
            [&](const RECT& divClientRc) {
                const D2D1_RECT_F r = D2D1::RectF(
                    static_cast<float>(divClientRc.left), static_cast<float>(divClientRc.top),
                    static_cast<float>(divClientRc.right), static_cast<float>(divClientRc.bottom));
                ID2D1SolidColorBrush* divBrush = GetCachedSolidColorBrush(D2D1::ColorF(
                    fasticc::UiPalette::kDivider.Rf(),
                    fasticc::UiPalette::kDivider.Gf(),
                    fasticc::UiPalette::kDivider.Bf()));
                if (divBrush) {
                    renderTarget_->FillRectangle(r, divBrush);
                    SafeRelease(divBrush);
                }
            });
    }

    void DrawToolbarBackground() {
        if (!renderTarget_ || toolbarSuppressedForLiveWindowResize_ ||
            PsdQuickEditActive() || AiElementEditActive() || ocrOverlay_.UsesSplitWorkspace()) {
            return;
        }
        if (EditorInspectorSurfaceVisible() && editWorkspacePresentationReady_) return;
        const auto toolbarSpec = BuildToolbarPresentationSpec();
        if (toolbarSpec.hidden && !toolbarAutoHideAnimating_ &&
            toolbarContentTransitionPhase_ == ToolbarContentTransitionPhase::None) {
            return;
        }
        if (ToolbarUsesLayeredAnimationOverlay() &&
            !(editWorkspaceRuntime_.Active() && !editWorkspacePresentationReady_)) {
            return;
        }
        const D2D1_RECT_F panel = ToolbarPanelRect();
        DrawSharedPanelChrome(panel, fasticc::UiPanelChromeVariant::Toolbar);
        if (editWorkspaceRuntime_.Active() && !editWorkspacePresentationReady_ && toolbarAnimationBitmap_) {
            // Presentation barrier: keep the last complete browse toolbar visible
            // until every editor child HWND has final geometry/state.
            DrawToolbarSnapshotBitmap(toolbarAnimationBitmap_, panel);
        } else if (toolbarAutoHideAnimating_ && toolbarAnimationBitmap_) {
            DrawToolbarSnapshotBitmap(toolbarAnimationBitmap_, panel);
        } else if (!toolbarSpec.hidden) {
            DrawToolbarDecorationsD2D(toolbarSpec);
        }
    }

    void ShowToast(const std::wstring& text, fasticc::UiToastKind kind = fasticc::UiToastKind::Status) {
        ClearColorSamplerCopyFeedback();
        ClearEditorSaveFeedback();
        toastText_ = text;
        toastKind_ = kind;
        ReleaseToastTextLayoutCache();
        KillTimer(hwnd_, kToastTimerId);
        if (!toastText_.empty()) {
            toastStartedAt_ = UiMotionNowMs();
            toastDurationMs_ = std::max<UINT>(420u, fasticc::ToastDurationMs(kind));
            toastActive_ = true;
            RefreshUiFeedbackTicker();
            constexpr UINT kFadeOutWakeLeadMs = 16u;
            const UINT fadeOutThresholdMs = fasticc::UiToastStyle::fadeInDurationMs +
                fasticc::UiToastStyle::fadeOutDurationMs + kFadeOutWakeLeadMs + 32u;
            const UINT timerDelayMs = (settings_.uiAnimations && toastDurationMs_ > fadeOutThresholdMs)
                ? (toastDurationMs_ - fasticc::UiToastStyle::fadeOutDurationMs - kFadeOutWakeLeadMs)
                : toastDurationMs_;
            if (SetTimer(hwnd_, kToastTimerId, timerDelayMs, nullptr) == 0u) {
                // Never leave a notification permanently painted if the expiry timer
                // cannot be created. The operation itself has already completed.
                toastText_.clear();
                toastActive_ = false;
            }
        } else {
            toastActive_ = false;
        }
        InvalidateImageViewport();
    }

    void ShowActionToast(const std::wstring& text) {
        if (text.empty()) return;
        ShowToast(text, fasticc::UiToastKind::ActionSuccess);
    }

    void ClearEditorSaveFeedback() {
        if (!editorSaveFeedbackButton_) return;
        InvalidateRect(editorSaveFeedbackButton_, nullptr, FALSE);
        editorSaveFeedbackButton_ = nullptr;
        editorSaveFeedbackSource_.clear();
    }

    D2D1_RECT_F DrawToastOverlay(const D2D1_RECT_F& statusRect,
                               const std::array<D2D1_RECT_F, 8>& localObstacles) {
        if (!renderTarget_ || !timelineTextFormat_ || !dwriteFactory_ || toastText_.empty()) return {};
        std::optional<fasticc::ScopedPerformanceStage> toastTiming;
        if (UiResourceProfilingEnabled()) toastTiming.emplace(fasticc::PerformanceStage::UiToast);
        using Style = fasticc::UiToastStyle;
        const RECT viewport = OverlaySafeViewportRect();
        const float maximumWidth = std::min(UiF(Style::maximumWidth),
            static_cast<float>(viewport.right - viewport.left) - UiF(24.0f));
        constexpr float contentInset = 2.0f * Style::horizontalPadding + Style::glyphExtent + Style::glyphGap;
        const float maxHeight = static_cast<float>(viewport.bottom - viewport.top) - UiF(16.0f);
        if (maximumWidth <= UiF(contentInset + 12.0f) || maxHeight < UiF(Style::minimumHeight)) return {};
        const float textMaxHeight = std::min(UiF(120.0f), maxHeight - UiF(2.0f * Style::verticalPadding));
        const UINT layoutDpi = currentDpi_ == 0u ? 96u : currentDpi_;
        if (!toastLayoutCache_.layout || toastLayoutCache_.text != toastText_ ||
            toastLayoutCache_.dpi != layoutDpi ||
            std::fabs(toastLayoutCache_.maximumWidth - maximumWidth) > 0.5f ||
            std::fabs(toastLayoutCache_.textMaxHeight - textMaxHeight) > 0.5f) {
            ReleaseToastTextLayoutCache();
            IDWriteTextLayout* created = nullptr;
            if (FAILED(dwriteFactory_->CreateTextLayout(
                    toastText_.c_str(), static_cast<UINT32>(toastText_.size()), timelineTextFormat_,
                    maximumWidth - UiF(contentInset), textMaxHeight, &created)) || !created) return {};
            created->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            created->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            created->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
            if (timelineEllipsisSign_) {
                const DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0u, 0u};
                created->SetTrimming(&trimming, timelineEllipsisSign_);
            }
            DWRITE_TEXT_METRICS metrics{};
            if (FAILED(created->GetMetrics(&metrics))) { SafeRelease(created); return {}; }
            const float measuredWidth = std::clamp(
                std::ceil(std::max(metrics.width, metrics.widthIncludingTrailingWhitespace) + UiF(contentInset)),
                std::min(UiF(Style::minimumWidth), maximumWidth), maximumWidth);
            const float measuredTextHeight = std::min(metrics.height, textMaxHeight);
            const float measuredHeight = std::max(UiF(Style::minimumHeight),
                measuredTextHeight + UiF(2.0f * Style::verticalPadding));
            created->SetMaxWidth(std::max(UiF(1.0f), measuredWidth - UiF(contentInset)));
            created->SetMaxHeight(std::max(UiF(1.0f), measuredTextHeight));
            toastLayoutCache_.text = toastText_;
            toastLayoutCache_.maximumWidth = maximumWidth;
            toastLayoutCache_.textMaxHeight = textMaxHeight;
            toastLayoutCache_.dpi = layoutDpi;
            toastLayoutCache_.layout = created;
            toastLayoutCache_.width = measuredWidth;
            toastLayoutCache_.textHeight = measuredTextHeight;
            toastLayoutCache_.height = measuredHeight;
        }
        IDWriteTextLayout* layout = toastLayoutCache_.layout;
        const float width = toastLayoutCache_.width;
        const float textHeight = toastLayoutCache_.textHeight;
        const float height = toastLayoutCache_.height;
        const float centerX = static_cast<float>(viewport.left + viewport.right) * 0.5f;
        float bottom = static_cast<float>(viewport.bottom) - UiF(Style::bottomMargin);
        // Keep bottom toast placement stable. The version display is top-anchored
        // and therefore does not participate in this bottom stacking lane.
        bottom = std::max(
            static_cast<float>(viewport.top) + height + UiF(8.0f), bottom);

        // Toast lifetime is independent from motion. With UI animations disabled,
        // render the stable final card and let the expiry timer remove it.
        const auto frame = fasticc::ToastFrame(UiMotionNowMs() - toastStartedAt_,
            toastDurationMs_, settings_.uiAnimations);
        const float opacity = Style::backgroundAlpha * frame.opacity;
        bottom -= UiF(frame.slideDip);

        const D2D1_RECT_F viewportBounds = D2D1::RectF(static_cast<float>(viewport.left),
            static_cast<float>(viewport.top), static_cast<float>(viewport.right), static_cast<float>(viewport.bottom));
        const D2D1_RECT_F rect = KeepMetadataHudClearOfPersistentOverlays(D2D1::RectF(
            centerX - width * 0.5f, bottom - height,
            centerX + width * 0.5f, bottom), viewportBounds, true, statusRect, localObstacles);
        ID2D1SolidColorBrush* background = GetCachedSolidColorBrushWithOpacity(
            D2D1::ColorF(Style::backgroundGray, Style::backgroundGray, Style::backgroundGray, 1.0f), opacity);
        ID2D1SolidColorBrush* text = GetCachedSolidColorBrushWithOpacity(
            D2D1::ColorF(Style::textColor.Rf(), Style::textColor.Gf(), Style::textColor.Bf(), 1.0f),
            frame.opacity * Style::textAlpha);
        if (background) renderTarget_->FillRoundedRectangle(
            D2D1::RoundedRect(rect, UiF(Style::radius), UiF(Style::radius)), background);
        const auto borderColor = Style::borderColor;
        ID2D1SolidColorBrush* border = GetCachedSolidColorBrushWithOpacity(
            D2D1::ColorF(borderColor.Rf(), borderColor.Gf(), borderColor.Bf(), 1.0f), frame.opacity);
        if (border) {
            const float stroke = UiF(Style::borderWidth);
            const float inset = stroke * 0.5f;
            const auto outline = D2D1::RectF(rect.left + inset, rect.top + inset,
                rect.right - inset, rect.bottom - inset);
            renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(outline,
                UiF(Style::radius), UiF(Style::radius)), border, stroke);
            SafeRelease(border);
        }
        const auto accentColor = Style::Accent(toastKind_);
        ID2D1SolidColorBrush* accent = GetCachedSolidColorBrushWithOpacity(
            D2D1::ColorF(accentColor.Rf(), accentColor.Gf(), accentColor.Bf(), 1.0f), frame.opacity);
        if (accent) {
            fasticc::DrawToastStatusGlyph(renderTarget_, accent, toastKind_,
                D2D1::Point2F(rect.left + UiF(Style::horizontalPadding + Style::glyphExtent * 0.5f),
                    (rect.top + rect.bottom) * 0.5f), UiF(Style::glyphExtent));
            SafeRelease(accent);
        }
        if (text) {
            const auto prevAa = renderTarget_->GetTextAntialiasMode();
            renderTarget_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
            renderTarget_->DrawTextLayout(
                D2D1::Point2F(rect.left + UiF(Style::horizontalPadding + Style::glyphExtent + Style::glyphGap),
                    rect.top + std::max(0.0f, (height - textHeight) * 0.5f)),
                layout, text, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            renderTarget_->SetTextAntialiasMode(prevAa);
        }
        SafeRelease(text);
        SafeRelease(background);
        return rect;
    }







    void ArmModeGuidanceExpiryTimer() {
        KillTimer(hwnd_, kModeGuidanceExpiryTimerId);
    }

    void SyncModeGuidanceTooltipActivation() {
        const bool suppress = modeGuidancePopupOpen_ || modeGuidancePopupAnimating_;
        if (suppress) {
            // Cancel both delayed producers as well as an already displayed native tip.
            // Closing animation still owns the help surface; re-enable only after it ends.
            ClearThumbnailFilenameTooltip();
            HideOperationReasonTooltip();
            if (tooltipWindow_) SendMessageW(tooltipWindow_, TTM_POP, 0, 0);
        }
        if (tooltipWindow_) SendMessageW(tooltipWindow_, TTM_ACTIVATE, !suppress, 0);
    }

    void ActivateModeGuidance() {
        modeGuidanceStartedAt_ = 1u;
        modeGuidancePopupOpen_ = false;
        modeGuidancePopupAnimating_ = false;
        SyncModeGuidanceTooltipActivation();
        modeGuidancePopupAnimationFrom_ = 0.0f;
        modeGuidancePopupAnimationStartedAt_ = 0u;
        ArmModeGuidanceExpiryTimer();
        RefreshUiFeedbackTicker();
        InvalidateImageViewport();
    }

    void CloseModeGuidancePopup() {
        if (!modeGuidancePopupOpen_) return;
        const bool instantOverModel3D =
            advancedPreviewHost_.ActiveMode() == qiewer::preview::AdvancedPreviewMode::Model3D;
        const float progress = ModeGuidancePopupProgress();
        modeGuidancePopupOpen_ = false;
        modeGuidancePopupAnimationFrom_ = progress;
        modeGuidancePopupAnimationStartedAt_ =
            (settings_.uiAnimations && !instantOverModel3D) ? UiMotionNowMs() : 0u;
        modeGuidancePopupAnimating_ = settings_.uiAnimations && !instantOverModel3D;
        if (!modeGuidancePopupAnimating_) modeGuidancePopupRect_ = D2D1::RectF();
        SyncModeGuidanceTooltipActivation();
        SyncAdvancedPreviewToolbarOcclusion();
        UpdateToolbarAutoHideFromCursor();
        RefreshUiFeedbackTicker();
        InvalidateImageViewport();
    }

    float ModeGuidancePopupProgress() const noexcept {
        const float target = modeGuidancePopupOpen_ ? 1.0f : 0.0f;
        if (!settings_.uiAnimations || !modeGuidancePopupAnimating_ ||
            modeGuidancePopupAnimationStartedAt_ == 0u) return target;
        const float t = std::clamp(
            static_cast<float>(UiMotionNowMs() - modeGuidancePopupAnimationStartedAt_) /
                static_cast<float>(kModeGuidancePopupDurationMs),
            0.0f, 1.0f);
        return modeGuidancePopupAnimationFrom_ +
            (target - modeGuidancePopupAnimationFrom_) * EaseOutCubic(t);
    }

    bool IsDangerousActionClick(int x, int y) const {
        if (IsCropMode() || IsRedactMode() || IsChromaMode() || IsSplitMode() || IsCollageMode() ||
            editWorkspaceRuntime_.Active() || (workspaceMode_ == WorkspaceMode::CompressionCompare)) {
            return true;
        }
        if (ToolbarPanelContainsPoint(x, y)) {
            return true;
        }
        return false;
    }

    bool ModeGuidancePopupContainsPoint(int x, int y) const noexcept {
        return (modeGuidancePopupOpen_ || modeGuidancePopupAnimating_) &&
            modeGuidancePopupRect_.right > modeGuidancePopupRect_.left &&
            IsPointInsideRect(modeGuidancePopupRect_, static_cast<float>(x), static_cast<float>(y));
    }

    void ScrollModeGuidancePopup(int delta) {
        if (modeGuidanceScrollMaximum_ <= 0.0f) return;
        modeGuidanceScrollOffset_ = std::clamp(modeGuidanceScrollOffset_ -
            static_cast<float>(delta) / static_cast<float>(WHEEL_DELTA) * UiF(42.0f),
            0.0f, modeGuidanceScrollMaximum_);
        InvalidateImageViewport();
    }

    bool HandleModeGuidanceClick(int x, int y, bool toggleTrigger = true) {
        if (GetCapture() == hwnd_ &&
            (modeGuidanceConsumedMainMouseDown_ || modeGuidanceConsumedRightMouseDown_)) return true;
        if (fasticc::IsPointerInteractionActive(pointerInteractionOwner_) ||
            (GetCapture() && GetCapture() != modeHelpButton_)) {
            return false; // The current drag/capture owner has priority over help.
        }
        if (!settings_.showModeHelpButton) {
            CloseModeGuidancePopup();
            return false;
        }
        if (modeGuidanceTriggerRect_.right > modeGuidanceTriggerRect_.left &&
            IsPointInsideRect(modeGuidanceTriggerRect_, static_cast<float>(x), static_cast<float>(y))) {
            if (!toggleTrigger) return true;
            const bool instantOverModel3D =
                advancedPreviewHost_.ActiveMode() == qiewer::preview::AdvancedPreviewMode::Model3D;
            const float current = ModeGuidancePopupProgress();
            modeGuidancePopupOpen_ = !modeGuidancePopupOpen_;
            if (modeGuidancePopupOpen_) {
                modeGuidanceScrollOffset_ = 0.0f;
                if (onboardingTipActive_) {
                    onboardingTipActive_ = false;
                    onboardingTipCardRect_ = onboardingTipAckRect_ = D2D1::RectF();
                    onboardingTipAckHovered_ = false;
                    onboardingTipSuppressDuringF1_ = true;
                }
            } else {
                onboardingTipSuppressDuringF1_ = false;
            }
            modeGuidancePopupAnimationFrom_ = current;
            modeGuidancePopupAnimationStartedAt_ =
                (settings_.uiAnimations && !instantOverModel3D) ? UiMotionNowMs() : 0u;
            modeGuidancePopupAnimating_ = settings_.uiAnimations && !instantOverModel3D;
            if (!modeGuidancePopupOpen_ && !modeGuidancePopupAnimating_) {
                modeGuidancePopupRect_ = D2D1::RectF();
            }
            SyncModeGuidanceTooltipActivation();
            // For Model3D, closing removes the child cutout immediately; opening
            // waits until Paint() has presented the opaque card to avoid flashing
            // the black parent backdrop first.
            if (!instantOverModel3D || !modeGuidancePopupOpen_) {
                SyncAdvancedPreviewToolbarOcclusion();
            }
            UpdateToolbarAutoHideFromCursor();
            RefreshUiFeedbackTicker();
            InvalidateImageViewport();
            return true;
        }
        if ((modeGuidancePopupOpen_ || modeGuidancePopupAnimating_) &&
            modeGuidancePopupRect_.right > modeGuidancePopupRect_.left &&
            IsPointInsideRect(modeGuidancePopupRect_, static_cast<float>(x), static_cast<float>(y))) {
            return true;
        }
        if (modeGuidancePopupOpen_ || modeGuidancePopupAnimating_) {
            // The closing visual still occupies an input surface. Prevent a
            // pointer press from reaching Save/Confirm/navigation until that
            // surface has fully faded and released its input lease.
            const bool fading = modeGuidancePopupAnimating_;
            CloseModeGuidancePopup();
            return fading || IsDangerousActionClick(x, y);
        }
        return false;
    }

    std::wstring ModeGuidanceShortcutLabel(std::uint16_t binding) const {
        return fasticc::FormatShortcutBinding(binding);
    }

    std::wstring ModeGuidanceBoundAction(
        fasticc::ShortcutAction action, fasticc::ShortcutContext context) const {
        if (!fasticc::ShortcutActionAllowed(action, context)) return {};
        for (const auto& definition : fasticc::kShortcutDefinitions) {
            if (definition.action != action) continue;
            const auto binding = settings_.*definition.member;
            if (fasticc::ResolveConfiguredShortcut(settings_, binding, context) != action) return {};
            return ModeGuidanceShortcutLabel(binding);
        }
        return {};
    }

    void HideModeGuidanceHelpControl() {
        // A hidden toolbar button must not retain keyboard focus when the mode,
        // user preference or editor rail changes while help is selected.
        if (modeHelpButton_ && GetFocus() == modeHelpButton_) SetFocus(hwnd_);
        SetControlVisibleIfChanged(modeHelpButton_, false);
        modeGuidanceScrollOffset_ = modeGuidanceScrollMaximum_ = 0.0f;
    }

    bool ModeGuidancePopupAvailable() const {
        // External editors and OCR have their own F1 help; interactive 3D
        // shares the standard toolbar help button and guidance popup.
        const bool isModel3D =
            advancedPreviewHost_.ActiveMode() == qiewer::preview::AdvancedPreviewMode::Model3D ||
            CurrentBrowseContentIsModel() || startupDirectModelEntryPending_;
        return settings_.showModeHelpButton && !AiElementEditActive() && !PsdQuickEditActive() &&
            !ocrOverlay_.UsesSplitWorkspace() &&
            (isModel3D || (ActiveWorkspaceSurface() != WorkspaceSurface::AdvancedPreview &&
                           !advancedPreviewHost_.AdvancedActive())) &&
            (!editWorkspaceRuntime_.Active() || FullEditorVisible());
    }

    int EditorRailButtonSize(const D2D1_RECT_F& rail) const {
        const int gap = Ui(static_cast<int>(kButtonGap));
        const int available = std::max(0, static_cast<int>(rail.bottom) -
            static_cast<int>(std::lround(rail.top + UiF(5.0f))) - Ui(8));
        return std::max(1, std::min(Ui(qiewer::editorshell::kToolButtonHeight), (available - 8 * gap) / 9));
    }

    D2D1_RECT_F EditorModeGuidanceControlRect(const D2D1_RECT_F& rail) const {
        const int toolButtonH = EditorRailButtonSize(rail);
        const int gap = Ui(static_cast<int>(kButtonGap));
        const int railX = static_cast<int>(std::lround(rail.left + UiF(6.0f)));
        const int railWidth = std::max(Ui(24), static_cast<int>(std::lround((rail.right - rail.left) - UiF(12.0f))));
        const int top = static_cast<int>(std::lround(rail.top + UiF(5.0f))) + 5 * (toolButtonH + gap);
        const int actionTop = static_cast<int>(rail.bottom) - Ui(8) - 4 * (toolButtonH + gap) + gap;
        if (toolButtonH <= 0 || top + toolButtonH + gap > actionTop) return D2D1::RectF();
        return D2D1::RectF(
            static_cast<float>(railX),
            static_cast<float>(top),
            static_cast<float>(railX + railWidth),
            static_cast<float>(top + toolButtonH));
    }

    struct ModeGuidanceEntry {
        std::wstring label;
        std::wstring key;
    };

    struct ModeGuidanceSection {
        std::wstring heading;
        std::vector<ModeGuidanceEntry> items;
        std::vector<std::wstring> notes;
    };

    struct ModeGuidanceSpec {
        std::wstring title;
        std::vector<ModeGuidanceSection> sections;
    };

    void AppendModeGuidanceViewportBindings(
        ModeGuidanceSection& section, fasticc::ShortcutContext context,
        const wchar_t* fitLabel = L"适应", const wchar_t* actualLabel = L"实际大小") const {
        const auto add = [&](fasticc::ShortcutAction action, const wchar_t* label) {
            const auto key = ModeGuidanceBoundAction(action, context);
            if (!key.empty()) section.items.push_back(ModeGuidanceEntry{label, key});
        };
        add(fasticc::ShortcutAction::Fit, fitLabel);
        add(fasticc::ShortcutAction::Actual, actualLabel);
        add(fasticc::ShortcutAction::ZoomIn, L"放大");
        add(fasticc::ShortcutAction::ZoomOut, L"缩小");
        add(fasticc::ShortcutAction::Fullscreen, L"全屏");
    }

    ModeGuidanceSpec BuildModeGuidanceSpec() const {
        ModeGuidanceSpec spec;
        const auto addAction = [this](ModeGuidanceSection& section,
                fasticc::ShortcutAction action, fasticc::ShortcutContext context,
                const wchar_t* label) {
            const auto key = ModeGuidanceBoundAction(action, context);
            if (!key.empty()) section.items.push_back(ModeGuidanceEntry{label, key});
        };

        if (IsCropMode()) {
            spec.title = L"裁剪";
            ModeGuidanceSection keys{L"快捷键"};
            addAction(keys, fasticc::ShortcutAction::Undo, fasticc::ShortcutContext::Edit, L"撤销选框");
            keys.items.push_back(ModeGuidanceEntry{L"确认裁剪", L"Enter / 双击"});
            keys.items.push_back(ModeGuidanceEntry{L"清除或退出", L"Esc"});
            spec.sections.push_back(std::move(keys));
            ModeGuidanceSection mouse{L"鼠标"};
            mouse.notes.push_back(L"拖动创建或调整选区，选框外拖动旋转；按住 Shift 吸附 15°");
            mouse.notes.push_back(L"裁剪框外按住 Ctrl + 滚轮快速切换常用比例");
            spec.sections.push_back(std::move(mouse));
        } else if (IsRedactMode()) {
            spec.title = L"打码";
            ModeGuidanceSection keys{L"快捷键"};
            addAction(keys, fasticc::ShortcutAction::Undo, fasticc::ShortcutContext::Edit, L"撤销笔画");
            keys.items.push_back(ModeGuidanceEntry{L"确认应用", L"Enter"});
            keys.items.push_back(ModeGuidanceEntry{L"退出", L"Esc"});
            spec.sections.push_back(std::move(keys));
            ModeGuidanceSection mouse{L"鼠标"};
            mouse.notes.push_back(L"选框、套索或画笔；画笔滚轮调大小；右键圈选快速打码");
            spec.sections.push_back(std::move(mouse));
        } else if (IsSplitMode()) {
            spec.title = L"分割";
            ModeGuidanceSection keys{L"操作与缩放"};
            const auto ctx = fasticc::ShortcutContext::Split;
            addAction(keys, fasticc::ShortcutAction::Delete, ctx, L"删除分割线");
            addAction(keys, fasticc::ShortcutAction::Undo, ctx, L"撤销");
            addAction(keys, fasticc::ShortcutAction::BlackWhitePreview, ctx, L"黑白预览");
            AppendModeGuidanceViewportBindings(keys, ctx);
            keys.items.push_back(ModeGuidanceEntry{L"导出结果", L"Enter"});
            keys.items.push_back(ModeGuidanceEntry{L"退出", L"Esc"});
            spec.sections.push_back(std::move(keys));
            ModeGuidanceSection mouse{L"鼠标"};
            mouse.notes.push_back(L"单击加线、拖动调整、右键删线");
            spec.sections.push_back(std::move(mouse));
        } else if (IsCollageMode()) {
            spec.title = L"拼合图片";
            ModeGuidanceSection keys{L"快捷键与操作"};
            keys.items.push_back(ModeGuidanceEntry{L"移除选中图片", L"Delete"});
            keys.items.push_back(ModeGuidanceEntry{L"调整选中顺序", L"← / →"});
            keys.items.push_back(ModeGuidanceEntry{L"粘贴剪贴板图片", L"Ctrl + V"});
            keys.items.push_back(ModeGuidanceEntry{L"撤销上一步", L"Ctrl + Z"});
            keys.items.push_back(ModeGuidanceEntry{L"适应窗口", L"0"});
            keys.items.push_back(ModeGuidanceEntry{L"导出结果", L"Enter"});
            keys.items.push_back(ModeGuidanceEntry{L"退出拼合", L"Esc"});
            spec.sections.push_back(std::move(keys));
            ModeGuidanceSection mouse{L"鼠标与拖放"};
            mouse.notes.push_back(L"「智能」模式可自动适配横竖混排；拖动内部切线微调比例；拖到另一格上交换位置；右键更多调整");
            spec.sections.push_back(std::move(mouse));
        } else if (IsChromaMode()) {
            spec.title = L"抠像";
            ModeGuidanceSection keys{L"操作与缩放"};
            const auto ctx = fasticc::ShortcutContext::Edit;
            addAction(keys, fasticc::ShortcutAction::Undo, ctx, L"撤销");
            const auto bwKey = ModeGuidanceShortcutLabel(settings_.shortcutBlackWhitePreview);
            if (!bwKey.empty()) keys.items.push_back(ModeGuidanceEntry{L"黑白预览", bwKey});
            AppendModeGuidanceViewportBindings(keys, ctx);
            keys.items.push_back(ModeGuidanceEntry{L"应用结果", L"Enter"});
            keys.items.push_back(ModeGuidanceEntry{L"撤销或退出", L"Esc"});
            spec.sections.push_back(std::move(keys));
            ModeGuidanceSection mouse{L"鼠标"};
            mouse.notes.push_back(L"单击取色，叠加移除或恢复");
            spec.sections.push_back(std::move(mouse));
        } else if (workspaceMode_ == WorkspaceMode::CompressionCompare) {
            // Compression review is deliberately a two-image, non-navigable
            // comparison. Its only inspection shortcut is the DifferencePreview hold.
            spec.title = L"压缩对比";
            ModeGuidanceSection keys{L"快捷键"};
            addAction(keys, fasticc::ShortcutAction::DifferencePreview,
                fasticc::ShortcutContext::Compare, L"按住查看差异热力图");
            if (keys.items.empty()) {
                keys.notes.push_back(L"未绑定差异预览快捷键");
            }
            keys.notes.push_back(L"先看体积变化与输出尺寸，确认按钮会说明替换原图或另存副本");
            spec.sections.push_back(std::move(keys));
        } else if (IsCompareVisualMode()) {
            spec.title = L"对比";
            const auto ctx = fasticc::ShortcutContext::Compare;
            ModeGuidanceSection inspect{L"对比与检查"};
            addAction(inspect, fasticc::ShortcutAction::DifferencePreview, ctx, L"按住差异热力图");
            addAction(inspect, fasticc::ShortcutAction::ColorSampler, ctx, L"同步取色");
            addAction(inspect, fasticc::ShortcutAction::BlackWhitePreview, ctx, L"黑白预览");
            addAction(inspect, fasticc::ShortcutAction::Paste, ctx, L"粘贴对比");
            addAction(inspect, fasticc::ShortcutAction::CompareGroupPrev, ctx, L"上一原图组");
            addAction(inspect, fasticc::ShortcutAction::CompareGroupNext, ctx, L"下一原图组");
            inspect.items.push_back(ModeGuidanceEntry{L"切换当前窗格", L"← / →"});
            inspect.items.push_back(ModeGuidanceEntry{L"退出对比", L"Esc"});
            spec.sections.push_back(std::move(inspect));
            ModeGuidanceSection view{L"视图与面板"};
            AppendModeGuidanceViewportBindings(view, ctx, L"适应当前窗格", L"实际大小");
            addAction(view, fasticc::ShortcutAction::ToggleThumbnailBrowser, ctx, L"缩略图墙");
            addAction(view, fasticc::ShortcutAction::ToggleFileDetails, ctx, L"文件信息");
            addAction(view, fasticc::ShortcutAction::ModeHelp, ctx, L"本模式帮助");
            view.notes.push_back(L"拖一栏到另一栏可交换位置；空栏双击缩略图加图；从文件夹拖图到画面边缘直接分屏");
            spec.sections.push_back(std::move(view));
        } else if (CurrentBrowseContentIsModel() || startupDirectModelEntryPending_ ||
                   advancedPreviewHost_.ActiveMode() == qiewer::preview::AdvancedPreviewMode::Model3D) {
            spec.title = L"3D 模型";
            const auto ctx = fasticc::ShortcutContext::Model3D;
            ModeGuidanceSection keys{L"视角与显示"};
            addAction(keys, fasticc::ShortcutAction::ModelRollHold, ctx, L"按住滚动视角");
            addAction(keys, fasticc::ShortcutAction::ModelResetRoll, ctx, L"重置旋转角度");
            addAction(keys, fasticc::ShortcutAction::Fit, ctx, L"复位视角");
            addAction(keys, fasticc::ShortcutAction::ZoomIn, ctx, L"拉近");
            addAction(keys, fasticc::ShortcutAction::ZoomOut, ctx, L"推远");
            addAction(keys, fasticc::ShortcutAction::ToggleFileDetails, ctx, L"文件信息");
            addAction(keys, fasticc::ShortcutAction::Fullscreen, ctx, L"全屏");
            keys.items.push_back(ModeGuidanceEntry{L"X 光透视", L"Alt+Z"});
            addAction(keys, fasticc::ShortcutAction::ModeHelp, ctx, L"本模式帮助");
            spec.sections.push_back(std::move(keys));
            ModeGuidanceSection presets{L"材质与环境"};
            presets.items.push_back(ModeGuidanceEntry{L"原始材质", L"Ctrl+1"});
            presets.items.push_back(ModeGuidanceEntry{L"灰模 / 白模", L"Ctrl+2 / Ctrl+3"});
            presets.items.push_back(ModeGuidanceEntry{L"金色 / 银色金属", L"Ctrl+4 / Ctrl+5"});
            presets.items.push_back(ModeGuidanceEntry{L"皮肤 / 粘土", L"Ctrl+6 / Ctrl+7"});
            presets.items.push_back(ModeGuidanceEntry{L"默认黑白 / 蓝天", L"1 / 2"});
            presets.items.push_back(ModeGuidanceEntry{L"夕阳 / 自定义环境", L"3 / 4"});
            spec.sections.push_back(std::move(presets));
            ModeGuidanceSection mouse{L"鼠标操作"};
            mouse.items.push_back(ModeGuidanceEntry{L"旋转镜头", L"左键拖动"});
            mouse.items.push_back(ModeGuidanceEntry{L"旋转灯光", L"Shift + 左键拖动"});
            mouse.items.push_back(ModeGuidanceEntry{L"平移 / 推拉镜头", L"中键拖动 / 滚轮"});
            mouse.items.push_back(ModeGuidanceEntry{L"调整镜头焦距", L"Ctrl + 滚轮"});
            mouse.notes.push_back(L"只读预览，不修改源文件");
            spec.sections.push_back(std::move(mouse));
        } else if (SequenceActive() || IsSequenceWorkspace()) {
            spec.title = L"序列帧";
            const auto ctx = fasticc::ShortcutContext::Sequence;
            ModeGuidanceSection keys{L"播放与帧导航"};
            addAction(keys, fasticc::ShortcutAction::PlayPause, ctx, L"播放 / 暂停");
            addAction(keys, fasticc::ShortcutAction::Previous, ctx, L"上一帧");
            addAction(keys, fasticc::ShortcutAction::Next, ctx, L"下一帧");
            addAction(keys, fasticc::ShortcutAction::FirstItem, ctx, L"首帧");
            addAction(keys, fasticc::ShortcutAction::LastItem, ctx, L"末帧");
            AppendModeGuidanceViewportBindings(keys, ctx, L"适应窗口", L"实际大小");
            addAction(keys, fasticc::ShortcutAction::ModeHelp, ctx, L"本模式帮助");
            keys.items.push_back(ModeGuidanceEntry{L"退出", L"Esc"});
            spec.sections.push_back(std::move(keys));
            ModeGuidanceSection bar{L"工具栏"};
            bar.notes.push_back(L"通过工具栏调整 FPS 或打开序列文件夹");
            spec.sections.push_back(std::move(bar));
        } else if (pdfRuntime_.DocumentActive()) {
            const auto ctx = fasticc::ShortcutContext::Pdf;
            if (pdfRuntime_.PageSelectionActive()) {
                spec.title = L"PDF 选页";
                ModeGuidanceSection keys{L"操作"};
                keys.items.push_back(ModeGuidanceEntry{L"全选页", L"Ctrl+A"});
                addAction(keys, fasticc::ShortcutAction::FirstItem, ctx, L"滚至顶部");
                addAction(keys, fasticc::ShortcutAction::LastItem, ctx, L"滚至底部");
                keys.items.push_back(ModeGuidanceEntry{L"确认选页", L"Enter"});
                keys.items.push_back(ModeGuidanceEntry{L"取消选页", L"Esc"});
                keys.notes.push_back(L"全选 / 全不选 / 反选 — 选中页单独导出或发送 PS");
                spec.sections.push_back(std::move(keys));
            } else {
                spec.title = L"PDF 阅读";
                ModeGuidanceSection keys{L"页面与视图"};
                addAction(keys, fasticc::ShortcutAction::Previous, ctx, L"上一页");
                addAction(keys, fasticc::ShortcutAction::Next, ctx, L"下一页");
                addAction(keys, fasticc::ShortcutAction::FirstItem, ctx, L"首页");
                addAction(keys, fasticc::ShortcutAction::LastItem, ctx, L"末页");
                addAction(keys, fasticc::ShortcutAction::PdfSearch, ctx, L"文本搜索");
                AppendModeGuidanceViewportBindings(keys, ctx, L"适应窗口", L"实际大小");
                addAction(keys, fasticc::ShortcutAction::ToggleFileDetails, ctx, L"文件信息");
                addAction(keys, fasticc::ShortcutAction::ModeHelp, ctx, L"本模式帮助");
                keys.items.push_back(ModeGuidanceEntry{L"退出", L"Esc"});
                keys.notes.push_back(L"工具栏支持文本处理、内容识别、导出图像与发送 PS；含 RGB 图的 PDF 点右下角标签可转 CMYK");
                spec.sections.push_back(std::move(keys));
            }
        } else if (FullEditorVisible()) {
            spec.title = L"完整编辑";
            const auto ctx = fasticc::ShortcutContext::Edit;
            ModeGuidanceSection keys{L"编辑与视图"};
            addAction(keys, fasticc::ShortcutAction::Save, ctx, L"保存");
            addAction(keys, fasticc::ShortcutAction::Undo, ctx, L"撤销");
            addAction(keys, fasticc::ShortcutAction::Redo, ctx, L"重做");
            addAction(keys, fasticc::ShortcutAction::QuickCrop, ctx, L"裁剪工具");
            addAction(keys, fasticc::ShortcutAction::DifferencePreview, ctx, L"按住差异热力图");
            addAction(keys, fasticc::ShortcutAction::EditToggleOriginal, ctx, L"切换原图 / 结果");
            AppendModeGuidanceViewportBindings(keys, ctx, L"适应窗口", L"实际大小");
            addAction(keys, fasticc::ShortcutAction::ModeHelp, ctx, L"本模式帮助");
            keys.items.push_back(ModeGuidanceEntry{L"取消或退出", L"Esc"});
            spec.sections.push_back(std::move(keys));
            ModeGuidanceSection mouse{L"鼠标"};
            mouse.notes.push_back(L"左侧选工具、右侧调参数；历史面板撤销/重做；文件菜单保存或保存副本");
            spec.sections.push_back(std::move(mouse));
        } else if (workspaceMode_ == WorkspaceMode::Normal) {
            spec.title = L"浏览";
            const auto ctx = fasticc::ShortcutContext::Normal;
            ModeGuidanceSection nav{L"浏览与缩放"};
            addAction(nav, fasticc::ShortcutAction::Previous, ctx, L"上一张");
            addAction(nav, fasticc::ShortcutAction::Next, ctx, L"下一张");
            addAction(nav, fasticc::ShortcutAction::FirstItem, ctx, L"首张");
            addAction(nav, fasticc::ShortcutAction::LastItem, ctx, L"末张");
            addAction(nav, fasticc::ShortcutAction::Fit, ctx, L"适应窗口");
            addAction(nav, fasticc::ShortcutAction::Actual, ctx, L"实际大小");
            addAction(nav, fasticc::ShortcutAction::ZoomIn, ctx, L"放大");
            addAction(nav, fasticc::ShortcutAction::ZoomOut, ctx, L"缩小");
            addAction(nav, fasticc::ShortcutAction::LockZoom, ctx, L"锁定当前比例");
            addAction(nav, fasticc::ShortcutAction::Fullscreen, ctx, L"全屏");
            addAction(nav, fasticc::ShortcutAction::Reload, ctx, L"刷新重载");
            if (CanSwitchRawJpegGroupMember()) {
                addAction(nav, fasticc::ShortcutAction::SwitchRawJpeg, ctx, L"切换 RAW/JPEG");
            }
            spec.sections.push_back(std::move(nav));

            ModeGuidanceSection edit{L"编辑与画面"};
            addAction(edit, fasticc::ShortcutAction::Open, ctx, L"打开");
            if (CanCopyCurrentImage()) {
                addAction(edit, fasticc::ShortcutAction::Copy, ctx, L"复制");
            }
            addAction(edit, fasticc::ShortcutAction::Paste, ctx, L"粘贴");
            if (!advancedPreviewHost_.Browse2DActive()) {
                if (CurrentOperationGate().CanCommit().allowed) {
                    addAction(edit, fasticc::ShortcutAction::Save, ctx, L"保存");
                }
                addAction(edit, fasticc::ShortcutAction::QuickCrop, ctx, L"快速裁剪");
                addAction(edit, fasticc::ShortcutAction::QuickResize, ctx, L"快速缩放变换");
                addAction(edit, fasticc::ShortcutAction::RotateLeft, ctx, L"左转 90°");
                addAction(edit, fasticc::ShortcutAction::RotateRight, ctx, L"右转 90°");
                addAction(edit, fasticc::ShortcutAction::Invert, ctx, L"反相");
                addAction(edit, fasticc::ShortcutAction::Undo, ctx, L"撤销");
                addAction(edit, fasticc::ShortcutAction::Redo, ctx, L"重做");
                addAction(edit, fasticc::ShortcutAction::Delete, ctx, L"删除");
            }
            addAction(edit, fasticc::ShortcutAction::BlackWhitePreview, ctx, L"黑白预览");
            addAction(edit, fasticc::ShortcutAction::ColorSampler, ctx, L"颜色取样");
            spec.sections.push_back(std::move(edit));

            ModeGuidanceSection tools{L"面板与动图"};
            addAction(tools, fasticc::ShortcutAction::ToggleThumbnailBrowser, ctx, L"缩略图墙");
            addAction(tools, fasticc::ShortcutAction::ToggleFileDetails, ctx, L"文件信息");
            addAction(tools, fasticc::ShortcutAction::ModeHelp, ctx, L"本模式帮助");
            if (StandaloneAnimationActive()) {
                addAction(tools, fasticc::ShortcutAction::PlayPause, ctx, L"播放 / 暂停");
                addAction(tools, fasticc::ShortcutAction::StepFramePrev, ctx, L"上一帧");
                addAction(tools, fasticc::ShortcutAction::StepFrameNext, ctx, L"下一帧");
            }
            spec.sections.push_back(std::move(tools));

            ModeGuidanceSection mouse{L"鼠标与手势"};
            const wchar_t* wheel = settings_.wheelBehavior == 1
                ? L"滚轮切换图片" : (settings_.wheelBehavior == 2 ? L"滚轮长图滚动" : L"滚轮缩放");
            mouse.notes.push_back(std::wstring(L"左键拖拽漫游 / ") + wheel);
            if (settings_.rightMouseGestures) {
                mouse.notes.push_back(L"右键手势：右划进入对比；上划加入选片篮；画圈文字识别或快速打码");
            }
            mouse.notes.push_back(L"点击右下角 RGB / CMYK 标签一键互转色彩（CMYK 图在「保存副本」可转 sRGB）");
            mouse.notes.push_back(L"打开 PSD / AI 后点工具栏「编辑」进入免装快编（PSD 也支持右键）");
            spec.sections.push_back(std::move(mouse));
        }

        return spec;
    }

    std::wstring BuildModeGuidanceText() const {
        const ModeGuidanceSpec spec = BuildModeGuidanceSpec();
        if (spec.title.empty() || spec.sections.empty()) return {};
        std::wstring text = spec.title;
        for (const auto& section : spec.sections) {
            if (section.items.empty() && section.notes.empty()) continue;
            if (!section.heading.empty()) text += L"\n" + section.heading;
            for (const auto& item : section.items) {
                text += L"\n" + item.key + L" " + item.label;
            }
            for (const auto& note : section.notes) {
                text += L"\n" + note;
            }
        }
        return text;
    }

    static std::wstring FormatCreationHourMinute(const FILETIME& utc, bool known) {
        if (!known || (utc.dwLowDateTime == 0u && utc.dwHighDateTime == 0u)) return {};
        FILETIME local{};
        SYSTEMTIME value{};
        if (!FileTimeToLocalFileTime(&utc, &local) || !FileTimeToSystemTime(&local, &value)) return {};
        wchar_t text[32]{};
        swprintf_s(text, L"%02u/%02u %02u:%02u", value.wMonth, value.wDay, value.wHour, value.wMinute);
        return text;
    }

    bool ShouldAutoShowOnboarding() const noexcept {
        if (shuttingDown_.load(std::memory_order_acquire)) return false;
        if (ControlledGuiValidationMode()) {
            wchar_t flag[8]{};
            const DWORD n = GetEnvironmentVariableW(L"QIEWER_TEST_ENABLE_ONBOARDING", flag, static_cast<DWORD>(std::size(flag)));
            return n > 0u && flag[0] == L'1';
        }
        return true;
    }

    void ScheduleStartupOnboardingWelcome() {
        if (startupOnboardingScheduled_ || !hwnd_ || !ShouldAutoShowOnboarding()) return;
        startupOnboardingScheduled_ = true;
        if (settings_.onboardingWelcomeVersion >= fasticc::kCurrentOnboardingWelcomeVersion) return;
        PostMessageW(hwnd_, kMessageOnboardingWelcome, 0, 0);
    }

    void MaybeShowOnboardingWelcome() {
        if (onboardingWelcomeOpen_ || settingsDialogOpen_ || !hwnd_ || !ShouldAutoShowOnboarding()) return;
        if (settings_.onboardingWelcomeVersion >= fasticc::kCurrentOnboardingWelcomeVersion) return;
        onboardingWelcomeOpen_ = true;
        const bool hadTip = onboardingTipActive_;
        onboardingTipActive_ = false;
        onboardingTipCardRect_ = onboardingTipAckRect_ = D2D1::RectF();
        onboardingTipAckHovered_ = false;
        if (hadTip) SyncAdvancedPreviewToolbarOcclusion();
        (void)fasticc::ShowOnboardingWelcomeDialog(hwnd_, instance_);
        if (!shuttingDown_.load(std::memory_order_acquire)) {
            (void)fasticc::PersistOnboardingWelcomeVersion(
                settings_, fasticc::kCurrentOnboardingWelcomeVersion);
        }
        onboardingWelcomeOpen_ = false;
        if (!shuttingDown_.load(std::memory_order_acquire)) {
            SyncOnboardingModeTip();
            InvalidateImageViewport();
        }
    }

    std::optional<fasticc::OnboardingTipBit> ResolveCurrentOnboardingTipBit() const noexcept {
        if (IsCollageMode()) return fasticc::OnboardingTipBit::CollageMode;
        if (IsSplitMode()) return fasticc::OnboardingTipBit::SplitMode;
        if (FullEditorVisible() &&
            !fasticc::IsOnboardingTipRead(settings_, fasticc::OnboardingTipBit::EditWorkspace) &&
            (onboardingSessionDismissedMask_ & fasticc::OnboardingTipMask(fasticc::OnboardingTipBit::EditWorkspace)) == 0u) {
            return fasticc::OnboardingTipBit::EditWorkspace;
        }
        if (QuickResizeInspectorVisible() ||
            (editWorkspaceRuntime_.Active() &&
             editActiveTool_ == fasticc::EditTool::CropTransform &&
             editorTransformSubMode_ != fasticc::CropTransformSubMode::Crop)) {
            return fasticc::OnboardingTipBit::QuickResize;
        }
        if (IsCropMode()) return fasticc::OnboardingTipBit::QuickCrop;
        if (workspaceMode_ == WorkspaceMode::CompressionCompare) return fasticc::OnboardingTipBit::QuickCompress;
        if (IsCompareVisualMode()) return fasticc::OnboardingTipBit::CompareMode;
        if (temporaryGroupRuntime_.State().open && !temporaryGroupRuntime_.State().collapsed &&
            !temporaryGroupRuntime_.State().paths.empty()) {
            return fasticc::OnboardingTipBit::SelectionBasket;
        }
        if (CurrentBrowseContentIsModel() ||
            advancedPreviewHost_.ActiveMode() == qiewer::preview::AdvancedPreviewMode::Model3D) {
            return fasticc::OnboardingTipBit::Model3D;
        }
        if (pdfRuntime_.DocumentActive()) return fasticc::OnboardingTipBit::PdfDocument;
        const std::wstring sourcePath = CurrentSourcePath();
        if (!sourcePath.empty()) {
            if (IsPsdExtension(sourcePath)) return fasticc::OnboardingTipBit::PsdFile;
            if (IsAiExtension(sourcePath)) return fasticc::OnboardingTipBit::AiFile;
            if (currentImage_ && currentImage_->sourceCmyk && !CanSwitchRawJpegGroupMember()) {
                return fasticc::OnboardingTipBit::CmykImage;
            }
        }
        if (workspaceMode_ == WorkspaceMode::Normal &&
            !editWorkspaceRuntime_.Active() &&
            !normalThumbnailBrowserState_.visible &&
            !IsCompareVisualMode() &&
            !IsCropMode() &&
            !IsSplitMode() &&
            !IsCollageMode() &&
            !pdfRuntime_.DocumentActive() &&
            !CurrentBrowseContentIsModel() &&
            currentImage_ && bitmap_) {
            return fasticc::OnboardingTipBit::NormalToolbar;
        }
        return std::nullopt;
    }

    static bool OnboardingTipAnchorsToToolbar(fasticc::OnboardingTipBit bit) noexcept {
        switch (bit) {
        case fasticc::OnboardingTipBit::PsdFile:
        case fasticc::OnboardingTipBit::AiFile:
        case fasticc::OnboardingTipBit::PdfDocument:
        case fasticc::OnboardingTipBit::Model3D:
        case fasticc::OnboardingTipBit::CompareMode:
        case fasticc::OnboardingTipBit::QuickCompress:
        case fasticc::OnboardingTipBit::SplitMode:
        case fasticc::OnboardingTipBit::CollageMode:
        case fasticc::OnboardingTipBit::NormalToolbar:
        case fasticc::OnboardingTipBit::EditWorkspace:
            return true;
        case fasticc::OnboardingTipBit::CmykImage:
        case fasticc::OnboardingTipBit::SelectionBasket:
        case fasticc::OnboardingTipBit::QuickCrop:
        case fasticc::OnboardingTipBit::QuickResize:
        case fasticc::OnboardingTipBit::BatchConvert:
        default:
            return false;
        }
    }

    bool OnboardingTipRequiresExpandedToolbar() const noexcept {
        return onboardingTipActive_ &&
            OnboardingTipAnchorsToToolbar(onboardingTipBit_) &&
            !EditorInspectorSurfaceVisible();
    }

    void SaveOnboardingEditStateIfNeeded() noexcept {
        if (onboardingSavedEditStateValid_ || !FullEditorVisible()) return;
        onboardingSavedEditStateValid_ = true;
        onboardingSavedEditTool_ = editActiveTool_;
        onboardingSavedTransformSubMode_ = editorTransformSubMode_;
        onboardingSavedInspectorVisible_ = editorInspectorVisible_;
    }

    void RestoreOnboardingSavedEditTool() {
        if (!onboardingSavedEditStateValid_) return;
        const bool wasValid = onboardingSavedEditStateValid_;
        const auto savedTool = onboardingSavedEditTool_;
        const auto savedSubMode = onboardingSavedTransformSubMode_;
        const bool savedInspector = onboardingSavedInspectorVisible_;
        onboardingSavedEditStateValid_ = false;
        if (!wasValid || !FullEditorVisible()) return;
        if (savedTool != fasticc::EditTool::None && editActiveTool_ != savedTool) {
            SelectEditTool(savedTool);
        }
        if (savedTool == fasticc::EditTool::CropTransform &&
            editActiveTool_ == fasticc::EditTool::CropTransform &&
            editorTransformSubMode_ != savedSubMode) {
            SetEditorCropTransformSubMode(savedSubMode);
        }
        if (editorInspectorVisible_ != savedInspector) {
            editorInspectorVisible_ = savedInspector;
            LayoutToolbarButtons();
            InvalidateImageViewport();
        }
    }

    void SyncOnboardingEditToolForStep() {
        if (!onboardingTipActive_ ||
            onboardingTipBit_ != fasticc::OnboardingTipBit::EditWorkspace ||
            !FullEditorVisible()) {
            return;
        }
        SaveOnboardingEditStateIfNeeded();
        switch (onboardingTipStepIndex_) {
        case 0u:  // 自动优化
            if (CurrentAutoOptimizeEligible(nullptr) && editActiveTool_ != fasticc::EditTool::AutoOptimize) {
                SelectEditTool(fasticc::EditTool::AutoOptimize);
            }
            break;
        case 1u:  // 颜色调整
            if (editActiveTool_ != fasticc::EditTool::ColorAdjustment) {
                SelectEditTool(fasticc::EditTool::ColorAdjustment);
            }
            break;
        case 2u:  // 裁剪
            if (editActiveTool_ != fasticc::EditTool::CropTransform) {
                SelectEditTool(fasticc::EditTool::CropTransform);
            }
            if (editActiveTool_ == fasticc::EditTool::CropTransform &&
                editorTransformSubMode_ != fasticc::CropTransformSubMode::Crop) {
                SetEditorCropTransformSubMode(fasticc::CropTransformSubMode::Crop);
            }
            break;
        case 3u:  // 变换（改尺寸）
            if (editActiveTool_ != fasticc::EditTool::CropTransform) {
                SelectEditTool(fasticc::EditTool::CropTransform);
            }
            if (editActiveTool_ == fasticc::EditTool::CropTransform &&
                editorTransformSubMode_ != fasticc::CropTransformSubMode::FixedSize) {
                SetEditorCropTransformSubMode(fasticc::CropTransformSubMode::FixedSize);
            }
            break;
        case 4u:  // 扩展画布
            if (editActiveTool_ != fasticc::EditTool::CropTransform) {
                SelectEditTool(fasticc::EditTool::CropTransform);
            }
            if (editActiveTool_ == fasticc::EditTool::CropTransform &&
                editorTransformSubMode_ != fasticc::CropTransformSubMode::ExpandMargins) {
                SetEditorCropTransformSubMode(fasticc::CropTransformSubMode::ExpandMargins);
            }
            break;
        case 5u:  // 抠像
            if (editActiveTool_ != fasticc::EditTool::Mask) {
                SelectEditTool(fasticc::EditTool::Mask);
            }
            break;
        case 6u:  // 批注打码
            if (editActiveTool_ != fasticc::EditTool::Annotation) {
                SelectEditTool(fasticc::EditTool::Annotation);
            }
            break;
        default:
            break;
        }
        if (onboardingTipBit_ == fasticc::OnboardingTipBit::EditWorkspace &&
            !editorInspectorVisible_ && editActiveTool_ != fasticc::EditTool::None) {
            editorInspectorVisible_ = true;
            LayoutToolbarButtons();
        }
    }

    void ClearOnboardingTipInteractiveState() noexcept {
        onboardingTipStepIndex_ = 0u;
        onboardingTipStepCount_ = 0u;
        onboardingTipEditSyncPending_ = false;
        onboardingTipCardRect_ = onboardingTipAckRect_ = onboardingTipSecondaryRect_ = D2D1::RectF();
        onboardingTipDotRects_.clear();
        onboardingTipHoveredPart_ = 0;
        onboardingTipAckHovered_ = false;
    }

    void RefreshOnboardingTipView() {
        if (!ControlledGuiValidationMode() && !inPaint_) {
            if (onboardingTipBit_ == fasticc::OnboardingTipBit::EditWorkspace) {
                SyncOnboardingEditToolForStep();
            }
            SyncOnboardingTipOverlayWindow();
        } else {
            if (onboardingTipBit_ == fasticc::OnboardingTipBit::EditWorkspace) {
                onboardingTipEditSyncPending_ = true;
            }
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
    }

    void DismissOnboardingTipAsRead() {
        if (!onboardingTipActive_) return;
        const auto bit = onboardingTipBit_;
        const std::uint32_t mask = fasticc::OnboardingTipMask(bit);
        onboardingSessionDismissedMask_ |= mask;
        onboardingTipActive_ = false;
        onboardingTipToolbarRevealPending_ = false;
        onboardingTipOverlaySyncPending_ = false;
        onboardingTipShownAtMs_ = 0u;
        ClearOnboardingTipInteractiveState();
        HideOnboardingTipOverlay();
        if (bit == fasticc::OnboardingTipBit::EditWorkspace && !inPaint_) {
            RestoreOnboardingSavedEditTool();
        }
        (void)fasticc::PersistOnboardingModeTipRead(settings_, mask);
        SyncAdvancedPreviewToolbarOcclusion();
        ScheduleToolbarAutoHideAfterIdle(true);
        RefreshUiFeedbackTicker();
        InvalidateRect(hwnd_, nullptr, FALSE);
        InvalidateImageViewport();
    }

    void StepOnboardingTip(int delta) {
        if (!onboardingTipActive_ || onboardingTipStepCount_ <= 1u) return;
        const long long next = std::clamp<long long>(
            static_cast<long long>(onboardingTipStepIndex_) + delta,
            0ll,
            static_cast<long long>(onboardingTipStepCount_ - 1u));
        const std::size_t nextIndex = static_cast<std::size_t>(next);
        if (nextIndex == onboardingTipStepIndex_) return;
        onboardingTipStepIndex_ = nextIndex;
        onboardingTipHoveredPart_ = 0;
        onboardingTipAckHovered_ = false;
        RefreshOnboardingTipView();
    }

    void AdvanceOrDismissOnboardingTip() {
        if (!onboardingTipActive_) return;
        if (onboardingTipStepCount_ > 0u && onboardingTipStepIndex_ + 1u < onboardingTipStepCount_) {
            StepOnboardingTip(1);
            return;
        }
        DismissOnboardingTipAsRead();
    }

    int HitTestOnboardingTipPart(int x, int y) const noexcept {
        if (!onboardingTipActive_) return 0;
        const float fx = static_cast<float>(x);
        const float fy = static_cast<float>(y);
        if (OnboardingRectValid(onboardingTipAckRect_) &&
            IsPointInsideRect(onboardingTipAckRect_, fx, fy)) {
            return 1;
        }
        if (OnboardingRectValid(onboardingTipSecondaryRect_) &&
            IsPointInsideRect(onboardingTipSecondaryRect_, fx, fy)) {
            return 2;
        }
        for (std::size_t i = 0u; i < onboardingTipDotRects_.size(); ++i) {
            if (IsPointInsideRect(onboardingTipDotRects_[i], fx, fy)) {
                return 100 + static_cast<int>(i);
            }
        }
        return 0;
    }

    static bool OnboardingTipNeedsSettleDelay(fasticc::OnboardingTipBit bit) noexcept {
        switch (bit) {
        case fasticc::OnboardingTipBit::EditWorkspace:
        case fasticc::OnboardingTipBit::CompareMode:
        case fasticc::OnboardingTipBit::SplitMode:
        case fasticc::OnboardingTipBit::CollageMode:
        case fasticc::OnboardingTipBit::PdfDocument:
        case fasticc::OnboardingTipBit::Model3D:
        case fasticc::OnboardingTipBit::QuickCrop:
        case fasticc::OnboardingTipBit::QuickResize:
        case fasticc::OnboardingTipBit::QuickCompress:
            return true;
        default:
            return false;
        }
    }

    void SyncOnboardingModeTip() {
        const bool wasActive = onboardingTipActive_;
        if (!ShouldAutoShowOnboarding() || onboardingWelcomeOpen_ || settingsDialogOpen_ ||
            modeGuidancePopupOpen_ || modeGuidancePopupAnimating_ ||
            editWorkspaceEnterVisualActive_ || editWorkspaceExitVisualActive_ ||
            compareEnterVisualActive_ ||
            AiElementEditActive() || PsdQuickEditActive() || ocrOverlay_.UsesSplitWorkspace()) {
            if (onboardingTipActive_) {
                onboardingTipActive_ = false;
                onboardingTipToolbarRevealPending_ = false;
                onboardingTipOverlaySyncPending_ = false;
                ClearOnboardingTipInteractiveState();
                HideOnboardingTipOverlay();
                SyncAdvancedPreviewToolbarOcclusion();
                if (!inPaint_) ScheduleToolbarAutoHideAfterIdle(true);
            }
            return;
        }
        if (settings_.onboardingWelcomeVersion < fasticc::kCurrentOnboardingWelcomeVersion) {
            // Layer 1 has not been dismissed yet; strictly suppress Layer 2 so cards never stack.
            if (onboardingTipActive_) {
                onboardingTipActive_ = false;
                onboardingTipToolbarRevealPending_ = false;
                onboardingTipOverlaySyncPending_ = false;
                ClearOnboardingTipInteractiveState();
                HideOnboardingTipOverlay();
                SyncAdvancedPreviewToolbarOcclusion();
                if (!inPaint_) ScheduleToolbarAutoHideAfterIdle(true);
            }
            return;
        }
        if (onboardingTipSuppressDuringF1_) return;

        const auto current = ResolveCurrentOnboardingTipBit();
        if (!current || !OnboardingTipNeedsSettleDelay(*current) ||
            (onboardingDelayTargetBit_ && *onboardingDelayTargetBit_ != *current)) {
            if (onboardingEditDelayActive_ && hwnd_) KillTimer(hwnd_, kOnboardingEditSettleTimerId);
            onboardingEditDelayActive_ = false;
            onboardingEditDelayReady_ = false;
            onboardingDelayTargetBit_.reset();
        }
        if (onboardingTipActive_ && (!current || *current != onboardingTipBit_)) {
            const bool leavingEditTour = onboardingTipBit_ == fasticc::OnboardingTipBit::EditWorkspace;
            onboardingTipActive_ = false;
            onboardingTipToolbarRevealPending_ = false;
            ClearOnboardingTipInteractiveState();
            onboardingTipShownAtMs_ = 0u;
            if (leavingEditTour && !inPaint_) RestoreOnboardingSavedEditTool();
            else if (leavingEditTour) onboardingSavedEditStateValid_ = false;
            SyncAdvancedPreviewToolbarOcclusion();
        }

        if (current &&
            !fasticc::IsOnboardingTipRead(settings_, *current) &&
            (onboardingSessionDismissedMask_ & fasticc::OnboardingTipMask(*current)) == 0u) {
            if (OnboardingTipNeedsSettleDelay(*current) &&
                !ControlledGuiValidationMode() && !onboardingEditDelayReady_) {
                if (!onboardingEditDelayActive_ && hwnd_) {
                    onboardingEditDelayActive_ = true;
                    onboardingDelayTargetBit_ = *current;
                    SetTimer(hwnd_, kOnboardingEditSettleTimerId, 280u, nullptr);
                }
                return;
            }
            if (!onboardingTipActive_ || onboardingTipBit_ != *current) {
                onboardingTipActive_ = true;
                onboardingTipBit_ = *current;
                const auto content = fasticc::BuildOnboardingTipContent(*current, settings_);
                onboardingTipStepIndex_ = 0u;
                onboardingTipStepCount_ = content.steps.size();
                onboardingTipShownAtMs_ = GetTickCount64();
                onboardingTipHoveredPart_ = 0;
                onboardingTipAckHovered_ = false;
                CancelToolbarAutoHideIdleTimer();
                if (onboardingTipBit_ == fasticc::OnboardingTipBit::EditWorkspace) {
                    SaveOnboardingEditStateIfNeeded();
                    if (!inPaint_) {
                        SyncOnboardingEditToolForStep();
                    } else {
                        onboardingTipEditSyncPending_ = true;
                    }
                }
                if (OnboardingTipRequiresExpandedToolbar() &&
                    (toolbarAutoHideProgress_ > 0.001f || toolbarAutoHideAnimating_ ||
                     toolbarContentTransitionPhase_ != ToolbarContentTransitionPhase::None ||
                     toolbarContentCollapseGeometryLocked_)) {
                    toolbarContentTransitionPhase_ = ToolbarContentTransitionPhase::None;
                    toolbarContentCollapseGeometryLocked_ = false;
                    if (!inPaint_) {
                        SetToolbarAutoHideStateImmediate(false, false);
                    } else {
                        onboardingTipToolbarRevealPending_ = true;
                        toolbarAutoHideAnimating_ = false;
                        toolbarAutoHideStartProgress_ = 0.0f;
                        toolbarAutoHideTarget_ = 0.0f;
                        toolbarAutoHideProgress_ = 0.0f;
                        ReleaseToolbarAnimationSnapshot();
                    }
                }
                SyncAdvancedPreviewToolbarOcclusion();
            }
        } else if (wasActive && !onboardingTipActive_ && !inPaint_) {
            ScheduleToolbarAutoHideAfterIdle(true);
        }
    }

    bool HandleOnboardingTipClick(int x, int y) {
        if (!onboardingTipActive_) return false;
        const int part = HitTestOnboardingTipPart(x, y);
        if (part == 1) {
            AdvanceOrDismissOnboardingTip();
        } else if (part == 2) {
            if (onboardingTipStepCount_ > 0u && onboardingTipStepIndex_ > 0u) {
                StepOnboardingTip(-1);
            } else {
                DismissOnboardingTipAsRead();
            }
        } else if (part >= 100) {
            const std::size_t targetIdx = static_cast<std::size_t>(part - 100);
            if (targetIdx < onboardingTipStepCount_ && targetIdx != onboardingTipStepIndex_) {
                onboardingTipStepIndex_ = targetIdx;
                onboardingTipHoveredPart_ = 0;
                onboardingTipAckHovered_ = false;
                RefreshOnboardingTipView();
            }
        }
        // Strict modal gate: consume all clicks on backdrop or card body until dismissed/finished.
        return true;
    }

    void UpdateOnboardingTipHover(int x, int y) {
        if (!onboardingTipActive_) return;
        const int next = HitTestOnboardingTipPart(x, y);
        if (next != onboardingTipHoveredPart_) {
            onboardingTipHoveredPart_ = next;
            onboardingTipAckHovered_ = (next == 1);
            RefreshOnboardingTipView();
        }
    }

    enum class OnboardingAnchorSide : std::uint8_t {
        Center,
        AboveRightAligned,
        AboveCentered,
        BelowCentered,
        LeftOfAnchor,
        RightOfAnchor,
    };

    struct OnboardingTipAnchor {
        D2D1_RECT_F rect = D2D1::RectF();
        OnboardingAnchorSide side = OnboardingAnchorSide::Center;
        bool valid = false;
    };

    static bool OnboardingRectValid(const D2D1_RECT_F& r) noexcept {
        return (r.right - r.left) > 4.0f && (r.bottom - r.top) > 4.0f;
    }

    D2D1_RECT_F ClientRectOfControl(HWND ctrl) const noexcept {
        if (!ctrl || !hwnd_ || !IsWindow(ctrl) || !IsWindowVisible(ctrl)) return D2D1::RectF();
        RECT wr{};
        if (!GetWindowRect(ctrl, &wr)) return D2D1::RectF();
        MapWindowPoints(nullptr, hwnd_, reinterpret_cast<POINT*>(&wr), 2);
        return D2D1::RectF(
            static_cast<float>(wr.left), static_cast<float>(wr.top),
            static_cast<float>(wr.right), static_cast<float>(wr.bottom));
    }

    static D2D1_RECT_F UnionOnboardingRects(const D2D1_RECT_F& a, const D2D1_RECT_F& b) noexcept {
        if (!OnboardingRectValid(a)) return b;
        if (!OnboardingRectValid(b)) return a;
        return D2D1::RectF(
            std::min(a.left, b.left),
            std::min(a.top, b.top),
            std::max(a.right, b.right),
            std::max(a.bottom, b.bottom));
    }

    D2D1_RECT_F UnionControlsRect(std::initializer_list<HWND> controls) const noexcept {
        D2D1_RECT_F combined = D2D1::RectF();
        for (HWND ctrl : controls) {
            combined = UnionOnboardingRects(combined, ClientRectOfControl(ctrl));
        }
        return combined;
    }

    OnboardingTipAnchor ResolveOnboardingTargetAnchor(fasticc::OnboardingTarget target) const noexcept {
        auto fromRect = [](const D2D1_RECT_F& r, OnboardingAnchorSide side) -> OnboardingTipAnchor {
            return OnboardingRectValid(r) ? OnboardingTipAnchor{r, side, true} : OnboardingTipAnchor{};
        };
        auto fromCtrl = [this, &fromRect](HWND ctrl, OnboardingAnchorSide side) -> OnboardingTipAnchor {
            return fromRect(ClientRectOfControl(ctrl), side);
        };
        switch (target) {
        case fasticc::OnboardingTarget::None:
            return {};
        case fasticc::OnboardingTarget::ToolbarPanel:
            return fromRect(ToolbarPanelBaseRect(), OnboardingAnchorSide::AboveCentered);
        case fasticc::OnboardingTarget::FormatBadge:
            if (OnboardingRectValid(currentImageFormatBadgeRect_)) {
                return {currentImageFormatBadgeRect_, OnboardingAnchorSide::AboveRightAligned, true};
            }
            if (OnboardingRectValid(currentImageInfoHitRect_)) {
                return {currentImageInfoHitRect_, OnboardingAnchorSide::AboveRightAligned, true};
            }
            return {};
        case fasticc::OnboardingTarget::SelectionBasketArea:
            return fromRect(TemporaryGroupVisualArea(), OnboardingAnchorSide::BelowCentered);
        case fasticc::OnboardingTarget::EditorInspector:
            if (EditorInspectorSurfaceVisible()) {
                return fromRect(EditorRect(CurrentEditorShellLayout().inspector), OnboardingAnchorSide::LeftOfAnchor);
            }
            return fromRect(ToolbarPanelBaseRect(), OnboardingAnchorSide::AboveCentered);
        case fasticc::OnboardingTarget::NormalSequence:
            return fromCtrl(sequenceButton_, OnboardingAnchorSide::AboveCentered);
        case fasticc::OnboardingTarget::NormalAdvancedPreview:
            return fromCtrl(advancedPreviewButton_, OnboardingAnchorSide::AboveCentered);
        case fasticc::OnboardingTarget::ToolbarThumbnailList:
            return fromCtrl(thumbnailListButton_, OnboardingAnchorSide::AboveCentered);
        case fasticc::OnboardingTarget::NormalOperations:
            return fromCtrl(operationsButton_, OnboardingAnchorSide::AboveCentered);
        case fasticc::OnboardingTarget::NormalEdit:
            return fromCtrl(autoOptimizeButton_, OnboardingAnchorSide::AboveCentered);
        case fasticc::OnboardingTarget::CompareSingleFlip:
            return fromCtrl(compareLayoutSingleFlipButton_, OnboardingAnchorSide::AboveCentered);
        case fasticc::OnboardingTarget::CompareLayoutGroup:
            return fromRect(UnionControlsRect({
                compareLayoutTwoVerticalButton_,
                compareLayoutTwoHorizontalButton_,
                compareLayoutThreeColumnsButton_,
                compareLayoutFourGridButton_,
            }), OnboardingAnchorSide::AboveCentered);
        case fasticc::OnboardingTarget::CompareSync:
            return fromCtrl(compareSyncButton_, OnboardingAnchorSide::AboveCentered);
        case fasticc::OnboardingTarget::CompareFollow:
            return fromCtrl(compareFollowButton_, OnboardingAnchorSide::AboveCentered);
        case fasticc::OnboardingTarget::CompareCandidateStrip:
            if (CompareCandidateStripVisible()) {
                const CompareCandidateStripLayout stripLayout = BuildCompareCandidateStripLayout();
                if (stripLayout.collapsed) {
                    return fromRect(stripLayout.expandPill, OnboardingAnchorSide::AboveCentered);
                }
                D2D1_RECT_F cellsRect = D2D1::RectF();
                for (const auto& cell : stripLayout.cells) {
                    cellsRect = UnionOnboardingRects(cellsRect, cell);
                }
                return fromRect(OnboardingRectValid(cellsRect) ? cellsRect : stripLayout.panel,
                    OnboardingAnchorSide::AboveCentered);
            }
            return fromCtrl(compareCandidateStripButton_, OnboardingAnchorSide::AboveCentered);
        case fasticc::OnboardingTarget::EditorAutoOptimize:
            return fromCtrl(editorToolAutoButton_, OnboardingAnchorSide::RightOfAnchor);
        case fasticc::OnboardingTarget::EditorColor:
            return fromCtrl(editorToolColorButton_, OnboardingAnchorSide::RightOfAnchor);
        case fasticc::OnboardingTarget::EditorMask:
            return fromCtrl(editorToolMaskButton_, OnboardingAnchorSide::RightOfAnchor);
        case fasticc::OnboardingTarget::EditorAnnotation:
            return fromCtrl(editorToolAnnotationButton_, OnboardingAnchorSide::RightOfAnchor);
        case fasticc::OnboardingTarget::EditorCropTab: {
            const D2D1_RECT_F tab = ClientRectOfControl(transformTabCropButton_);
            if (OnboardingRectValid(tab)) return {tab, OnboardingAnchorSide::LeftOfAnchor, true};
            return fromCtrl(editorToolCropButton_, OnboardingAnchorSide::RightOfAnchor);
        }
        case fasticc::OnboardingTarget::EditorCropOrResizeTab: {
            const D2D1_RECT_F tab = ClientRectOfControl(transformTabFixedSizeButton_);
            if (OnboardingRectValid(tab)) return {tab, OnboardingAnchorSide::LeftOfAnchor, true};
            return fromCtrl(editorToolCropButton_, OnboardingAnchorSide::RightOfAnchor);
        }
        case fasticc::OnboardingTarget::EditorCropOrExpandTab: {
            const D2D1_RECT_F tab = ClientRectOfControl(transformTabExpandButton_);
            if (OnboardingRectValid(tab)) return {tab, OnboardingAnchorSide::LeftOfAnchor, true};
            return fromCtrl(editorToolCropButton_, OnboardingAnchorSide::RightOfAnchor);
        }
        case fasticc::OnboardingTarget::EditorExpandMarginsOrApply: {
            const D2D1_RECT_F expandGroup = UnionControlsRect({
                transformTabExpandButton_,
                transformExpandWidthEdit_,
                transformExpandHeightEdit_,
                transformExpandTopEdit_,
                transformExpandBottomEdit_,
                transformExpandLeftEdit_,
                transformExpandRightEdit_,
                transformExpandBgTransparentButton_,
                transformExpandBgWhiteButton_,
                transformExpandBgColorButton_,
            });
            if (OnboardingRectValid(expandGroup)) return {expandGroup, OnboardingAnchorSide::LeftOfAnchor, true};
            const D2D1_RECT_F applyBtn = ClientRectOfControl(transformApplyButton_);
            if (OnboardingRectValid(applyBtn)) return {applyBtn, OnboardingAnchorSide::LeftOfAnchor, true};
            return fromCtrl(editorToolCropButton_, OnboardingAnchorSide::RightOfAnchor);
        }
        case fasticc::OnboardingTarget::SplitDirectionGroup:
            return fromRect(UnionControlsRect({
                splitLongButton_,
                splitWideButton_,
                splitGridButton_,
            }), OnboardingAnchorSide::AboveCentered);
        case fasticc::OnboardingTarget::SplitRedetect: {
            const D2D1_RECT_F r = ClientRectOfControl(splitRedetectButton_);
            if (OnboardingRectValid(r)) return {r, OnboardingAnchorSide::AboveCentered, true};
            return fromCtrl(splitUndoButton_, OnboardingAnchorSide::AboveCentered);
        }
        case fasticc::OnboardingTarget::SplitConfirm:
            return fromCtrl(splitConfirmButton_, OnboardingAnchorSide::AboveCentered);
        case fasticc::OnboardingTarget::CollageLayoutGroup:
            return fromRect(UnionControlsRect({
                collageSmartButton_,
                collageGridButton_,
                collageLongButton_,
                collageWideButton_,
            }), OnboardingAnchorSide::AboveCentered);
        case fasticc::OnboardingTarget::CollageVariant: {
            const D2D1_RECT_F r = ClientRectOfControl(collageVariantButton_);
            if (OnboardingRectValid(r)) return {r, OnboardingAnchorSide::AboveCentered, true};
            return fromCtrl(collageSmartButton_, OnboardingAnchorSide::AboveCentered);
        }
        case fasticc::OnboardingTarget::CollageStyleGroup:
            return fromRect(UnionControlsRect({
                collageGapButton_,
                collageBackgroundButton_,
            }), OnboardingAnchorSide::AboveCentered);
        case fasticc::OnboardingTarget::PdfSpread:
            return fromCtrl(pdfSpreadButton_, OnboardingAnchorSide::AboveCentered);
        case fasticc::OnboardingTarget::PdfSearch:
            return fromCtrl(pdfSearchButton_, OnboardingAnchorSide::AboveCentered);
        case fasticc::OnboardingTarget::PdfOcr:
            return fromCtrl(pdfOcrButton_, OnboardingAnchorSide::AboveCentered);
        case fasticc::OnboardingTarget::PdfExport:
            return fromCtrl(pdfExportButton_, OnboardingAnchorSide::AboveCentered);
        case fasticc::OnboardingTarget::CompressionSave:
            return fromCtrl(compressionSaveButton_, OnboardingAnchorSide::AboveCentered);
        }
        return {};
    }

    OnboardingTipAnchor ResolveOnboardingTipAnchor(fasticc::OnboardingTipBit bit) const noexcept {
        const auto content = fasticc::BuildOnboardingTipContent(bit, settings_);
        if (!content.steps.empty()) {
            const std::size_t idx = std::min(onboardingTipStepIndex_, content.steps.size() - 1u);
            return ResolveOnboardingTargetAnchor(content.steps[idx].target);
        }
        auto fromRect = [](const D2D1_RECT_F& r, OnboardingAnchorSide side) -> OnboardingTipAnchor {
            return OnboardingRectValid(r) ? OnboardingTipAnchor{r, side, true} : OnboardingTipAnchor{};
        };
        switch (bit) {
        case fasticc::OnboardingTipBit::CmykImage:
            return ResolveOnboardingTargetAnchor(fasticc::OnboardingTarget::FormatBadge);
        case fasticc::OnboardingTipBit::PsdFile:
        case fasticc::OnboardingTipBit::AiFile: {
            const D2D1_RECT_F btn = ClientRectOfControl(autoOptimizeButton_);
            if (OnboardingRectValid(btn)) return {btn, OnboardingAnchorSide::AboveCentered, true};
            return fromRect(ToolbarPanelBaseRect(), OnboardingAnchorSide::AboveCentered);
        }
        case fasticc::OnboardingTipBit::SelectionBasket:
            return ResolveOnboardingTargetAnchor(fasticc::OnboardingTarget::SelectionBasketArea);
        case fasticc::OnboardingTipBit::QuickCrop:
        case fasticc::OnboardingTipBit::QuickResize:
            return ResolveOnboardingTargetAnchor(fasticc::OnboardingTarget::EditorInspector);
        case fasticc::OnboardingTipBit::PdfDocument:
        case fasticc::OnboardingTipBit::Model3D:
        case fasticc::OnboardingTipBit::QuickCompress:
        case fasticc::OnboardingTipBit::SplitMode:
        case fasticc::OnboardingTipBit::CollageMode:
        case fasticc::OnboardingTipBit::CompareMode:
        case fasticc::OnboardingTipBit::NormalToolbar:
        case fasticc::OnboardingTipBit::EditWorkspace:
            return fromRect(ToolbarPanelBaseRect(), OnboardingAnchorSide::AboveCentered);
        case fasticc::OnboardingTipBit::BatchConvert:
            return {};
        }
        return {};
    }

    void HideOnboardingTipOverlay() noexcept {
        if (onboardingTipOverlayHwnd_ && IsWindow(onboardingTipOverlayHwnd_) &&
            IsWindowVisible(onboardingTipOverlayHwnd_)) {
            ShowWindow(onboardingTipOverlayHwnd_, SW_HIDE);
        }
        onboardingTipOverlayCache_.valid = false;
    }

    void DestroyOnboardingTipOverlay() noexcept {
        if (onboardingTipOverlayHwnd_) {
            if (IsWindow(onboardingTipOverlayHwnd_)) DestroyWindow(onboardingTipOverlayHwnd_);
            onboardingTipOverlayHwnd_ = nullptr;
        }
        onboardingTipOverlayCache_ = {};
    }

    bool EnsureOnboardingTipOverlayWindow() {
        if (onboardingTipOverlayHwnd_ && IsWindow(onboardingTipOverlayHwnd_)) return true;
        onboardingTipOverlayHwnd_ = nullptr;
        if (!hwnd_ || !IsWindow(hwnd_)) return false;
        if (!RegisterOnboardingTipOverlayClass(instance_)) return false;
        static const wchar_t kClassName[] = L"QiewerOnboardingTipOverlay";
        onboardingTipOverlayHwnd_ = CreateWindowExW(
            WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
            kClassName, nullptr, WS_POPUP,
            0, 0, 1, 1, hwnd_, nullptr, instance_, this);
        return onboardingTipOverlayHwnd_ != nullptr;
    }

    void SyncOnboardingTipOverlayPosition() noexcept {
        if (!onboardingTipOverlayHwnd_ || !IsWindow(onboardingTipOverlayHwnd_) || !hwnd_) return;
        RECT client{};
        if (!GetClientRect(hwnd_, &client)) return;
        POINT origin{client.left, CustomTitleBarHeightPx()};
        if (!ClientToScreen(hwnd_, &origin)) return;
        if (onboardingTipOverlayCache_.valid &&
            onboardingTipOverlayCache_.screenX == origin.x &&
            onboardingTipOverlayCache_.screenY == origin.y) {
            return;
        }
        SetWindowPos(onboardingTipOverlayHwnd_, HWND_TOP, origin.x, origin.y, 0, 0,
            SWP_NOSIZE | SWP_NOACTIVATE);
        onboardingTipOverlayCache_.screenX = origin.x;
        onboardingTipOverlayCache_.screenY = origin.y;
    }

    void RenderOnboardingTipIntoTarget(
        ID2D1RenderTarget* target,
        float clientW,
        float clientH,
        float topInset,
        float dpiScale,
        bool layeredSurface,
        const OnboardingTipAnchor& anchor,
        const D2D1_RECT_F& spot,
        bool hasSpot) {
        if (!target || !dwriteFactory_) return;
        const auto S = [dpiScale](float dip) noexcept { return dip * dpiScale; };
        const auto content = fasticc::BuildOnboardingTipContent(onboardingTipBit_, settings_);
        const auto makeBrush = [&](const D2D1_COLOR_F& c) {
            Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> b;
            target->CreateSolidColorBrush(c, &b);
            return b;
        };
        const auto toColor = [](fasticc::UiRgb c, float a = 1.0f) {
            return D2D1::ColorF(c.Rf(), c.Gf(), c.Bf(), a);
        };

        if (layeredSurface) {
            target->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
            target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        }

        const auto backdropBrush = makeBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.48f));
        const bool isStepTour = !content.steps.empty();
        const std::size_t stepCount = content.steps.size();
        const std::size_t stepIdx = isStepTour ? std::min(onboardingTipStepIndex_, stepCount - 1u) : 0u;
        const bool isFirstStep = stepIdx == 0u;
        const bool isLastStep = isStepTour && (stepIdx + 1u == stepCount);
        const bool stripExpanded = CompareCandidateStripVisible() && !compareCandidateStripCollapsed_;
        const bool isCompareStripStep = isStepTour &&
            onboardingTipBit_ == fasticc::OnboardingTipBit::CompareMode &&
            content.steps[stepIdx].target == fasticc::OnboardingTarget::CompareCandidateStrip;
        const bool showCompareStripMiniDiagram = isCompareStripStep && !stripExpanded;
        const std::wstring stepTitle = isStepTour
            ? ((isCompareStripStep && stripExpanded) ? std::wstring(L"对比临时区（拖拽互换）") : content.steps[stepIdx].title)
            : content.title;
        const std::wstring stepDescription = isStepTour
            ? ((isCompareStripStep && stripExpanded)
                ? std::wstring(L"临时区内互相拖拽缩略图可交换分栏位置；拖到画面分栏可替换，拖到边缘可扩展分屏。")
                : content.steps[stepIdx].description)
            : std::wstring{};
        const float spotCorner = S(isStepTour ? 8.0f : 6.0f);

        const bool drawBackdrop = (onboardingTipBit_ != fasticc::OnboardingTipBit::EditWorkspace);
        if (drawBackdrop && backdropBrush) {
            bool drewCutout = false;
            if (layeredSurface && hasSpot && d2dFactory_) {
                Microsoft::WRL::ComPtr<ID2D1RectangleGeometry> fullGeom;
                Microsoft::WRL::ComPtr<ID2D1RoundedRectangleGeometry> spotGeom;
                Microsoft::WRL::ComPtr<ID2D1PathGeometry> combined;
                Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
                if (SUCCEEDED(d2dFactory_->CreateRectangleGeometry(
                        D2D1::RectF(0.0f, topInset, clientW, clientH), &fullGeom)) &&
                    SUCCEEDED(d2dFactory_->CreateRoundedRectangleGeometry(
                        D2D1::RoundedRect(spot, spotCorner, spotCorner), &spotGeom)) &&
                    SUCCEEDED(d2dFactory_->CreatePathGeometry(&combined)) &&
                    SUCCEEDED(combined->Open(&sink))) {
                    if (SUCCEEDED(fullGeom->CombineWithGeometry(
                            spotGeom.Get(), D2D1_COMBINE_MODE_EXCLUDE, nullptr, sink.Get())) &&
                        SUCCEEDED(sink->Close())) {
                        target->FillGeometry(combined.Get(), backdropBrush.Get());
                        drewCutout = true;
                    }
                }
            }
            if (!drewCutout) {
                if (hasSpot) {
                    if (spot.top > topInset)
                        target->FillRectangle(D2D1::RectF(0.0f, topInset, clientW, spot.top), backdropBrush.Get());
                    if (spot.bottom < clientH)
                        target->FillRectangle(D2D1::RectF(0.0f, spot.bottom, clientW, clientH), backdropBrush.Get());
                    if (spot.left > 0.0f)
                        target->FillRectangle(D2D1::RectF(0.0f, spot.top, spot.left, spot.bottom), backdropBrush.Get());
                    if (spot.right < clientW)
                        target->FillRectangle(D2D1::RectF(spot.right, spot.top, clientW, spot.bottom), backdropBrush.Get());
                } else {
                    target->FillRectangle(D2D1::RectF(0.0f, topInset, clientW, clientH), backdropBrush.Get());
                }
            }
        }
        if (hasSpot) {
            if (isStepTour) {
                if (const auto glowBrush = makeBrush(toColor(fasticc::UiPalette::kBrandAccent, 0.34f))) {
                    target->DrawRoundedRectangle(
                        D2D1::RoundedRect(
                            D2D1::RectF(spot.left - S(3.0f), spot.top - S(3.0f),
                                spot.right + S(3.0f), spot.bottom + S(3.0f)),
                            spotCorner + S(2.0f), spotCorner + S(2.0f)),
                        glowBrush.Get(), S(4.0f));
                }
            }
            if (const auto ringBrush = makeBrush(toColor(fasticc::UiPalette::kBrandAccent, 0.98f))) {
                target->DrawRoundedRectangle(
                    D2D1::RoundedRect(spot, spotCorner, spotCorner), ringBrush.Get(), S(2.2f));
            }
        }

        const float cardW = std::min(S(isStepTour ? 330.0f : 360.0f), std::max(S(240.0f), clientW - S(40.0f)));
        const float padH = S(18.0f);
        const float padV = S(16.0f);
        const float innerW = std::max(S(140.0f), cardW - padH * 2.0f);

        auto makeFormat = [&](float dipSize, DWRITE_FONT_WEIGHT weight) -> IDWriteTextFormat* {
            IDWriteTextFormat* fmt = nullptr;
            if (SUCCEEDED(dwriteFactory_->CreateTextFormat(
                    fasticc::UiTypography::family, nullptr, weight,
                    DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                    S(dipSize), L"zh-CN", &fmt)) && fmt) {
                fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
                fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            }
            return fmt;
        };
        IDWriteTextFormat* titleFmt = makeFormat(15.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        IDWriteTextFormat* bodyFmt = makeFormat(12.8f, DWRITE_FONT_WEIGHT_NORMAL);
        IDWriteTextFormat* hintFmt = makeFormat(11.5f, DWRITE_FONT_WEIGHT_NORMAL);
        IDWriteTextFormat* btnFmt = makeFormat(12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        IDWriteTextFormat* badgeFmt = makeFormat(11.5f, DWRITE_FONT_WEIGHT_BOLD);

        const auto measureHeight = [&](const std::wstring& text, IDWriteTextFormat* fmt, float width) -> float {
            if (!fmt || text.empty()) return 0.0f;
            IDWriteTextLayout* layout = nullptr;
            float h = S(18.0f);
            if (SUCCEEDED(dwriteFactory_->CreateTextLayout(
                    text.c_str(), static_cast<UINT32>(text.size()), fmt, width, S(400.0f), &layout)) && layout) {
                DWRITE_TEXT_METRICS m{};
                if (SUCCEEDED(layout->GetMetrics(&m))) h = std::ceil(m.height);
                SafeRelease(layout);
            }
            return h;
        };

        const std::wstring& displayTitle = stepTitle;
        const float titleTextLeftOffset = isStepTour ? S(28.0f) : S(16.0f);
        const float counterReserve = isStepTour ? S(38.0f) : 0.0f;
        const float titleH = std::max(S(22.0f),
            measureHeight(displayTitle, titleFmt, innerW - titleTextLeftOffset - counterReserve));

        std::vector<float> bulletHeights;
        float bodyTotalH = 0.0f;
        const float bulletGap = S(8.0f);
        if (isStepTour) {
            bodyTotalH = measureHeight(stepDescription, bodyFmt, innerW);
        } else {
            bulletHeights.reserve(content.bullets.size());
            const float bulletTextW = std::max(S(100.0f), innerW - S(16.0f));
            for (const auto& b : content.bullets) {
                const float bh = measureHeight(b, bodyFmt, bulletTextW);
                bulletHeights.push_back(bh);
                bodyTotalH += bh;
            }
            if (content.bullets.size() > 1u) {
                bodyTotalH += bulletGap * static_cast<float>(content.bullets.size() - 1u);
            }
        }

        const float diagramH = showCompareStripMiniDiagram ? S(64.0f) : 0.0f;
        const float diagramGap = showCompareStripMiniDiagram ? S(10.0f) : 0.0f;
        const float footerH = S(32.0f);
        const float cardH = padV + titleH + S(10.0f) + bodyTotalH + diagramGap + diagramH + S(14.0f) + S(1.0f) + S(12.0f) + footerH + padV;

        const float margin = S(16.0f);
        const float gap = S(isStepTour ? 26.0f : 14.0f);
        const float safeLeft = margin;
        const float safeTop = topInset + margin;
        const float safeRight = std::max(safeLeft + cardW, clientW - margin);
        const float safeBottom = std::max(safeTop + cardH, clientH - margin);
        const float centerLeft = (clientW - cardW) * 0.5f;
        const float centerTop = topInset + (clientH - topInset - cardH) * 0.5f;

        float cardLeft = centerLeft;
        float cardTop = centerTop;
        if (hasSpot) {
            switch (anchor.side) {
            case OnboardingAnchorSide::AboveRightAligned:
                cardLeft = spot.right - cardW;
                cardTop = (spot.top - gap - cardH >= safeTop)
                    ? (spot.top - gap - cardH)
                    : ((spot.bottom + gap + cardH <= safeBottom) ? (spot.bottom + gap) : centerTop);
                break;
            case OnboardingAnchorSide::AboveCentered:
                cardLeft = (spot.left + spot.right - cardW) * 0.5f;
                cardTop = (spot.top - gap - cardH >= safeTop)
                    ? (spot.top - gap - cardH)
                    : ((spot.bottom + gap + cardH <= safeBottom) ? (spot.bottom + gap) : centerTop);
                break;
            case OnboardingAnchorSide::BelowCentered:
                cardLeft = (spot.left + spot.right - cardW) * 0.5f;
                cardTop = (spot.bottom + gap + cardH <= safeBottom)
                    ? (spot.bottom + gap)
                    : ((spot.top - gap - cardH >= safeTop) ? (spot.top - gap - cardH) : centerTop);
                break;
            case OnboardingAnchorSide::LeftOfAnchor:
                if (spot.left - gap - cardW >= safeLeft) {
                    cardLeft = spot.left - gap - cardW;
                    cardTop = (spot.top + spot.bottom - cardH) * 0.5f;
                } else {
                    cardLeft = centerLeft;
                    cardTop = (spot.top - gap - cardH >= safeTop)
                        ? (spot.top - gap - cardH) : centerTop;
                }
                break;
            case OnboardingAnchorSide::RightOfAnchor:
                if (spot.right + gap + cardW <= safeRight) {
                    cardLeft = spot.right + gap;
                    cardTop = (spot.top + spot.bottom - cardH) * 0.5f;
                } else {
                    cardLeft = centerLeft;
                    cardTop = (spot.top - gap - cardH >= safeTop)
                        ? (spot.top - gap - cardH) : centerTop;
                }
                break;
            case OnboardingAnchorSide::Center:
            default:
                break;
            }
        }
        cardLeft = std::round(std::clamp(cardLeft, safeLeft, std::max(safeLeft, safeRight - cardW)));
        cardTop = std::round(std::clamp(cardTop, safeTop, std::max(safeTop, safeBottom - cardH)));
        if (isStepTour && hasSpot && CompareCandidateStripVisible() &&
            anchor.side == OnboardingAnchorSide::AboveCentered) {
            const CompareCandidateStripLayout stripLayout = BuildCompareCandidateStripLayout();
            const D2D1_RECT_F stripArea = stripLayout.collapsed ? stripLayout.expandPill : stripLayout.panel;
            if (OnboardingRectValid(stripArea) && spot.top >= stripArea.bottom - S(2.0f) &&
                cardTop + cardH + S(10.0f) > stripArea.top) {
                cardTop = std::round(std::max(safeTop, stripArea.top - S(16.0f) - cardH));
            }
        }
        const D2D1_RECT_F card = D2D1::RectF(cardLeft, cardTop, cardLeft + cardW, cardTop + cardH);
        onboardingTipCardRect_ = card;

        // Draw crisp directional arrow from card edge to spotlight target in step tours.
        if (isStepTour && hasSpot) {
            const float spotCx = (spot.left + spot.right) * 0.5f;
            const float spotCy = (spot.top + spot.bottom) * 0.5f;
            D2D1_POINT_2F pStart{};
            D2D1_POINT_2F pEnd{};
            bool drawArrow = false;
            if (card.right + S(8.0f) <= spot.left) {
                pStart = D2D1::Point2F(card.right + S(3.0f),
                    std::clamp(spotCy, card.top + S(18.0f), card.bottom - S(18.0f)));
                pEnd = D2D1::Point2F(spot.left - S(6.0f), spotCy);
                drawArrow = true;
            } else if (spot.right + S(8.0f) <= card.left) {
                pStart = D2D1::Point2F(card.left - S(3.0f),
                    std::clamp(spotCy, card.top + S(18.0f), card.bottom - S(18.0f)));
                pEnd = D2D1::Point2F(spot.right + S(6.0f), spotCy);
                drawArrow = true;
            } else if (card.bottom + S(8.0f) <= spot.top) {
                pStart = D2D1::Point2F(
                    std::clamp(spotCx, card.left + S(22.0f), card.right - S(22.0f)),
                    card.bottom + S(3.0f));
                pEnd = D2D1::Point2F(spotCx, spot.top - S(6.0f));
                drawArrow = true;
            } else if (spot.bottom + S(8.0f) <= card.top) {
                pStart = D2D1::Point2F(
                    std::clamp(spotCx, card.left + S(22.0f), card.right - S(22.0f)),
                    card.top - S(3.0f));
                pEnd = D2D1::Point2F(spotCx, spot.bottom + S(6.0f));
                drawArrow = true;
            }
            if (drawArrow) {
                const float dx = pEnd.x - pStart.x;
                const float dy = pEnd.y - pStart.y;
                const float len = std::hypot(dx, dy);
                if (len > S(8.0f)) {
                    const float ux = dx / len;
                    const float uy = dy / len;
                    const float headLen = S(8.5f);
                    const float headHalf = S(5.2f);
                    const auto arrowBrush = makeBrush(toColor(fasticc::UiPalette::kBrandAccent, 0.98f));
                    if (arrowBrush) {
                        const D2D1_POINT_2F shaftEnd = D2D1::Point2F(
                            pEnd.x - ux * (headLen * 0.6f), pEnd.y - uy * (headLen * 0.6f));
                        target->DrawLine(pStart, shaftEnd, arrowBrush.Get(), S(2.6f));
                        if (d2dFactory_) {
                            Microsoft::WRL::ComPtr<ID2D1PathGeometry> headGeom;
                            Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
                            if (SUCCEEDED(d2dFactory_->CreatePathGeometry(&headGeom)) &&
                                SUCCEEDED(headGeom->Open(&sink))) {
                                const D2D1_POINT_2F baseL = D2D1::Point2F(
                                    pEnd.x - ux * headLen - uy * headHalf,
                                    pEnd.y - uy * headLen + ux * headHalf);
                                const D2D1_POINT_2F baseR = D2D1::Point2F(
                                    pEnd.x - ux * headLen + uy * headHalf,
                                    pEnd.y - uy * headLen - ux * headHalf);
                                sink->BeginFigure(pEnd, D2D1_FIGURE_BEGIN_FILLED);
                                sink->AddLine(baseL);
                                sink->AddLine(baseR);
                                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                                if (SUCCEEDED(sink->Close())) {
                                    target->FillGeometry(headGeom.Get(), arrowBrush.Get());
                                }
                            }
                        }
                    }
                }
            }
        }

        const float cardRad = S(12.0f);
        struct ShadowLayer { float expand; float offsetY; float alpha; };
        const ShadowLayer shadows[] = {
            {S(8.0f), S(7.0f), 0.04f},
            {S(4.0f), S(4.0f), 0.06f},
            {S(1.5f), S(2.0f), 0.08f},
        };
        for (const auto& sh : shadows) {
            if (const auto sb = makeBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, sh.alpha))) {
                const D2D1_RECT_F sr = D2D1::RectF(
                    card.left - sh.expand, card.top - sh.expand * 0.5f + sh.offsetY,
                    card.right + sh.expand, card.bottom + sh.expand * 0.5f + sh.offsetY);
                target->FillRoundedRectangle(
                    D2D1::RoundedRect(sr, cardRad + sh.expand * 0.5f, cardRad + sh.expand * 0.5f), sb.Get());
            }
        }

        const auto bgBrush = makeBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.995f));
        const auto borderBrush = makeBrush(toColor(fasticc::UiPalette::kBrandLightBorder));
        const auto accentBrush = makeBrush(toColor(fasticc::UiPalette::kBrandAccent));
        const auto textBrush = makeBrush(toColor(fasticc::UiPalette::kTextPrimary));
        const auto subBrush = makeBrush(toColor(fasticc::UiPalette::kTextSecondary));
        const auto dividerBrush = makeBrush(toColor(fasticc::UiPalette::kDivider));
        const auto btnBrush = makeBrush(toColor(
            onboardingTipHoveredPart_ == 1
                ? fasticc::UiPalette::kPrimarySubmitHover
                : fasticc::UiPalette::kPrimarySubmit));
        const auto secondaryFillBrush = makeBrush(toColor(
            onboardingTipHoveredPart_ == 2
                ? fasticc::UiPalette::kSurfacePanel
                : fasticc::UiPalette::kSurfaceCard));
        const auto btnTextBrush = makeBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f));
        const auto dotInactiveBrush = makeBrush(toColor(fasticc::UiPalette::kDivider));

        const D2D1_ROUNDED_RECT rr{card, cardRad, cardRad};
        if (bgBrush) target->FillRoundedRectangle(rr, bgBrush.Get());
        if (borderBrush) target->DrawRoundedRectangle(rr, borderBrush.Get(), S(1.2f));

        float y = card.top + padV;
        if (isStepTour) {
            const float badgeR = S(9.5f);
            const D2D1_POINT_2F bc = D2D1::Point2F(card.left + padH + badgeR, y + titleH * 0.5f);
            if (accentBrush) target->FillEllipse(D2D1::Ellipse(bc, badgeR, badgeR), accentBrush.Get());
            if (badgeFmt && btnTextBrush) {
                const std::wstring numStr = std::to_wstring(stepIdx + 1u);
                badgeFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                badgeFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                target->DrawText(numStr.c_str(), static_cast<UINT32>(numStr.size()),
                    badgeFmt, D2D1::RectF(bc.x - badgeR, bc.y - badgeR, bc.x + badgeR, bc.y + badgeR),
                    btnTextBrush.Get());
            }
            if (hintFmt && subBrush) {
                const std::wstring counterStr = std::to_wstring(stepIdx + 1u) + L"/" + std::to_wstring(stepCount);
                hintFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
                hintFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                target->DrawText(counterStr.c_str(), static_cast<UINT32>(counterStr.size()),
                    hintFmt, D2D1::RectF(card.right - padH - S(38.0f), y, card.right - padH, y + titleH),
                    subBrush.Get());
                hintFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            }
        } else if (accentBrush) {
            target->FillEllipse(
                D2D1::Ellipse(D2D1::Point2F(card.left + padH + S(4.5f), y + titleH * 0.5f), S(4.5f), S(4.5f)),
                accentBrush.Get());
        }
        if (titleFmt && textBrush) {
            titleFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            target->DrawText(displayTitle.c_str(), static_cast<UINT32>(displayTitle.size()),
                titleFmt, D2D1::RectF(card.left + padH + titleTextLeftOffset, y,
                    card.right - padH - counterReserve, y + titleH), textBrush.Get());
        }
        y += titleH + S(10.0f);

        if (isStepTour) {
            if (bodyFmt && textBrush) {
                target->DrawText(stepDescription.c_str(), static_cast<UINT32>(stepDescription.size()), bodyFmt,
                    D2D1::RectF(card.left + padH, y, card.right - padH, y + bodyTotalH + S(2.0f)),
                    textBrush.Get());
            }
            y += bodyTotalH;
            if (showCompareStripMiniDiagram) {
                y += diagramGap;
                const D2D1_RECT_F box = D2D1::RectF(card.left + padH, y, card.right - padH, y + diagramH);
                const auto panelBg = makeBrush(toColor(fasticc::UiPalette::kSurfacePanel, 0.96f));
                const auto chipBg = makeBrush(toColor(fasticc::UiPalette::kSurfaceCard, 0.99f));
                const auto chipHiBg = makeBrush(toColor(fasticc::UiPalette::kBrandLightFill, 0.98f));
                const auto chipBorder = makeBrush(toColor(fasticc::UiPalette::kBrandLightBorder, 0.98f));
                if (panelBg) target->FillRoundedRectangle(D2D1::RoundedRect(box, S(8.0f), S(8.0f)), panelBg.Get());
                if (dividerBrush) target->DrawRoundedRectangle(D2D1::RoundedRect(box, S(8.0f), S(8.0f)), dividerBrush.Get(), S(1.0f));

                // Left schematic: candidate strip [A] [B] [C] [D] with drag-swap arc
                const float cellS = S(26.0f);
                const float cellGap = S(4.5f);
                const float stripX = box.left + S(14.0f);
                const float stripY = box.top + S(20.0f);
                const wchar_t* labels[4] = {L"A", L"B", L"C", L"D"};
                for (int i = 0; i < 4; ++i) {
                    const float cx0 = stripX + static_cast<float>(i) * (cellS + cellGap);
                    const D2D1_RECT_F cr = D2D1::RectF(cx0, stripY, cx0 + cellS, stripY + cellS);
                    const bool swapped = (i == 0 || i == 2);
                    if (auto fill = swapped ? chipHiBg.Get() : chipBg.Get()) {
                        target->FillRoundedRectangle(D2D1::RoundedRect(cr, S(4.5f), S(4.5f)), fill);
                    }
                    if (auto stroke = swapped ? accentBrush.Get() : dividerBrush.Get()) {
                        target->DrawRoundedRectangle(D2D1::RoundedRect(cr, S(4.5f), S(4.5f)), stroke, S(swapped ? 1.5f : 1.0f));
                    }
                    if (badgeFmt && textBrush) {
                        badgeFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                        badgeFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                        target->DrawText(labels[i], 1u, badgeFmt, cr, swapped ? accentBrush.Get() : textBrush.Get());
                    }
                }
                // Swap indicator line between A and C above the strip
                if (accentBrush) {
                    const float ax = stripX + cellS * 0.5f;
                    const float cx = stripX + 2.0f * (cellS + cellGap) + cellS * 0.5f;
                    const float ay = stripY - S(7.5f);
                    target->DrawLine(D2D1::Point2F(ax, ay), D2D1::Point2F(cx, ay), accentBrush.Get(), S(1.6f));
                    target->DrawLine(D2D1::Point2F(ax, ay), D2D1::Point2F(ax, stripY - S(2.0f)), accentBrush.Get(), S(1.5f));
                    target->DrawLine(D2D1::Point2F(cx, ay), D2D1::Point2F(cx, stripY - S(2.0f)), accentBrush.Get(), S(1.5f));
                }
                if (hintFmt && subBrush) {
                    hintFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                    hintFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
                    target->DrawText(L"拖图互换", 4u, hintFmt,
                        D2D1::RectF(stripX, stripY + cellS + S(2.0f), stripX + 4.0f * cellS + 3.0f * cellGap, box.bottom - S(1.0f)),
                        subBrush.Get());
                }

                // Middle arrow ->
                const float midLeft = stripX + 4.0f * cellS + 3.0f * cellGap + S(12.0f);
                const float gridW = S(58.0f);
                const float gridX = box.right - S(14.0f) - gridW;
                const float midX = (midLeft + gridX) * 0.5f;
                const float midY = stripY + cellS * 0.5f;
                if (accentBrush) {
                    target->DrawLine(D2D1::Point2F(midX - S(9.0f), midY), D2D1::Point2F(midX + S(7.0f), midY), accentBrush.Get(), S(1.8f));
                    target->DrawLine(D2D1::Point2F(midX + S(2.5f), midY - S(4.5f)), D2D1::Point2F(midX + S(7.5f), midY), accentBrush.Get(), S(1.8f));
                    target->DrawLine(D2D1::Point2F(midX + S(2.5f), midY + S(4.5f)), D2D1::Point2F(midX + S(7.5f), midY), accentBrush.Get(), S(1.8f));
                }

                // Right schematic: 2x2 four-grid preview
                const float gw = S(27.0f);
                const float gh = S(16.0f);
                const float gGap = S(3.5f);
                const float gridTop = box.top + S(11.0f);
                for (int row = 0; row < 2; ++row) {
                    for (int col = 0; col < 2; ++col) {
                        const float gx0 = gridX + static_cast<float>(col) * (gw + gGap);
                        const float gy0 = gridTop + static_cast<float>(row) * (gh + gGap);
                        const D2D1_RECT_F gr = D2D1::RectF(gx0, gy0, gx0 + gw, gy0 + gh);
                        if (chipHiBg) target->FillRoundedRectangle(D2D1::RoundedRect(gr, S(3.0f), S(3.0f)), chipHiBg.Get());
                        if (chipBorder) target->DrawRoundedRectangle(D2D1::RoundedRect(gr, S(3.0f), S(3.0f)), chipBorder.Get(), S(1.1f));
                    }
                }
                if (hintFmt && subBrush) {
                    hintFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                    hintFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
                    target->DrawText(L"最多 2×2", 6u, hintFmt,
                        D2D1::RectF(gridX - S(6.0f), stripY + cellS + S(2.0f), gridX + gridW + S(6.0f), box.bottom - S(1.0f)),
                        subBrush.Get());
                }
                if (hintFmt) hintFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                y += diagramH;
            }
            y += S(14.0f);
        } else {
            for (std::size_t i = 0; i < content.bullets.size(); ++i) {
                const float bh = bulletHeights[i];
                if (accentBrush) {
                    target->FillEllipse(
                        D2D1::Ellipse(D2D1::Point2F(card.left + padH + S(3.5f), y + S(9.5f)), S(2.4f), S(2.4f)),
                        accentBrush.Get());
                }
                if (bodyFmt && textBrush) {
                    target->DrawText(content.bullets[i].c_str(),
                        static_cast<UINT32>(content.bullets[i].size()), bodyFmt,
                        D2D1::RectF(card.left + padH + S(16.0f), y, card.right - padH, y + bh + S(2.0f)),
                        textBrush.Get());
                }
                y += bh + bulletGap;
            }
            if (!content.bullets.empty()) y -= bulletGap;
            y += S(14.0f);
        }

        if (dividerBrush) {
            target->FillRectangle(
                D2D1::RectF(card.left + padH, y, card.right - padH, y + S(1.0f)), dividerBrush.Get());
        }
        y += S(13.0f);

        onboardingTipDotRects_.clear();
        onboardingTipSecondaryRect_ = D2D1::RectF();

        if (isStepTour) {
            // Progress dots on the left
            const float dotY = y + footerH * 0.5f;
            float dotX = card.left + padH;
            const float dotGap = S(4.5f);
            const float dotH = S(6.0f);
            onboardingTipDotRects_.reserve(stepCount);
            for (std::size_t i = 0u; i < stepCount; ++i) {
                const bool activeDot = (i == stepIdx);
                const float dotW = activeDot ? S(16.0f) : S(6.0f);
                const D2D1_RECT_F visDot = D2D1::RectF(dotX, dotY - dotH * 0.5f, dotX + dotW, dotY + dotH * 0.5f);
                const D2D1_RECT_F hitDot = D2D1::RectF(dotX - S(2.0f), dotY - S(9.0f), dotX + dotW + S(2.0f), dotY + S(9.0f));
                onboardingTipDotRects_.push_back(hitDot);
                const auto fillDot = activeDot ? accentBrush.Get() : dotInactiveBrush.Get();
                if (fillDot) {
                    target->FillRoundedRectangle(D2D1::RoundedRect(visDot, dotH * 0.5f, dotH * 0.5f), fillDot);
                }
                dotX += dotW + dotGap;
            }

            // Primary button (下一步 → / 完成)
            const std::wstring primaryLabel = isLastStep ? L"完成" : L"下一步 →";
            const float ackW = S(isLastStep ? 72.0f : 82.0f);
            const float ackH = S(30.0f);
            onboardingTipAckRect_ = D2D1::RectF(
                card.right - padH - ackW,
                y + (footerH - ackH) * 0.5f,
                card.right - padH,
                y + (footerH + ackH) * 0.5f);

            // Secondary button (关闭 / 上一步)
            const std::wstring secondaryLabel = isFirstStep ? L"关闭" : L"上一步";
            const float secW = S(isFirstStep ? 48.0f : 58.0f);
            onboardingTipSecondaryRect_ = D2D1::RectF(
                onboardingTipAckRect_.left - S(8.0f) - secW,
                y + (footerH - ackH) * 0.5f,
                onboardingTipAckRect_.left - S(8.0f),
                y + (footerH + ackH) * 0.5f);

            if (secondaryFillBrush && onboardingTipHoveredPart_ == 2) {
                target->FillRoundedRectangle(
                    D2D1::RoundedRect(onboardingTipSecondaryRect_, S(6.0f), S(6.0f)),
                    secondaryFillBrush.Get());
            }
            if (!isFirstStep && borderBrush) {
                target->DrawRoundedRectangle(
                    D2D1::RoundedRect(onboardingTipSecondaryRect_, S(6.0f), S(6.0f)),
                    borderBrush.Get(), S(1.0f));
            }
            if (hintFmt && subBrush) {
                hintFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                hintFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                target->DrawText(secondaryLabel.c_str(), static_cast<UINT32>(secondaryLabel.size()),
                    hintFmt, onboardingTipSecondaryRect_, isFirstStep ? subBrush.Get() : textBrush.Get());
            }
            if (btnBrush) {
                target->FillRoundedRectangle(
                    D2D1::RoundedRect(onboardingTipAckRect_, S(7.0f), S(7.0f)), btnBrush.Get());
            }
            if (btnFmt && btnTextBrush) {
                btnFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                btnFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                target->DrawText(primaryLabel.c_str(), static_cast<UINT32>(primaryLabel.size()),
                    btnFmt, onboardingTipAckRect_, btnTextBrush.Get());
            }
        } else {
            const float ackW = S(84.0f);
            const float ackH = S(32.0f);
            onboardingTipAckRect_ = D2D1::RectF(
                card.right - padH - ackW,
                y + (footerH - ackH) * 0.5f,
                card.right - padH,
                y + (footerH + ackH) * 0.5f);

            if (hintFmt && subBrush) {
                hintFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                target->DrawText(content.footerHint.c_str(),
                    static_cast<UINT32>(content.footerHint.size()), hintFmt,
                    D2D1::RectF(card.left + padH, y, onboardingTipAckRect_.left - S(10.0f), y + footerH),
                    subBrush.Get());
            }
            if (btnBrush) {
                target->FillRoundedRectangle(
                    D2D1::RoundedRect(onboardingTipAckRect_, S(7.0f), S(7.0f)), btnBrush.Get());
            }
            if (btnFmt && btnTextBrush) {
                btnFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                btnFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                target->DrawText(L"知道了", 3u, btnFmt, onboardingTipAckRect_, btnTextBrush.Get());
            }
        }

        SafeRelease(titleFmt);
        SafeRelease(bodyFmt);
        SafeRelease(hintFmt);
        SafeRelease(btnFmt);
        SafeRelease(badgeFmt);
    }

    void SyncOnboardingTipOverlayWindow() {
        if (!onboardingTipActive_ || !hwnd_ || !IsWindow(hwnd_) || !IsWindowVisible(hwnd_) ||
            IsIconic(hwnd_) || windowMinimized_ || liveWindowResizeActive_ ||
            toolbarContentTransitionPhase_ != ToolbarContentTransitionPhase::None ||
            onboardingTipToolbarRevealPending_ || onboardingTipEditSyncPending_ ||
            editorLayoutRedrawBarrierActive_ ||
            editWorkspaceEnterVisualActive_ || editWorkspaceExitVisualActive_ ||
            compareEnterVisualActive_ ||
            ControlledGuiValidationMode() || !d2dFactory_ || !dwriteFactory_) {
            HideOnboardingTipOverlay();
            return;
        }
        RECT client{};
        if (!GetClientRect(hwnd_, &client)) return;
        const UINT dpi = std::max<UINT>(96u, GetDpiForWindow(hwnd_));
        const float dpiScale = static_cast<float>(dpi) / 96.0f;
        const auto S = [dpiScale](float dip) noexcept { return dip * dpiScale; };
        const int topInsetPx = CustomTitleBarHeightPx();
        const int overlayW = static_cast<int>(client.right - client.left);
        const int overlayH = static_cast<int>(client.bottom - client.top) - topInsetPx;
        if (overlayW < static_cast<int>(S(260.0f)) || overlayH < static_cast<int>(S(180.0f))) {
            HideOnboardingTipOverlay();
            return;
        }
        POINT origin{client.left, topInsetPx};
        if (!ClientToScreen(hwnd_, &origin)) return;

        const float clientW = static_cast<float>(client.right - client.left);
        const float clientH = static_cast<float>(client.bottom - client.top);
        const float topInset = static_cast<float>(topInsetPx);
        const OnboardingTipAnchor anchor = ResolveOnboardingTipAnchor(onboardingTipBit_);
        D2D1_RECT_F spot = D2D1::RectF();
        const bool hasSpot = anchor.valid &&
            anchor.rect.right > 0.0f && anchor.rect.left < clientW &&
            anchor.rect.bottom > topInset && anchor.rect.top < clientH;
        const auto contentCheck = fasticc::BuildOnboardingTipContent(onboardingTipBit_, settings_);
        if (!contentCheck.steps.empty()) {
            const std::size_t idx = std::min(onboardingTipStepIndex_, contentCheck.steps.size() - 1u);
            if (contentCheck.steps[idx].target != fasticc::OnboardingTarget::None && !hasSpot) {
                HideOnboardingTipOverlay();
                return;
            }
        }
        if (hasSpot) {
            const float pad = S(4.0f);
            spot = D2D1::RectF(
                std::max(0.0f, anchor.rect.left - pad),
                std::max(topInset, anchor.rect.top - pad),
                std::min(clientW, anchor.rect.right + pad),
                std::min(clientH, anchor.rect.bottom + pad));
        }

        const auto sameRect = [](const D2D1_RECT_F& a, const D2D1_RECT_F& b) noexcept {
            return std::fabs(a.left - b.left) < 0.5f && std::fabs(a.top - b.top) < 0.5f &&
                std::fabs(a.right - b.right) < 0.5f && std::fabs(a.bottom - b.bottom) < 0.5f;
        };
        const bool stripOpenNow = CompareCandidateStripVisible() && !compareCandidateStripCollapsed_;
        const auto& prev = onboardingTipOverlayCache_;
        const bool sameContent = prev.valid &&
            prev.bit == onboardingTipBit_ &&
            prev.stepIndex == onboardingTipStepIndex_ &&
            prev.width == overlayW && prev.height == overlayH &&
            prev.dpi == dpi && prev.hasSpot == hasSpot &&
            (!hasSpot || sameRect(prev.spot, spot)) &&
            prev.hoveredPart == onboardingTipHoveredPart_ &&
            prev.candidateStripOpen == stripOpenNow;
        if (sameContent && onboardingTipOverlayHwnd_ && IsWindow(onboardingTipOverlayHwnd_) &&
            IsWindowVisible(onboardingTipOverlayHwnd_)) {
            if (prev.screenX != origin.x || prev.screenY != origin.y) {
                SyncOnboardingTipOverlayPosition();
            }
            return;
        }

        if (!EnsureOnboardingTipOverlayWindow()) return;

        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = overlayW;
        bmi.bmiHeader.biHeight = -overlayH;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        HDC screenDc = GetDC(hwnd_);
        HDC memDc = screenDc ? CreateCompatibleDC(screenDc) : nullptr;
        HBITMAP dib = (screenDc && memDc)
            ? CreateDIBSection(screenDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
        if (screenDc) ReleaseDC(hwnd_, screenDc);
        if (!memDc || !dib || !bits) {
            if (dib) DeleteObject(dib);
            if (memDc) DeleteDC(memDc);
            return;
        }
        HGDIOBJ oldBmp = SelectObject(memDc, dib);

        const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f, 96.0f, D2D1_RENDER_TARGET_USAGE_NONE, D2D1_FEATURE_LEVEL_DEFAULT);
        Microsoft::WRL::ComPtr<ID2D1DCRenderTarget> dcTarget;
        HRESULT hr = d2dFactory_->CreateDCRenderTarget(&props, &dcTarget);
        if (SUCCEEDED(hr) && dcTarget) {
            RECT subRect{0, 0, overlayW, overlayH};
            hr = dcTarget->BindDC(memDc, &subRect);
            if (SUCCEEDED(hr)) {
                dcTarget->BeginDraw();
                dcTarget->SetTransform(D2D1::Matrix3x2F::Translation(0.0f, -topInset));
                RenderOnboardingTipIntoTarget(
                    dcTarget.Get(), clientW, clientH, topInset, dpiScale, true, anchor, spot, hasSpot);
                dcTarget->SetTransform(D2D1::Matrix3x2F::Identity());
                hr = dcTarget->EndDraw();
            }
        }
        GdiFlush();

        if (SUCCEEDED(hr)) {
            POINT srcPt{};
            SIZE sz{overlayW, overlayH};
            BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
            if (UpdateLayeredWindow(onboardingTipOverlayHwnd_, nullptr, &origin, &sz, memDc,
                    &srcPt, 0, &blend, ULW_ALPHA)) {
                SetWindowPos(onboardingTipOverlayHwnd_, HWND_TOP, origin.x, origin.y,
                    overlayW, overlayH, SWP_NOACTIVATE | SWP_SHOWWINDOW);
                onboardingTipOverlayCache_ = OnboardingOverlayRenderKey{
                    true, onboardingTipBit_, onboardingTipStepIndex_, origin.x, origin.y,
                    overlayW, overlayH, dpi, hasSpot, spot, onboardingTipHoveredPart_, stripOpenNow};
            }
        }

        if (oldBmp && oldBmp != HGDI_ERROR) SelectObject(memDc, oldBmp);
        DeleteObject(dib);
        DeleteDC(memDc);
    }

    void DrawOnboardingTipOverlay() {
        SyncOnboardingModeTip();
        if (!onboardingTipActive_ || !renderTarget_ || !dwriteFactory_ || !timelineTextFormat_) {
            if (!ControlledGuiValidationMode()) onboardingTipOverlaySyncPending_ = false;
            return;
        }
        if (!ControlledGuiValidationMode()) {
            // Render Layer 2 on an owned premultiplied WS_EX_LAYERED popup window
            // after EndPaint so native child HWNDs (toolbar buttons, edit fields,
            // sliders) are uniformly dimmed instead of punching through D2D.
            onboardingTipOverlaySyncPending_ = true;
            return;
        }

        const float dpiScale = std::max(1.0f, static_cast<float>(GetDpiForWindow(hwnd_)) / 96.0f);
        const auto S = [dpiScale](float dip) noexcept { return dip * dpiScale; };
        RECT client{};
        GetClientRect(hwnd_, &client);
        const float clientW = static_cast<float>(client.right - client.left);
        const float clientH = static_cast<float>(client.bottom - client.top);
        const float topInset = static_cast<float>(CustomTitleBarHeightPx());
        if (clientW < S(260.0f) || clientH - topInset < S(180.0f)) return;

        const OnboardingTipAnchor anchor = ResolveOnboardingTipAnchor(onboardingTipBit_);
        D2D1_RECT_F spot = D2D1::RectF();
        const bool hasSpot = anchor.valid &&
            anchor.rect.right > 0.0f && anchor.rect.left < clientW &&
            anchor.rect.bottom > topInset && anchor.rect.top < clientH;
        const auto contentCheck = fasticc::BuildOnboardingTipContent(onboardingTipBit_, settings_);
        if (!contentCheck.steps.empty()) {
            const std::size_t idx = std::min(onboardingTipStepIndex_, contentCheck.steps.size() - 1u);
            if (contentCheck.steps[idx].target != fasticc::OnboardingTarget::None && !hasSpot) {
                return;
            }
        }
        if (hasSpot) {
            const float pad = S(4.0f);
            spot = D2D1::RectF(
                std::max(0.0f, anchor.rect.left - pad),
                std::max(topInset, anchor.rect.top - pad),
                std::min(clientW, anchor.rect.right + pad),
                std::min(clientH, anchor.rect.bottom + pad));
        }

        RenderOnboardingTipIntoTarget(
            renderTarget_, clientW, clientH, topInset, dpiScale, false, anchor, spot, hasSpot);

        if (advancedPreviewHost_.ActiveMode() == qiewer::preview::AdvancedPreviewMode::Model3D) {
            SyncAdvancedPreviewToolbarOcclusion();
        }
    }

    void DrawModeGuidanceOverlay() {
        if (!renderTarget_ || !timelineTextFormat_ || !dwriteFactory_) {
            modeGuidanceRect_ = modeGuidanceTriggerRect_ = modeGuidancePopupRect_ = D2D1::RectF();
            return;
        }
        const ModeGuidanceSpec spec = ModeGuidancePopupAvailable() ? BuildModeGuidanceSpec() : ModeGuidanceSpec{};
        if (spec.title.empty() || spec.sections.empty()) {
            modeGuidanceRect_ = modeGuidanceTriggerRect_ = modeGuidancePopupRect_ = D2D1::RectF();
            const bool wasActive = modeGuidancePopupOpen_ || modeGuidancePopupAnimating_;
            modeGuidancePopupOpen_ = false;
            modeGuidancePopupAnimating_ = false;
            if (wasActive) {
                SyncModeGuidanceTooltipActivation();
                SyncAdvancedPreviewToolbarOcclusion();
            }
            modeGuidanceScrollOffset_ = modeGuidanceScrollMaximum_ = 0.0f;
            return;
        }

        modeGuidanceStartedAt_ = 1u;
        const bool fullEditor = FullEditorVisible();
        const D2D1_RECT_F rail = fullEditor ? EditorToolRailAnimatedRect() : D2D1::RectF();
        modeGuidanceTriggerRect_ = D2D1::RectF();
        if (fullEditor) {
            if (rail.right > rail.left && rail.bottom > rail.top)
                modeGuidanceTriggerRect_ = EditorModeGuidanceControlRect(rail);
        } else {
            const auto panel = ToolbarPanelRect();
            RECT helpRect{};
            if (panel.right > panel.left && panel.bottom > panel.top && modeHelpButton_ &&
                GetWindowRect(modeHelpButton_, &helpRect)) {
                MapWindowPoints(nullptr, hwnd_, reinterpret_cast<POINT*>(&helpRect), 2);
                modeGuidanceTriggerRect_ = D2D1::RectF(static_cast<float>(helpRect.left),
                    static_cast<float>(helpRect.top), static_cast<float>(helpRect.right),
                    static_cast<float>(helpRect.bottom));
            }
        }
        if (modeGuidanceTriggerRect_.right <= modeGuidanceTriggerRect_.left ||
            modeGuidanceTriggerRect_.bottom <= modeGuidanceTriggerRect_.top ||
            (modeHelpButton_ && !modeGuidancePopupOpen_ && !modeGuidancePopupAnimating_)) {
            // Native button paints its own glyph; closed help needs no text layouts.
            modeGuidanceRect_ = modeGuidanceTriggerRect_;
            modeGuidancePopupRect_ = D2D1::RectF();
            return;
        }
        const RECT viewport = OverlaySafeViewportRect();
        const float padH = UiF(14.0f);
        const float padV = UiF(10.0f);
        const float horizontalMargin = UiF(10.0f);
        const float viewportWidth = std::max(UiF(1.0f),
            static_cast<float>(viewport.right - viewport.left) - horizontalMargin * 2.0f - UiF(26.0f));
        const float canvasWidth = FullEditorVisible()
            ? CurrentEditorShellLayout().safeCanvas.right -
                EditorToolRailAnimatedRect().right - UiF(14.0f)
            : viewportWidth;
        const float availableWidth = std::max(UiF(1.0f), std::min(viewportWidth, canvasWidth));
        const float baseFont = UiF(fasticc::UiTypography::body);
        const float titleFont = UiF(fasticc::UiTypography::title);
        const float sectionFont = UiF(fasticc::UiTypography::section);
        const float keyFont = UiF(fasticc::UiTypography::auxiliary);
        const float noteFont = UiF(fasticc::UiTypography::compact);
        const float keyPadH = UiF(6.0f);
        const float minimumKeyHeight = UiF(20.0f);
        const float minimumRowHeight = UiF(24.0f);
        const float rowGap = UiF(4.0f);
        const float colGap = UiF(16.0f);
        const float sectionGap = UiF(12.0f);

        auto createTextLayout = [&](const std::wstring& text, float maxW, float fontSize,
                                    DWRITE_FONT_WEIGHT weight, DWRITE_WORD_WRAPPING wrap,
                                    DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING) -> IDWriteTextLayout* {
            IDWriteTextLayout* layout = nullptr;
            if (FAILED(dwriteFactory_->CreateTextLayout(
                    text.c_str(), static_cast<UINT32>(text.size()), timelineTextFormat_,
                    std::max(UiF(1.0f), maxW), UiF(4000.0f), &layout)) || !layout) {
                SafeRelease(layout);
                return nullptr;
            }
            const DWRITE_TEXT_RANGE all{0u, static_cast<UINT32>(text.size())};
            layout->SetFontSize(fontSize, all);
            layout->SetFontWeight(weight, all);
            layout->SetTextAlignment(align);
            layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            layout->SetWordWrapping(wrap);
            return layout;
        };

        // Compute a lightweight content signature so repeated animation/scroll frames
        // reuse cached DirectWrite layouts instead of recreating ~100+ layouts per frame.
        auto hashStr = [](std::uint64_t h, const std::wstring& s) noexcept -> std::uint64_t {
            for (wchar_t ch : s) {
                h ^= static_cast<std::uint64_t>(ch);
                h *= 1099511628211ull;
            }
            h ^= 0xffull;
            h *= 1099511628211ull;
            return h;
        };
        std::uint64_t specHash = 14695981039346656037ull;
        specHash = hashStr(specHash, spec.title);
        for (const auto& section : spec.sections) {
            specHash = hashStr(specHash, section.heading);
            for (const auto& item : section.items) {
                specHash = hashStr(specHash, item.label);
                specHash = hashStr(specHash, item.key);
            }
            for (const auto& note : section.notes) {
                specHash = hashStr(specHash, note);
            }
        }
        const UINT layoutDpi = currentDpi_ == 0u ? 96u : currentDpi_;
        const float maxInner = std::max(UiF(1.0f), std::min(UiF(560.0f), availableWidth) - padH * 2.0f);

        auto buildGuidanceCacheForWidth = [&](float layoutInnerWidth) {
            ReleaseModeGuidanceLayoutCache();
            auto measureText = [&](const std::wstring& text, float width, float fontSize,
                                   DWRITE_WORD_WRAPPING wrap) {
                DWRITE_TEXT_METRICS metrics{};
                IDWriteTextLayout* layout = createTextLayout(text, width, fontSize,
                    DWRITE_FONT_WEIGHT_NORMAL, wrap);
                if (layout) {
                    layout->GetMetrics(&metrics);
                    SafeRelease(layout);
                }
                return metrics;
            };
            auto naturalWidth = [&](const std::wstring& text, float fontSize) {
                return measureText(text, 32768.0f, fontSize,
                    DWRITE_WORD_WRAPPING_NO_WRAP).widthIncludingTrailingWhitespace;
            };

            IDWriteTextLayout* titleLayout = createTextLayout(
                spec.title, layoutInnerWidth, titleFont, DWRITE_FONT_WEIGHT_NORMAL,
                DWRITE_WORD_WRAPPING_WRAP);
            DWRITE_TEXT_METRICS tm{};
            if (titleLayout) titleLayout->GetMetrics(&tm);
            const float outTitleHeight = std::max(UiF(18.0f), tm.height);
            float y = padV + outTitleHeight + UiF(8.0f);
            const bool twoCols = layoutInnerWidth >= UiF(400.0f);

            modeGuidanceLayoutCache_.titleLayout = titleLayout;
            modeGuidanceLayoutCache_.titleHeight = outTitleHeight;

            for (std::size_t sIdx = 0u; sIdx < spec.sections.size(); ++sIdx) {
                const auto& src = spec.sections[sIdx];
                if (src.items.empty() && src.notes.empty()) continue;
                ModeGuidanceCachedSection ms;
                ms.heading = src.heading;
                ms.columns = (twoCols && src.items.size() >= 2u) ? 2 : 1;
                ms.colWidth = ms.columns == 2
                    ? std::max(UiF(1.0f), (layoutInnerWidth - colGap) * 0.5f)
                    : layoutInnerWidth;

                if (!modeGuidanceLayoutCache_.sections.empty()) y += sectionGap;
                if (!ms.heading.empty()) {
                    ms.headingLayout = createTextLayout(ms.heading, layoutInnerWidth, sectionFont,
                        DWRITE_FONT_WEIGHT_NORMAL, DWRITE_WORD_WRAPPING_CHARACTER);
                    DWRITE_TEXT_METRICS hm{};
                    if (ms.headingLayout) ms.headingLayout->GetMetrics(&hm);
                    ms.headingHeight = std::max(UiF(18.0f), hm.height);
                    y += ms.headingHeight + UiF(3.0f);
                }
                for (const auto& item : src.items) {
                    ModeGuidanceCachedItem measured;
                    measured.label = item.label;
                    measured.key = item.key;
                    const float naturalKey = naturalWidth(item.key, keyFont) + 2.0f * keyPadH;
                    const float naturalLabel = naturalWidth(item.label, baseFont);
                    measured.stacked = naturalKey + naturalLabel + UiF(10.0f) > ms.colWidth;
                    measured.keyWidth = std::min(ms.colWidth, std::max(UiF(24.0f), naturalKey));
                    measured.labelWidth = measured.stacked ? ms.colWidth :
                        std::max(UiF(1.0f), ms.colWidth - measured.keyWidth - UiF(8.0f));
                    measured.labelLayout = createTextLayout(item.label, measured.labelWidth, baseFont,
                        DWRITE_FONT_WEIGHT_NORMAL, DWRITE_WORD_WRAPPING_CHARACTER);
                    DWRITE_TEXT_METRICS lm{};
                    if (measured.labelLayout) measured.labelLayout->GetMetrics(&lm);
                    measured.labelHeight = std::max(baseFont, lm.height);
                    measured.keyLayout = createTextLayout(item.key,
                        std::max(UiF(1.0f), measured.keyWidth - 2.0f * keyPadH), keyFont,
                        DWRITE_FONT_WEIGHT_NORMAL, DWRITE_WORD_WRAPPING_CHARACTER,
                        DWRITE_TEXT_ALIGNMENT_CENTER);
                    DWRITE_TEXT_METRICS km{};
                    if (measured.keyLayout) measured.keyLayout->GetMetrics(&km);
                    measured.keyTextHeight = km.height;
                    measured.keyHeight = std::max(minimumKeyHeight, km.height + UiF(4.0f));
                    measured.height = std::max(minimumRowHeight, measured.stacked
                        ? measured.labelHeight + UiF(3.0f) + measured.keyHeight
                        : std::max(measured.labelHeight, measured.keyHeight));
                    const auto row = ms.items.size() / static_cast<std::size_t>(ms.columns);
                    if (row == ms.rowHeights.size()) ms.rowHeights.push_back(0.0f);
                    ms.rowHeights[row] = std::max(ms.rowHeights[row], measured.height);
                    ms.items.push_back(std::move(measured));
                }
                for (const float rowHeight : ms.rowHeights) y += rowHeight + rowGap;
                for (const auto& note : src.notes) {
                    IDWriteTextLayout* nl = createTextLayout(
                        note, layoutInnerWidth, noteFont, DWRITE_FONT_WEIGHT_NORMAL,
                        DWRITE_WORD_WRAPPING_CHARACTER);
                    DWRITE_TEXT_METRICS nm{};
                    if (nl) nl->GetMetrics(&nm);
                    const float nh = std::max(UiF(15.0f), nm.height);
                    ms.notes.push_back(ModeGuidanceCachedNote{note, nh, nl});
                    y += nh + UiF(3.0f);
                }
                modeGuidanceLayoutCache_.sections.push_back(std::move(ms));
            }
            modeGuidanceLayoutCache_.contentHash = specHash;
            modeGuidanceLayoutCache_.innerWidth = layoutInnerWidth;
            modeGuidanceLayoutCache_.dpi = layoutDpi;
            modeGuidanceLayoutCache_.totalContentHeight = y + padV;
            modeGuidanceLayoutCache_.valid = true;
        };

        const bool cacheHitForMaxInner = modeGuidanceLayoutCache_.valid &&
            modeGuidanceLayoutCache_.contentHash == specHash &&
            modeGuidanceLayoutCache_.dpi == layoutDpi &&
            modeGuidanceLayoutCache_.innerWidth <= maxInner + 0.5f;
        float innerWidth = cacheHitForMaxInner ? modeGuidanceLayoutCache_.innerWidth : 0.0f;
        if (!cacheHitForMaxInner) {
            auto measureText = [&](const std::wstring& text, float width, float fontSize,
                                   DWRITE_WORD_WRAPPING wrap) {
                DWRITE_TEXT_METRICS metrics{};
                IDWriteTextLayout* layout = createTextLayout(text, width, fontSize,
                    DWRITE_FONT_WEIGHT_NORMAL, wrap);
                if (layout) {
                    layout->GetMetrics(&metrics);
                    SafeRelease(layout);
                }
                return metrics;
            };
            auto naturalWidth = [&](const std::wstring& text, float fontSize) {
                return measureText(text, 32768.0f, fontSize,
                    DWRITE_WORD_WRAPPING_NO_WRAP).widthIncludingTrailingWhitespace;
            };
            std::size_t totalItems = 0u;
            float maxItemNeed = 0.0f;
            float maxNoteNatural = 0.0f;
            float maxHeadingWidth = 0.0f;
            const float titleWidth = naturalWidth(spec.title, titleFont);
            for (const auto& section : spec.sections) {
                if (!section.heading.empty()) {
                    maxHeadingWidth = std::max(maxHeadingWidth,
                        naturalWidth(section.heading, sectionFont));
                }
                totalItems += section.items.size();
                for (const auto& item : section.items) {
                    const float labelW = naturalWidth(item.label, baseFont);
                    const float keyW = naturalWidth(item.key, keyFont) + keyPadH * 2.0f;
                    maxItemNeed = std::max(maxItemNeed, labelW + UiF(12.0f) + keyW);
                }
                for (const auto& note : section.notes) {
                    maxNoteNatural = std::max(maxNoteNatural,
                        naturalWidth(note, noteFont) + UiF(8.0f));
                }
            }
            if (maxInner >= UiF(400.0f) && totalItems >= 3u) {
                const float colNatural = std::max(UiF(190.0f), std::min((maxInner - colGap) * 0.5f, maxItemNeed));
                innerWidth = std::min(maxInner, std::max(colNatural * 2.0f + colGap,
                    std::min(maxInner, std::max(titleWidth, maxNoteNatural))));
            } else {
                const float singleNeed = std::max({titleWidth, maxHeadingWidth, maxItemNeed,
                    std::min(maxInner, maxNoteNatural)});
                innerWidth = std::min(maxInner, std::max(UiF(210.0f), singleNeed));
            }
            buildGuidanceCacheForWidth(innerWidth);
        }

        float titleHeight = modeGuidanceLayoutCache_.titleHeight;
        float totalContentHeight = modeGuidanceLayoutCache_.totalContentHeight;

        const float width = std::min(innerWidth + padH * 2.0f, availableWidth);
        const auto panelForHeight = FullEditorVisible() ? D2D1::RectF() : ToolbarPanelBaseRect();
        const float popupBottom = FullEditorVisible()
            ? static_cast<float>(viewport.bottom) - UiF(6.0f)
            : std::min(static_cast<float>(viewport.bottom) - UiF(6.0f), panelForHeight.top - UiF(6.0f));
        const float maxPopupHeight = std::max(0.0f,
            popupBottom - static_cast<float>(viewport.top) - UiF(6.0f));
        if (maxPopupHeight < UiF(28.0f) || availableWidth < UiF(40.0f)) {
            modeGuidancePopupRect_ = D2D1::RectF();
            modeGuidanceRect_ = modeGuidanceTriggerRect_;
            return;
        }
        float height = std::min(maxPopupHeight, std::max(UiF(28.0f), totalContentHeight));

        const float diameter = UiF(22.0f);
        D2D1_POINT_2F anchor{};
        D2D1_RECT_F finalPopupRect{};

        if (FullEditorVisible()) {
            anchor = D2D1::Point2F(rail.right + UiF(8.0f), modeGuidanceTriggerRect_.top);
            const auto canvas = CurrentEditorShellLayout().safeCanvas;
            const float canvasRight = std::max(anchor.x + UiF(1.0f),
                std::min(canvas.right, static_cast<float>(viewport.right)) - UiF(6.0f));
            const float visibleWidth = std::min(width, std::max(UiF(1.0f), canvasRight - anchor.x));
            if (visibleWidth + 0.5f < width) {
                innerWidth = std::max(UiF(1.0f), visibleWidth - padH * 2.0f);
                if (!modeGuidanceLayoutCache_.valid ||
                    std::fabs(modeGuidanceLayoutCache_.innerWidth - innerWidth) > 0.5f) {
                    buildGuidanceCacheForWidth(innerWidth);
                }
                titleHeight = modeGuidanceLayoutCache_.titleHeight;
                totalContentHeight = modeGuidanceLayoutCache_.totalContentHeight;
                height = std::min(maxPopupHeight, std::max(UiF(28.0f), totalContentHeight));
            }
            const float left = std::min(anchor.x, canvasRight - visibleWidth);
            const float top = std::clamp(anchor.y, static_cast<float>(viewport.top) + UiF(6.0f),
                std::max(static_cast<float>(viewport.top) + UiF(6.0f),
                    static_cast<float>(viewport.bottom) - height - UiF(6.0f)));
            finalPopupRect = D2D1::RectF(left, top, left + visibleWidth, top + height);
        } else {
            anchor = D2D1::Point2F(modeGuidanceTriggerRect_.left, popupBottom);
            const float left = std::clamp(anchor.x, static_cast<float>(viewport.left) + UiF(6.0f),
                std::max(static_cast<float>(viewport.left) + UiF(6.0f),
                    static_cast<float>(viewport.right) - width - UiF(6.0f)));
            const float bottom = std::max(static_cast<float>(viewport.top) + height + UiF(6.0f),
                std::min(anchor.y, static_cast<float>(viewport.bottom) - UiF(6.0f)));
            finalPopupRect = D2D1::RectF(left, bottom - height, left + width, bottom);
            const D2D1_RECT_F bounds = D2D1::RectF(
                static_cast<float>(viewport.left) + UiF(6.0f),
                static_cast<float>(viewport.top) + UiF(6.0f),
                static_cast<float>(viewport.right) - UiF(6.0f), popupBottom);
            finalPopupRect = KeepMetadataHudClearOfPersistentOverlays(finalPopupRect, bounds, true);
        }

        modeGuidanceScrollMaximum_ = std::max(0.0f, totalContentHeight - height);
        modeGuidanceScrollOffset_ = std::clamp(modeGuidanceScrollOffset_, 0.0f, modeGuidanceScrollMaximum_);
        const float finalWidth = finalPopupRect.right - finalPopupRect.left;
        const float progress = ModeGuidancePopupProgress();
        const D2D1_RECT_F rect = FullEditorVisible()
            ? D2D1::RectF(finalPopupRect.left, finalPopupRect.top,
                finalPopupRect.left + finalWidth * progress,
                finalPopupRect.top + height * progress)
            : D2D1::RectF(finalPopupRect.left, finalPopupRect.bottom - height * progress,
                finalPopupRect.left + finalWidth * progress, finalPopupRect.bottom);
        modeGuidancePopupRect_ = progress > 0.001f ? rect : D2D1::RectF();
        // Model3D syncs the child window region right after EndDraw/Present1
        // so the hole never opens over an unpresented black parent backdrop.
        if (advancedPreviewHost_.Browse2DActive() &&
            (modeGuidancePopupOpen_ || modeGuidancePopupAnimating_)) SyncAdvancedPreviewToolbarOcclusion();
        modeGuidanceRect_ = D2D1::RectF(
            std::min(modeGuidanceTriggerRect_.left, finalPopupRect.left),
            std::min(modeGuidanceTriggerRect_.top, finalPopupRect.top),
            std::max(modeGuidanceTriggerRect_.right, finalPopupRect.right),
            std::max(modeGuidanceTriggerRect_.bottom, finalPopupRect.bottom));

        ID2D1SolidColorBrush* triggerBackground = GetCachedSolidColorBrush(
            modeGuidancePopupOpen_
                ? PaletteColor(fasticc::UiPalette::kBrandLightFill)
                : PaletteColor(fasticc::UiPalette::kSurfaceCard));
        ID2D1SolidColorBrush* triggerText = GetCachedSolidColorBrush(
            PaletteColor(fasticc::UiPalette::kNeutralIcon));
        if (!modeHelpButton_ && triggerBackground) renderTarget_->FillEllipse(
            D2D1::Ellipse(
                D2D1::Point2F((modeGuidanceTriggerRect_.left + modeGuidanceTriggerRect_.right) * 0.5f,
                    (modeGuidanceTriggerRect_.top + modeGuidanceTriggerRect_.bottom) * 0.5f),
                diameter * 0.5f, diameter * 0.5f),
            triggerBackground);
        if (triggerText && !modeHelpButton_) {
            const wchar_t question[] = L"?";
            timelineTextFormat_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            timelineTextFormat_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            renderTarget_->DrawTextW(question, 1u, timelineTextFormat_,
                modeGuidanceTriggerRect_, triggerText, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            timelineTextFormat_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            timelineTextFormat_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        }
        SafeRelease(triggerText);
        SafeRelease(triggerBackground);

        if (progress <= 0.001f) {
            return;
        }

        ID2D1SolidColorBrush* background = GetCachedSolidColorBrushWithOpacity(
            PaletteColor(fasticc::UiPalette::kSurfaceCard, 1.0f), progress);
        ID2D1SolidColorBrush* border = GetCachedSolidColorBrushWithOpacity(
            PaletteColor(fasticc::UiPalette::kControlBorder, 1.0f), progress);
        ID2D1SolidColorBrush* titleBrush = GetCachedSolidColorBrushWithOpacity(
            PaletteColor(fasticc::UiPalette::kTextPrimary, 1.0f), progress);
        ID2D1SolidColorBrush* dividerBrush = GetCachedSolidColorBrushWithOpacity(
            PaletteColor(fasticc::UiPalette::kDivider, 1.0f), progress);
        ID2D1SolidColorBrush* headingBrush = GetCachedSolidColorBrushWithOpacity(
            PaletteColor(fasticc::UiPalette::kTextSecondary, 1.0f), progress);
        ID2D1SolidColorBrush* itemTextBrush = GetCachedSolidColorBrushWithOpacity(
            PaletteColor(fasticc::UiPalette::kTextPrimary, 1.0f), progress);
        ID2D1SolidColorBrush* noteBrush = GetCachedSolidColorBrushWithOpacity(
            PaletteColor(fasticc::UiPalette::kTextSecondary, 1.0f), progress);
        ID2D1SolidColorBrush* keyBgBrush = GetCachedSolidColorBrushWithOpacity(
            PaletteColor(fasticc::UiPalette::kQuietControlFill, 1.0f), progress);
        ID2D1SolidColorBrush* keyBorderBrush = GetCachedSolidColorBrushWithOpacity(
            PaletteColor(fasticc::UiPalette::kControlBorder, 1.0f), progress);
        ID2D1SolidColorBrush* keyTextBrush = GetCachedSolidColorBrushWithOpacity(
            PaletteColor(fasticc::UiPalette::kTextPrimary, 1.0f), progress);

        renderTarget_->PushAxisAlignedClip(rect, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        if (background) {
            renderTarget_->FillRoundedRectangle(
                D2D1::RoundedRect(rect, UiF(8.0f), UiF(8.0f)), background);
        }
        if (border) {
            renderTarget_->DrawRoundedRectangle(
                D2D1::RoundedRect(rect, UiF(8.0f), UiF(8.0f)), border, UiF(1.0f));
        }

        const float contentLeft = finalPopupRect.left + padH;
        float cursorY = finalPopupRect.top + padV - modeGuidanceScrollOffset_;
        if (titleBrush && modeGuidanceLayoutCache_.titleLayout) {
            if (headingBrush) {
                renderTarget_->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(contentLeft, cursorY + UiF(2.0f),
                        contentLeft + UiF(3.0f), cursorY + titleHeight - UiF(2.0f)),
                        UiF(1.5f), UiF(1.5f)), headingBrush);
            }
            renderTarget_->DrawTextLayout(
                D2D1::Point2F(contentLeft + UiF(10.0f), cursorY),
                modeGuidanceLayoutCache_.titleLayout, titleBrush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
        cursorY += titleHeight + UiF(4.0f);
        if (dividerBrush) {
            renderTarget_->DrawLine(
                D2D1::Point2F(contentLeft, cursorY),
                D2D1::Point2F(contentLeft + innerWidth, cursorY),
                dividerBrush, UiF(1.0f));
        }
        cursorY += UiF(4.0f);

        for (std::size_t sIdx = 0u; sIdx < modeGuidanceLayoutCache_.sections.size(); ++sIdx) {
            const auto& sec = modeGuidanceLayoutCache_.sections[sIdx];
            if (sIdx > 0u) {
                if (dividerBrush) renderTarget_->DrawLine(
                    D2D1::Point2F(contentLeft, cursorY + sectionGap * 0.5f),
                    D2D1::Point2F(contentLeft + innerWidth, cursorY + sectionGap * 0.5f),
                    dividerBrush, UiF(1.0f));
                cursorY += sectionGap;
            }
            if (!sec.heading.empty()) {
                if (headingBrush && sec.headingLayout) {
                    renderTarget_->DrawTextLayout(
                        D2D1::Point2F(contentLeft, cursorY),
                        sec.headingLayout, headingBrush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                }
                cursorY += sec.headingHeight + UiF(3.0f);
            }
            if (!sec.items.empty()) {
                for (std::size_t r = 0u; r < sec.rowHeights.size(); ++r) {
                    const float rowHeight = sec.rowHeights[r];
                    for (int c = 0; c < sec.columns; ++c) {
                        const std::size_t idx = r * static_cast<std::size_t>(sec.columns) +
                            static_cast<std::size_t>(c);
                        if (idx >= sec.items.size()) break;
                        const auto& item = sec.items[idx];
                        const float cellLeft = contentLeft + static_cast<float>(c) * (sec.colWidth + colGap);
                        const float cellRight = cellLeft + sec.colWidth;
                        const float labelY = item.stacked ? cursorY :
                            cursorY + (rowHeight - item.labelHeight) * 0.5f;
                        const float pillTop = item.stacked ? cursorY + item.labelHeight + UiF(3.0f) :
                            cursorY + (rowHeight - item.keyHeight) * 0.5f;
                        const float pillLeft = item.stacked ? cellLeft : cellRight - item.keyWidth;
                        const D2D1_RECT_F pillRect = D2D1::RectF(
                            pillLeft, pillTop, pillLeft + item.keyWidth, pillTop + item.keyHeight);
                        const auto pillRRect = D2D1::RoundedRect(pillRect, UiF(4.0f), UiF(4.0f));
                        if (keyBgBrush) renderTarget_->FillRoundedRectangle(pillRRect, keyBgBrush);
                        if (keyBorderBrush) renderTarget_->DrawRoundedRectangle(pillRRect, keyBorderBrush, UiF(1.0f));
                        if (itemTextBrush && item.labelLayout) {
                            renderTarget_->DrawTextLayout(D2D1::Point2F(cellLeft, labelY),
                                item.labelLayout, itemTextBrush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                        }
                        if (keyTextBrush && item.keyLayout) {
                            const float ky = pillTop + std::max(0.0f, (item.keyHeight - item.keyTextHeight) * 0.5f);
                            renderTarget_->DrawTextLayout(D2D1::Point2F(pillLeft + keyPadH, ky),
                                item.keyLayout, keyTextBrush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                        }
                    }
                    cursorY += rowHeight + rowGap;
                }
            }
            for (const auto& note : sec.notes) {
                if (noteBrush && note.layout) {
                    renderTarget_->DrawTextLayout(
                        D2D1::Point2F(contentLeft, cursorY),
                        note.layout, noteBrush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                }
                cursorY += note.height + UiF(3.0f);
            }
        }
        // The indicator reflects the existing wheel scroll offset; it is not a
        // new draggable control and never changes the help input owner.
        if (modeGuidanceScrollMaximum_ > 0.0f && dividerBrush && keyBorderBrush &&
            finalWidth > UiF(40.0f) && height > UiF(30.0f)) {
            const float trackHeight = height - UiF(12.0f);
            const float thumbHeight = std::min(trackHeight,
                std::max(UiF(16.0f), trackHeight * height / totalContentHeight));
            const float thumbTop = finalPopupRect.top + UiF(6.0f) +
                (trackHeight - thumbHeight) * modeGuidanceScrollOffset_ / modeGuidanceScrollMaximum_;
            const float x = finalPopupRect.right - UiF(6.0f);
            renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(
                x, finalPopupRect.top + UiF(6.0f), x + UiF(3.0f),
                finalPopupRect.bottom - UiF(6.0f)), UiF(1.5f), UiF(1.5f)), dividerBrush);
            renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(
                x, thumbTop, x + UiF(3.0f), thumbTop + thumbHeight),
                UiF(1.5f), UiF(1.5f)), keyBorderBrush);
        }
        renderTarget_->PopAxisAlignedClip();

        SafeRelease(keyTextBrush);
        SafeRelease(keyBorderBrush);
        SafeRelease(keyBgBrush);
        SafeRelease(noteBrush);
        SafeRelease(itemTextBrush);
        SafeRelease(headingBrush);
        SafeRelease(dividerBrush);
        SafeRelease(titleBrush);
        SafeRelease(border);
        SafeRelease(background);
    }

    bool EnsureProcessingLogoGeometry() {
        if (processingLogoGeometry_) return true;
        if (!d2dFactory_) return false;

        ID2D1EllipseGeometry* outer = nullptr;
        ID2D1EllipseGeometry* inner = nullptr;
        ID2D1PathGeometry* corner = nullptr;
        ID2D1GeometrySink* sink = nullptr;
        HRESULT hr = d2dFactory_->CreateEllipseGeometry(
            D2D1::Ellipse(D2D1::Point2F(85.874233f, 85.901411f), 72.0f, 72.0f), &outer);
        if (SUCCEEDED(hr)) {
            hr = d2dFactory_->CreateEllipseGeometry(
                D2D1::Ellipse(D2D1::Point2F(70.374233f, 65.705549f), 36.110413f, 36.110413f), &inner);
        }
        if (SUCCEEDED(hr)) hr = d2dFactory_->CreatePathGeometry(&corner);
        if (SUCCEEDED(hr) && corner) hr = corner->Open(&sink);
        if (SUCCEEDED(hr) && sink) {
            sink->BeginFigure(D2D1::Point2F(118.674847f, 172.564417f), D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine(D2D1::Point2F(171.975460f, 117.791411f));
            sink->AddLine(D2D1::Point2F(171.975460f, 172.564417f));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            hr = sink->Close();
        }
        SafeRelease(sink);
        if (SUCCEEDED(hr) && outer && inner && corner) {
            ID2D1Geometry* parts[] = {outer, inner, corner};
            hr = d2dFactory_->CreateGeometryGroup(
                D2D1_FILL_MODE_ALTERNATE, parts, ARRAYSIZE(parts), &processingLogoGeometry_);
        }
        SafeRelease(corner);
        SafeRelease(inner);
        SafeRelease(outer);
        return SUCCEEDED(hr) && processingLogoGeometry_;
    }

    bool EnsureProcessingLogoGradientBrush() {
        if (processingLogoGradientBrush_) return true;
        if (!renderTarget_) return false;
        const D2D1_GRADIENT_STOP stops[] = {
            {0.0f, MapColorForTarget(D2D1::ColorF(1.0f, 0.94f, 0.58f, 1.0f))},
            {1.0f, MapColorForTarget(D2D1::ColorF(1.0f, 0.38f, 0.02f, 1.0f))},
        };
        ID2D1GradientStopCollection* collection = nullptr;
        HRESULT hr = renderTarget_->CreateGradientStopCollection(
            stops, ARRAYSIZE(stops), swapChainIsHdr16F_ ? D2D1_GAMMA_1_0 : D2D1_GAMMA_2_2,
            D2D1_EXTEND_MODE_CLAMP, &collection);
        if (SUCCEEDED(hr) && collection) {
            hr = renderTarget_->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(
                    D2D1::Point2F(0.0f, 0.0f),
                    D2D1::Point2F(0.0f, kProcessingLogoViewSize)),
                collection, &processingLogoGradientBrush_);
        }
        SafeRelease(collection);
        return SUCCEEDED(hr) && processingLogoGradientBrush_;
    }

    void DrawProcessingStatusMark(const D2D1_RECT_F& iconRect) {
        if (!renderTarget_ || iconRect.right <= iconRect.left || iconRect.bottom <= iconRect.top ||
            !EnsureProcessingLogoGeometry() || !EnsureProcessingLogoGradientBrush()) return;

        ID2D1SolidColorBrush* darkBase = GetCachedSolidColorBrush(
            D2D1::ColorF(0.20f, 0.17f, 0.15f, 1.0f));
        if (!darkBase) return;

        const float pulse = UiFeedbackPulseProgress();
        const float easedPulse = settings_.uiAnimations ? (pulse * pulse * (3.0f - 2.0f * pulse)) : 1.0f;

        D2D1_MATRIX_3X2_F previous{};
        renderTarget_->GetTransform(&previous);
        const float width = iconRect.right - iconRect.left;
        const float height = iconRect.bottom - iconRect.top;
        float scale = std::min(width, height) / kProcessingLogoViewSize;
        if (settings_.uiAnimations) {
            const float breathe = 1.0f + 0.035f * easedPulse;
            scale *= breathe;
        }
        const float drawWidth = kProcessingLogoViewSize * scale;
        const float drawHeight = kProcessingLogoViewSize * scale;
        const float left = iconRect.left + (width - drawWidth) * 0.5f;
        const float top = iconRect.top + (height - drawHeight) * 0.5f;

        renderTarget_->SetTransform(
            D2D1::Matrix3x2F::Scale(scale, scale) * D2D1::Matrix3x2F::Translation(left, top));

        // 1. Dark base layer: provides deep obsidian gold base in trough, eliminating washed-out gray.
        renderTarget_->FillGeometry(processingLogoGeometry_, darkBase);

        // 2. Vibrant gold-orange gradient: dramatic opacity range (0.08 to 1.00) from dormant dusk to blazing gold.
        const float gradientOpacity = settings_.uiAnimations ? (0.08f + 0.92f * easedPulse) : 1.0f;
        processingLogoGradientBrush_->SetOpacity(gradientOpacity);
        renderTarget_->FillGeometry(processingLogoGeometry_, processingLogoGradientBrush_);
        processingLogoGradientBrush_->SetOpacity(1.0f);

        // 3. Peak radiance: intense white-gold core highlight and edge shimmer when nearing peak pulse.
        ID2D1SolidColorBrush* glowBrush = nullptr;
        ID2D1SolidColorBrush* edgeBrush = nullptr;
        if (settings_.uiAnimations && pulse > 0.20f) {
            const float glowProgress = (pulse - 0.20f) / 0.80f;
            const float glowCurve = glowProgress * glowProgress;
            glowBrush = GetCachedSolidColorBrushWithOpacity(
                D2D1::ColorF(1.0f, 0.98f, 0.85f, 1.0f), glowCurve * 0.60f);
            if (glowBrush) {
                renderTarget_->FillGeometry(processingLogoGeometry_, glowBrush);
            }
            edgeBrush = GetCachedSolidColorBrushWithOpacity(
                D2D1::ColorF(1.0f, 0.90f, 0.50f, 1.0f), glowCurve * 0.75f);
            if (edgeBrush) {
                renderTarget_->DrawGeometry(processingLogoGeometry_, edgeBrush, 1.5f);
            }
        }

        renderTarget_->SetTransform(previous);
        SafeRelease(edgeBrush);
        SafeRelease(glowBrush);
        SafeRelease(darkBase);
    }

    D2D1_RECT_F DrawEditorTopStatusPill(const std::wstring& label, float topOffsetDip = 12.0f,
                                         const std::array<D2D1_RECT_F, 8>& localObstacles = {}) {
        if (!renderTarget_ || !timelineTextFormat_ || label.empty()) return {};
        const RECT viewport = OverlaySafeViewportRect();
        const float maxW = static_cast<float>(viewport.right - viewport.left) - UiF(24.0f);
        if (maxW < UiF(24.0f)) return {};
        const float width = std::min(maxW, std::max(UiF(150.0f), MeasureSingleLineTextWidth(label) + UiF(28.0f)));
        const float height = UiF(28.0f);
        const float centerX = (static_cast<float>(viewport.left) + static_cast<float>(viewport.right)) * 0.5f;
        const float top = static_cast<float>(viewport.top) + UiF(topOffsetDip);
        if (top + height > viewport.bottom) return {};
        const auto desired = D2D1::RectF(centerX - width * 0.5f, top, centerX + width * 0.5f, top + height);
        const auto bounds = D2D1::RectF(static_cast<float>(viewport.left), static_cast<float>(viewport.top),
            static_cast<float>(viewport.right), static_cast<float>(viewport.bottom));
        return DrawGestureStatusCard(renderTarget_, label, desired, bounds, 1.0f,
            FullEditorVisible() ? EditorInspectionOverlayRect() : D2D1_RECT_F{}, localObstacles);
    }

    D2D1_RECT_F EditorInspectionOverlayRect() const {
        const RECT v = OverlaySafeViewportRect();
        const float right = static_cast<float>(v.right) - UiF(10.0f);
        const float left = std::max(static_cast<float>(v.left) + UiF(10.0f), right - UiF(248.0f));
        const float top = static_cast<float>(v.top) + UiF(10.0f);
        return D2D1::RectF(left, top, right, top + UiF(editorHistogramExpanded_ ? 162.0f : 30.0f));
    }

    bool EditorInspectionOverlayContainsPoint(int x, int y) const {
        if (!FullEditorVisible() || !currentImage_ || editWorkspaceExitVisualActive_) return false;
        return IsPointInsideRect(EditorInspectionOverlayRect(), static_cast<float>(x), static_cast<float>(y));
    }

    bool HandleEditorInspectionOverlayClick(int x, int y) {
        if (!FullEditorVisible() || !currentImage_ || editWorkspaceExitVisualActive_) return false;
        const auto rect = EditorInspectionOverlayRect();
        if (!IsPointInsideRect(rect, static_cast<float>(x), static_cast<float>(y))) return false;
        const float row = static_cast<float>(y) - rect.top;
        const float mid = (rect.left + rect.right) * 0.5f;
        if (row < UiF(30.0f)) {
            if (static_cast<float>(x) < mid) ToggleEditOriginalInspection();
            else editorHistogramExpanded_ = !editorHistogramExpanded_;
        } else if (editorHistogramExpanded_ && row >= UiF(126.0f)) {
            if (static_cast<float>(x) < mid) editorShadowWarning_ = !editorShadowWarning_;
            else editorHighlightWarning_ = !editorHighlightWarning_;
        }
        InvalidateImageViewport();
        return true;
    }

    void DrawEditorInspectionOverlay() {
        if (!renderTarget_ || !FullEditorVisible() || !currentImage_ || editWorkspaceExitVisualActive_) return;
        const auto rect = EditorInspectionOverlayRect();
        if (rect.right <= rect.left || rect.bottom <= rect.top) return;

        auto* bg = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kSurfacePanel, 0.94f));
        auto* border = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kShellBorder, 0.96f));
        auto* text = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kTextPrimary));
        auto* mutedText = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kTextSecondary));
        auto* activeText = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kBrandLightText));
        if (bg && text && border) {
            const float hudRadius = UiF(9.0f);
            const auto outerRounded = D2D1::RoundedRect(rect, hudRadius, hudRadius);
            renderTarget_->FillRoundedRectangle(outerRounded, bg);
            renderTarget_->DrawRoundedRectangle(outerRounded, border, 1.0f);

            const float headerBottom = rect.top + UiF(30.0f);
            const float mid = (rect.left + rect.right) * 0.5f;
            const float pillInset = UiF(3.0f);
            const float pillRadius = UiF(6.0f);

            if (editEffectsHidden_) {
                if (auto* origPill = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kBrandLightFill, 0.98f))) {
                    const auto leftPill = D2D1::RoundedRect(
                        D2D1::RectF(rect.left + pillInset, rect.top + pillInset, mid - UiF(1.5f), headerBottom - pillInset),
                        pillRadius, pillRadius);
                    renderTarget_->FillRoundedRectangle(leftPill, origPill);
                    SafeRelease(origPill);
                }
            }
            if (editorHistogramExpanded_) {
                if (auto* rgbPill = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kBrandLightFill))) {
                    const auto rightPill = D2D1::RoundedRect(
                        D2D1::RectF(mid + UiF(1.5f), rect.top + pillInset, rect.right - pillInset, headerBottom - pillInset),
                        pillRadius, pillRadius);
                    renderTarget_->FillRoundedRectangle(rightPill, rgbPill);
                    SafeRelease(rgbPill);
                }
            }

            if (auto* sepBrush = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kDivider))) {
                renderTarget_->DrawLine(
                    D2D1::Point2F(mid, rect.top + UiF(7.0f)),
                    D2D1::Point2F(mid, headerBottom - UiF(7.0f)), sepBrush, 1.0f);
                if (editorHistogramExpanded_) {
                    renderTarget_->DrawLine(
                        D2D1::Point2F(rect.left + UiF(8.0f), headerBottom),
                        D2D1::Point2F(rect.right - UiF(8.0f), headerBottom), sepBrush, 1.0f);
                }
                SafeRelease(sepBrush);
            }

            DrawThumbnailText(editEffectsHidden_ ? L"原图中 · 恢复" : L"查看原图",
                D2D1::RectF(rect.left + pillInset, rect.top, mid - UiF(1.5f), headerBottom),
                (editEffectsHidden_ && activeText) ? activeText : text,
                DWRITE_TEXT_ALIGNMENT_CENTER);
            DrawThumbnailText(editorHistogramExpanded_ ? L"RGB ▴" : L"RGB ▾",
                D2D1::RectF(mid + UiF(1.5f), rect.top, rect.right - pillInset, headerBottom),
                editorHistogramExpanded_ ? (activeText ? activeText : text) : (mutedText ? mutedText : text),
                DWRITE_TEXT_ALIGNMENT_CENTER);

            if (editorHistogramExpanded_) {
                if (editorHistogramImage_.lock() != currentImage_ || editorHistogramRevision_ != currentImage_->recipeRevision) {
                    editorHistogram_ = fasticc::SampleEditorPreviewHistogram(currentImage_->srgbPixels,
                        currentImage_->width, currentImage_->height);
                    editorHistogramImage_ = currentImage_;
                    editorHistogramRevision_ = currentImage_->recipeRevision;
                }
                const auto& h = editorHistogram_;

                // Normalize against interior bins [1..254] when present so a single
                // clipped white/black spike does not flatten the entire midtone curve.
                std::uint32_t interiorPeak = 0u;
                std::uint32_t fullPeak = 1u;
                for (const auto& channel : h.rgb) {
                    for (std::size_t bin = 0; bin < 256u; ++bin) {
                        fullPeak = std::max(fullPeak, channel[bin]);
                        if (bin > 0u && bin < 255u) {
                            interiorPeak = std::max(interiorPeak, channel[bin]);
                        }
                    }
                }
                const float peak = static_cast<float>(interiorPeak > 0u ? interiorPeak : fullPeak);

                const D2D1_RECT_F well = D2D1::RectF(
                    rect.left + UiF(8.0f), rect.top + UiF(36.0f),
                    rect.right - UiF(8.0f), rect.top + UiF(122.0f));
                const float wellRadius = UiF(6.0f);
                if (auto* wellBg = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kQuietControlFill))) {
                    renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(well, wellRadius, wellRadius), wellBg);
                    SafeRelease(wellBg);
                }
                if (auto* wellBorder = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kControlBorder))) {
                    renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(well, wellRadius, wellRadius), wellBorder, 1.0f);
                    SafeRelease(wellBorder);
                }

                const float plotLeft = well.left + UiF(3.0f);
                const float plotRight = well.right - UiF(3.0f);
                const float plotTop = well.top + UiF(6.0f);
                const float plotBottom = well.bottom - UiF(2.0f);
                const float plotWidth = std::max(1.0f, plotRight - plotLeft);
                const float plotHeight = std::max(1.0f, plotBottom - plotTop);

                if (auto* gridBrush = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kNeutralDisabled, 0.30f))) {
                    for (float frac : {0.25f, 0.50f, 0.75f}) {
                        const float gx = well.left + (well.right - well.left) * frac;
                        renderTarget_->DrawLine(
                            D2D1::Point2F(gx, well.top + UiF(2.0f)),
                            D2D1::Point2F(gx, well.bottom - UiF(2.0f)), gridBrush, 1.0f);
                    }
                    SafeRelease(gridBrush);
                }

                const D2D1_COLOR_F fillColors[]{
                    D2D1::ColorF(0.90f, 0.24f, 0.24f, 0.24f),
                    D2D1::ColorF(0.14f, 0.68f, 0.34f, 0.24f),
                    D2D1::ColorF(0.20f, 0.46f, 0.92f, 0.24f)};
                const D2D1_COLOR_F strokeColors[]{
                    D2D1::ColorF(0.86f, 0.20f, 0.20f, 0.92f),
                    D2D1::ColorF(0.10f, 0.62f, 0.29f, 0.92f),
                    D2D1::ColorF(0.18f, 0.44f, 0.88f, 0.92f)};

                renderTarget_->PushAxisAlignedClip(well, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                if (plotRight > plotLeft && d2dFactory_) {
                    for (std::size_t channel = 0; channel < 3u; ++channel) {
                        const auto pt = [&](std::size_t j) {
                            const float norm = std::clamp(
                                static_cast<float>(h.rgb[channel][j]) / peak, 0.0f, 1.0f);
                            return D2D1::Point2F(
                                plotLeft + plotWidth * static_cast<float>(j) / 255.0f,
                                plotBottom - plotHeight * norm);
                        };
                        ID2D1PathGeometry* fillGeo = nullptr;
                        if (SUCCEEDED(d2dFactory_->CreatePathGeometry(&fillGeo)) && fillGeo) {
                            ID2D1GeometrySink* sink = nullptr;
                            if (SUCCEEDED(fillGeo->Open(&sink)) && sink) {
                                sink->BeginFigure(D2D1::Point2F(plotLeft, plotBottom), D2D1_FIGURE_BEGIN_FILLED);
                                for (std::size_t j = 0; j < 256u; ++j) sink->AddLine(pt(j));
                                sink->AddLine(D2D1::Point2F(plotRight, plotBottom));
                                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                                sink->Close();
                                SafeRelease(sink);
                                if (auto* fillBrush = GetCachedSolidColorBrush(fillColors[channel])) {
                                    renderTarget_->FillGeometry(fillGeo, fillBrush);
                                    SafeRelease(fillBrush);
                                }
                            }
                            SafeRelease(fillGeo);
                        }
                        ID2D1PathGeometry* strokeGeo = nullptr;
                        if (SUCCEEDED(d2dFactory_->CreatePathGeometry(&strokeGeo)) && strokeGeo) {
                            ID2D1GeometrySink* sink = nullptr;
                            if (SUCCEEDED(strokeGeo->Open(&sink)) && sink) {
                                sink->BeginFigure(pt(0), D2D1_FIGURE_BEGIN_HOLLOW);
                                for (std::size_t j = 1; j < 256u; ++j) sink->AddLine(pt(j));
                                sink->EndFigure(D2D1_FIGURE_END_OPEN);
                                sink->Close();
                                SafeRelease(sink);
                                if (auto* strokeBrush = GetCachedSolidColorBrush(strokeColors[channel])) {
                                    renderTarget_->DrawGeometry(strokeGeo, strokeBrush, UiF(1.25f));
                                    SafeRelease(strokeBrush);
                                }
                            }
                            SafeRelease(strokeGeo);
                        }
                    }
                }
                renderTarget_->PopAxisAlignedClip();

                IDWriteTextFormat* pillFormat = editorInspectorHintFormat_ ? editorInspectorHintFormat_ : timelineTextFormat_;
                const auto drawClippingPill = [&](const D2D1_RECT_F& pillRect, bool enabled,
                                                  const wchar_t* label, std::uint32_t count,
                                                  const D2D1_COLOR_F& dotColor,
                                                  const D2D1_COLOR_F& activeFill,
                                                  const D2D1_COLOR_F& activeBorder,
                                                  const D2D1_COLOR_F& activeTextColor) {
                    const float r = UiF(5.0f);
                    const auto rr = D2D1::RoundedRect(pillRect, r, r);
                    if (auto* pFill = GetCachedSolidColorBrush(enabled ? activeFill : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.92f))) {
                        renderTarget_->FillRoundedRectangle(rr, pFill);
                        SafeRelease(pFill);
                    }
                    if (auto* pBorder = GetCachedSolidColorBrush(enabled ? activeBorder : D2D1::ColorF(214.0f / 255.0f, 220.0f / 255.0f, 226.0f / 255.0f, 1.0f))) {
                        renderTarget_->DrawRoundedRectangle(rr, pBorder, 1.0f);
                        SafeRelease(pBorder);
                    }
                    const float dotCenterX = pillRect.left + UiF(11.0f);
                    const float dotCenterY = (pillRect.top + pillRect.bottom) * 0.5f;
                    const float dotR = UiF(3.5f);
                    const D2D1_COLOR_F effectiveDot = enabled ? dotColor
                        : D2D1::ColorF(dotColor.r, dotColor.g, dotColor.b, 0.55f);
                    if (auto* dotBrush = GetCachedSolidColorBrush(effectiveDot)) {
                        renderTarget_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dotCenterX, dotCenterY), dotR, dotR), dotBrush);
                        SafeRelease(dotBrush);
                    }
                    std::wstring textStr = label;
                    if (enabled) {
                        textStr += L" ";
                        textStr += h.count ? fasticc::EditorClippingPercent(count, h.count) : L"—";
                    }
                    const D2D1_RECT_F textRect = D2D1::RectF(
                        dotCenterX + dotR + UiF(5.0f), pillRect.top,
                        pillRect.right - UiF(6.0f), pillRect.bottom);
                    auto* activeTextBrush = enabled ? GetCachedSolidColorBrush(activeTextColor) : nullptr;
                    ID2D1SolidColorBrush* pillTextBrush = activeTextBrush ? activeTextBrush : (mutedText ? mutedText : text);
                    if (pillFormat) {
                        const auto prevAlign = pillFormat->GetTextAlignment();
                        const auto prevPara = pillFormat->GetParagraphAlignment();
                        pillFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                        pillFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                        renderTarget_->DrawTextW(textStr.c_str(), static_cast<UINT32>(textStr.size()),
                            pillFormat, textRect, pillTextBrush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                        pillFormat->SetTextAlignment(prevAlign);
                        pillFormat->SetParagraphAlignment(prevPara);
                    }
                    SafeRelease(activeTextBrush);
                };

                const float toggleTop = rect.top + UiF(128.0f);
                const float toggleBottom = rect.top + UiF(154.0f);
                drawClippingPill(
                    D2D1::RectF(rect.left + UiF(8.0f), toggleTop, mid - UiF(3.0f), toggleBottom),
                    editorShadowWarning_, L"阴影", h.shadows,
                    D2D1::ColorF(0.22f, 0.50f, 0.94f, 1.0f),
                    D2D1::ColorF(232.0f / 255.0f, 241.0f / 255.0f, 254.0f / 255.0f, 1.0f),
                    D2D1::ColorF(96.0f / 255.0f, 165.0f / 255.0f, 250.0f / 255.0f, 0.92f),
                    D2D1::ColorF(30.0f / 255.0f, 64.0f / 255.0f, 175.0f / 255.0f, 1.0f));
                drawClippingPill(
                    D2D1::RectF(mid + UiF(3.0f), toggleTop, rect.right - UiF(8.0f), toggleBottom),
                    editorHighlightWarning_, L"高光", h.highlights,
                    D2D1::ColorF(0.90f, 0.24f, 0.24f, 1.0f),
                    D2D1::ColorF(254.0f / 255.0f, 236.0f / 255.0f, 236.0f / 255.0f, 1.0f),
                    D2D1::ColorF(248.0f / 255.0f, 113.0f / 255.0f, 113.0f / 255.0f, 0.92f),
                    D2D1::ColorF(185.0f / 255.0f, 28.0f / 255.0f, 28.0f / 255.0f, 1.0f));
            }
        }
        SafeRelease(activeText); SafeRelease(mutedText); SafeRelease(text); SafeRelease(border); SafeRelease(bg);
    }

    void DrawEditorClippingOverlay(const D2D1_RECT_F& destination) {
        if (!renderTarget_ || !FullEditorVisible() || editWorkspaceExitVisualActive_ ||
            editEffectsHidden_ || !currentImage_ || (!editorHighlightWarning_ && !editorShadowWarning_)) {
            return;
        }
        const bool dirty = !editorClippingOverlayBitmap_ ||
            editorClippingOverlayImage_.lock() != currentImage_ ||
            editorClippingOverlayRevision_ != currentImage_->recipeRevision ||
            editorClippingOverlayHighlight_ != editorHighlightWarning_ ||
            editorClippingOverlayShadow_ != editorShadowWarning_;
        if (dirty) {
            SafeRelease(editorClippingOverlayBitmap_);
            editorClippingOverlayImage_ = currentImage_;
            editorClippingOverlayRevision_ = currentImage_->recipeRevision;
            editorClippingOverlayHighlight_ = editorHighlightWarning_;
            editorClippingOverlayShadow_ = editorShadowWarning_;
            std::vector<unsigned char> overlayBgra;
            std::size_t overlayW = 0, overlayH = 0;
            if (fasticc::BuildEditorClippingOverlayBgra(
                    currentImage_->srgbPixels, currentImage_->width, currentImage_->height,
                    editorHighlightWarning_, editorShadowWarning_,
                    overlayBgra, overlayW, overlayH)) {
                const auto properties = D2D1::BitmapProperties(
                    D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
                    96.0f, 96.0f);
                renderTarget_->CreateBitmap(
                    D2D1::SizeU(static_cast<UINT32>(overlayW), static_cast<UINT32>(overlayH)),
                    overlayBgra.data(), static_cast<UINT32>(overlayW * 4u),
                    properties, &editorClippingOverlayBitmap_);
            }
        }
        if (editorClippingOverlayBitmap_) {
            DrawBitmapScaled(editorClippingOverlayBitmap_, destination, 1.0f,
                D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
        }
    }

    struct RawPreviewStatusVisual {
        bool visible = false;
        float bgAlpha = 0.0f;
        float textAlpha = 0.0f;
        float dotAlpha = 0.0f;
        UINT nextTimerMs = 0u;
    };

    static RawPreviewStatusVisual ComputeRawPreviewStatusVisual(
        bool quick, std::uint64_t elapsedMs) noexcept {
        RawPreviewStatusVisual out{};
        if (quick) {
            constexpr float kBgStart = 0.34f, kBgRest = 0.14f;
            constexpr float kTextStart = 0.80f, kTextRest = 0.42f;
            constexpr float kDotStart = 0.72f, kDotRest = 0.38f;
            out.visible = true;
            if (elapsedMs < kRawPreviewHoldMs) {
                out.bgAlpha = kBgStart;
                out.textAlpha = kTextStart;
                out.dotAlpha = kDotStart;
                out.nextTimerMs = static_cast<UINT>(kRawPreviewHoldMs - elapsedMs);
            } else if (elapsedMs < kRawPreviewHoldMs + kRawPreviewFadeDownMs) {
                const float t = EaseOutCubic(
                    static_cast<float>(elapsedMs - kRawPreviewHoldMs) /
                    static_cast<float>(kRawPreviewFadeDownMs));
                out.bgAlpha = kBgStart + (kBgRest - kBgStart) * t;
                out.textAlpha = kTextStart + (kTextRest - kTextStart) * t;
                out.dotAlpha = kDotStart + (kDotRest - kDotStart) * t;
                out.nextTimerMs = kRawStatusAnimFrameMs;
            } else {
                out.bgAlpha = kBgRest;
                out.textAlpha = kTextRest;
                out.dotAlpha = kDotRest;
                out.nextTimerMs = 0u;
            }
            return out;
        }
        constexpr float kReadyBg = 0.32f, kReadyText = 0.78f, kReadyDot = 0.70f;
        if (elapsedMs < kRawReadyHoldMs) {
            out.visible = true;
            out.bgAlpha = kReadyBg;
            out.textAlpha = kReadyText;
            out.dotAlpha = kReadyDot;
            out.nextTimerMs = static_cast<UINT>(kRawReadyHoldMs - elapsedMs);
            return out;
        }
        if (elapsedMs < kRawReadyHoldMs + kRawReadyFadeOutMs) {
            const float t = EaseOutCubic(
                static_cast<float>(elapsedMs - kRawReadyHoldMs) /
                static_cast<float>(kRawReadyFadeOutMs));
            const float remain = 1.0f - t;
            out.visible = remain > 0.005f;
            out.bgAlpha = kReadyBg * remain;
            out.textAlpha = kReadyText * remain;
            out.dotAlpha = kReadyDot * remain;
            out.nextTimerMs = kRawStatusAnimFrameMs;
            return out;
        }
        return out;
    }

    void HandleRawStatusTimer() {
        if (!hwnd_) return;
        const auto staleRect = rawStatusPaintRect_;
        if (editWorkspaceRuntime_.Active() || !currentImage_ ||
            !IsRawExtension(CurrentSourcePath()) || !CurrentImageActuallyDisplays(CurrentSourcePath())) {
            KillTimer(hwnd_, kRawStatusExpiryTimerId);
            InvalidateOverlayRect(staleRect);
            return;
        }
        const auto& img = *currentImage_;
        const bool quick = img.fromRawPreview || img.displayProxy || img.firstFrameOnly || img.progressiveDraft;
        const auto now = GetTickCount64();
        const std::uint64_t elapsedMs = now >= rawStatusPhaseStartedAt_ ? now - rawStatusPhaseStartedAt_ : 0u;
        const auto visual = ComputeRawPreviewStatusVisual(quick, elapsedMs);
        if (visual.nextTimerMs > 0u) {
            SetTimer(hwnd_, kRawStatusExpiryTimerId, visual.nextTimerMs, nullptr);
        } else {
            KillTimer(hwnd_, kRawStatusExpiryTimerId);
        }
        InvalidateOverlayRect(staleRect);
    }

    D2D1_RECT_F DrawRawPreviewStatus() {
        if (!renderTarget_ || !timelineTextFormat_ || !dwriteFactory_ ||
            editWorkspaceRuntime_.Active() || !currentImage_ ||
            !IsRawExtension(CurrentSourcePath()) || !CurrentImageActuallyDisplays(CurrentSourcePath())) {
            if (hwnd_) KillTimer(hwnd_, kRawStatusExpiryTimerId);
            return {};
        }
        const auto& img = *currentImage_;
        const bool quick = img.fromRawPreview || img.displayProxy || img.firstFrameOnly || img.progressiveDraft;
        const auto generation = imageLoad_.CurrentGeneration();
        const auto now = GetTickCount64();
        const auto path = CurrentSourcePath();
        const bool phaseChanged = rawStatusPath_ != path ||
            rawStatusGeneration_ != generation || rawStatusWasPreview_ != quick;
        if (phaseChanged) {
            rawStatusPath_ = path;
            rawStatusGeneration_ = generation;
            rawStatusWasPreview_ = quick;
            rawStatusPhaseStartedAt_ = now;
        }
        const std::uint64_t elapsedMs = now >= rawStatusPhaseStartedAt_ ? now - rawStatusPhaseStartedAt_ : 0u;
        const auto visual = ComputeRawPreviewStatusVisual(quick, elapsedMs);
        if (phaseChanged && hwnd_) {
            if (visual.nextTimerMs > 0u) {
                SetTimer(hwnd_, kRawStatusExpiryTimerId, visual.nextTimerMs, nullptr);
            } else {
                KillTimer(hwnd_, kRawStatusExpiryTimerId);
            }
        }
        if (!visual.visible) {
            return {};
        }
        const auto dims = [](UINT w, UINT h) { return w && h ? std::to_wstring(w) + L"×" + std::to_wstring(h) : std::wstring(L"未知"); };
        std::wstring label = quick ? L"快速预览" : L"高清图已就绪";
        // A RAW proxy's source dimensions may describe its embedded JPEG,
        // not the sensor/developed image. Never present them as RAW dimensions.
        qiewer::raw::RawOrientedDimensions geometry{};
        if (!quick) geometry={img.sourceWidth,img.sourceHeight};
        else {
            if (rawStatusRead_ && !RawStatusReadCurrent(*rawStatusRead_)) {
                rawStatusRead_->cancelled.store(true,std::memory_order_relaxed);
                if (!rawStatusReadPending_) rawStatusRead_.reset();
            }
            if (!rawStatusRead_) StartRawStatusRead();
            if (rawStatusRead_ && !rawStatusReadPending_ && RawStatusReadCurrent(*rawStatusRead_) &&
                !rawStatusRead_->cancelled.load(std::memory_order_relaxed)) geometry=rawStatusRead_->rawDimensions;
        }
        label += L" · 原始 " + dims(geometry.width,geometry.height) + L" · 当前 " + dims(img.width,img.height);
        const auto v = OverlaySafeViewportRect();
        const auto bounds = D2D1::RectF(
            static_cast<float>(v.left), static_cast<float>(v.top),
            static_cast<float>(v.right), static_cast<float>(v.bottom));
        const float availableW = bounds.right - bounds.left - UiF(16.0f);
        const float availableH = bounds.bottom - bounds.top - UiF(12.0f);
        if (availableW < UiF(40.0f) || availableH < UiF(24.0f)) {
            return {};
        }
        const float padX = UiF(11.0f);
        const float dotRadius = UiF(2.5f);
        const float dotGap = UiF(6.5f);
        const float leadingContent = dotRadius * 2.0f + dotGap;
        const float height = std::min(availableH, UiF(24.0f));
        const float desiredW = std::ceil(MeasureSingleLineTextWidth(label)) + leadingContent + padX * 2.0f;
        const float width = std::min(availableW, std::max(UiF(96.0f), desiredW));
        const float cx = (bounds.left + bounds.right) * 0.5f;
        const float bottom = bounds.bottom - UiF(10.0f);
        const auto box = KeepMetadataHudClearOfPersistentOverlays(
            D2D1::RectF(cx - width * 0.5f, bottom - height, cx + width * 0.5f, bottom),
            bounds, true);
        const float textMaxW = std::max(1.0f, (box.right - box.left) - padX * 2.0f - leadingContent);
        IDWriteTextLayout* layout = nullptr;
        if (FAILED(dwriteFactory_->CreateTextLayout(
                label.c_str(), static_cast<UINT32>(label.size()),
                timelineTextFormat_, textMaxW, height, &layout)) || !layout) {
            return {};
        }
        layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        if (timelineEllipsisSign_) {
            const DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0u, 0u};
            layout->SetTrimming(&trimming, timelineEllipsisSign_);
        }
        const float pillRadius = (box.bottom - box.top) * 0.5f;
        const auto rounded = D2D1::RoundedRect(box, pillRadius, pillRadius);
        auto* bg = GetCachedSolidColorBrush(
            D2D1::ColorF(18.0f / 255.0f, 18.0f / 255.0f, 22.0f / 255.0f, visual.bgAlpha));
        auto* dot = GetCachedSolidColorBrush(quick
            ? D2D1::ColorF(245.0f / 255.0f, 184.0f / 255.0f, 96.0f / 255.0f, visual.dotAlpha)
            : D2D1::ColorF(110.0f / 255.0f, 214.0f / 255.0f, 152.0f / 255.0f, visual.dotAlpha));
        auto* text = GetCachedSolidColorBrush(
            D2D1::ColorF(246.0f / 255.0f, 246.0f / 255.0f, 248.0f / 255.0f, visual.textAlpha));
        renderTarget_->PushAxisAlignedClip(bounds, D2D1_ANTIALIAS_MODE_ALIASED);
        if (bg) renderTarget_->FillRoundedRectangle(rounded, bg);
        if (dot) {
            const float dotCx = box.left + padX + dotRadius;
            const float dotCy = (box.top + box.bottom) * 0.5f;
            renderTarget_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dotCx, dotCy), dotRadius, dotRadius), dot);
        }
        if (text) {
            renderTarget_->DrawTextLayout(
                D2D1::Point2F(box.left + padX + leadingContent, box.top),
                layout, text, D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
        renderTarget_->PopAxisAlignedClip();
        SafeRelease(text); SafeRelease(dot); SafeRelease(bg); SafeRelease(layout);
        return box;
    }

    D2D1_RECT_F DrawEditorEffectsHiddenPill(const D2D1_RECT_F& cropRect) {
        if (!renderTarget_ || !editWorkspaceRuntime_.Active() || !editEffectsHidden_) return {};
        const float offset = QuickCropModeHintVisible() ? 48.0f : 12.0f;
        return DrawEditorTopStatusPill(L"原图对比中 · 按 Ctrl+H 恢复", offset, {{cropRect}});
    }

    D2D1_RECT_F DrawCenteredStatusOverlay(const std::array<D2D1_RECT_F, 8>& localObstacles) {
        if (!renderTarget_ || !timelineTextFormat_) return {};
        std::wstring label;
        if (ocrBusy_) {
            label = L"正在识别文字…";
        } else if (chromaBusy_) {
            if (!chromaCommitPending_ && chromaSample_.valid && (chromaPendingPreview_ ||
                ChromaParameterGestureActive(chromaToleranceScrubButton_) ||
                ChromaParameterGestureActive(chromaConnectivityScrubButton_) ||
                ChromaParameterGestureActive(chromaToleranceEdit_) ||
                ChromaParameterGestureActive(chromaConnectivityEdit_))) {
                // Do not obscure the very image being adjusted by an interactive proxy request.
                return DrawEditorTopStatusPill(L"正在更新抠像预览…", editEffectsHidden_ ? 48.0f : 12.0f, localObstacles);
            }
            label = chromaCommitPending_
                ? L"正在生成最终抠像结果…"
                : L"正在生成抠像预览…";
        } else if (!loadStatusOverlayText_.empty()) {
            label = loadStatusOverlayText_;
        } else if (SequenceActive() && sequenceSession_.Buffering() && sequenceSession_.PlaybackRequested() && !sequenceSession_.Playing()) {
            label = L"正在缓冲序列帧…";
        }
        if (label.empty()) {
            if (editWorkspaceRuntime_.Active() && pendingRestorePreviewToken_.generation != 0u) {
                const float offset = (QuickCropModeHintVisible() ? 36.0f : 0.0f) +
                    (editEffectsHidden_ ? 36.0f : 0.0f) + 12.0f;
                return DrawEditorTopStatusPill(L"正在恢复预览…", offset, localObstacles);
            }
            return {};
        }


        if (!dwriteFactory_) return {};
        const RECT viewport = OverlaySafeViewportRect();
        const float viewportWidth = static_cast<float>(viewport.right - viewport.left);
        const float viewportHeight = static_cast<float>(viewport.bottom - viewport.top);
        const float maximumWidth = std::min(UiF(430.0f), viewportWidth - UiF(24.0f));
        const float maximumHeight = viewportHeight - UiF(24.0f);
        if (maximumWidth < UiF(40.0f) || maximumHeight < UiF(36.0f)) return {};

        // Reduce decorative geometry before sacrificing the status text.
        const float sidePad = std::min(UiF(24.0f), maximumWidth * 0.15f);
        const float topPad = std::min(UiF(20.0f), maximumHeight * 0.12f);
        const float bottomPad = std::min(UiF(16.0f), maximumHeight * 0.10f);
        const float logoSize = std::min({UiF(64.0f), maximumWidth - sidePad * 2.0f,
            std::max(0.0f, maximumHeight - topPad - bottomPad - UiF(36.0f))});
        const float gap = logoSize > 0.0f ? UiF(6.0f) : 0.0f;
        const float textMaximumHeight = std::max(1.0f, std::min(UiF(120.0f),
            maximumHeight - topPad - bottomPad - logoSize - gap));

        IDWriteTextLayout* layout = nullptr;
        if (FAILED(dwriteFactory_->CreateTextLayout(
                label.c_str(), static_cast<UINT32>(label.size()), timelineTextFormat_,
                maximumWidth - sidePad * 2.0f, textMaximumHeight, &layout)) || !layout) return {};
        layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        layout->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        DWRITE_TEXT_METRICS metrics{};
        if (timelineEllipsisSign_) {
            const DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0u, 0u};
            layout->SetTrimming(&trimming, timelineEllipsisSign_);
        }
        if (FAILED(layout->GetMetrics(&metrics))) { SafeRelease(layout); return {}; }
        const float textWidth = std::max(metrics.width, metrics.widthIncludingTrailingWhitespace);
        const float width = std::clamp(
            std::max(logoSize, textWidth) + sidePad * 2.0f,
            std::min(UiF(120.0f), maximumWidth), maximumWidth);
        const float textHeight = std::min(metrics.height, textMaximumHeight);
        const float height = topPad + logoSize + gap + textHeight + bottomPad;
        layout->SetMaxWidth(std::max(UiF(1.0f), width - sidePad * 2.0f));
        layout->SetMaxHeight(std::max(1.0f, textHeight));
        const float centerX = static_cast<float>(viewport.left + viewport.right) * 0.5f;
        const float centerY = static_cast<float>(viewport.top + viewport.bottom) * 0.5f;
        const D2D1_RECT_F rect = KeepMetadataHudClearOfPersistentOverlays(D2D1::RectF(
            centerX - width * 0.5f, centerY - height * 0.5f,
            centerX + width * 0.5f, centerY + height * 0.5f), D2D1::RectF(
                static_cast<float>(viewport.left), static_cast<float>(viewport.top),
                static_cast<float>(viewport.right), static_cast<float>(viewport.bottom)), true,
            FullEditorVisible() ? EditorInspectionOverlayRect() : D2D1_RECT_F{}, localObstacles);
        const float cornerRadius = UiF(12.0f);
        ID2D1SolidColorBrush* shadow = GetCachedSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.16f));
        ID2D1SolidColorBrush* background = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kSurfaceCard, 0.98f));
        ID2D1SolidColorBrush* text = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kTextPrimary));
        if (shadow) {
            const D2D1_RECT_F shadowRect = D2D1::RectF(
                rect.left, rect.top + UiF(2.0f), rect.right, rect.bottom + UiF(2.0f));
            renderTarget_->FillRoundedRectangle(
                D2D1::RoundedRect(shadowRect, cornerRadius, cornerRadius), shadow);
        }
        if (background) {
            renderTarget_->FillRoundedRectangle(
                D2D1::RoundedRect(rect, cornerRadius, cornerRadius), background);
        }
        auto* border = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kDivider));
        if (border) renderTarget_->DrawRoundedRectangle(
            D2D1::RoundedRect(rect, cornerRadius, cornerRadius), border, UiF(1.0f));
        SafeRelease(border);
        // Logo: centered horizontally, at the top of the card.
        const float logoLeft = (rect.left + rect.right - logoSize) * 0.5f;
        const float logoTop = rect.top + topPad;
        if (logoSize > 0.0f) DrawProcessingStatusMark(D2D1::RectF(
            logoLeft, logoTop, logoLeft + logoSize, logoTop + logoSize));
        // Text: centered below logo.
        if (text) {
            renderTarget_->DrawTextLayout(
                D2D1::Point2F(rect.left + sidePad, logoTop + logoSize + gap),
                layout, text, D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
        SafeRelease(layout);
        SafeRelease(text);
        SafeRelease(background);
        SafeRelease(shadow);
        return rect;
    }

    void EnsureSequenceSecondMarkerCache() {
        const bool embedded = SequenceUsesEmbeddedAnimation();
        const size_t frameCount = sequenceSession_.Frames().size();
        const DecodedImage* source = embedded ? sequenceSession_.AnimatedSource().get() : nullptr;
        if (sequenceSession_.SecondMarkerCacheMatches(source, frameCount, embedded)) {
            return;
        }
        sequenceSession_.ResetSecondMarkerCache(source, frameCount, embedded);
        if (frameCount < 2u) return;
        if (embedded && sequenceSession_.AnimationTimelineState().cycleMs > 0u) {
            size_t previous = std::numeric_limits<size_t>::max();
            for (std::uint64_t millisecond = 0u;
                 millisecond < sequenceSession_.AnimationTimelineState().cycleMs; millisecond += 1000u) {
                const auto marker = fasticc::ResolveAnimationClockTarget(
                    millisecond, sequenceSession_.AnimationTimelineState(), false);
                if (marker.frameIndex < frameCount && marker.frameIndex != previous) {
                    sequenceSession_.AddSecondMarkerIndex(marker.frameIndex);
                    previous = marker.frameIndex;
                }
                if (sequenceSession_.AnimationTimelineState().cycleMs - millisecond <= 1000u) break;
            }
        } else {
            const size_t fpsMarkerStep = static_cast<size_t>(std::max(1, sequenceSession_.Fps()));
            for (size_t index = 0; index < frameCount; index += fpsMarkerStep) {
                sequenceSession_.AddSecondMarkerIndex(index);
                if (frameCount - index <= fpsMarkerStep) break;
            }
        }
    }

    void DrawSequenceTimeline() {
        if (!SequenceActive() || !renderTarget_) {
            return;
        }
        const D2D1_RECT_F rect = SequenceTimelineRect();
        if (rect.right <= rect.left || rect.bottom <= rect.top) return;
        const float width = rect.right - rect.left;
        const size_t frameCount = sequenceSession_.Frames().size();
        if (frameCount < 2) {
            return;
        }

        ID2D1SolidColorBrush* backgroundBrush = nullptr;
        ID2D1SolidColorBrush* borderBrush = nullptr;
        ID2D1SolidColorBrush* lineBrush = nullptr;
        ID2D1SolidColorBrush* minorBrush = nullptr;
        ID2D1SolidColorBrush* accentBrush = nullptr;
        ID2D1SolidColorBrush* bufferBrush = nullptr;
        ID2D1SolidColorBrush* fpsMarkerBrush = nullptr;
        backgroundBrush = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kSurfaceCard, 0.98f));
        borderBrush = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kControlBorder));
        lineBrush = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kNeutralIcon));
        minorBrush = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kTextSecondary, 0.72f));
        accentBrush = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kPrimarySubmit));
        bufferBrush = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kBrandAccent, 0.24f));
        fpsMarkerBrush = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kBrandLightText));

        if (backgroundBrush) {
            renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(rect, UiF(6.0f), UiF(6.0f)), backgroundBrush);
        }
        if (borderBrush) {
            renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(rect, UiF(6.0f), UiF(6.0f)), borderBrush, UiF(1.0f));
        }
        renderTarget_->PushAxisAlignedClip(rect, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        const float baselineY = rect.bottom - UiF(3.5f);
        if (lineBrush) {
            renderTarget_->DrawLine(
                D2D1::Point2F(rect.left + UiF(4.0f), baselineY),
                D2D1::Point2F(rect.right - UiF(4.0f), baselineY),
                lineBrush,
                UiF(1.0f));
        }

        const size_t maximumTicks = static_cast<size_t>(std::max<double>(2.0, std::floor(width / UiF(8.0f))));
        const size_t minorStep = std::max<size_t>(
            1,
            (frameCount - 1 + maximumTicks - 1) / maximumTicks);
        const size_t majorStep = std::max<size_t>(minorStep, minorStep * 5u);
        for (size_t index = 0; index < frameCount; index += minorStep) {
            const float ratio = static_cast<float>(index) / static_cast<float>(frameCount - 1);
            const float x = rect.left + ratio * width;
            const bool major = index == 0 || index + minorStep >= frameCount || index % majorStep == 0;
            ID2D1SolidColorBrush* tickBrush = major ? lineBrush : minorBrush;
            if (tickBrush) {
                renderTarget_->DrawLine(
                    D2D1::Point2F(x, baselineY),
                    D2D1::Point2F(x, baselineY - (major ? UiF(6.5f) : UiF(4.0f))),
                    tickBrush,
                    major ? UiF(1.25f) : UiF(0.95f));
            }
        }
        if ((frameCount - 1) % minorStep != 0 && lineBrush) {
            renderTarget_->DrawLine(
                D2D1::Point2F(rect.right, baselineY),
                D2D1::Point2F(rect.right, baselineY - UiF(6.5f)),
                lineBrush,
                UiF(1.25f));
        }

        // Orange markers denote exact one-second boundaries. Cache these
        // indices; repainting a long animation must not rescan its whole timebase.
        EnsureSequenceSecondMarkerCache();
        const auto& secondMarkerIndices = sequenceSession_.SecondMarkerIndices();
        if (fpsMarkerBrush) {
            for (const size_t index : secondMarkerIndices) {
                const float ratio = static_cast<float>(index) / static_cast<float>(frameCount - 1u);
                const float x = rect.left + ratio * width;
                renderTarget_->DrawLine(
                    D2D1::Point2F(x, baselineY),
                    D2D1::Point2F(x, baselineY - UiF(8.0f)),
                    fpsMarkerBrush,
                    UiF(2.0f));
            }
        }

        const float currentRatio = static_cast<float>(sequenceSession_.Cursor()) /
            static_cast<float>(frameCount - 1);
        const float currentX = rect.left + currentRatio * width;

        // Draw absolute GPU-resident frame ranges. The band no longer follows
        // the playhead, so a fully cached sequence remains a fixed full-width
        // strip on every loop instead of appearing to render again.
        std::vector<std::uint8_t> readyFrames;
        UpdateSequenceResidentState(bufferBrush ? &readyFrames : nullptr);
        UpdateSequenceBufferUiState();
        if (bufferBrush) {
            const float bandTop = rect.bottom - UiF(7.5f);
            const float bandBottom = rect.bottom - UiF(4.0f);
            if (sequenceSession_.AllFramesResident()) {
                renderTarget_->FillRectangle(
                    D2D1::RectF(rect.left + UiF(2.0f), bandTop, rect.right - UiF(2.0f), bandBottom),
                    bufferBrush);
            } else {
                const bool useReadySnapshot = readyFrames.size() == frameCount;
                const auto frameReady = [&](size_t frameIndex) {
                    return useReadySnapshot
                        ? readyFrames[frameIndex] != 0u
                        : IsSequenceFrameGpuReady(frameIndex);
                };
                size_t index = 0;
                while (index < frameCount) {
                    while (index < frameCount && !frameReady(index)) {
                        ++index;
                    }
                    if (index >= frameCount) break;
                    const size_t runStart = index;
                    while (index + 1u < frameCount &&
                           frameReady(index + 1u)) {
                        ++index;
                    }
                    const size_t runEnd = index;
                    const float startRatio = static_cast<float>(runStart) /
                        static_cast<float>(frameCount - 1u);
                    const float endRatio = runEnd + 1u >= frameCount
                        ? 1.0f
                        : static_cast<float>(runEnd + 1u) /
                            static_cast<float>(frameCount - 1u);
                    const float startX = rect.left + startRatio * width;
                    const float endX = rect.left + endRatio * width;
                    renderTarget_->FillRectangle(
                        D2D1::RectF(startX, bandTop,
                            std::max(startX + UiF(1.0f), endX), bandBottom),
                        bufferBrush);
                    ++index;
                }
            }
        }
        if (accentBrush) {
            if (currentX > rect.left) {
                renderTarget_->FillRectangle(
                    D2D1::RectF(rect.left, rect.bottom - UiF(4.0f), currentX, rect.bottom - UiF(2.0f)),
                    accentBrush);
            }
            renderTarget_->FillRoundedRectangle(
                D2D1::RoundedRect(
                    D2D1::RectF(currentX - UiF(2.0f), rect.top + UiF(1.5f), currentX + UiF(2.0f), rect.bottom - UiF(1.5f)),
                    UiF(2.0f),
                    UiF(2.0f)),
                accentBrush);
        }

        if (timelineTextFormat_ && fpsMarkerBrush) {
            float lastLabelRight = -std::numeric_limits<float>::infinity();
            const float labelGap = UiF(6.0f);
            for (const size_t index : secondMarkerIndices) {
                const float ratio = static_cast<float>(index) / static_cast<float>(frameCount - 1u);
                const float centerX = rect.left + ratio * width;
                // Reject crowded markers before allocating a text layout. Only
                // labels that could fit are measured, even for long sequences.
                if (centerX < lastLabelRight + labelGap) continue;
                const std::wstring text = std::to_wstring(index);
                const float labelWidth = std::min(width,
                    std::max(UiF(16.0f), std::ceil(MeasureSingleLineTextWidth(text)) + UiF(4.0f)));
                const float labelLeft = std::clamp(centerX - labelWidth * 0.5f,
                    rect.left, rect.right - labelWidth);
                if (labelLeft < lastLabelRight + labelGap) continue;
                const D2D1_RECT_F labelRect = D2D1::RectF(labelLeft, rect.top,
                    labelLeft + labelWidth, rect.top + UiF(13.0f));
                DrawThumbnailText(text, labelRect, fpsMarkerBrush, DWRITE_TEXT_ALIGNMENT_CENTER);
                lastLabelRight = labelRect.right;
            }
        }

        renderTarget_->PopAxisAlignedClip();
        SafeRelease(fpsMarkerBrush);
        SafeRelease(bufferBrush);
        SafeRelease(accentBrush);
        SafeRelease(minorBrush);
        SafeRelease(lineBrush);
        SafeRelease(borderBrush);
        SafeRelease(backgroundBrush);
    }

    void DrawCropOverlay(const D2D1_RECT_F& destination) {
        if (!cropHasSelection_) return;
        const D2D1_RECT_F cropScreen = CropRectToScreen();
        const D2D1_POINT_2F cropCenter = D2D1::Point2F(
            (cropScreen.left + cropScreen.right) * 0.5f,
            (cropScreen.top + cropScreen.bottom) * 0.5f);
        // Photoshop-style crop overlay: the crop frame and thirds grid stay
        // strictly horizontal/vertical upright while the canvas rotates behind it.
        const std::array<D2D1_POINT_2F, 4> corners{{
            D2D1::Point2F(cropScreen.left, cropScreen.top),
            D2D1::Point2F(cropScreen.right, cropScreen.top),
            D2D1::Point2F(cropScreen.right, cropScreen.bottom),
            D2D1::Point2F(cropScreen.left, cropScreen.bottom)}};
        std::array<D2D1_POINT_2F, 4> canvasCorners{{
            D2D1::Point2F(destination.left, destination.top),
            D2D1::Point2F(destination.right, destination.top),
            D2D1::Point2F(destination.right, destination.bottom),
            D2D1::Point2F(destination.left, destination.bottom)}};
        if (std::fabs(cropRotationDegrees_) > 0.001f) {
            for (auto& pt : canvasCorners) {
                pt = RotateCropPoint(pt, cropCenter, -cropRotationDegrees_);
            }
        }
        ID2D1SolidColorBrush* dimBrush = GetCachedSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.58f));
        ID2D1SolidColorBrush* lineBrush = GetCachedSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f));
        ID2D1SolidColorBrush* gridBrush = GetCachedSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.34f));
        ID2D1SolidColorBrush* handleBrush = GetCachedSolidColorBrush(D2D1::ColorF(0.12f, 0.12f, 0.12f, 1.0f));

        if (dimBrush && d2dFactory_) {
            ID2D1PathGeometry* geometry = nullptr;
            ID2D1GeometrySink* sink = nullptr;
            if (SUCCEEDED(d2dFactory_->CreatePathGeometry(&geometry)) && geometry &&
                SUCCEEDED(geometry->Open(&sink)) && sink) {
                sink->SetFillMode(D2D1_FILL_MODE_ALTERNATE);
                sink->BeginFigure(canvasCorners[0], D2D1_FIGURE_BEGIN_FILLED);
                sink->AddLine(canvasCorners[1]);
                sink->AddLine(canvasCorners[2]);
                sink->AddLine(canvasCorners[3]);
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                sink->BeginFigure(corners[0], D2D1_FIGURE_BEGIN_FILLED);
                sink->AddLine(corners[1]); sink->AddLine(corners[2]); sink->AddLine(corners[3]);
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                sink->Close();
                renderTarget_->FillGeometry(geometry, dimBrush);
            }
            SafeRelease(sink); SafeRelease(geometry);
        }

        if (lineBrush) {
            for (int i = 0; i < 4; ++i) renderTarget_->DrawLine(corners[i], corners[(i + 1) % 4], lineBrush, UiF(1.5f));
            if (gridBrush) {
                for (int third = 1; third <= 2; ++third) {
                    const float u = static_cast<float>(third) / 3.0f;
                    const auto lerp = [u](D2D1_POINT_2F a, D2D1_POINT_2F b) {
                        return D2D1::Point2F(a.x + (b.x-a.x)*u, a.y + (b.y-a.y)*u);
                    };
                    renderTarget_->DrawLine(lerp(corners[0], corners[1]), lerp(corners[3], corners[2]), gridBrush, UiF(1.0f));
                    renderTarget_->DrawLine(lerp(corners[0], corners[3]), lerp(corners[1], corners[2]), gridBrush, UiF(1.0f));
                }
            }
            const std::array<D2D1_POINT_2F, 8> points{{
                corners[0], D2D1::Point2F((corners[0].x+corners[1].x)*0.5f,(corners[0].y+corners[1].y)*0.5f),
                corners[1], D2D1::Point2F((corners[1].x+corners[2].x)*0.5f,(corners[1].y+corners[2].y)*0.5f),
                corners[2], D2D1::Point2F((corners[2].x+corners[3].x)*0.5f,(corners[2].y+corners[3].y)*0.5f),
                corners[3], D2D1::Point2F((corners[3].x+corners[0].x)*0.5f,(corners[3].y+corners[0].y)*0.5f)}};
            const std::array<CropDragMode, 8> pointModes{{
                CropDragMode::TopLeft, CropDragMode::Top,
                CropDragMode::TopRight, CropDragMode::Right,
                CropDragMode::BottomRight, CropDragMode::Bottom,
                CropDragMode::BottomLeft, CropDragMode::Left}};
            CropDragMode highlightedHandle = cropDragMode_;
            if (highlightedHandle == CropDragMode::None && hwnd_) {
                POINT pt{};
                if (GetCursorPos(&pt) && ScreenToClient(hwnd_, &pt)) {
                    highlightedHandle = HitTestCrop(pt.x, pt.y);
                }
            }
            ID2D1SolidColorBrush* activeHandleBrush = GetCachedSolidColorBrush(
                D2D1::ColorF(0.75f, 0.49f, 0.24f, 1.0f));
            for (std::size_t idx = 0; idx < points.size(); ++idx) {
                const bool emphasized = pointModes[idx] == highlightedHandle;
                const float handle = UiF(emphasized ? 6.5f : 5.0f);
                const D2D1_RECT_F r = D2D1::RectF(points[idx].x-handle, points[idx].y-handle,
                    points[idx].x+handle, points[idx].y+handle);
                if (emphasized && activeHandleBrush) {
                    renderTarget_->FillRectangle(r, activeHandleBrush);
                    renderTarget_->DrawRectangle(r, lineBrush, UiF(1.5f));
                } else {
                    if (handleBrush) renderTarget_->FillRectangle(r, handleBrush);
                    renderTarget_->DrawRectangle(r, lineBrush, UiF(1.0f));
                }
            }
            SafeRelease(activeHandleBrush);
            if (IsCropRotateDragMode(cropDragMode_)) {
                const float snapped15 = std::round(cropRotationDegrees_ / 15.0f) * 15.0f;
                const bool snapped = (GetKeyState(VK_SHIFT) & 0x8000) != 0 &&
                    std::fabs(cropRotationDegrees_ - snapped15) < 0.05f;
                wchar_t angleBuf[64]{};
                swprintf_s(angleBuf, snapped ? L"%+.1f° · 吸附" : L"%+.1f°", cropRotationDegrees_);
                const std::wstring angleText(angleBuf);
                const float badgeW = std::max(UiF(72.0f), MeasureSingleLineTextWidth(angleText) + UiF(20.0f));
                const float badgeH = UiF(26.0f);
                const D2D1_RECT_F hud = D2D1::RectF(
                    cropCenter.x - badgeW * 0.5f, cropCenter.y - badgeH * 0.5f,
                    cropCenter.x + badgeW * 0.5f, cropCenter.y + badgeH * 0.5f);
                const RECT viewport = OverlaySafeViewportRect();
                DrawGestureStatusCard(renderTarget_, angleText, hud, D2D1::RectF(
                    static_cast<float>(viewport.left), static_cast<float>(viewport.top),
                    static_cast<float>(viewport.right), static_cast<float>(viewport.bottom)));
            }
        }
        SafeRelease(handleBrush); SafeRelease(gridBrush); SafeRelease(lineBrush); SafeRelease(dimBrush);
    }

    void DrawOcrSelectionOverlay() {
        if (!renderTarget_ || !ocrBoxSelectionActive_ || !ocrBoxDragging_) return;
        const float x0 = static_cast<float>(std::min(ocrBoxStart_.x, ocrBoxCurrent_.x));
        const float x1 = static_cast<float>(std::max(ocrBoxStart_.x, ocrBoxCurrent_.x));
        const float y0 = static_cast<float>(std::min(ocrBoxStart_.y, ocrBoxCurrent_.y));
        const float y1 = static_cast<float>(std::max(ocrBoxStart_.y, ocrBoxCurrent_.y));
        if (x1 - x0 < 1.0f || y1 - y0 < 1.0f) return;
        const D2D1_RECT_F box = D2D1::RectF(x0, y0, x1, y1);
        ID2D1SolidColorBrush* fillBrush = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kBrandAccent, 0.18f));
        ID2D1SolidColorBrush* borderBrush = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kPrimarySubmit, 0.90f));
        ID2D1SolidColorBrush* whiteBrush = GetCachedSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.70f));
        if (fillBrush) renderTarget_->FillRectangle(box, fillBrush);
        if (whiteBrush) renderTarget_->DrawRectangle(D2D1::RectF(box.left - 1.0f, box.top - 1.0f, box.right + 1.0f, box.bottom + 1.0f), whiteBrush, 1.0f);
        if (borderBrush) renderTarget_->DrawRectangle(box, borderBrush, UiF(1.5f));
    }

    bool IsTextEntryFocused() const noexcept {
        HWND focus = GetFocus();
        if (!focus || focus == hwnd_ || !IsChild(hwnd_, focus)) return false;
        wchar_t className[32]{};
        if (!GetClassNameW(focus, className, static_cast<int>(std::size(className)))) return false;
        return _wcsicmp(className, L"Edit") == 0 || _wcsicmp(className, L"ComboBox") == 0;
    }

    bool ShortcutMatches(std::uint16_t binding, WPARAM key) const noexcept {
        if (fasticc::ShortcutVirtualKey(binding) == 0u ||
            fasticc::ShortcutVirtualKey(binding) != static_cast<std::uint8_t>(key & 0xffu)) return false;
        std::uint8_t modifiers = 0u;
        if ((GetKeyState(VK_CONTROL) & 0x8000) != 0) modifiers |= fasticc::kShortcutModifierCtrl;
        if ((GetKeyState(VK_SHIFT) & 0x8000) != 0) modifiers |= fasticc::kShortcutModifierShift;
        if ((GetKeyState(VK_MENU) & 0x8000) != 0) modifiers |= fasticc::kShortcutModifierAlt;
        return modifiers == fasticc::ShortcutModifiers(binding);
    }

    std::uint16_t CurrentShortcutBinding(WPARAM key, bool syntheticControl = false) const noexcept {
        std::uint8_t modifiers = 0u;
        if (syntheticControl || (GetKeyState(VK_CONTROL) & 0x8000) != 0) modifiers |= fasticc::kShortcutModifierCtrl;
        if ((GetKeyState(VK_SHIFT) & 0x8000) != 0) modifiers |= fasticc::kShortcutModifierShift;
        if ((GetKeyState(VK_MENU) & 0x8000) != 0) modifiers |= fasticc::kShortcutModifierAlt;
        return fasticc::MakeShortcutBinding(static_cast<std::uint8_t>(key & 0xffu), modifiers);
    }

    bool ShortcutMatchesWithControl(std::uint16_t binding, WPARAM key, bool control) const noexcept {
        return binding != 0u && CurrentShortcutBinding(key, control) == binding;
    }

    bool AnyConfiguredShortcutMatches(WPARAM key) const noexcept {
        const std::uint16_t binding = CurrentShortcutBinding(key);
        if (binding == 0u) return false;
        for (const auto& definition : fasticc::kShortcutDefinitions) {
            if (settings_.*definition.member == binding) return true;
        }
        return false;
    }

    bool ShortcutVirtualKeyMatchesAnyLatchOrNavigation(WPARAM key) const noexcept {
        const std::uint8_t vk = static_cast<std::uint8_t>(key & 0xffu);
        auto matchesKey = [key, vk](WPARAM latched, std::uint16_t configured) noexcept {
            return (latched != 0 && latched == key) ||
                (configured != 0u && fasticc::ShortcutVirtualKey(configured) == vk);
        };
        return matchesKey(colorSamplerActiveKey_, settings_.shortcutColorSampler) ||
            matchesKey(fileDetailsActiveKey_, settings_.shortcutFileDetails) ||
            matchesKey(compareDifferenceActiveKey_, settings_.shortcutDifferencePreview) ||
            matchesKey(editDifferenceActiveKey_, settings_.shortcutDifferencePreview) ||
            matchesKey(editOriginalActiveKey_, settings_.shortcutEditToggleOriginal) ||
            matchesKey(modelRollActiveKey_, settings_.shortcutModelRollHold) ||
            matchesKey(navigationHeldKey_, settings_.shortcutPrevious) ||
            matchesKey(navigationHeldKey_, settings_.shortcutNext) ||
            (settings_.shortcutModelResetRoll != 0u &&
                fasticc::ShortcutVirtualKey(settings_.shortcutModelResetRoll) == vk);
    }

    short KeyZoomDelta(WPARAM key) const noexcept {
        return fasticc::ViewportZoomShortcutDelta(settings_, CurrentShortcutBinding(key));
    }

    static bool IsBrowseNavigationKey(WPARAM key) noexcept {
        return key == VK_LEFT || key == VK_RIGHT ||
            key == VK_PRIOR || key == VK_NEXT || key == VK_BACK || key == VK_SPACE;
    }

    void BeginBrowseKeyHold(WPARAM key) {
        if (files_.empty() && !folderBrowse_.InitialPathResolvePending()) return;
        if (!IsBrowseNavigationKey(key) &&
            fasticc::ShortcutVirtualKey(settings_.shortcutPrevious) != static_cast<std::uint8_t>(key & 0xffu) &&
            fasticc::ShortcutVirtualKey(settings_.shortcutNext) != static_cast<std::uint8_t>(key & 0xffu)) return;
        if (navigationHeldKey_ != key) {
            navigationHeldKey_ = key;
            navigationKeyDownTick_ = GetTickCount64();
        }
    }

    void BeginFastBrowseFeedbackSessionIfNeeded(int direction) {
        if (fastBrowseFeedbackSessionActive_) return;
        fastBrowseFeedbackSessionActive_ = true;
        fastBrowseFeedbackPresentedGeneration_ = 0u;
        fastBrowseFeedbackDirection_ = direction < 0 ? -1 : 1;
        fastBrowseFeedbackSession_.fetch_add(1u, std::memory_order_acq_rel);
    }
