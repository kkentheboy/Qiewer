// PR01 ViewerApp physical split: private implementation fragment.
// Included inside class ViewerApp; this file is not an independent translation unit.

// PR01_MOVED: CommitPdfPageEdit
    void CommitPdfPageEdit() {
        if (pdfPageEditReverting_) return;
        if (!pdfPageEdit_ || !pdfRuntime_.DocumentActive() || pdfRuntime_.Document().PageCount() == 0u) return;
        wchar_t buffer[32]{};
        GetWindowTextW(pdfPageEdit_, buffer, static_cast<int>(std::size(buffer)));
        wchar_t* end = nullptr;
        const unsigned long long parsed = wcstoull(buffer, &end, 10);
        if (end != buffer && parsed > 0) {
            const std::uint32_t targetPage = static_cast<std::uint32_t>(
                std::clamp<unsigned long long>(parsed, 1ull, static_cast<unsigned long long>(pdfRuntime_.Document().PageCount()))) - 1u;
            if (targetPage != pdfRuntime_.PageIndex()) {
                RequestPdfPage(targetPage);
            }
        }
        SetControlTextIfChanged(pdfPageEdit_, std::to_wstring(pdfRuntime_.PageIndex() + 1u));
        if (GetFocus() == pdfPageEdit_) {
            SetFocus(hwnd_);
        }
    }

// PR01_MOVED: RevertPdfPageEdit
    void RevertPdfPageEdit() {
        if (pdfPageEdit_ && pdfRuntime_.DocumentActive()) {
            pdfPageEditReverting_ = true;
            SetControlTextIfChanged(pdfPageEdit_, std::to_wstring(pdfRuntime_.PageIndex() + 1u));
            if (GetFocus() == pdfPageEdit_) {
                SetFocus(hwnd_);
            }
            pdfPageEditReverting_ = false;
        }
    }

// PR01_MOVED: EnsurePdfControls
    void EnsurePdfControls() {
        if (pdfPreviousButton_) return;
        pdfPreviousButton_ = CreateOwnerButton(L"上一页", kPdfPreviousPage, 58);
        pdfPageEdit_ = CreateWindowExW(
            0, L"EDIT", L"1",
            WS_CHILD | WS_TABSTOP | ES_NUMBER | ES_CENTER | ES_AUTOHSCROLL,
            0, 0, Ui(36), Ui(24), hwnd_,
            reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kPdfEditPage)), instance_, nullptr);
        if (pdfPageEdit_) {
            SetPropW(pdfPageEdit_, L"QiewerOwner", reinterpret_cast<HANDLE>(this));
            SendMessageW(pdfPageEdit_, EM_SETLIMITTEXT, 6, 0);
            oldPdfPageEditWndProc_ = reinterpret_cast<WNDPROC>(
                SetWindowLongPtrW(pdfPageEdit_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(PdfPageEditSubclassProc)));
            fasticc::MakeEditControlVerticallyCentered(pdfPageEdit_);
        }
        pdfPageTotalLabel_ = CreateWindowExW(
            0, L"STATIC", L"/ 1",
            WS_CHILD | SS_LEFT | SS_CENTERIMAGE,
            0, 0, Ui(34), Ui(24), hwnd_, nullptr, instance_, nullptr);
        pdfNextButton_ = CreateOwnerButton(L"下一页", kPdfNextPage, 58);
        pdfZoomRatioButton_ = CreateOwnerButton(L"100%", kPdfZoomRatio, 58);
        pdfSearchButton_ = CreateOwnerButton(L"文本处理", kPdfSearch, 76);
        pdfOcrButton_ = CreateOwnerButton(L"内容识别", kPdfOcr, 76);
        pdfExportButton_ = CreateOwnerButton(L"导出", kPdfExport, 52);
        pdfSendPhotoshopButton_ = CreateOwnerButton(L"发送到 PS", kPdfSendPhotoshop, 86);
        pdfSelectAllButton_ = CreateOwnerButton(L"全选", kPdfSelectAll, 50);
        pdfSelectNoneButton_ = CreateOwnerButton(L"全不选", kPdfSelectNone, 58);
        pdfSelectInvertButton_ = CreateOwnerButton(L"反选", kPdfSelectInvert, 50);
        pdfSelectionStatusButton_ = CreateOwnerButton(L"已选 1 / 1", kPdfSelectionStatus, 90);
        pdfSelectionCancelButton_ = CreateOwnerButton(L"取消", kPdfSelectionCancel, 54);
        pdfSelectionExportAllButton_ = CreateOwnerButton(L"导出全部", kPdfExportAll, 72);
        pdfSelectionExportSelectedButton_ = CreateOwnerButton(L"导出当前选中", kPdfExportCustom, 104);
        pdfSelectionSendButton_ = CreateOwnerButton(L"当前选中发送到 PS", kPdfSelectionSend, 132);
        pdfSearchEdit_ = CreateWindowExW(
            0, L"EDIT", L"", WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
            0, 0, Ui(240), Ui(28), hwnd_,
            reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kPdfSearchEdit)), instance_, nullptr);
        if (pdfSearchEdit_) {
            SetPropW(pdfSearchEdit_, L"QiewerOwner", reinterpret_cast<HANDLE>(this));
            SendMessageW(pdfSearchEdit_, EM_SETLIMITTEXT, 160, 0);
            SendMessageW(pdfSearchEdit_, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"搜索 PDF 文字"));
            oldPdfSearchEditWndProc_ = reinterpret_cast<WNDPROC>(
                SetWindowLongPtrW(pdfSearchEdit_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(PdfSearchEditSubclassProc)));
            fasticc::MakeEditControlVerticallyCentered(pdfSearchEdit_);
        }
        pdfSearchGoButton_ = CreateOwnerButton(L"查找", kPdfSearchGo, 54);
        pdfSearchCloseButton_ = CreateOwnerButton(L"关闭", kPdfSearchClose, 54);
        ApplyToolbarFonts();
        AddToolbarTooltip(pdfZoomRatioButton_, L"缩放比例：左右拖动可平滑缩放，双击适应窗口");
        AddToolbarTooltip(pdfSearchButton_, L"正在检查文档文字内容…");
        AddToolbarTooltip(pdfOcrButton_, L"内容识别：可选择整个文档识别、单页内容识别或框选范围识别");
        AddToolbarTooltip(pdfExportButton_, L"进入 PDF 缩略图导出视图，可导出或发送全部/当前选中页面");
        AddToolbarTooltip(pdfSelectionExportAllButton_, L"高质量导出 PDF 全部页面为图片");
        AddToolbarTooltip(pdfSelectionExportSelectedButton_, L"只导出当前勾选的 PDF 页面");
        AddToolbarTooltip(pdfSendPhotoshopButton_, L"高质量渲染全部 PDF 页面并发送到 Photoshop");
        AddToolbarTooltip(pdfSelectionSendButton_, L"高质量渲染当前勾选的 PDF 页面并发送到 Photoshop");
    }

