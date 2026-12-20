void DrawStatusBadgeCell(const DialogState& state, HDC dc, int rowIndex,
                         const RECT& cell, COLORREF rowBg) {
    if (!dc || rowIndex < 0 || static_cast<std::size_t>(rowIndex) >= state.rows.size()) return;
    HBRUSH bgBrush = CreateSolidBrush(rowBg);
    FillRect(dc, &cell, bgBrush);
    DeleteObject(bgBrush);

    const BatchRow& row = state.rows[static_cast<std::size_t>(rowIndex)];
    const std::wstring text = StageText(row);
    COLORREF pillFill = kNeutralBadgeBgColor;
    COLORREF textColor = kMutedTextColor;
    switch (row.stage) {
        case RowStage::Completed:
            pillFill = kSuccessBgColor;
            textColor = kSuccessColor;
            break;
        case RowStage::Failed:
            pillFill = kErrorBgColor;
            textColor = kErrorColor;
            break;
        case RowStage::Inspecting:
        case RowStage::Converting:
            pillFill = kWorkingBgColor;
            textColor = kWorkingColor;
            break;
        case RowStage::Ready:
            if (!row.preview.error.empty()) {
                pillFill = kErrorBgColor;
                textColor = kErrorColor;
            } else {
                pillFill = kNeutralBadgeBgColor;
                textColor = kMutedTextColor;
            }
            break;
        case RowStage::Cancelled:
            pillFill = kNeutralBadgeBgColor;
            // Cancelled is a readable result, not a disabled control.
            textColor = kMutedTextColor;
            break;
        case RowStage::WaitingInspection:
            pillFill = kNeutralBadgeBgColor;
            textColor = kMutedTextColor;
            break;
    }

    const int cellW = cell.right - cell.left;
    const int cellH = cell.bottom - cell.top;
    const int pillW = std::min(cellW - Scale(state, 10), Scale(state, 74));
    const int pillH = std::min(cellH - Scale(state, 10), Scale(state, 24));
    if (pillW <= 0 || pillH <= 0) return;

    RECT pill{
        cell.left + (cellW - pillW) / 2,
        cell.top + (cellH - pillH) / 2,
        cell.left + (cellW - pillW) / 2 + pillW,
        cell.top + (cellH - pillH) / 2 + pillH
    };
    qiewer::editorshell::PaintSmoothRoundRect(
        dc, pill, static_cast<float>(pillH) * 0.5f,
        rowBg, true, pillFill, false, 0, 0.0f);

    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, textColor);
    const HGDIOBJ oldFont = SelectObject(dc,
        state.smallFont ? state.smallFont : state.font);
    DrawTextW(dc, text.c_str(), -1, &pill,
        DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    SelectObject(dc, oldFont);
}

void DrawOutputActionCell(const DialogState& state, HDC dc, int rowIndex,
                          const RECT& cell, COLORREF rowBg) {
    if (!dc) return;
    HBRUSH bgBrush = CreateSolidBrush(rowBg);
    FillRect(dc, &cell, bgBrush);
    DeleteObject(bgBrush);

    RECT button{};
    if (!GetOutputActionButtonRect(state, rowIndex, button)) return;
    const BatchRow& row = state.rows[static_cast<std::size_t>(rowIndex)];
    const bool isErrorDetail = HasFailedDetailsButton(row);
    const bool hovered = state.hoveredActionRow == rowIndex;

    const COLORREF fill = isErrorDetail
        ? (hovered ? RGB(251, 224, 221) : kErrorBgColor)
        : (hovered ? qiewer::editorshell::kToolSelectedFill : kCardColor);
    const COLORREF border = isErrorDetail
        ? (hovered ? kErrorColor : kErrorBorderColor)
        : (hovered ? kFocusBorderColor : kControlBorderColor);
    const COLORREF textColor = isErrorDetail
        ? kErrorColor
        : (hovered ? qiewer::editorshell::kToolSelectedText : kTextColor);

    qiewer::editorshell::PaintSmoothRoundRect(
        dc, button, static_cast<float>(Scale(state, 6)),
        rowBg, true, fill, true, border, 1.0f);

    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, textColor);
    const HGDIOBJ oldFont = SelectObject(dc,
        state.emphasisFont ? state.emphasisFont : state.font);
    DrawTextW(dc, isErrorDetail ? L"详情" : L"打开", -1, &button,
        DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, oldFont);
}

