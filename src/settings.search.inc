bool IsSettingsSearchControl(const SettingsWindowState& state, HWND control) {
    return control && (control == state.searchEdit || control == state.searchClear ||
        control == state.searchCount || control == state.searchResults);
}

bool IsSettingsSearchPathDisplay(const SettingsWindowState& state, HWND control) {
    return control == state.staticEditorPath || control == state.rawEditorPath ||
        control == state.psdEditorPath || control == state.aiEditorPath;
}

bool IsSettingsSearchClass(HWND control, const wchar_t* expected) {
    if (!control || !expected) return false;
    wchar_t className[64]{};
    GetClassNameW(control, className, static_cast<int>(std::size(className)));
    return _wcsicmp(className, expected) == 0;
}

bool IsSettingsSearchTarget(const SettingsWindowState& state, HWND control) {
    if (!control || IsSettingsSearchControl(state, control) ||
        IsSettingsSearchPathDisplay(state, control) || control == state.helpText ||
        std::find(state.tabs.begin(), state.tabs.end(), control) != state.tabs.end() ||
        std::find(state.helpNavButtons.begin(), state.helpNavButtons.end(), control) !=
            state.helpNavButtons.end()) {
        return false;
    }
    return IsSettingsSearchClass(control, L"BUTTON") ||
        IsSettingsSearchClass(control, L"EDIT") ||
        IsSettingsSearchClass(control, L"COMBOBOX") ||
        IsSettingsSearchClass(control, L"msctls_hotkey32");
}

std::wstring SettingsSearchSection(const SettingsWindowState& state,
    const ControlPlacement& placement) {
    for (const SectionCard& card : state.sectionCards) {
        if (card.tab == placement.tab && placement.y >= card.y &&
            placement.y < card.y + card.height) {
            return card.title;
        }
    }
    return {};
}

std::wstring SettingsSearchNearbyLabel(const SettingsWindowState& state,
    const ControlPlacement& target) {
    const std::wstring targetSection = SettingsSearchSection(state, target);
    const int targetCenterY = target.y + target.height / 2;
    int bestScore = std::numeric_limits<int>::max();
    std::wstring best;
    for (const ControlPlacement& candidate : state.controls) {
        if (!candidate.hwnd || candidate.hwnd == target.hwnd || candidate.tab != target.tab ||
            IsSettingsSearchPathDisplay(state, candidate.hwnd) ||
            IsSettingsSearchControl(state, candidate.hwnd)) {
            continue;
        }
        if (SettingsSearchSection(state, candidate) != targetSection) continue;
        const bool staticLabel = IsSettingsSearchClass(candidate.hwnd, L"STATIC");
        const bool buttonLabel = IsSettingsSearchClass(candidate.hwnd, L"BUTTON");
        if (!staticLabel && !buttonLabel) continue;
        const std::wstring text = ControlText(candidate.hwnd);
        if (text.empty() || text == L"更换…") continue;

        const int candidateCenterY = candidate.y + candidate.height / 2;
        const int verticalDistance = std::abs(candidateCenterY - targetCenterY);
        const bool toLeft = candidate.x + candidate.width <= target.x + 4;
        const bool toRight = candidate.x >= target.x + target.width - 4;
        // Prefer a caption immediately to the left.  This keeps the existing
        // "秒" suffix from winning over the toolbar switch caption, while
        // still allowing a right-side suffix when no row label exists.
        const int directionPenalty = toLeft ? 0 : (toRight ? 800 : 1600);
        const int score = verticalDistance * 1000 + directionPenalty +
            std::abs(candidate.x - target.x);
        if (score < bestScore) {
            bestScore = score;
            best = text;
        }
    }
    return best;
}

std::wstring SettingsSearchLabel(const SettingsWindowState& state, HWND control) {
    if (IsSettingsSearchPathDisplay(state, control)) return {};
    for (std::size_t index = 0; index < state.shortcutControls.size(); ++index) {
        if (control == state.shortcutControls[index]) return kShortcutLabels[index];
    }

    const auto placement = std::find_if(state.controls.begin(), state.controls.end(),
        [&](const ControlPlacement& item) { return item.hwnd == control; });
    if (placement == state.controls.end()) return {};
    const bool input = IsSettingsSearchClass(control, L"EDIT") ||
        IsSettingsSearchClass(control, L"COMBOBOX") ||
        IsSettingsSearchClass(control, L"msctls_hotkey32");
    const std::wstring nearby = SettingsSearchNearbyLabel(state, *placement);
    if (input) {
        // Never index the live contents of edits or combos.  In particular,
        // OCR credentials and editor paths stay outside the search metadata.
        return nearby;
    }

    const std::wstring text = ControlText(control);
    if (text == L"更换…" && !nearby.empty()) return nearby + L" " + text;
    return text;
}