// PR01_MOVED: PdfSelectionOptionPanelRect
    D2D1_RECT_F PdfSelectionOptionPanelRect() const {
        RECT client{}; GetClientRect(hwnd_, &client);
        const float clientWidth = static_cast<float>(std::max<LONG>(1, client.right-client.left));
        const float available = std::max(1.0f, clientWidth-UiF(16.0f));
        const float width = std::min(UiF(310.0f), available);
        const float left = std::max(0.0f,(clientWidth-width)*0.5f);
        return D2D1::RectF(left,UiF(14.0f),left+width,UiF(58.0f));
    }

// PR01_MOVED: PdfSearchPanelRect
    D2D1_RECT_F PdfSearchPanelRect() const {
        RECT client{}; GetClientRect(hwnd_, &client);
        const float clientWidth=static_cast<float>(std::max<LONG>(1,client.right-client.left));
        const float available=std::max(1.0f,clientWidth-UiF(16.0f));
        const float width=std::min(UiF(430.0f),available);
        const float left=std::max(0.0f,(clientWidth-width)*0.5f);
        return D2D1::RectF(left,UiF(14.0f),left+width,UiF(58.0f));
    }

// PR01_MOVED: DrawPdfWorkspaceChrome
    void DrawPdfWorkspaceChrome() {
        if (!renderTarget_ || !pdfRuntime_.DocumentActive() || (!pdfRuntime_.PageSelectionActive() && !pdfRuntime_.SearchPanelActive())) return;
        const auto panelRect = pdfRuntime_.PageSelectionActive() ? PdfSelectionOptionPanelRect() : PdfSearchPanelRect();
        DrawSharedPanelChrome(panelRect, fasticc::UiPanelChromeVariant::Workspace);
    }

// R3: search geometry highlight uses the existing PDF session and page transform.
    void DrawPdfSearchHighlights() {
        if (!renderTarget_ || !pdfRuntime_.DocumentActive() || !pdfRuntime_.SearchPanelActive() ||
            pdfRuntime_.SearchReport().matches.empty() || !bitmap_) return;
        const D2D1_RECT_F destination = DestinationRect();
        if (!(destination.right > destination.left && destination.bottom > destination.top)) return;
        ID2D1SolidColorBrush* weak = GetCachedSolidColorBrush(D2D1::ColorF(1.0f, 0.78f, 0.05f, 0.24f));
        ID2D1SolidColorBrush* strong = GetCachedSolidColorBrush(D2D1::ColorF(1.0f, 0.48f, 0.0f, 0.42f));
        ID2D1SolidColorBrush* outline = GetCachedSolidColorBrush(D2D1::ColorF(1.0f, 0.42f, 0.0f, 0.95f));
        const auto current = pdfRuntime_.CurrentSearchMatchIndex();
        for (std::size_t matchIndex = 0u; matchIndex < pdfRuntime_.SearchReport().matches.size(); ++matchIndex) {
            const auto& match = pdfRuntime_.SearchReport().matches[matchIndex];
            if (match.pageIndex != pdfRuntime_.PageIndex()) continue;
            for (const auto& rect : match.rects) {
                const D2D1_RECT_F screen = D2D1::RectF(
                    destination.left + (destination.right - destination.left) * rect.left,
                    destination.top + (destination.bottom - destination.top) * rect.top,
                    destination.left + (destination.right - destination.left) * rect.right,
                    destination.top + (destination.bottom - destination.top) * rect.bottom);
                if (!(screen.right > screen.left && screen.bottom > screen.top)) continue;
                const bool selected = current && *current == matchIndex;
                if (selected && strong) renderTarget_->FillRectangle(screen, strong);
                else if (weak) renderTarget_->FillRectangle(screen, weak);
                if (selected && outline) renderTarget_->DrawRectangle(screen, outline, UiF(1.5f));
            }
        }
        SafeRelease(weak); SafeRelease(strong); SafeRelease(outline);
    }

// PR01_MOVED: PdfToolbarUsesTwoRows
    bool PdfToolbarUsesTwoRows() const noexcept {
        if (!hwnd_ || !pdfRuntime_.DocumentActive() || pdfRuntime_.PageSelectionActive()) return false;
        RECT client{};
        GetClientRect(hwnd_, &client);
        // Use client pixels here because Ui() already converts the DIP threshold.
        return (client.right - client.left) < Ui(640);
    }