LRESULT HandleQualitySliderCustomDraw(const DialogState& state, const NMCUSTOMDRAW* cd) {
    if (!cd) return CDRF_DODEFAULT;
    if (cd->dwDrawStage == CDDS_PREPAINT) {
        return CDRF_NOTIFYITEMDRAW | CDRF_NOTIFYPOSTPAINT;
    }
    if (cd->dwDrawStage == CDDS_POSTPAINT) {
        if (GetFocus() == state.qualitySlider && IsWindowEnabled(state.qualitySlider)) {
            RECT focus{}; GetClientRect(state.qualitySlider, &focus);
            InflateRect(&focus, -1, -1);
            DrawFocusRect(cd->hdc, &focus);
        }
        return CDRF_DODEFAULT;
    }
    if (cd->dwDrawStage != CDDS_ITEMPREPAINT) {
        return CDRF_DODEFAULT;
    }
    const bool disabled = !IsWindowEnabled(state.qualitySlider);
    if (cd->dwItemSpec == TBCD_CHANNEL) {
        RECT client{};
        GetClientRect(state.qualitySlider, &client);
        FillRect(cd->hdc, &client, state.cardBackground);

        RECT ch = cd->rc;
        const int trackH = std::max(2, Scale(state, 2));
        const int cy = (ch.top + ch.bottom) / 2;
        RECT track{ch.left, cy - trackH / 2, ch.right, cy + (trackH + 1) / 2};
        const float r = static_cast<float>(trackH) * 0.5f;
        qiewer::editorshell::PaintSmoothRoundRect(
            cd->hdc, track, r,
            kCardColor, true, kProgressTrackColor, false, 0, 0.0f);

        RECT thumbRc{};
        SendMessageW(state.qualitySlider, TBM_GETTHUMBRECT, 0, reinterpret_cast<LPARAM>(&thumbRc));
        const LONG thumbCenter = (thumbRc.left + thumbRc.right) / 2;
        if (thumbCenter > track.left) {
            RECT active{track.left, track.top, std::min(track.right, thumbCenter), track.bottom};
            qiewer::editorshell::PaintSmoothRoundRect(
                cd->hdc, active, r,
                kCardColor, true, disabled ? qiewer::editorshell::kTextDisabled : kAccentColor,
                false, 0, 0.0f);
        }
        return CDRF_SKIPDEFAULT;
    }
    if (cd->dwItemSpec == TBCD_THUMB) {
        RECT t = cd->rc;
        const int d = std::min(std::max(1, static_cast<int>(std::min(t.right - t.left, t.bottom - t.top))), Scale(state, 10));
        const float cx = static_cast<float>(t.left + t.right) * 0.5f;
        const float cy = static_cast<float>(t.top + t.bottom) * 0.5f;
        const COLORREF fill = disabled ? qiewer::editorshell::kTextDisabled
            : ((cd->uItemState & CDIS_SELECTED) ? kAccentPressedColor
                : ((cd->uItemState & CDIS_HOT) ? kAccentHoverColor : kAccentColor));
        // Composite onto the actual channel, rather than erasing it with a square.
        qiewer::editorshell::PaintSmoothCircle(cd->hdc, cx, cy,
            static_cast<float>(d) * 0.5f, fill);
        return CDRF_SKIPDEFAULT;
    }
    return CDRF_DODEFAULT;
}