std::wstring SettingsSearchTab(const SettingsWindowState& state, int tab) {
    if (tab < 0 || tab >= static_cast<int>(state.tabs.size())) return {};
    return ControlText(state.tabs[static_cast<std::size_t>(tab)]);
}

void BuildSettingsSearchIndex(SettingsWindowState& state) {
    state.searchEntries.clear();
    for (const ControlPlacement& placement : state.controls) {
        if (placement.tab < 0 || !IsSettingsSearchTarget(state, placement.hwnd)) continue;
        std::wstring label = SettingsSearchLabel(state, placement.hwnd);
        if (label.empty()) continue;
        const std::wstring section = SettingsSearchSection(state, placement);
        const std::wstring tab = SettingsSearchTab(state, placement.tab);
        std::wstring indexed = label + L" " + section + L" " + tab;
        const auto tooltip = state.tooltipTexts.find(placement.hwnd);
        if (tooltip != state.tooltipTexts.end()) indexed += L" " + tooltip->second;
        state.searchEntries.push_back(SettingsSearchEntry{
            placement.hwnd, placement.tab, section, std::move(label), LowerSettingsText(std::move(indexed))});
    }
}

std::wstring SettingsSearchResultLabel(const SettingsSearchEntry& entry) {
    if (entry.section.empty()) return entry.label;
    return entry.label + L" · " + entry.section;
}

void UpdateSettingsSearchResults(SettingsWindowState& state) {
    if (!state.searchEdit || !state.searchResults) return;
    const std::wstring query = LowerSettingsText(ControlText(state.searchEdit));
    state.searchMatches.clear();
    SendMessageW(state.searchResults, LB_RESETCONTENT, 0, 0);
    if (query.empty()) {
        SetControlText(state.searchCount, L"输入关键词搜索设置");
        LayoutSettingsControls(state);
        InvalidateRect(state.hwnd, nullptr, FALSE);
        return;
    }
    for (std::size_t index = 0; index < state.searchEntries.size(); ++index) {
        const SettingsSearchEntry& entry = state.searchEntries[index];
        bool collapsed = false;
        for (const ControlPlacement& placement : state.controls) {
            if (placement.hwnd == entry.target) {
                collapsed = placement.collapsed;
                break;
            }
        }
        if (collapsed) continue;
        if (entry.indexedText.find(query) == std::wstring::npos) continue;
        const std::wstring display = SettingsSearchResultLabel(entry);
        const LRESULT row = SendMessageW(state.searchResults, LB_ADDSTRING, 0,
            reinterpret_cast<LPARAM>(display.c_str()));
        if (row == LB_ERR || row == LB_ERRSPACE) continue;
        state.searchMatches.push_back(index);
    }
    if (state.searchMatches.empty()) {
        SetControlText(state.searchCount, L"无匹配设置");
    } else {
        SetControlText(state.searchCount, L"匹配 " +
            std::to_wstring(state.searchMatches.size()) + L" 项");
    }
    LayoutSettingsControls(state);
    InvalidateRect(state.hwnd, nullptr, FALSE);
}

void FocusSettingsSearchResult(SettingsWindowState& state, std::size_t matchIndex) {
    if (matchIndex >= state.searchMatches.size()) return;
    const std::size_t entryIndex = state.searchMatches[matchIndex];
    if (entryIndex >= state.searchEntries.size()) return;
    const SettingsSearchEntry& entry = state.searchEntries[entryIndex];
    for (const ControlPlacement& placement : state.controls) {
        if (placement.hwnd == entry.target && placement.collapsed) return;
    }
    SetSettingsTab(state, entry.tab);
    const auto placement = std::find_if(state.measuredControls.begin(), state.measuredControls.end(),
        [&](const ControlPlacement& item) { return item.hwnd == entry.target; });
    if (placement == state.measuredControls.end()) return;

    const int targetTop = ScaleForSettings(state, 16 + placement->y);
    const int topContent = ScaleForSettings(state, 16);
    ScrollSettingsTo(state, std::max(0, targetTop - topContent - ScaleForSettings(state, 48)));

    RECT client{};
    GetClientRect(state.hwnd, &client);
    const int logicalLeft = ScaleForSettings(state, placement->x);
    const int contentStart = ScaleForSettings(state, state.navigationWidthLogical + 16);
    const int contentWidth = std::max(1, static_cast<int>(client.right) -
        ScaleForSettings(state, state.navigationWidthLogical + 32));
    if (logicalLeft - state.scrollX < contentStart ||
        logicalLeft - state.scrollX >= contentStart + contentWidth) {
        ScrollSettingsHorizontalTo(state, logicalLeft - contentStart);
    }
    SetFocus(entry.target);
}