LRESULT HandleBatchCustomDraw(DialogState& state, NMHDR* notification) {
    if (!notification || notification->code != NM_CUSTOMDRAW) return CDRF_DODEFAULT;
    if (notification->hwndFrom == state.qualitySlider) {
        return HandleQualitySliderCustomDraw(
            state, reinterpret_cast<const NMCUSTOMDRAW*>(notification));
    }
    const HWND header = state.fileList ? ListView_GetHeader(state.fileList) : nullptr;
    if (notification->hwndFrom == header) {
        auto* draw = reinterpret_cast<NMCUSTOMDRAW*>(notification);
        if (draw->dwDrawStage == CDDS_PREPAINT) {
            return CDRF_NOTIFYITEMDRAW | CDRF_NOTIFYPOSTPAINT;
        }
        if (draw->dwDrawStage == CDDS_POSTPAINT) {
            const int count = Header_GetItemCount(header);
            RECT headerRc{};
            GetClientRect(header, &headerRc);
            int rightEdge = headerRc.left;
            if (count > 0) {
                RECT lastRc{};
                if (Header_GetItemRect(header, count - 1, &lastRc)) {
                    rightEdge = lastRc.right;
                }
            }
            if (rightEdge < headerRc.right) {
                RECT tail{rightEdge, headerRc.top, headerRc.right, headerRc.bottom};
                HBRUSH fill = CreateSolidBrush(kHeaderBgColor);
                FillRect(draw->hdc, &tail, fill);
                DeleteObject(fill);
                HPEN divider = CreatePen(PS_SOLID, 1, kCardBorderColor);
                const HGDIOBJ oldPen = SelectObject(draw->hdc, divider);
                MoveToEx(draw->hdc, tail.left, tail.bottom - 1, nullptr);
                LineTo(draw->hdc, tail.right, tail.bottom - 1);
                SelectObject(draw->hdc, oldPen);
                DeleteObject(divider);
            }
            return CDRF_DODEFAULT;
        }
        if (draw->dwDrawStage == CDDS_ITEMPREPAINT) {
            RECT item = draw->rc;
            HBRUSH fill = CreateSolidBrush(kHeaderBgColor);
            FillRect(draw->hdc, &item, fill);
            DeleteObject(fill);
            HPEN divider = CreatePen(PS_SOLID, 1, kCardBorderColor);
            const HGDIOBJ oldPen = SelectObject(draw->hdc, divider);
            MoveToEx(draw->hdc, item.left, item.bottom - 1, nullptr);
            LineTo(draw->hdc, item.right, item.bottom - 1);
            SelectObject(draw->hdc, oldPen);
            DeleteObject(divider);

            wchar_t text[96]{};
            HDITEMW headerItem{};
            headerItem.mask = HDI_TEXT;
            headerItem.pszText = text;
            headerItem.cchTextMax = static_cast<int>(std::size(text));
            Header_GetItem(header, static_cast<int>(draw->dwItemSpec), &headerItem);
            RECT textRect = item;
            textRect.left += Scale(state, 10);
            textRect.right -= Scale(state, 8);
            SetBkMode(draw->hdc, TRANSPARENT);
            SetTextColor(draw->hdc, kMutedTextColor);
            const HGDIOBJ oldFont = SelectObject(draw->hdc, state.font);
            const UINT align = (draw->dwItemSpec == kStatusColumn || draw->dwItemSpec == kOutputActionColumn)
                ? DT_CENTER : ((draw->dwItemSpec == 2 || draw->dwItemSpec == 3 ||
                    draw->dwItemSpec == 5 || draw->dwItemSpec == 6) ? DT_RIGHT : DT_LEFT);
            DrawTextW(draw->hdc, text, -1, &textRect,
                align | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            SelectObject(draw->hdc, oldFont);
            return CDRF_SKIPDEFAULT;
        }
        return CDRF_DODEFAULT;
    }
    if (notification->hwndFrom != state.fileList) return CDRF_DODEFAULT;

    auto* draw = reinterpret_cast<NMLVCUSTOMDRAW*>(notification);
    if (draw->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
    if (draw->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
        const int index = static_cast<int>(draw->nmcd.dwItemSpec);
        const bool selected = ListView_GetItemState(state.fileList, index, LVIS_SELECTED) != 0;
        const COLORREF background = selected ? kRowSelectedColor
            : ((index & 1) ? kRowAltColor : kCardColor);
        draw->clrText = kTextColor;
        draw->clrTextBk = background;
        // Native hot tracking can repaint only part of an item. Painting a
        // whole-row background here erases text/icons outside that repaint,
        // which the control is then entitled to leave untouched. Supply colors
        // only for default subitems and draw badges/buttons inside their exact
        // subitem bounds.
        return CDRF_NOTIFYSUBITEMDRAW;
    }
    if ((draw->nmcd.dwDrawStage & (CDDS_ITEMPREPAINT | CDDS_SUBITEM)) ==
        (CDDS_ITEMPREPAINT | CDDS_SUBITEM)) {
        const int index = static_cast<int>(draw->nmcd.dwItemSpec);
        const bool selected = ListView_GetItemState(state.fileList, index, LVIS_SELECTED) != 0;
        const COLORREF background = selected ? kRowSelectedColor
            : ((index & 1) ? kRowAltColor : kCardColor);

        if (draw->iSubItem == kStatusColumn) {
            RECT cell{};
            if (ListView_GetSubItemRect(state.fileList, index, kStatusColumn, LVIR_BOUNDS, &cell)) {
                DrawStatusBadgeCell(state, draw->nmcd.hdc, index, cell, background);
                return CDRF_SKIPDEFAULT;
            }
        }
        if (draw->iSubItem == kOutputActionColumn) {
            RECT cell{};
            if (ListView_GetSubItemRect(state.fileList, index, kOutputActionColumn, LVIR_BOUNDS, &cell)) {
                DrawOutputActionCell(state, draw->nmcd.hdc, index, cell, background);
                return CDRF_SKIPDEFAULT;
            }
        }

        COLORREF textColor = kTextColor;
        if (index >= 0 && static_cast<std::size_t>(index) < state.rows.size()) {
            const BatchRow& row = state.rows[static_cast<std::size_t>(index)];
            if (draw->iSubItem == 4) {
                textColor = kTextColor;
            } else if (draw->iSubItem == 6 && row.stage == RowStage::Completed &&
                       row.preview.bytes > 0u && row.result.bytes > 0u &&
                       row.result.bytes < row.preview.bytes) {
                textColor = kSuccessColor;
            }
        }
        draw->clrText = textColor;
        draw->clrTextBk = background;
        return CDRF_DODEFAULT;
    }
    return CDRF_DODEFAULT;
}
