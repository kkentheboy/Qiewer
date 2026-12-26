
    std::wstring CurrentSaveOverwriteBlockReason(const std::wstring& source) const {
        if (!currentImage_ || source.empty()) return L"当前图片尚未准备好，不能安全覆盖原文件。";
        const DWORD attributes = GetFileAttributesW(source.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_READONLY))
            return L"原文件不可用或为只读文件，不能覆盖。";
        if (IsRawExtension(source)) return L"RAW 源文件不会被编辑结果直接覆盖。";
        if (IsPsdExtension(source)) return L"PSD/PSB 源文件不会被普通图片保存流程直接覆盖。";
        if (currentImage_->IsAnimated()) return L"动态图片不会用当前单帧编辑结果覆盖原文件。";
        if (pdfRuntime_.DocumentActive() && fasticc::IsPdfDocumentPath(source)) return {};
        if (!IsEditableExtension(source)) {
            const std::wstring format = DisplayFormatName(source);
            return (format.empty() ? L"当前格式" : format) +
                L"目前没有安全的原地写回编码器。";
        }
        if (HasMeaningfulAlpha(*currentImage_) && !IsAlphaCapableEditableExtension(source)) {
            const std::wstring format = DisplayFormatName(source);
            return L"当前编辑结果包含透明像素，而" +
                (format.empty() ? std::wstring(L"源格式") : format) +
                L"不能安全保存透明度。";
        }
        if (editWorkspaceRuntime_.Session().Active() &&
            SamePath(editWorkspaceRuntime_.SourcePath(), source) &&
            editWorkspaceRuntime_.Session().State().convertToCmyk &&
            !fasticc::SaveFormatSupportsCmyk(fasticc::SaveFormatFromExtension(source))) {
            const std::wstring format = DisplayFormatName(source);
            return L"当前编辑结果已转换为 CMYK，而" +
                (format.empty() ? std::wstring(L"源格式") : format) +
                L"不支持 CMYK 编码。";
        }
        return {};
    }

    bool CurrentSaveCanOverwrite(const std::wstring& source) const {
        return CurrentSaveOverwriteBlockReason(source).empty();
    }

    SaveWriteChoice ChooseSaveWriteMode(bool promptUser, const std::wstring& source) {
        const std::wstring overwriteBlockReason = CurrentSaveOverwriteBlockReason(source);
        const bool overwriteAllowed = overwriteBlockReason.empty();
        if (settings_.overwriteOriginal && overwriteAllowed) return SaveWriteChoice::Overwrite;
        if (!promptUser) return SaveWriteChoice::Copy;

        const TASKDIALOG_BUTTON overwriteButtons[] = {
            {kSavePromptCopy, L"保存为副本"},
            {kSavePromptOverwrite, L"覆盖"},
            {kSavePromptCancel, L"取消"}
        };
        const TASKDIALOG_BUTTON copyOnlyButtons[] = {
            {kSavePromptCopy, L"保存为副本"},
            {kSavePromptCancel, L"取消"}
        };
        std::wstring content = L"原文件：\n" + source + L"\n\n覆盖将写入上述文件；保存副本将另选输出位置。";
        if (!overwriteAllowed) {
            content += L"\n\n" + overwriteBlockReason + L" 本次只能保存为副本。";
            if (settings_.overwriteOriginal) {
                content += L"\n“保存时默认覆盖”已开启，但只对可安全覆盖的图片生效。";
            }
        }
        TASKDIALOGCONFIG config{};
        config.cbSize = sizeof(config);
        config.hwndParent = hwnd_;
        config.dwFlags = TDF_POSITION_RELATIVE_TO_WINDOW | TDF_ALLOW_DIALOG_CANCELLATION;
        config.pszWindowTitle = L"Qiewer";
        config.pszMainInstruction = L"保存当前修改";
        config.pszContent = content.c_str();
        config.cButtons = static_cast<UINT>(overwriteAllowed
            ? std::size(overwriteButtons) : std::size(copyOnlyButtons));
        config.pButtons = overwriteAllowed ? overwriteButtons : copyOnlyButtons;
        config.nDefaultButton = kSavePromptCopy;
        config.pszVerificationText = overwriteAllowed
            ? L"默认覆盖，下次不再出现提醒" : nullptr;
        int pressed = kSavePromptCancel;
        BOOL rememberOverwrite = FALSE;
        const HRESULT hr = ControlledGuiValidationMode() && controlledSaveWritePrompt_
            ? controlledSaveWritePrompt_(pressed, rememberOverwrite)
            : TaskDialogIndirect(&config, &pressed, nullptr, &rememberOverwrite);
        if (FAILED(hr) || (pressed != kSavePromptCopy &&
            (pressed != kSavePromptOverwrite || !overwriteAllowed))) return SaveWriteChoice::Cancel;
        // The checkbox is only a preference for a confirmed, safe overwrite.
        // Selecting “保存为副本” or “取消” must never silently change the
        // next-save default.
        if (pressed == kSavePromptOverwrite && overwriteAllowed && rememberOverwrite) {
            settings_.overwriteOriginal = true;
            QueueSettingsSave();
            UpdateToolbarState();
        }
        if (pressed == kSavePromptOverwrite && overwriteAllowed) return SaveWriteChoice::Overwrite;
        return SaveWriteChoice::Copy;
    }

    bool ConfirmQuickCropCopyAfterReplacementRefusal(
        const std::wstring& source, const std::wstring& reason) {
        const TASKDIALOG_BUTTON buttons[] = {
            {kSavePromptCopy, L"在完整编辑中保存副本"},
            {kSavePromptCancel, L"保留当前编辑"}
        };
        const std::wstring content = source + L"\n\n" + reason +
            L"\n\n原文件未被替换。可以在完整编辑中另选位置保存副本，或保留当前裁剪。";
        TASKDIALOGCONFIG config{};
        config.cbSize = sizeof(config);
        config.hwndParent = hwnd_;
        config.dwFlags = TDF_POSITION_RELATIVE_TO_WINDOW | TDF_ALLOW_DIALOG_CANCELLATION;
        config.pszWindowTitle = L"Qiewer";
        config.pszMainInstruction = L"无法安全覆盖原文件";
        config.pszContent = content.c_str();
        config.cButtons = static_cast<UINT>(std::size(buttons));
        config.pButtons = buttons;
        config.nDefaultButton = kSavePromptCancel;
        int pressed = kSavePromptCancel;
        BOOL unused = FALSE;
        const HRESULT hr = ControlledGuiValidationMode()
            ? (controlledSaveWritePrompt_ ? controlledSaveWritePrompt_(pressed, unused) : E_FAIL)
            : TaskDialogIndirect(&config, &pressed, nullptr, &unused);
        if (FAILED(hr)) {
            if (ControlledGuiValidationMode()) return false;
            const std::wstring fallback = content + L"\n\n是否打开完整编辑并保存副本？";
            return ShowCenteredMessageBox(hwnd_, fallback.c_str(), L"Qiewer",
                MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES;
        }
        return pressed == kSavePromptCopy;
    }

    bool DisplayedSourceStillMatchesDisk(
        const std::wstring& source,
        const FileIdentityRecord& currentIdentity) const {
        if (source.empty() || !currentIdentity.valid || !displayedSourceIdentity_.valid ||
            displayedSourceIdentityPath_.empty() ||
            !SamePath(displayedSourceIdentityPath_, source)) {
            return false;
        }
        return SameFileIdentity(displayedSourceIdentity_, currentIdentity);
    }

    fasticc::EditCommitPostAction MakePostCommitAction(
        fasticc::EditCommitPostActionKind kind,
        const std::wstring& path = {},
        std::int64_t index = -1,
        const std::vector<std::pair<std::wstring, FileIdentityRecord>>* capturedMembers = nullptr) const {
        fasticc::EditCommitPostAction action;
        action.kind = kind;
        action.path = path;
        action.index = index;
        if (kind == fasticc::EditCommitPostActionKind::DeleteSource) {
            action.path = path.empty() ? CurrentSourcePath() : path;
            if (capturedMembers) action.deleteSourceMembers = *capturedMembers;
            else if (PhotoAssetPaths(action.path, &action.deleteSourceMembers).empty())
                action.deleteSourceMembers.clear();
            action.sourceViewGeneration = imageLoad_.CurrentGeneration();
        }
        return action;
    }

    void BindPendingThumbnailDeletePresentationAuthority(
        const fasticc::EditCommitPostAction& action,
        std::uint64_t authority,
        const std::wstring& source) {
        if (!pendingThumbnailDeletePresentation_) return;
        const std::wstring expectedPath = action.path.empty() ? source : action.path;
        if (action.kind != fasticc::EditCommitPostActionKind::DeleteSource ||
            authority == 0u || expectedPath.empty() ||
            !SamePath(pendingThumbnailDeletePresentation_->path, expectedPath)) {
            pendingThumbnailDeletePresentation_.reset();
            return;
        }
        pendingThumbnailDeletePresentation_->authority = authority;
    }

    void RetirePostCommitActionAuthority(std::uint64_t authority) {
        if (authority == 0u) return;
        fasticc::OverlayLease closeLease{};
        if (closeDrainOverlayLease_.Valid() && closeDrainOverlayLease_.requestId == authority) {
            closeLease = closeDrainOverlayLease_;
            closeDrainOverlayLease_ = {};
        }
        if (pendingThumbnailDeletePresentation_ &&
            pendingThumbnailDeletePresentation_->authority == authority) {
            pendingThumbnailDeletePresentation_.reset();
        }
        if (postCommitActionAuthority_.Matches(authority)) {
            postCommitActionAuthority_.Cancel();
        }
        // Presentation can synchronously dispatch completions. Cancel the
        // action first so those completions cannot execute the retiring close.
        if (closeLease.Valid()) CompleteOverlayLease(closeLease);
    }

    void RetireSupersededPostActionForSource(const std::wstring& source,
        const LogicalPathKey& knownKey = {}) {
        const auto authority = recipeSave_.PendingPostActionAuthority(source, knownKey);
        if (authority) RetirePostCommitActionAuthority(*authority);
    }

    void CancelPostCommitActionAuthority() {
        const auto closeLease = closeDrainOverlayLease_;
        closeDrainOverlayLease_ = {};
        pendingThumbnailDeletePresentation_.reset();
        postCommitActionAuthority_.Cancel();
        if (closeLease.Valid()) CompleteOverlayLease(closeLease);
    }

    void CancelPendingPostCommitActions() {
        CancelPostCommitActionAuthority();
        recipeSave_.CancelPostActions();
    }

    bool ArmCloseAfterPendingRecipeSaves(const std::wstring& statusText) {
        if (!recipeSave_.HasPending()) return false;
        CancelPendingPostCommitActions();
        const std::uint64_t authority = postCommitActionAuthority_.Begin();
        if (!recipeSave_.ArmDrainPostAction(
                MakePostCommitAction(fasticc::EditCommitPostActionKind::CloseWindow),
                authority)) {
            CancelPostCommitActionAuthority();
            return false;
        }
        // Creating/presenting the lease may synchronously dispatch a window
        // message and consume the last completion. Keep the lease local until
        // that dispatch returns; otherwise its assignment can resurrect a
        // lease already retired by the completion (or replace a newer lease).
        const auto closeLease = BeginOverlayLease(
            fasticc::OverlayLeaseKind::CloseDrain, authority, statusText);
        if (!postCommitActionAuthority_.Matches(authority) || !recipeSave_.HasDrainPostAction()) {
            CompleteOverlayLease(closeLease);
            return true;
        }
        closeDrainOverlayLease_ = closeLease;
        UpdateTitle();
        InvalidateRect(hwnd_, nullptr, FALSE);
        UpdateToolbarState();
        return true;
    }

    void ExecuteRecipeDrainPostActionIfReady(unsigned int remaining) {
        const auto drainAction = recipeSave_.TakeDrainPostActionIfDrained(remaining);
        if (!drainAction || !postCommitActionAuthority_.Matches(drainAction->authority)) return;
        postCommitActionAuthority_.Complete(drainAction->authority);
        if (closeDrainOverlayLease_.Valid()) {
            const auto lease = closeDrainOverlayLease_;
            closeDrainOverlayLease_ = {};
            CompleteOverlayLease(lease);
        }
        ExecutePostCommitAction(drainAction->action, {}, {});
    }

    std::wstring ResolvePostCommitActionPath(
        const fasticc::EditCommitPostAction& action,
        const std::wstring& source,
        const std::wstring& output) const {
        if (action.kind == fasticc::EditCommitPostActionKind::DeleteSource)
            return action.path.empty() ? source : action.path;
        if (action.kind == fasticc::EditCommitPostActionKind::OpenExternalEditor && !output.empty())
            return output;
        if (!action.path.empty() && !SamePath(action.path, source)) return action.path;
        if (!output.empty() && !SamePath(output, source)) return output;
        return source;
    }

    void ExecutePostCommitAction(
        const fasticc::EditCommitPostAction& action,
        const std::wstring& source,
        const std::wstring& output,
        std::uint64_t authority = 0u,
        const FileIdentityRecord* committedIdentity = nullptr,
        const fasticc::SourceRevisionToken* sourceToken = nullptr,
        const std::function<void(const std::vector<std::pair<std::wstring, FileIdentityRecord>>&)>& controlledDelete = {}) {
        if (action.kind == fasticc::EditCommitPostActionKind::None) return;
        const std::wstring effectivePath = ResolvePostCommitActionPath(action, source, output);
        switch (action.kind) {
            case fasticc::EditCommitPostActionKind::OpenExternalEditor:
                RequestExternalEditorLaunch(effectivePath);
                break;
            case fasticc::EditCommitPostActionKind::DeleteSource: {
                const auto retirePresentation = [&]() {
                    if (pendingThumbnailDeletePresentation_ &&
                        pendingThumbnailDeletePresentation_->authority == authority &&
                        SamePath(pendingThumbnailDeletePresentation_->path, effectivePath))
                        pendingThumbnailDeletePresentation_.reset();
                };
                // Capability refusal still applies to any retained continuation.
                const bool simulateDelete = ControlledGuiValidationMode() && static_cast<bool>(controlledDelete);
                if (!fasticc::OperationGate::NativeRecycleAvailable() && !simulateDelete) {
                    retirePresentation();
                    ShowToast(fasticc::OperationGate::NativeRecycleUnavailableReason());
                    break;
                }
                if (!sourceToken) { retirePresentation(); return; }
                const auto resolved = fasticc::ResolveDeleteSourcePostAction(
                    action, *sourceToken, source, output, committedIdentity);
                if (!resolved.Valid() || std::any_of(resolved.members.begin(), resolved.members.end(),
                        [](const auto& member) { return !SameFileIdentity(member.second, QueryFileIdentity(member.first)); })) {
                    ShowToast(L"新文件已保存，源文件集合已变化，已取消回收原文件", fasticc::UiToastKind::WarningOrError);
                    retirePresentation();
                    return;
                }
                // An explicit local callback observes the fully validated source
                // set. It cannot enable the production Shell adapter.
                if (simulateDelete) {
                    controlledDelete(resolved.members);
                    retirePresentation();
                    return;
                }
                const bool useThumbnailPresentation =
                    pendingThumbnailDeletePresentation_.has_value() &&
                    authority != 0u &&
                    pendingThumbnailDeletePresentation_->authority == authority &&
                    SamePath(pendingThumbnailDeletePresentation_->path, effectivePath);
                DeletePhotoAsset(
                    effectivePath, false, -1, CompareRole::Original, useThumbnailPresentation,
                    &resolved.members.front().second, &resolved.members);
                retirePresentation();
                break;
            }
            case fasticc::EditCommitPostActionKind::Navigate:
                if (action.index >= 0 &&
                    static_cast<std::uint64_t>(action.index) < files_.size()) {
                    NavigateTo(static_cast<std::size_t>(action.index));
                }
                break;
            case fasticc::EditCommitPostActionKind::CloseWindow:
                PostMessageW(hwnd_, WM_CLOSE, 0, 0);
                break;
            case fasticc::EditCommitPostActionKind::None:
                break;
        }
    }

    void ExecutePostCommitActionIfCurrent(
        const fasticc::EditCommitPostAction& action,
        std::uint64_t authority,
        const fasticc::SourceRevisionToken& sourceToken,
        std::uint64_t generation,
        std::uint64_t revision,
        const std::wstring& source,
        const std::wstring& output,
        const FileIdentityRecord* committedIdentity = nullptr,
        const std::function<void(const std::vector<std::pair<std::wstring, FileIdentityRecord>>&)>& controlledDelete = {}) {
        if (action.kind == fasticc::EditCommitPostActionKind::None) return;
        if (authority == 0u || !postCommitActionAuthority_.Matches(authority)) return;
        if (action.kind == fasticc::EditCommitPostActionKind::DeleteSource &&
            (action.sourceViewGeneration == 0u ||
             action.sourceViewGeneration != imageLoad_.CurrentGeneration() ||
             (!SamePath(CurrentSourcePath(), source) &&
              !(committedIdentity && committedIdentity->valid && !output.empty() &&
                SamePath(CurrentSourcePath(), output) &&
                SameFileIdentity(*committedIdentity, QueryFileIdentity(output)))))) {
            RetirePostCommitActionAuthority(authority);
            return;
        }
        if (!sourceToken.MatchesSubmission(generation, revision, source)) {
            // This exact continuation is still the active authority, but its
            // source/revision token can no longer authorize execution. Retire it
            // here so stale thumbnail-delete presentation metadata cannot survive.
            RetirePostCommitActionAuthority(authority);
            return;
        }
        postCommitActionAuthority_.Complete(authority);
        ExecutePostCommitAction(action, source, output, authority, committedIdentity, &sourceToken, controlledDelete);
    }

    bool PromptSaveCopyOptions(
        const std::wstring& source,
        bool cropOutput,
        fasticc::SaveCopyOptions& outOptions) {
        outOptions = {};
        if (source.empty()) return false;
        if (ControlledGuiValidationMode() && !controlledSaveCopyOptionsPrompt_) {
            return true;
        }
        const bool sourceIsCmyk =
            CurrentImageEffectiveCmyk() ||
            (editWorkspaceRuntime_.OriginalPreview() && editWorkspaceRuntime_.OriginalPreview()->sourceCmyk) ||
            (currentImage_ && currentImage_->sourceCmyk);
        const bool hasAlpha = currentImage_ ? HasMeaningfulAlpha(*currentImage_) : false;
        const fasticc::SaveFormat sourceFormat = fasticc::SaveFormatFromExtension(source);
        const fasticc::SaveFormat initialFormat = fasticc::ResolveDefaultCopyFormat(
            sourceFormat, hasAlpha, settings_.saveOpaqueAsJpeg,
            settings_.editDefaultSaveFormat, true);
        const fasticc::SaveCopyColorSpace initialColorSpace =
            (sourceIsCmyk && fasticc::SaveFormatSupportsCmyk(initialFormat))
                ? fasticc::SaveCopyColorSpace::Cmyk
                : fasticc::SaveCopyColorSpace::Rgb;

        const std::filesystem::path sourceFs(source);
        std::wstring stem = sourceFs.stem().wstring();
        if (stem.empty()) stem = L"image";
        const wchar_t* suffix = cropOutput
            ? L"_crop"
            : ((IsRawExtension(source) || IsPsdExtension(source))
                ? L"_preview"
                : ((currentImage_ && currentImage_->IsAnimated()) ? L"_frame" : L"_edited"));

        fasticc::SaveCopyDialogInput input{};
        input.sourceFileName = sourceFs.filename().wstring();
        input.previewBaseName = stem + suffix;
        input.sourceIsCmyk = sourceIsCmyk;
        input.hasMeaningfulAlpha = hasAlpha;
        input.initialFormat = initialFormat;
        input.initialColorSpace = initialColorSpace;
        input.initialJpegQuality = std::clamp(settings_.cropJpegQuality, 60, 100);

        fasticc::SaveCopyDialogResult dialogResult{};
        if (ControlledGuiValidationMode() && controlledSaveCopyOptionsPrompt_) {
            if (!controlledSaveCopyOptionsPrompt_(input, dialogResult)) return false;
        } else {
            dialogResult = fasticc::ShowSaveCopyOptionsDialog(hwnd_, instance_, input);
        }
        if (!dialogResult.accepted) return false;
        // The existing options dialog owns format and quality; the native save
        // dialog owns the final path. Controlled tests continue to inject options.
        std::wstring confirmedOutput;
        if (!ControlledGuiValidationMode()) {
            const wchar_t* extension = fasticc::SaveFormatExtension(dialogResult.format);
            if (!extension || !*extension) return false;
            std::wstring baseName = dialogResult.customBaseName.empty()
                ? input.previewBaseName : dialogResult.customBaseName;
            std::wstring directory = settings_.lastSaveCopyDirectory.empty()
                ? sourceFs.parent_path().wstring() : settings_.lastSaveCopyDirectory;
            for (;;) {
                std::vector<wchar_t> buffer(32768u, L'\0');
                const auto suggested = baseName + extension;
                if (suggested.size() >= buffer.size()) return false;
                std::copy(suggested.begin(), suggested.end(), buffer.begin());
                const std::wstring filterLabel = std::wstring(L"图像 (*") + extension + L")";
                std::wstring filter = filterLabel + L'\0' + L"*" + extension + L'\0' + L'\0';
                OPENFILENAMEW dialog{};
                dialog.lStructSize = sizeof(dialog);
                dialog.hwndOwner = hwnd_;
                dialog.lpstrFilter = filter.c_str();
                dialog.lpstrFile = buffer.data();
                dialog.nMaxFile = static_cast<DWORD>(buffer.size());
                dialog.lpstrInitialDir = directory.c_str();
                dialog.lpstrTitle = L"选择保存副本的完整路径（不会覆盖已有文件）";
                dialog.lpstrDefExt = extension + 1;
                dialog.Flags = OFN_EXPLORER | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_NOREADONLYRETURN;
                if (!GetSaveFileNameW(&dialog)) return false;
                const std::filesystem::path selected(buffer.data());
                std::wstring nameError;
                if (!fasticc::NormalizeSaveCopyBaseName(selected.filename().wstring(), dialogResult.format,
                        baseName, &nameError, fasticc::IsImageExtension) || baseName.empty()) {
                    ShowCenteredMessageBox(hwnd_, nameError.c_str(), L"Qiewer", MB_OK | MB_ICONWARNING);
                    continue;
                }
                directory = selected.parent_path().wstring();
                const auto target = (selected.parent_path() / (baseName + extension)).wstring();
                std::error_code ec;
                const bool exists = std::filesystem::exists(target, ec);
                if (ec || exists || SamePath(source, target)) {
                    ShowCenteredMessageBox(hwnd_, L"最终目标已存在或无法确认，请更换文件名。",
                        L"Qiewer", MB_OK | MB_ICONWARNING);
                    continue;
                }
                confirmedOutput = target;
                settings_.lastSaveCopyDirectory = directory;
                QueueSettingsSave();
                break;
            }
        }
        if (dialogResult.setAsEditDefaultFormat) {
            settings_.editDefaultSaveFormat = fasticc::PreferenceFromSaveFormat(dialogResult.format);
            QueueSettingsSave();
        }
        outOptions.explicitChoice = true;
        outOptions.format = dialogResult.format;
        outOptions.colorSpace = dialogResult.colorSpace;
        outOptions.jpegQuality = std::clamp(dialogResult.jpegQuality, 60, 100);
        outOptions.customBaseName = dialogResult.customBaseName;
        outOptions.explicitOutputPath = std::move(confirmedOutput);
        return true;
    }

    // The write destination is chosen once at the actual save boundary, not
    // when a crop draft is accepted. Keep the existing commit authority intact.
    bool QueueInteractiveEditorSave(const fasticc::EditCommitRequest& requested) {
        if (!editWorkspaceRuntime_.Active()) return false;
        const auto decision = CurrentOperationGate().CanCommit();
        if (!decision.allowed) {
            if (decision.block == fasticc::OperationGateBlock::EditorTransientAction)
                ShowToast(OperationGateReason(decision.block));
            return false;
        }
        const std::wstring source = editWorkspaceRuntime_.SourcePath();
        if (source.empty()) return false;
        const auto generation = imageLoad_.CurrentGeneration();
        const auto revision = editWorkspaceRuntime_.Session().Revision();
        const auto stillCurrent = [&] {
            return editWorkspaceRuntime_.Active() &&
                generation == imageLoad_.CurrentGeneration() &&
                revision == editWorkspaceRuntime_.Session().Revision() &&
                SamePath(editWorkspaceRuntime_.SourcePath(), source);
        };
        const auto choice = ChooseSaveWriteMode(true, source);
        if (choice == SaveWriteChoice::Cancel || !stillCurrent()) return false;
        auto request = requested;
        if (choice == SaveWriteChoice::Copy) {
            fasticc::SaveCopyOptions options{};
            if (!PromptSaveCopyOptions(source, CurrentEditSessionState().crop.enabled, options) ||
                !stillCurrent()) return false;
            request.writeMode = fasticc::EditCommitWriteMode::SaveCopy;
            request.undoPolicy = fasticc::EditCommitUndoPolicy::None;
            request.overwriteRule = fasticc::EditCommitOverwriteRule::AllowCopyFallback;
            request.copyOptions = std::move(options);
        }
        return QueueEditCommit(request);
    }

    bool PromptAndQueueEditSaveCopy() {
        const fasticc::OperationGateDecision commitDecision = CurrentOperationGate().CanCommit();
        if (!commitDecision.allowed) {
            if (commitDecision.block == fasticc::OperationGateBlock::EditorTransientAction) {
                ShowToast(OperationGateReason(commitDecision.block));
            }
            return false;
        }
        const std::wstring source = editWorkspaceRuntime_.SourcePath();
        if (source.empty()) return false;
        const auto viewGeneration = imageLoad_.CurrentGeneration();
        const auto contextEpoch = editWorkspaceRuntime_.ContextEpoch();
        const auto sourceIdentity = editWorkspaceRuntime_.SourceIdentity();
        const auto revision = editWorkspaceRuntime_.Session().Revision();
        fasticc::SaveCopyOptions copyOptions{};
        if (!PromptSaveCopyOptions(source, CurrentEditSessionState().crop.enabled, copyOptions)) {
            return false;
        }
        if (!editWorkspaceRuntime_.Active() || viewGeneration != imageLoad_.CurrentGeneration() ||
            contextEpoch != editWorkspaceRuntime_.ContextEpoch() ||
            revision != editWorkspaceRuntime_.Session().Revision() ||
            !fasticc::MatchesStableFileIdentity(sourceIdentity, editWorkspaceRuntime_.SourceIdentity()) ||
            !SamePath(editWorkspaceRuntime_.SourcePath(), source)) {
            return false;
        }
        fasticc::EditCommitRequest request = fasticc::EditCommitRequest::SaveCopy();
        request.copyOptions = copyOptions;
        return QueueEditCommit(request);
    }

    fasticc::EditCommitRequest MakeSessionSaveCommitRequest(bool overwriteRequested) const {
        fasticc::EditCommitRequest request = overwriteRequested
            ? fasticc::EditCommitRequest::InteractiveSave()
            : fasticc::EditCommitRequest::SaveCopy();
        // A quick Session lives in browse mode, so there is no workspace exit
        // transaction to run after publication. The overwrite and disk-Undo
        // policies remain identical to an interactive workspace save.
        if (!editWorkspaceRuntime_.Active()) {
            request.exitPolicy = fasticc::EditCommitExitPolicy::StayInWorkspace;
        }
        return request;
    }

    bool SaveCurrentEdits(const fasticc::ViewerSaveRequest& request = {}) {
        if (request.postAction.kind == fasticc::EditCommitPostActionKind::DeleteSource &&
            !fasticc::OperationGate::NativeRecycleAvailable()) {
            ShowToast(fasticc::OperationGate::NativeRecycleUnavailableReason());
            return false;
        }
        if (CaptureControlledInputAction(L"Save")) return true;
        const bool notifyUser = request.notifyUser;
        if (!dirty_) return true;
        if (pdfRuntime_.DocumentActive() && pdfRuntime_.HasUnsavedColorChange()) {
            return SaveCurrentPdfColorConversion(notifyUser);
        }
        const fasticc::OperationGateDecision saveGate = CurrentOperationGate().CanCommit();
        if (!saveGate.allowed) return false;

        const std::wstring source = CurrentSourcePath();
        if (source.empty()) return false;
        const auto synchronousViewGeneration = imageLoad_.CurrentGeneration();
        FileIdentityRecord expectedSourceIdentity = QueryFileIdentity(
            source, fasticc::FileIdentityQuerySite::WriteBoundary);
        if (!expectedSourceIdentity.valid) {
            if (notifyUser) {
                ShowCenteredMessageBox(hwnd_, L"无法确认原文件身份，本次保存已取消。",
                    L"Qiewer", MB_OK | MB_ICONWARNING);
            }
            return false;
        }
        const FileIdentityRecord originalSourceIdentity = expectedSourceIdentity;
        if (request.postAction.kind == fasticc::EditCommitPostActionKind::DeleteSource) {
            const auto& members = request.postAction.deleteSourceMembers;
            if (request.postAction.sourceViewGeneration != synchronousViewGeneration ||
                !SamePath(request.postAction.path, source) || members.empty() ||
                !SamePath(members.front().first, source) ||
                !SameFileIdentity(members.front().second, originalSourceIdentity)) return false;
            for (std::size_t i = 0u; i < members.size(); ++i) {
                if (members[i].first.empty() || !members[i].second.valid ||
                    !SameFileIdentity(members[i].second, QueryFileIdentity(members[i].first))) return false;
                for (std::size_t j = 0u; j < i; ++j)
                    if (SamePath(members[i].first, members[j].first)) return false;
            }
        }
        saveStatusWarning_.clear();

        const SaveWriteChoice writeChoice = ChooseSaveWriteMode(notifyUser, source);
        if (writeChoice == SaveWriteChoice::Cancel ||
            synchronousViewGeneration != imageLoad_.CurrentGeneration() ||
            !SamePath(CurrentSourcePath(), source)) return false;
        const bool overwriteRequested = writeChoice == SaveWriteChoice::Overwrite;
        fasticc::SaveCopyOptions copyOptions{};
        if (!overwriteRequested && notifyUser) {
            const bool isCropCopy = editWorkspaceRuntime_.Session().Active()
                ? CurrentEditSessionState().crop.enabled
                : (editOutputKind_ == EditOutputKind::Crop);
            if (!PromptSaveCopyOptions(source, isCropCopy, copyOptions) ||
                synchronousViewGeneration != imageLoad_.CurrentGeneration() ||
                !SamePath(CurrentSourcePath(), source)) {
                return false;
            }
        }
        if (overwriteRequested && settings_.replaceSourceAfterFormatChange &&
            !fasticc::OperationGate::NativeRecycleAvailable()) {
            ShowToast(L"当前版本暂不支持回收原文件；若保存为新格式，原文件将保留", fasticc::UiToastKind::WarningOrError);
        }
        const bool sessionSave = editWorkspaceRuntime_.Session().Active() &&
            !editWorkspaceRuntime_.SourcePath().empty() &&
            SamePath(editWorkspaceRuntime_.SourcePath(), source) &&
            editWorkspaceRuntime_.OriginalPreview() &&
            editWorkspaceRuntime_.Recipe().Empty();
        const bool recipeSave = !sessionSave &&
            editWorkspaceRuntime_.RecipeSourceImage() && !editWorkspaceRuntime_.Recipe().Empty();
        const bool sourceStillMatchesDisplay =
            DisplayedSourceStillMatchesDisk(source, expectedSourceIdentity);
        // Overwrite is destructive, while recipe saves (including save-as-copy)
        // may need to re-decode the full-resolution source. Both therefore must
        // stay anchored to the file that produced the displayed pixels.
        // Keep this guard explicit for the legacy recipe path: the source
        // identity contract audits this exact condition.  The DocumentSession
        // path has the same safety requirement in the adjacent guard below.
        if ((overwriteRequested || recipeSave) && !sourceStillMatchesDisplay) {
            if (notifyUser) {
                const wchar_t* detail = recipeSave
                    ? L"当前编辑需要使用原文件生成完整质量结果。请先刷新或重新打开文件，再重新应用编辑。"
                    : L"为避免用旧画面的编辑覆盖外部修改，本次覆盖保存已取消。请先刷新或重新打开文件。";
                ShowCenteredMessageBox(
                    hwnd_,
                    (std::wstring(L"原文件在当前画面加载后已被其他程序修改或替换。\n\n") + detail).c_str(),
                    L"Qiewer", MB_OK | MB_ICONWARNING);
            }
            return false;
        }
        if (sessionSave && !sourceStillMatchesDisplay) {
            if (notifyUser) {
                ShowCenteredMessageBox(
                    hwnd_,
                    L"原文件在当前画面加载后已被其他程序修改或替换。当前编辑需要使用原文件生成完整质量结果，请先刷新或重新打开文件，再重新应用编辑。",
                    L"Qiewer", MB_OK | MB_ICONWARNING);
            }
            return false;
        }
        if (sessionSave) {
            fasticc::EditCommitRequest commitRequest =
                MakeSessionSaveCommitRequest(overwriteRequested);
            commitRequest.notifyUser = notifyUser;
            commitRequest.postAction = request.postAction;
            commitRequest.copyOptions = copyOptions;
            return QueueEditCommit(commitRequest);
        }
        if (recipeSave) {
            return QueueRecipeSave(
                notifyUser, overwriteRequested, expectedSourceIdentity, request.postAction, copyOptions);
        }

        // Every proxy edit is expected to have a replayable recipe. Never let an
        // unexpected legacy path overwrite a full-resolution file with the
        // bounded viewport pixels.
        if (currentImage_->displayProxy && (!editWorkspaceRuntime_.RecipeSourceImage() || editWorkspaceRuntime_.Recipe().Empty())) {
            if (notifyUser) {
                ShowCenteredMessageBox(hwnd_,
                    L"当前编辑没有可重放的完整质量配方；为避免低分辨率覆盖，保存已取消。",
                    L"Qiewer", MB_OK | MB_ICONERROR);
            }
            return false;
        }

        std::shared_ptr<DecodedImage> saveImage = currentImage_;

        fasticc::SaveSourceKind kind = fasticc::SaveSourceKind::StaticRaster;
        if (IsRawExtension(source)) kind = fasticc::SaveSourceKind::RawPreview;
        else if (IsPsdExtension(source)) kind = fasticc::SaveSourceKind::PsdPreview;
        else if (saveImage->IsAnimated()) kind = fasticc::SaveSourceKind::AnimatedImage;

        const bool alpha = HasMeaningfulAlpha(*saveImage);
        const fasticc::SavePolicyDecision decision = fasticc::ResolveSavePolicy({
            kind,
            overwriteRequested,
            IsEditableExtension(source),
            IsAlphaCapableEditableExtension(source),
            alpha,
            fasticc::policy::kSavePreviewBesideSource,
            settings_.saveOpaqueAsJpeg,
            fasticc::SaveFormatFromExtension(source),
            settings_.editDefaultSaveFormat});

        const std::shared_ptr<DecodedImage> preDiskImage = CurrentDiskBaselineImage();
        if (imageLoad_.CurrentGeneration() != synchronousViewGeneration ||
            !SamePath(CurrentSourcePath(), source) || !CurrentOperationGate().CanCommit().allowed)
            return false;
        const std::uint64_t synchronousActionAuthority =
            request.postAction.kind == fasticc::EditCommitPostActionKind::None
                ? 0u : postCommitActionAuthority_.Begin();
        struct SynchronousActionRetirement {
            ViewerApp& app;
            std::uint64_t authority;
            ~SynchronousActionRetirement() { app.RetirePostCommitActionAuthority(authority); }
        } actionRetirement{*this, synchronousActionAuthority};
        BindPendingThumbnailDeletePresentationAuthority(request.postAction, synchronousActionAuthority, source);
        fasticc::SourceRevisionToken synchronousSourceToken;
        synchronousSourceToken.sourcePath = source;
        synchronousSourceToken.sourceIdentity = originalSourceIdentity;
        synchronousSourceToken.sessionRevision = editWorkspaceRuntime_.Recipe().revision;
        synchronousSourceToken.submissionGeneration = synchronousActionAuthority;
        std::wstring diskUndoBackup;
        FileIdentityRecord committedIdentity{};
        bool saved = false;
        std::wstring output;
        if (decision.overwriteSource) {
            FileIdentityRecord backupIdentity{};
            diskUndoBackup = CreateUndoBackup(
                source, &backupIdentity, &expectedSourceIdentity);
            if (diskUndoBackup.empty()) {
                ShowCenteredMessageBox(
                    hwnd_, L"无法建立覆盖保存的撤销备份；本次保存已取消。",
                    L"Qiewer", MB_OK | MB_ICONERROR);
                return false;
            }
            if (!backupIdentity.valid) {
                DeleteUndoBackupFile(diskUndoBackup);
                ShowCenteredMessageBox(
                    hwnd_, L"原文件在建立撤销备份后发生变化，本次保存已取消。",
                    L"Qiewer", MB_OK | MB_ICONWARNING);
                return false;
            }
            expectedSourceIdentity = backupIdentity;
            saved = SaveImageOverOriginal(*saveImage, &expectedSourceIdentity, &committedIdentity);
            if (saved) output = source;
            if (!saved) {
                DeleteUndoBackupFile(diskUndoBackup);
                diskUndoBackup.clear();
            }
        } else {
            const bool cropOutput = kind == fasticc::SaveSourceKind::StaticRaster &&
                editOutputKind_ == EditOutputKind::Crop;
            const auto& explicitPath = copyOptions.explicitOutputPath;
            const std::filesystem::path folder = std::filesystem::path(explicitPath.empty() ? source : explicitPath).parent_path();
            std::error_code error;
            if (explicitPath.empty()) std::filesystem::create_directories(folder, error);
            else if (!std::filesystem::is_directory(folder, error)) {
                ShowCenteredMessageBox(hwnd_, L"指定保存目录不可用。", L"Qiewer", MB_OK | MB_ICONERROR);
                return false;
            }
            if (error) {
                ShowCenteredMessageBox(hwnd_, L"无法创建保存目录。", L"Qiewer", MB_OK | MB_ICONERROR);
                return false;
            }

            const bool explicitCopy = copyOptions.explicitChoice && !overwriteRequested;
            fasticc::SaveFormat targetFormat = explicitCopy ? copyOptions.format : decision.format;
            if (fasticc::FindSaveCopyFormatInfo(targetFormat) == nullptr) {
                targetFormat = alpha ? fasticc::SaveFormat::Png : fasticc::SaveFormat::Jpeg;
            }
            const wchar_t* extension = fasticc::SaveFormatExtension(targetFormat);
            GUID container = GUID_ContainerFormatJpeg;
            if (!ResolveSaveFormatContainer(targetFormat, container)) {
                ShowCenteredMessageBox(hwnd_, L"所选输出格式不受支持。", L"Qiewer", MB_OK | MB_ICONERROR);
                return false;
            }
            const int effectiveJpegQuality = explicitCopy
                ? std::clamp(copyOptions.jpegQuality, 60, 100)
                : std::clamp(settings_.cropJpegQuality, 60, 100);
            const bool formatConversion = !explicitCopy && decision.formatConversion;
            const wchar_t* defaultCopySuffix =
                (kind == fasticc::SaveSourceKind::RawPreview || kind == fasticc::SaveSourceKind::PsdPreview)
                    ? L"_preview"
                    : ((kind == fasticc::SaveSourceKind::AnimatedImage || kind == fasticc::SaveSourceKind::SequenceFrame)
                        ? L"_frame" : L"_edited");
            const wchar_t* suffix = formatConversion
                ? L""
                : (cropOutput ? L"_crop"
                    : (explicitCopy
                        ? defaultCopySuffix
                        : (decision.suffix.empty() ? L"_edited" : decision.suffix.c_str())));
            if (explicitCopy && !copyOptions.explicitOutputPath.empty()) {
                output = copyOptions.explicitOutputPath;
            } else if (explicitCopy && !copyOptions.customBaseName.empty()) {
                output = BuildUniquePathForBaseName(
                    folder.wstring(), copyOptions.customBaseName, extension, source);
            } else {
                output = BuildUniqueEditedPath(
                    folder.wstring(), source, suffix, extension);
            }
            const bool containerSupportsMetadata =
                !IsEqualGUID(container, GUID_ContainerFormatGif) &&
                !IsEqualGUID(container, GUID_ContainerFormatBmp);
            const std::wstring metadataSource = (kind == fasticc::SaveSourceKind::StaticRaster && containerSupportsMetadata)
                ? source : std::wstring{};
            if (formatConversion && overwriteRequested &&
                settings_.replaceSourceAfterFormatChange &&
                fasticc::OperationGate::NativeRecycleAvailable()) {
                FileIdentityRecord backupIdentity{};
                diskUndoBackup = CreateUndoBackup(
                    source, &backupIdentity, &expectedSourceIdentity);
                if (diskUndoBackup.empty()) {
                    saveStatusWarning_ = L"无法建立撤销备份，因此原文件将保留";
                } else if (backupIdentity.valid) {
                    expectedSourceIdentity = backupIdentity;
                }
            }
            BatchNativeColorInput cmykNative{};
            const BatchNativeColorInput* nativePtr = nullptr;
            if (explicitCopy &&
                copyOptions.colorSpace == fasticc::SaveCopyColorSpace::Cmyk &&
                fasticc::SaveFormatSupportsCmyk(targetFormat)) {
                BatchNativeColorModel srcModel = BatchNativeColorModel::Unsupported;
                std::vector<BYTE> srcIcc;
                ReadSourceColorProfileForSave(wicFactory_, source, srcModel, srcIcc);
                const HRESULT cmykHr = ConvertRenderedSrgbToNativeColorInput(
                    wicFactory_, *saveImage, BatchNativeColorModel::Cmyk, srcIcc, {}, cmykNative);
                if (FAILED(cmykHr)) {
                    ShowCenteredMessageBox(hwnd_, L"无法转换为 CMYK 色彩空间，保存副本已取消。",
                        L"Qiewer", MB_OK | MB_ICONERROR);
                    return false;
                }
                nativePtr = &cmykNative;
            }
            saved = SaveImageToChosenPath(*saveImage, output, container, metadataSource,
                nullptr, nullptr, nullptr, {}, nullptr, effectiveJpegQuality, false, 0u, {},
                &committedIdentity, nativePtr);
        }
        if (!saved) return false;

        dirty_ = false;
        currentImageMatchesSource_ = decision.overwriteSource;
        editOutputKind_ = EditOutputKind::General;
        if (decision.overwriteSource) {
            InstallDiskCommitUndoBoundary(preDiskImage, diskUndoBackup, source, {}, false, false, &committedIdentity);
            diskUndoBackup.clear();
            diskBaselineImage_ = currentImage_;
            displayedSourceIdentity_ = committedIdentity;
            displayedSourceIdentityPath_ = source;
            InvalidateCachedPath(source);
            StoreCachedImage(source, currentImage_);
        } else if (!copyOptions.explicitChoice && decision.formatConversion && !output.empty()) {
            // The edited image now belongs to the new alpha-capable file. Make
            // the browsing session follow it immediately; a subsequent folder
            // scan reconciles the source being kept or moved to the recycle bin.
            bool sourceRecycled = false;
            bool sourceChangedAfterSave = false;
            if (overwriteRequested && settings_.replaceSourceAfterFormatChange &&
                !fasticc::OperationGate::NativeRecycleAvailable()) {
                saveStatusWarning_ = L"新文件已保存，原文件已保留：" + output + L"\n" +
                    fasticc::OperationGate::NativeRecycleUnavailableReason();
            }
            if (overwriteRequested && settings_.replaceSourceAfterFormatChange &&
                fasticc::OperationGate::NativeRecycleAvailable() &&
                !diskUndoBackup.empty()) {
                if (!SameFileIdentity(expectedSourceIdentity, QueryFileIdentity(
                        source, fasticc::FileIdentityQuerySite::WriteBoundary))) {
                    sourceChangedAfterSave = true;
                    saveStatusWarning_ = L"新文件已保存，但原文件随后发生变化，因此未移入回收站";
                } else {
                    FileCommitActivity commitActivity(activeFileCommitCount_, fileCommitActivityRevision_, shuttingDown_, fileCommitAdmissionMutex_);
                    sourceRecycled = commitActivity.Allowed() && MovePathToRecycleBin(source, expectedSourceIdentity);
                }
                if (sourceRecycled) {
                    SHChangeNotify(SHCNE_DELETE, SHCNF_PATHW, source.c_str(), nullptr);
                    InvalidateCachedPath(source);
                } else if (!sourceChangedAfterSave) {
                    saveStatusWarning_ = L"格式转换结果已保存；原文件未能移入回收站，原文件或撤销备份已保留";
                    if (notifyUser) {
                        ShowCenteredMessageBox(
                            hwnd_,
                            L"PNG 已成功保存并验证，但原文件未能移到回收站，因此原文件已保留。",
                            L"Qiewer",
                            MB_OK | MB_ICONWARNING);
                    }
                }
            }
            InvalidateCachedPath(output);
            const bool reconciledConversion = ApplyVerifiedBrowseChange(source,
                sourceRecycled ? std::vector<std::wstring>{source} : std::vector<std::wstring>{},
                {{output, committedIdentity}}, output);
            if (!reconciledConversion && currentIndex_ < files_.size()) files_[currentIndex_] = output;
            currentImageMatchesSource_ = true;
            diskBaselineImage_ = currentImage_;
            displayedSourceIdentity_ = committedIdentity;
            displayedSourceIdentityPath_ = output;
            BeginImagePresentationEpoch(L"save-format-conversion");
            StoreCachedImage(output, currentImage_);
            // Format conversion changes the backing path. If the user asked
            // for overwrite semantics, Ctrl+Z returns to the original source and
            // removes this generated replacement. Save-as-copy keeps the exported
            // file and therefore does not claim ownership of it in Undo.
            if (overwriteRequested) {
                InstallDiskCommitUndoBoundary(
                    preDiskImage, diskUndoBackup, source, output, true, sourceRecycled, &committedIdentity);
                diskUndoBackup.clear();
            } else {
                // Exporting a copy is not a destructive disk commit. Preserve the
                // current edit history; Ctrl+Z must never delete the exported file.
            }
            if (!reconciledConversion) {
                folderBrowse_.SetPendingFolderPath(output);
                const uint64_t scanGeneration = folderBrowse_.NextScanGeneration();
                QueueFolderScan(output, scanGeneration);
            }
        }
        UpdateToolbarState();
        UpdateTitle();
        if (!diskUndoBackup.empty()) {
            DeleteUndoBackupFile(diskUndoBackup);
            diskUndoBackup.clear();
        }
        if (notifyUser && !output.empty()) {
            if (!copyOptions.explicitOutputPath.empty()) lastEditCopyOutputPath_ = output;
            if (saveStatusWarning_.empty()) ShowActionToast(L"已保存 " + std::filesystem::path(output).filename().wstring());
            else ShowToast(saveStatusWarning_, fasticc::UiToastKind::WarningOrError);
        }
        if (request.postAction.kind == fasticc::EditCommitPostActionKind::DeleteSource &&
            (request.postAction.sourceViewGeneration != synchronousViewGeneration ||
             synchronousViewGeneration != imageLoad_.CurrentGeneration())) {
            RetirePostCommitActionAuthority(synchronousActionAuthority);
        } else {
            ExecutePostCommitActionIfCurrent(request.postAction, synchronousActionAuthority,
                synchronousSourceToken, synchronousActionAuthority, synchronousSourceToken.sessionRevision,
                source, output, &committedIdentity);
        }
        return true;
    }

    void ReapCompareUpgradeThreads() {
        auto iterator = compareSession_.UpgradeThreads().begin();
        while (iterator != compareSession_.UpgradeThreads().end()) {
            if (iterator->worker.joinable() &&
                WaitForSingleObject(iterator->worker.native_handle(), 0) == WAIT_OBJECT_0) {
                iterator->worker.join();
                iterator = compareSession_.UpgradeThreads().erase(iterator);
            } else {
                ++iterator;
            }
        }
    }

    void CancelCompareDetailUpgradeIo(std::optional<std::size_t> roleIndex = std::nullopt) {
        heavyInteractiveMutex_.NotifyCancel();
        for (auto& entry : compareSession_.UpgradeThreads()) {
            if (roleIndex.has_value() && entry.roleIndex != *roleIndex) continue;
            if (entry.worker.joinable()) CancelSynchronousIo(entry.worker.native_handle());
        }
    }

    void CancelCompareDetailUpgradesForInteraction() {
        // Viewport gestures are transform-only. They must not revoke Native intent
        // or cancel unrelated pane decodes; only source replacement/Compare exit
        // owns upgrade cancellation. Keep this hook as a reap-only compatibility
        // boundary for existing interaction call sites.
        ReapCompareUpgradeThreads();
    }

    void ReapRecipePreviewThreads() {
        editWorkspaceRuntime_.ReapFinishedRecipePreviewWorkers();
    }

    void InterruptRecipePreviewIo() {
        // The UI retires the request presentation before interrupting IO. A
        // cancelled worker may intentionally never post a result.
        CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::PreviewQuality);
        editWorkspaceRuntime_.CancelRecipePreviewSynchronousIo();
    }

    std::uint64_t AdvanceRecipePreviewGeneration() {
        CancelOverlayLeasesOfKindWithRequestId(fasticc::OverlayLeaseKind::PreviewQuality,
            editWorkspaceRuntime_.CurrentRecipePreviewGeneration());
        const std::uint64_t next = editWorkspaceRuntime_.NextRecipePreviewGeneration();
        heavyInteractiveMutex_.NotifyCancel();
        return next;
    }

    void ReapAuxiliaryThreads() {
        auto iterator = auxiliaryThreads_.begin();
        while (iterator != auxiliaryThreads_.end()) {
            if (iterator->joinable() &&
                WaitForSingleObject(iterator->native_handle(), 0) == WAIT_OBJECT_0) {
                iterator->join();
                iterator = auxiliaryThreads_.erase(iterator);
            } else {
                ++iterator;
            }
        }
    }

    static bool ThreadHasExited(std::thread& worker) noexcept {
        return worker.joinable() &&
            WaitForSingleObject(worker.native_handle(), 0u) == WAIT_OBJECT_0;
    }

    static void ReapFinishedThread(std::thread& worker) noexcept {
        if (ThreadHasExited(worker)) worker.join();
    }


    HRESULT CreateBitmapForImage(const std::shared_ptr<DecodedImage>& image, ID2D1Bitmap** output) {
        if (!output) return E_POINTER;
        SafeRelease(*output);
        if (!renderTarget_ || !image || image->width == 0 || image->height == 0) return E_FAIL;
        const auto& normalPixels = image->displayPixels.empty() ? image->srgbPixels : image->displayPixels;
        if (normalPixels.empty() || image->width > std::numeric_limits<UINT>::max() / 4u) return E_INVALIDARG;
        const std::uint64_t requiredBytes = static_cast<std::uint64_t>(image->width) * image->height * 4ull;
        if (requiredBytes > normalPixels.size()) return E_INVALIDARG;
        std::vector<BYTE> blackWhitePixels;
        const std::size_t required = static_cast<std::size_t>(requiredBytes);
        const std::vector<BYTE>* srgb = image->srgbPixels.size() >= required ? &image->srgbPixels : nullptr;
        const std::vector<BYTE>* pixels = &normalPixels;
        if (blackWhitePreview_ && BuildBlackWhitePreviewPixels(
                image->width, image->height, normalPixels, srgb, blackWhitePixels)) {
            pixels = &blackWhitePixels;
        }
        const UINT maximumBitmapSize = renderTarget_->GetMaximumBitmapSize();
        if (maximumBitmapSize > 0u &&
            (image->width > maximumBitmapSize || image->height > maximumBitmapSize)) {
            return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
        }
        const D2D1_BITMAP_PROPERTIES properties = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
        return renderTarget_->CreateBitmap(
            D2D1::SizeU(image->width, image->height), pixels->data(),
            static_cast<UINT>(image->width * 4u), properties, output);
    }

    bool CanReplaceCompareRole(CompareRole role) const noexcept {
        return role == CompareRole::Original || IsComparisonRole(role);
    }

    void TouchCompareRoleMru(CompareRole role) noexcept {
        if (!IsComparisonRole(role)) return;
        compareSession_.PromoteRoleMru(role);
    }

    std::wstring CompareSourceDisplayName(std::size_t roleIndex) const {
        if (roleIndex >= compareSession_.PaneDisplayName().size()) return {};
        if (!compareSession_.PaneDisplayName()[roleIndex].empty()) return compareSession_.PaneDisplayName()[roleIndex];
        if (!compareSession_.PanePath()[roleIndex].empty()) {
            const std::wstring name = std::filesystem::path(compareSession_.PanePath()[roleIndex]).filename().wstring();
            return name.empty() ? compareSession_.PanePath()[roleIndex] : name;
        }
        return {};
    }

    // SyncComparisonRolesForReplacementOriginal: build tracked comparison sources for replacing the Original role.
    std::array<std::optional<ImageLoadSource>, 3>
    BuildTrackedComparisonSourcesForReplacementOriginal(const std::wstring& replacementPath,
        const std::wstring& priorOriginal={},const std::vector<std::wstring>* candidates=nullptr) {
        std::array<std::optional<ImageLoadSource>, 3> followers{};
        if (workspaceMode_ != WorkspaceMode::Compare || replacementPath.empty() ||
            !compareSession_.FollowNavigation()) return followers;

        const std::wstring previousOriginal = priorOriginal.empty() ?
            compareSession_.PanePath()[CompareRoleIndex(CompareRole::Original)] : priorOriginal;
        const auto previousOriginalDescriptor =
            fasticc::DescribeCompareFamilyPath(previousOriginal);
        if (!previousOriginalDescriptor.valid()) return followers;

        const auto replacementDescriptor = fasticc::DescribeCompareFamilyPath(replacementPath);
        if (!replacementDescriptor.valid()) return followers;
        const std::array<CompareRole, 3> roles{
            CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3};
        std::array<std::wstring,3> current{};
        std::array<bool,3> canFollow{};
        std::array<std::optional<fasticc::CompareFamilyDescriptor>,3> variants{};
        for (std::size_t i = 0; i < roles.size(); ++i) {
            current[i] = compareSession_.PanePath()[CompareRoleIndex(roles[i])];
            if (compareSession_.RoleFixed(roles[i]) || compareSession_.PendingSourceByRole()[CompareRoleIndex(roles[i])]) continue;
            if (current[i].empty()) {
                canFollow[i] = roles[i] == CompareRole::Compare1 && compareSession_.PrefixRuleActive();
                continue;
            }
            const auto descriptor = fasticc::DescribeCompareFamilyPath(current[i]);
            canFollow[i] = fasticc::SameCompareFamily(previousOriginalDescriptor, descriptor) &&
                SamePath(std::filesystem::path(current[i]).parent_path().wstring(),
                         std::filesystem::path(previousOriginal).parent_path().wstring());
            if (canFollow[i]) variants[i] = descriptor;
        }
        const auto parent = std::filesystem::path(replacementPath).parent_path();
        const auto planned = fasticc::PlanCompareFollowerPaths(replacementPath, current, canFollow,
            [&](std::size_t i, const std::vector<std::wstring>& reserved) {
                auto occupied = reserved;
                for (const auto& pending : compareSession_.PendingSourceByRole())
                    if (pending && pending->kind == ImageLoadSourceKind::File && !pending->path.empty())
                        occupied.push_back(pending->path);
                return FindCompareFamilyMember(replacementDescriptor.familyKey, parent,
                    replacementPath, variants[i], variants[i].has_value(), occupied,candidates);
            }, [](const auto& a, const auto& b) { return SamePath(a,b); });
        for (std::size_t i = 0; i < planned.size(); ++i)
            if (planned[i]) followers[i] = FileImageLoadSource(*planned[i]);
        return followers;
    }

    bool RequestReplaceCompareRole(
        CompareRole role,
        const ImageLoadSource& source,
        CompareLoadReason reason) {
        if (workspaceMode_ != WorkspaceMode::Compare || !source.Valid()) return false;
        if (source.kind == ImageLoadSourceKind::File &&
            BrowseContentKindForPath(source.path) != BrowseContentKind::Image2D) {
            ShowToast(L"对比仅支持 2D 图片");
            return false;
        }
        if (autoCompareTransferActive_) {
            ShowToast(L"正在接入其他 Qiewer 窗口，请稍候");
            return false;
        }
        if (role == CompareRole::Original) {
            if (dirty_) {
                ShowCenteredMessageBox(hwnd_,
                    L"当前原图有未保存的修改。请先退出对比，保存或放弃当前修改后，再替换原图。",
                    L"Qiewer", MB_OK | MB_ICONWARNING);
                return false;
            }
            CancelCompareFamilyNavigationPlan(true);
            if (source.kind == ImageLoadSourceKind::File && reason != CompareLoadReason::FormatSwitch) {
                // Any way of replacing A (F picker, open/drop or plain navigation)
                // uses the same transaction: A first; tracked versions B/C/D only
                // after A has committed, one at a time.
                std::size_t targetFileIndex = std::numeric_limits<std::size_t>::max();
                for (std::size_t i = 0u; i < files_.size(); ++i) {
                    if (SamePath(files_[i], source.path)) {
                        targetFileIndex = i;
                        break;
                    }
                }
                const auto previous=compareSession_.PanePath()[CompareRoleIndex(CompareRole::Original)];
                const bool crossDirectory=!SamePath(
                    std::filesystem::path(previous).parent_path().wstring(),std::filesystem::path(source.path).parent_path().wstring());
                compareSession_.BeginFamilyNavigationPlan(source.path,targetFileIndex,
                    crossDirectory ? std::array<std::optional<ImageLoadSource>,3>{} : BuildTrackedComparisonSourcesForReplacementOriginal(source.path),
                    reason,previous,crossDirectory);
                StartCompareLoadForRole(source, role, reason);
                return true;
            }
        }
        if (IsComparisonRole(role) && reason != CompareLoadReason::Navigation &&
            reason != CompareLoadReason::FormatSwitch) TouchCompareRoleMru(role);
        StartCompareLoadForRole(source, role, reason);
        return true;
    }

    // SyncComparisonRolesForReplacementOriginal

    void PasteClipboardIntoCompareRole(CompareRole role) {

        if (workspaceMode_ != WorkspaceMode::Compare) return;
        const int pane = ComparePaneForRole(role);
        if (pane >= 0 && ComparePaneShowsThumbnailBrowser(pane)) return;
        if (CaptureControlledInputAction(L"PasteCompare")) return;
        ImageLoadSource source;
        std::wstring error;
        if (!ReadClipboardImageSource(source, error)) {
            if (!error.empty()) ShowToast(error, fasticc::UiToastKind::WarningOrError);
            return;
        }
        RequestReplaceCompareRole(role, source, CompareLoadReason::Paste);
    }

    void PasteClipboardIntoCompareAtCursor() {
        if (workspaceMode_ != WorkspaceMode::Compare) return;
        POINT point{};
        if (!GetCursorPos(&point)) return;
        ScreenToClient(hwnd_, &point);
        const int pane = ComparePaneAtPoint(point.x, point.y);
        if (pane < 0 || pane >= ComparePaneCount()) {
            ShowToast(L"请把鼠标移到要粘贴的对比窗格上");
            return;
        }
        PasteClipboardIntoCompareRole(CompareRoleAtPane(pane));
    }

    struct CompareZoomAnimRole {
        bool active = false;
        float startZoom = 1.0f;
        float targetZoom = 1.0f;
        float startU = 0.5f;
        float targetU = 0.5f;
        float startV = 0.5f;
        float targetV = 0.5f;
        bool requestDetailAtEnd = false;
    };

    void ApplyCompareZoomAnimRoleTarget(std::size_t idx, const CompareZoomAnimRole& role) {
        if (!role.active || idx >= fasticc::CompareSessionRuntime::kPaneCount) return;
        if (compareSession_.PaneImage()[idx]) {
            compareSession_.ApplyFitActualView(idx, role.targetZoom, role.requestDetailAtEnd);
            if (std::fabs(role.targetU - 0.5f) > 0.0005f ||
                std::fabs(role.targetV - 0.5f) > 0.0005f) {
                compareSession_.SetPaneView(idx, role.targetZoom, role.targetU, role.targetV);
            }
        } else {
            compareSession_.ClearPendingLoadWheelGesture(idx);
            compareSession_.SetPaneView(idx, role.targetZoom, role.targetU, role.targetV);
        }
    }

    void CancelCompareSmoothZoom(bool snapToTarget = false) {
        if (!compareZoomAnimating_) return;
        const auto roles = compareZoomAnimRoles_;
        compareZoomAnimating_ = false;
        compareZoomAnimRoles_ = {};
        if (!zoomAnimating_) StopSmoothZoomTicker();
        if (snapToTarget) {
            for (std::size_t idx = 0u; idx < fasticc::CompareSessionRuntime::kPaneCount; ++idx) {
                ApplyCompareZoomAnimRoleTarget(idx, roles[idx]);
            }
        }
    }

    void StartCompareViewTransformAnimation(
        const std::array<CompareZoomAnimRole, fasticc::CompareSessionRuntime::kPaneCount>& roles,
        float durationMs = 145.0f) {
        CancelCompareSmoothZoom(false);
        bool anyDelta = false;
        for (const auto& r : roles) {
            if (!r.active) continue;
            if (std::fabs(r.targetZoom - r.startZoom) > 0.0005f ||
                std::fabs(r.targetU - r.startU) > 0.0005f ||
                std::fabs(r.targetV - r.startV) > 0.0005f) {
                anyDelta = true;
                break;
            }
        }
        if (!settings_.uiAnimations || !anyDelta) {
            for (std::size_t idx = 0u; idx < fasticc::CompareSessionRuntime::kPaneCount; ++idx) {
                ApplyCompareZoomAnimRoleTarget(idx, roles[idx]);
            }
            ScheduleNextCompareNativeWarmup();
            return;
        }
        compareZoomAnimRoles_ = roles;
        compareZoomAnimDurationMs_ = std::max(1.0f, durationMs);
        compareZoomAnimStartTimeMs_ = UiMotionNowPreciseMs();
        compareZoomAnimating_ = true;
        bool wakeSourceReady = true;
        if (zoomUsingFallbackTimer_) {
            wakeSourceReady = SetTimer(hwnd_, kZoomTimerId, UiAnimationTickMs(), nullptr) != 0u;
        } else if (!zoomTicker_.Running() && !zoomTicker_.StartUs(hwnd_, kMessageZoomTick, UiAnimationTickUs())) {
            zoomUsingFallbackTimer_ = SetTimer(hwnd_, kZoomTimerId, UiAnimationTickMs(), nullptr) != 0u;
            wakeSourceReady = zoomUsingFallbackTimer_;
        } else if (zoomTicker_.Running()) {
            zoomUsingFallbackTimer_ = false;
        }
        if (!wakeSourceReady) {
            CancelCompareSmoothZoom(true);
            ScheduleNextCompareNativeWarmup();
        }
    }

    void FitActiveComparePane() {
        CancelCompareDetailUpgradesForInteraction();
        std::array<CompareZoomAnimRole, fasticc::CompareSessionRuntime::kPaneCount> roles{};
        auto populateRole = [&](std::size_t idx) {
            if (idx >= fasticc::CompareSessionRuntime::kPaneCount) return;
            roles[idx].active = true;
            roles[idx].startZoom = compareSession_.ZoomFactor()[idx];
            roles[idx].targetZoom = 1.0f;
            roles[idx].startU = compareSession_.CenterU()[idx];
            roles[idx].targetU = 0.5f;
            roles[idx].startV = compareSession_.CenterV()[idx];
            roles[idx].targetV = 0.5f;
            roles[idx].requestDetailAtEnd = false;
        };
        if (compareSession_.Layout() == CompareLayout::SingleFlip) {
            for (std::size_t idx = 0u; idx < fasticc::CompareSessionRuntime::kPaneCount; ++idx) {
                populateRole(idx);
            }
        } else if (compareSession_.SyncOperations()) {
            for (int pane = 0; pane < ComparePaneCount(); ++pane) {
                populateRole(CompareStorageIndexForPane(pane));
            }
        } else {
            const int pane = std::clamp(compareSession_.ActivePane(), 0, ComparePaneCount() - 1);
            populateRole(CompareStorageIndexForPane(pane));
        }
        StartCompareViewTransformAnimation(roles, 135.0f);
    }

    void ResetCompareTransforms() {
        CancelCompareSmoothZoom(false);
        compareSession_.ResetTransforms();
    }

    void InvalidateComparePane(int pane) {
        if (!hwnd_ || pane < 0 || pane >= ComparePaneCount()) return;
        const auto rects = ComparePaneRects();
        const D2D1_RECT_F rect = rects[static_cast<std::size_t>(pane)];
        RECT dirty{
            static_cast<LONG>(std::floor(rect.left)),
            static_cast<LONG>(std::floor(rect.top)),
            static_cast<LONG>(std::ceil(rect.right)),
            static_cast<LONG>(std::ceil(rect.bottom))};
        InvalidateRect(hwnd_, &dirty, FALSE);
    }

    void InvalidateVisibleComparePanes() {
        if (!hwnd_) return;
        const RECT viewport = ImageCanvasRect();
        InvalidateRect(hwnd_, &viewport, FALSE);
    }

    float ComparePaneFitScale(int pane) const {
        if (pane < 0 || pane >= ComparePaneCount()) return 1.0f;
        const std::size_t index = CompareStorageIndexForPane(pane);
        const auto& image = compareSession_.PaneImage()[index];
        if (!image || image->width == 0u || image->height == 0u) return 1.0f;
        const auto rects = ComparePaneRects();
        const D2D1_RECT_F side = rects[static_cast<std::size_t>(pane)];
        const float sideWidth = std::max(1.0f, side.right - side.left);
        const float sideHeight = std::max(1.0f, side.bottom - side.top);
        return std::max(0.0001f, std::min(
            sideWidth / static_cast<float>(image->width),
            sideHeight / static_cast<float>(image->height)));
    }

    float ComparePaneActualProxyScale(int pane) const {
        if (pane < 0 || pane >= ComparePaneCount()) return 1.0f;
        const std::size_t index = CompareStorageIndexForPane(pane);
        const auto& image = compareSession_.PaneImage()[index];
        if (!image || image->width == 0u) return 1.0f;
        const UINT sourceWidth = image->sourceWidth == 0u ? image->width : image->sourceWidth;
        return std::max(1.0f, static_cast<float>(sourceWidth) /
            static_cast<float>(image->width));
    }

    void ToggleCompareFitAndActual(int sourcePane, int mouseX = -1, int mouseY = -1) {
        if (sourcePane < 0 || sourcePane >= ComparePaneCount()) return;
        CancelCompareDetailUpgradesForInteraction();
        const std::size_t sourceIndex = CompareStorageIndexForPane(sourcePane);
        const auto& sourceImage = compareSession_.PaneImage()[sourceIndex];
        if (!sourceImage) {
            compareSession_.ClearPendingLoadWheelGesture(sourceIndex);
            return;
        }
        HideToolbarForViewportTransform();
        const bool sourceIsFit = std::fabs(compareSession_.ZoomFactor()[sourceIndex] - 1.0f) <= 0.015f;
        const bool targetActual = sourceIsFit;
        float sharedFactor = 1.0f;
        if (targetActual) {
            const float fit = ComparePaneFitScale(sourcePane);
            const float actualProxyScale = ComparePaneActualProxyScale(sourcePane);
            sharedFactor = std::clamp(actualProxyScale / fit, 0.05f, 64.0f);
        }
        float targetU = 0.5f;
        float targetV = 0.5f;
        if (targetActual && mouseX >= 0 && mouseY >= 0 &&
            sourceImage->width > 0u && sourceImage->height > 0u) {
            const auto rects = ComparePaneRects();
            const D2D1_RECT_F side = rects[static_cast<std::size_t>(sourcePane)];
            const float sideWidth = std::max(1.0f, side.right - side.left);
            const float sideHeight = std::max(1.0f, side.bottom - side.top);
            const D2D1_RECT_F before = ComparePaneDestination(*sourceImage, side, sourcePane);
            const float u = std::clamp((static_cast<float>(mouseX) - before.left) /
                std::max(1.0f, before.right - before.left), 0.0f, 1.0f);
            const float v = std::clamp((static_cast<float>(mouseY) - before.top) /
                std::max(1.0f, before.bottom - before.top), 0.0f, 1.0f);
            const float fit = std::min(sideWidth / static_cast<float>(sourceImage->width),
                sideHeight / static_cast<float>(sourceImage->height));
            const float targetScale = std::max(0.0001f, fit * sharedFactor);
            const float centerX = (side.left + side.right) * 0.5f;
            const float centerY = (side.top + side.bottom) * 0.5f;
            targetU = std::clamp(u - (static_cast<float>(mouseX) - centerX) /
                (static_cast<float>(sourceImage->width) * targetScale), 0.0f, 1.0f);
            targetV = std::clamp(v - (static_cast<float>(mouseY) - centerY) /
                (static_cast<float>(sourceImage->height) * targetScale), 0.0f, 1.0f);
            const float drawnWidth = static_cast<float>(sourceImage->width) * targetScale;
            const float drawnHeight = static_cast<float>(sourceImage->height) * targetScale;
            if (drawnWidth <= sideWidth) {
                targetU = 0.5f;
            } else {
                const float halfVisU = (sideWidth * 0.5f) / drawnWidth;
                targetU = std::clamp(targetU, halfVisU, 1.0f - halfVisU);
            }
            if (drawnHeight <= sideHeight) {
                targetV = 0.5f;
            } else {
                const float halfVisV = (sideHeight * 0.5f) / drawnHeight;
                targetV = std::clamp(targetV, halfVisV, 1.0f - halfVisV);
            }
        }
        std::array<CompareZoomAnimRole, fasticc::CompareSessionRuntime::kPaneCount> roles{};
        const auto populateRole = [&](std::size_t index, bool isSourceRole) {
            if (index >= fasticc::CompareSessionRuntime::kPaneCount) return;
            roles[index].active = true;
            roles[index].startZoom = compareSession_.ZoomFactor()[index];
            roles[index].targetZoom = sharedFactor;
            roles[index].startU = compareSession_.CenterU()[index];
            roles[index].targetU = targetU;
            roles[index].startV = compareSession_.CenterV()[index];
            roles[index].targetV = targetV;
            const auto& img = compareSession_.PaneImage()[index];
            const bool canRequestDetail = img && (img->displayProxy || img->fromRawPreview);
            roles[index].requestDetailAtEnd = targetActual && isSourceRole && canRequestDetail &&
                (!img->fromRawPreview || !RawFullDecodeKnownUnavailable(compareSession_.PanePath()[index]));
        };
        if (compareSession_.Layout() == CompareLayout::SingleFlip) {
            for (std::size_t index = 0u; index < fasticc::CompareSessionRuntime::kPaneCount; ++index) {
                populateRole(index, index == sourceIndex);
            }
        } else if (compareSession_.SyncOperations()) {
            for (int pane = 0; pane < ComparePaneCount(); ++pane) {
                populateRole(CompareStorageIndexForPane(pane), pane == sourcePane);
            }
        } else {
            populateRole(sourceIndex, true);
        }
        compareSession_.SetActivePane(sourcePane);
        // 100% owns only the viewport transform. ApplyFitActualView may raise the
        // source pane's quality intent to NativeRequired, but the independent
        // sequential warm-up scheduler remains the only owner of decode dispatch.
        StartCompareViewTransformAnimation(roles, 145.0f);
    }

    void DemoteCompareDetailToInteractiveProxiesForGesture() {
        // Native residency is independent from the viewport transform. Keeping this
        // function intentionally empty prevents legacy wheel/layout paths from
        // swapping a ready Native pane back to its interactive proxy.
    }

    bool ApplyCompareWheelToPane(int pane,float pointX,float pointY,
                                 std::int32_t wheelDelta,bool syncPeers) {
        if (pane < 0 || pane >= ComparePaneCount() || wheelDelta == 0) return false;
        const std::size_t index = CompareStorageIndexForPane(pane);
        const auto& image = compareSession_.PaneImage()[index];
        if (!image || image->width == 0u || image->height == 0u) return false;
        const auto rects = ComparePaneRects();
        const D2D1_RECT_F side = rects[static_cast<std::size_t>(pane)];
        const float sideWidth = std::max(1.0f, side.right - side.left);
        const float sideHeight = std::max(1.0f, side.bottom - side.top);
        const D2D1_RECT_F before = ComparePaneDestination(*image, side, pane);
        const float u = (pointX - before.left) / std::max(1.0f, before.right - before.left);
        const float v = (pointY - before.top) / std::max(1.0f, before.bottom - before.top);
        const float factor = std::pow(1.17f, static_cast<float>(wheelDelta) / WHEEL_DELTA);
        const float zoom = std::clamp(compareSession_.ZoomFactor()[index] * factor, 0.05f, 64.0f);
        const float fit = std::min(sideWidth / image->width, sideHeight / image->height);
        const float scale = std::max(0.0001f, fit * zoom);
        const float centerX = (side.left + side.right) * 0.5f;
        const float centerY = (side.top + side.bottom) * 0.5f;
        const float centerU = std::clamp(u - (pointX - centerX) / (image->width * scale), 0.0f, 1.0f);
        const float centerV = std::clamp(v - (pointY - centerY) / (image->height * scale), 0.0f, 1.0f);
        if (syncPeers) {
            const auto visible = CompareVisibleStorageIndices();
            compareSession_.ApplyZoom(index, zoom, centerU, centerV, factor, visible.first, visible.second);
        } else {
            // Deferred input is already reflected in any currently visible peers.
            // Apply it only to this role so a committed target cannot sync twice.
            compareSession_.SetPaneView(index, zoom, centerU, centerV);
        }
        return true;
    }

    void ZoomCompare(short wheelDelta, POINT point) {
        if (!IsCompareVisualMode() || wheelDelta == 0) return;
        CancelCompareSmoothZoom(false);
        CancelCompareDetailUpgradesForInteraction();
        DemoteCompareDetailToInteractiveProxiesForGesture();
        PauseSpeculativePrefetchForViewportInteraction();
        ArmViewportInteractionSettle(160u);
        const int pane = ComparePaneAtPoint(point.x, point.y);
        if (pane < 0 || pane >= ComparePaneCount()) return;
        const std::size_t index = CompareStorageIndexForPane(pane);
        const auto& image = compareSession_.PaneImage()[index];
        const auto rects = ComparePaneRects();
        const D2D1_RECT_F side = rects[static_cast<std::size_t>(pane)];
        const float sideWidth = std::max(1.0f, side.right - side.left);
        const float sideHeight = std::max(1.0f, side.bottom - side.top);
        const std::uint64_t loadGeneration = compareSession_.LoadGenerationValue(index);
        const bool pendingReplacement = compareSession_.HasCurrentPendingReplacementLoad(index, loadGeneration);
        if (!image) {
            if (pendingReplacement) {
                compareSession_.RecordPendingLoadWheelEvent(index, loadGeneration, wheelDelta,
                    (static_cast<float>(point.x) - side.left) / sideWidth,
                    (static_cast<float>(point.y) - side.top) / sideHeight, false);
            }
            return;
        }
        HideToolbarForViewportTransform();
        if (pendingReplacement) {
            compareSession_.RecordPendingLoadWheelEvent(index, loadGeneration, wheelDelta,
                (static_cast<float>(point.x) - side.left) / sideWidth,
                (static_cast<float>(point.y) - side.top) / sideHeight, true);
        }
        if (!ApplyCompareWheelToPane(pane, static_cast<float>(point.x),
                                    static_cast<float>(point.y), wheelDelta, true)) return;
        compareSession_.SetActivePane(pane);
        InvalidateVisibleComparePanes();
    }

    void ReplayPendingCompareWheelEvents(
        int pane,const std::vector<fasticc::ComparePendingWheelEvent>& events,bool syncAtCommit) {
        if (pane < 0 || pane >= ComparePaneCount() || events.empty()) return;
        const auto rects = ComparePaneRects();
        const D2D1_RECT_F side = rects[static_cast<std::size_t>(pane)];
        const float sideWidth = std::max(1.0f, side.right - side.left);
        const float sideHeight = std::max(1.0f, side.bottom - side.top);
        std::size_t replayed = 0u;
        for (const auto& event : events) {
            // When Sync is on, wheel input already changed a committed target
            // pane and all participating peers. Replay only events received while
            // the target was empty. Sync-off commit resets the target to Fit, so
            // all captured wheel events must be applied to this pane alone.
            if (syncAtCommit && event.targetHadImage) continue;
            const float pointX = side.left + std::clamp(event.paneU, 0.0f, 1.0f) * sideWidth;
            const float pointY = side.top + std::clamp(event.paneV, 0.0f, 1.0f) * sideHeight;
            if (ApplyCompareWheelToPane(pane, pointX, pointY, event.wheelDelta, false)) ++replayed;
        }
        if (replayed != 0u) {
            const std::size_t index = CompareStorageIndexForPane(pane);
            fasticc::AppendDiagnosticLogVerbose(L"COMPARE_WHEEL",
                L"replay role=" + std::to_wstring(index) + L" events=" +
                    std::to_wstring(replayed) + L" zoom=" +
                    std::to_wstring(compareSession_.ZoomFactor()[index]));
        }
    }

    void BeginCompressionCompareTransition(const std::wstring& sourcePath,
                                           const std::shared_ptr<DecodedImage>& sourcePreview,
                                           std::uint64_t sourceBytes,
                                           bool sourceBytesKnown) {
        if (!sourcePreview) return;
        const D2D1_RECT_F sourceRect = DestinationRect();
        SetWorkspaceMode(WorkspaceMode::CompressionCompare);
        compareSession_.ApplyLayout(CompareLayout::TwoVertical, BuildCompareLayoutRoles(CompareLayout::TwoVertical));
        compareSession_.SetSyncOperations(true);
        ClearComparePanes();
        compareSession_.CommitPaneFilePreview(0u, sourcePath, sourcePreview, sourceBytes, sourceBytesKnown);
        EnsureRenderTarget();
        if (compareSession_.PaneImage()[0]) {
            ID2D1Bitmap* sourceBitmap = nullptr;
            D2dTiledPresentation sourceTiledPresentation;
            if (SUCCEEDED(PrepareD2dPresentation(
                    compareSession_.PaneImage()[0], &sourceBitmap, sourceTiledPresentation)) &&
                sourceBitmap) {
                compareSession_.PaneBitmap()[0] = sourceBitmap;
                compareTiledPresentation_[0] = std::move(sourceTiledPresentation);
            }
        }
        ResetCompareTransforms();
        compressionResultRevealActive_ = false;
        compressionResultRevealStartedAt_ = 0u;
        StartCompareEnterVisualAnimation(sourceRect);
        LayoutToolbarButtons();
        UpdateToolbarState();
        UpdateTitle();
        InvalidateVisibleComparePanes();
    }

    void ExitCompressionCompareTransition() {
        CancelCompareSmoothZoom(false);
        compareEnterVisualActive_ = false;
        compareEnterVisualStartedAt_ = 0u;
        compressionResultRevealActive_ = false;
        compressionResultRevealStartedAt_ = 0u;
        compressionComparePreparationActive_ = false;
        ClearComparePanes();
        SetWorkspaceMode(WorkspaceMode::Normal);
        LayoutToolbarButtons();
        UpdateToolbarState();
        UpdateTitle();
        InvalidateImagePresentation();
    }

    void ClearComparePanes() {
        ResetCompareFamilyNavigationPlan();
        compareFamilyDirectory_.clear();
        compareFamilyDirectoryFiles_.clear();
        compareSession_.ResetFixedRoles();
        CancelCompareSmoothZoom(false);
        CancelCompareNativeUpload();
        compareCurtainActive_ = false;
        compareCurtainDragging_ = false;
        compareCurtainPosition_ = 0.5f;
        compareDifferenceKeyDown_ = false;
        ClearCompareDifferencePreview(false);
        compressionResultRevealActive_ = false;
        compressionResultRevealStartedAt_ = 0u;
        ReleaseCompareHudFilenameLayouts();
        ClearCompareCandidateStripState();
        CancelAllCompareShootingInfoReads();
        compareCmykProof_ = {};
        compareFormatBadgeRects_ = {};
        compareInfoHitRects_ = {};
        compareInfoExpanded_ = {};
        compareInfoExpandedPath_.fill({});
        compareInfoExpansionAnimating_ = {};
        compareInfoExpansionStartedAt_ = {};
        compareInfoExpansionFrom_ = {};
        thumbnailChromeActiveComparePane_ = -1;
        CloseThumbnailPopupPanels(false);
        HideThumbnailSearchEdit();
        ResetCompareEmptyPickerState();
        compareSession_.SetInitialPopulatePending(false);
        compareSession_.ClearPrefixRule();
        ResetCompareFamilyNavigationPlan();
        edgeCompareInitialDropPending_ = false;
        edgeCompareCommitFadeActive_ = false;
        edgeCompareCommitFadeStartedAt_ = 0u;
        ResetCompareDropPreviewState();
        CancelCompareLoadIo();
        compareSession_.ClearAllPendingLoadsAndInvalidate();
        compareSession_.ClearSessionCache();
        compareSession_.ClearCandidatePool();
        for (std::size_t index = 0; index < compareSession_.PaneBitmap().size(); ++index) {
            ReleaseComparePanePresentation(index);
            SafeRelease(compareSession_.InteractiveProxyBitmap()[index]);
            compareSession_.ClearInteractiveProxyImage(index);
            compareSession_.ClearPaneBusinessState(index);
        }
    }

    void RefreshCompareLayoutButtonVisuals() {
        for (HWND button : {compareLayoutSingleFlipButton_, compareLayoutTwoVerticalButton_, compareLayoutTwoHorizontalButton_,
                compareLayoutThreeColumnsButton_, compareLayoutFourGridButton_}) {
            if (!button || !IsWindow(button)) continue;
            InvalidateRect(button, nullptr, FALSE);
        }
    }

    bool CompareTransferBusy() const noexcept {
        return compression_.busy || ocrBusy_ || ocrOverlay_.IsVisible() || imageLoad_.IsForegroundActive() ||
            clipboardPasteBusy_ || folderBrowse_.FolderRefreshInProgress() ||
            recipeSave_.PendingCount() > 0u || activeFileCommitCount_.load(std::memory_order_acquire) > 0u ||
            recipeSave_.HasFailedSaves() ||
            !pendingExternalEditRequestPath_.empty() ||
            externalEditPrepareBusy_ ||
            panning_ ||
            temporaryGroupRightTracking_ || temporaryGroupDragging_ || temporaryGroupPressedIndex_.has_value() ||
            temporaryGroupPressedControl_ != TemporaryGroupControl::None ||
            ComparePaneReplacementPending() ||
            (contextPopupWindow_ && IsWindowVisible(contextPopupWindow_)) ||
            compareTransferCommitClosing_ || shuttingDown_.load();
    }

    bool CanBecomeExternalCompareSession() const {
        // This window stays alive and becomes the Compare master, so it does not
        // need the much stricter "safe to transfer and close" checks used for
        // source windows. Keep only conditions that ToggleCompareMode itself
        // cannot safely cross.
        if (workspaceMode_ != WorkspaceMode::Normal || SequenceActive() || CurrentFileUsesStandaloneViewer() ||
            (dirty_) || (!CurrentHdrBrowse2D() && (!currentImage_ || !bitmap_)) ||
            !IsWindowEnabled(hwnd_) || compression_.busy ||
            imageLoad_.IsForegroundActive() || folderBrowse_.FolderRefreshInProgress() || ocrBusy_ ||
            clipboardPasteBusy_ || panning_ ||
            temporaryGroupRightTracking_ || temporaryGroupDragging_ || temporaryGroupPressedIndex_.has_value() ||
            temporaryGroupPressedControl_ != TemporaryGroupControl::None ||
            recipeSave_.PendingCount() > 0u || activeFileCommitCount_.load(std::memory_order_acquire) > 0u ||
            !pendingExternalEditRequestPath_.empty() ||
            externalEditPrepareBusy_ ||
            compareTransferLeaseActive_ || compareTransferCommitClosing_ ||
            shuttingDown_.load()) {
            return false;
        }
        const std::wstring path = FullPath(CurrentSourcePath());
        if (path.empty() || IsPreviewCoreTexturePath(path)) return false;
        // Eligibility is queried from WM_COPYDATA/UI transitions. Never probe slow
        // storage here; the transfer worker validates the published identity before
        // commit and compare decode validates the appended path on its worker.
        return displayedSourceIdentity_.valid && SamePath(displayedSourceIdentityPath_, path);
    }

    bool IsEligibleForCompareTransfer(bool ignoreLease = false) const {
        if (workspaceMode_ != WorkspaceMode::Normal || SequenceActive() || dirty_ ||
            CurrentFileUsesStandaloneViewer() ||
            (!ignoreLease && !IsWindowEnabled(hwnd_)) || CompareTransferBusy() ||
            (!ignoreLease && compareTransferLeaseActive_)) return false;
        if (!CurrentHdrBrowse2D() && (!currentImage_ || !bitmap_ || !currentImageMatchesSource_)) return false;
        const std::wstring path = FullPath(CurrentSourcePath());
        if (path.empty() || IsPreviewCoreTexturePath(path) || !displayedSourceIdentity_.valid ||
            !SamePath(displayedSourceIdentityPath_, path)) return false;
        return true;
    }

    void ReleaseCompareTransferLease() {
        KillTimer(hwnd_, kCompareTransferLeaseTimerId);
        compareTransferLeaseActive_ = false;
        compareTransferLeaseRequestId_ = 0u;
        compareTransferLeaseRequester_ = nullptr;
        compareTransferLeasePath_.clear();
        compareTransferLeaseIdentity_ = {};
        if (hwnd_ && IsWindow(hwnd_) && !compareTransferCommitClosing_) EnableWindow(hwnd_, TRUE);
    }



    bool HandleCompareCopyData(HWND sender, const COPYDATASTRUCT* data) {
        if (!data || !data->lpData) return false;
        if ((data->dwData == kCompareQueryCopyData || data->dwData == kRunningPreviewQueryCopyData) &&
            data->cbData == sizeof(CompareIpcQueryPayload)) {
            const auto* query = static_cast<const CompareIpcQueryPayload*>(data->lpData);
            if (query->version != kCompareIpcVersion) return false;
            HWND requester = reinterpret_cast<HWND>(static_cast<UINT_PTR>(query->requesterHwnd));
            if (!requester || !IsWindow(requester) || sender != requester) return false;
            DWORD requesterPid = 0u;
            GetWindowThreadProcessId(requester, &requesterPid);
            if (requesterPid != query->requesterPid) return false;
            CompareIpcStatePayload state{};
            state.requestId = query->requestId;
            state.sourceHwnd = static_cast<std::uint64_t>(reinterpret_cast<UINT_PTR>(hwnd_));
            state.sourcePid = GetCurrentProcessId();
            state.workspaceMode = static_cast<std::uint32_t>(workspaceMode_);
            state.dirty = dirty_ ? 1u : 0u;
            state.busy = (CompareTransferBusy() || compareTransferLeaseActive_ ||
                !IsWindowEnabled(hwnd_)) ? 1u : 0u;
            const std::wstring path = displayedSourceIdentity_.valid
                ? FullPath(displayedSourceIdentityPath_) : FullPath(CurrentSourcePath());
            state.identity = ToCompareIpcWireIdentity(
                displayedSourceIdentity_.valid && SamePath(displayedSourceIdentityPath_, path)
                    ? displayedSourceIdentity_ : FileIdentityRecord{});
            state.eligible = IsEligibleForCompareTransfer() ? 1u : 0u;
            if (!path.empty()) wcsncpy_s(state.path, std::size(state.path), path.c_str(), _TRUNCATE);
            COPYDATASTRUCT response{};
            response.dwData = kCompareStateCopyData;
            response.cbData = sizeof(state);
            response.lpData = &state;
            std::unique_ptr<RunningPreviewPayload> preview;
            if (data->dwData == kRunningPreviewQueryCopyData) {
                try {
                    preview = std::make_unique<RunningPreviewPayload>();
                    preview->state = state;
                    if (RunningImagePanelEligible() && CurrentHdrBrowse2D()) {
                        if (const auto hdr = advancedPreviewHost_.RetainedHdrPixels(path, displayedSourceIdentity_)) {
                            CopyHdrRunningPreview(*hdr, preview->width, preview->height, preview->pixels);
                        }
                    } else if (RunningImagePanelEligible() && !firstDrawPending_ && currentImage_ &&
                        currentImage_->width && currentImage_->height &&
                        currentImage_->srgbPixels.size() >= static_cast<uint64_t>(currentImage_->width) * currentImage_->height * 4u) {
                        const double scale = std::min(1.0, static_cast<double>(kRunningPreviewEdge) /
                            std::max(currentImage_->width, currentImage_->height));
                        preview->width = std::max(1u, static_cast<UINT>(currentImage_->width * scale));
                        preview->height = std::max(1u, static_cast<UINT>(currentImage_->height * scale));
                        for (UINT y = 0; y < preview->height; ++y) {
                            const UINT sy = static_cast<UINT>(static_cast<uint64_t>(y) * currentImage_->height / preview->height);
                            for (UINT x = 0; x < preview->width; ++x) {
                                const UINT sx = static_cast<UINT>(static_cast<uint64_t>(x) * currentImage_->width / preview->width);
                                std::memcpy(preview->pixels + (y * preview->width + x) * 4u,
                                    currentImage_->srgbPixels.data() + (static_cast<size_t>(sy) * currentImage_->width + sx) * 4u, 4u);
                            }
                        }
                    }
                    response.dwData = kRunningPreviewStateCopyData;
                    response.cbData = sizeof(*preview);
                    response.lpData = preview.get();
                } catch (...) { return false; }
            }
            DWORD_PTR ignored = 0u;
            return SendMessageTimeoutW(requester, WM_COPYDATA, reinterpret_cast<WPARAM>(hwnd_),
                reinterpret_cast<LPARAM>(&response), SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT,
                kCompareIpcTimeoutMs, &ignored) != FALSE;
        }
        if (data->dwData == kCompareAppendPathCopyData && data->cbData == sizeof(CompareAppendPathPayload)) {
            const auto* append = static_cast<const CompareAppendPathPayload*>(data->lpData);
            if (append->version != kCompareIpcVersion || append->path[kCompareIpcPathChars - 1u] != L'\0') {
                return false;
            }
            HWND requester = reinterpret_cast<HWND>(static_cast<UINT_PTR>(append->requesterHwnd));
            if (!requester || !IsWindow(requester) || sender != requester) return false;
            DWORD requesterPid = 0u;
            GetWindowThreadProcessId(requester, &requesterPid);
            if (requesterPid == 0u || requesterPid != append->requesterPid) return false;
            return AppendExternalPathToCompareSession(append->path);
        }
        if ((data->dwData == kComparePrepareCopyData || data->dwData == kCompareCommitCopyData ||
             data->dwData == kCompareCancelCopyData) && data->cbData == sizeof(CompareIpcTransferPayload)) {
            const auto* transfer = static_cast<const CompareIpcTransferPayload*>(data->lpData);
            if (transfer->version != kCompareIpcVersion ||
                transfer->path[kCompareIpcPathChars - 1u] != L'\0') return false;
            HWND requester = reinterpret_cast<HWND>(static_cast<UINT_PTR>(transfer->requesterHwnd));
            DWORD requesterPid = 0u;
            if (!requester || !IsWindow(requester) || sender != requester) return false;
            GetWindowThreadProcessId(requester, &requesterPid);
            if (requesterPid != transfer->requesterPid) return false;
            if (data->dwData == kCompareCancelCopyData) {
                if (compareTransferLeaseActive_ && compareTransferLeaseRequestId_ == transfer->requestId &&
                    compareTransferLeaseRequester_ == requester) ReleaseCompareTransferLease();
                return true;
            }
            if (transfer->deadlineTick == 0u || GetTickCount64() > transfer->deadlineTick) return false;
            const std::wstring currentPath = FullPath(CurrentSourcePath());
            const FileIdentityRecord currentIdentity = displayedSourceIdentity_.valid &&
                SamePath(displayedSourceIdentityPath_, currentPath)
                ? displayedSourceIdentity_ : FileIdentityRecord{};
            const FileIdentityRecord transferIdentity =
                FromCompareIpcWireIdentity(transfer->identity, transfer->path);
            const bool sameSource = !currentPath.empty() && SamePath(currentPath, transfer->path) &&
                currentIdentity.valid && SameFileIdentity(currentIdentity, transferIdentity);
            if (data->dwData == kComparePrepareCopyData) {
                if (!sameSource || !IsEligibleForCompareTransfer()) return false;
                compareTransferLeaseActive_ = true;
                compareTransferLeaseRequestId_ = transfer->requestId;
                compareTransferLeaseRequester_ = requester;
                compareTransferLeasePath_ = currentPath;
                compareTransferLeaseIdentity_ = currentIdentity;
                EnableWindow(hwnd_, FALSE);
                if (SetTimer(hwnd_, kCompareTransferLeaseTimerId, kCompareTransferLeaseMs, nullptr) == 0u) {
                    ReleaseCompareTransferLease();
                    return false;
                }
                return true;
            }
            if (!compareTransferLeaseActive_ || compareTransferLeaseRequestId_ != transfer->requestId ||
                compareTransferLeaseRequester_ != requester || !sameSource ||
                !SamePath(compareTransferLeasePath_, currentPath) ||
                !SameFileIdentity(compareTransferLeaseIdentity_, currentIdentity) ||
                !IsEligibleForCompareTransfer(true)) {
                ReleaseCompareTransferLease();
                return false;
            }
            const bool failClosePost = ControlledGuiValidationMode() &&
                GetEnvironmentVariableW(L"QIEWER_TEST_FAIL_COMPARE_CLOSE_POST", nullptr, 0u) != 0u;
            if (failClosePost || !PostMessageW(hwnd_, WM_CLOSE, 0, 0)) {
                ReleaseCompareTransferLease();
                fasticc::AppendDiagnosticLogVerbose(L"COMPARE_TRANSFER", L"event=close-post-failed lease=released");
                return false;
            }
            KillTimer(hwnd_, kCompareTransferLeaseTimerId);
            compareTransferCommitClosing_ = true;
            compareTransferLeaseActive_ = false;
            return true;
        }
        (void)sender;
        return false;
    }

    void CancelAutoCompareTransfer() {
        ++autoCompareIpcGeneration_;
        autoCompareTransferActive_ = false;
        CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::UserExportAction);
    }

    bool ForwardCompareRunningCommandToEligibleWindow() {
        struct WindowCandidate {
            HWND hwnd = nullptr;
            ULONGLONG activeTick = 0u;
            bool compareMaster = false;
            bool normalHost = false;
        };
        std::vector<WindowCandidate> windows;
        struct EnumContext { HWND self; std::vector<WindowCandidate>* output; } context{hwnd_, &windows};
        EnumWindows([](HWND candidate, LPARAM raw) -> BOOL {
            auto* context = reinterpret_cast<EnumContext*>(raw);
            if (!context || candidate == context->self || !IsWindowVisible(candidate) ||
                !IsWindowEnabled(candidate)) return TRUE;
            wchar_t className[64]{};
            if (GetClassNameW(candidate, className, static_cast<int>(std::size(className))) <= 0 ||
                wcscmp(className, L"QiewerWindow") != 0) return TRUE;
            const ULONG_PTR protocol = reinterpret_cast<ULONG_PTR>(
                GetPropW(candidate, kCompareProtocolPropertyName));
            if (protocol != static_cast<ULONG_PTR>(kCompareIpcVersion)) return TRUE;
            WindowCandidate item{};
            item.hwnd = candidate;
            item.activeTick = static_cast<ULONGLONG>(reinterpret_cast<ULONG_PTR>(
                GetPropW(candidate, kCompareActiveTickPropertyName)));
            item.compareMaster = GetPropW(candidate, kCompareMasterPropertyName) != nullptr;
            item.normalHost = GetPropW(candidate, kCompareNormalHostPropertyName) != nullptr;
            context->output->push_back(item);
            return TRUE;
        }, reinterpret_cast<LPARAM>(&context));
        const bool hasMaster = std::any_of(windows.begin(), windows.end(), [](const WindowCandidate& item) {
            return item.compareMaster;
        });
        windows.erase(std::remove_if(windows.begin(), windows.end(), [hasMaster](const WindowCandidate& item) {
            return hasMaster ? !item.compareMaster : !item.normalHost;
        }), windows.end());
        std::sort(windows.begin(), windows.end(), [](const WindowCandidate& left, const WindowCandidate& right) {
            if (left.compareMaster != right.compareMaster) return left.compareMaster;
            if (left.activeTick != right.activeTick) return left.activeTick > right.activeTick;
            return reinterpret_cast<UINT_PTR>(left.hwnd) < reinterpret_cast<UINT_PTR>(right.hwnd);
        });
        if (windows.empty()) return false;
        // Do not synchronously probe every process from this UI thread. Forward
        // to the most recently active compatible Qiewer and let that window run
        // the normal eligibility checks itself.
        HWND target = windows.front().hwnd;
        if (!target || !IsWindow(target)) return false;
        if (IsIconic(target)) ShowWindow(target, SW_RESTORE);
        PostMessageW(target, CompareRunningCommandMessage(), 1u, 0);
        SetForegroundWindow(target);
        return true;
    }

    void HandleCompareRunningCommand(bool forwarded) {
        if (workspaceMode_ != WorkspaceMode::Normal && workspaceMode_ != WorkspaceMode::Compare) {
            if (!forwarded && ForwardCompareRunningCommandToEligibleWindow()) return;
            ShowToast(L"请先退出当前功能，再合并 Qiewer 窗口");
            return;
        }
        if (workspaceMode_ == WorkspaceMode::Normal) {
            if (dirty_) {
                ShowToast(L"请先保存或撤销当前编辑，再合并 Qiewer 窗口");
                return;
            }
            if (IsPreviewCoreTexturePath(CurrentSourcePath())) {
                ShowToast(kPreviewCoreTextureCompareReason);
                return;
            }
            if (!CanBecomeExternalCompareSession()) {
                if (!forwarded && ForwardCompareRunningCommandToEligibleWindow()) return;
                ShowToast(L"当前图片还没准备好进入对比，请稍后再试");
                return;
            }
            if (!CanStartBrowseCompare()) return;
            autoCompareReportEmpty_ = true;
            autoCompareRollbackEmptySession_ = true;
            CompareEntryRequest request;
            request.autoFill = CompareEntryAutoFillPolicy::RecallPrefixOrWindows;
            request.directRecallSession = true;
            request.initialLayout = CompareLayout::TwoVertical;
            request.roleMru = {CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3};
            request.roleOrder = BuildCompareLayoutRoles(CompareLayout::TwoVertical);
            EnterCompareWorkspace(request);
            if (workspaceMode_ == WorkspaceMode::Compare && !autoCompareTransferActive_) {
                bool hasComparison = false;
                for (CompareRole role : {CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3}) {
                    const std::size_t index = CompareRoleIndex(role);
                    hasComparison = hasComparison || compareSession_.PaneImage()[index] || compareSession_.PendingSourceByRole()[index];
                }
                if (!hasComparison) {
                    autoCompareReportEmpty_ = false;
                    autoCompareRollbackEmptySession_ = false;
                    ExitCompareWorkspace();
                    ShowToast(L"没有找到可安全合并的 Qiewer 窗口");
                }
            }
            return;
        }
        if (autoCompareTransferActive_) {
            ShowToast(L"正在合并其他 Qiewer 窗口，请稍候");
            return;
        }
        if (dirty_ || CurrentSourcePath().empty() || !IsWindowEnabled(hwnd_) || CompareTransferBusy()) {
            ShowToast(L"当前对比会话暂时不能继续合并窗口");
            return;
        }
        autoCompareReportEmpty_ = true;
        autoCompareRollbackEmptySession_ = false;
        BeginAutoCompareFromOtherWindows();
        if (!autoCompareTransferActive_) {
            autoCompareReportEmpty_ = false;
            ShowToast(L"没有找到可安全合并的 Qiewer 窗口");
        }
    }

    void DrainAutoCompareCompletion() {
        std::unique_ptr<AutoCompareIpcAsyncResult> result;
        {
            std::lock_guard<std::mutex> lock(autoCompareCompletionMutex_);
            result = std::move(autoCompareCompletion_);
        }
        if (result && !shuttingDown_.load()) ApplyAutoCompareIpcResult(result.release());
    }

    void ApplyAutoCompareIpcResult(AutoCompareIpcAsyncResult* rawResult) {
        std::unique_ptr<AutoCompareIpcAsyncResult> result(rawResult);
        if (!result || result->generation != autoCompareIpcGeneration_.load()) return;
        autoCompareTransferActive_ = false;
        CancelOverlayLeasesOfKindWithRequestId(fasticc::OverlayLeaseKind::UserExportAction, result->generation);
        UpdateToolbarState();
        InvalidateImageViewport();
        if (workspaceMode_ != WorkspaceMode::Compare) return;

        std::vector<std::wstring> committedPaths;
        committedPaths.reserve(result->committed.size());
        for (const CompareTransferSnapshot& snapshot : result->committed) {
            if (!IsCompareRasterPath(snapshot.path)) {
                ++result->skipped;
                continue;
            }
            const FileIdentityRecord current = QueryFileIdentity(
                snapshot.path, fasticc::FileIdentityQuerySite::Background);
            if (!current.valid || !SameFileIdentity(current, snapshot.identity)) {
                ++result->skipped;
                continue;
            }
            if (CompareAnyRoleForPath(snapshot.path) || ComparePendingRoleForPath(snapshot.path)) continue;
            committedPaths.push_back(snapshot.path);
        }

        for (const auto& path : committedPaths) compareSession_.AppendCandidate(path);
        AutoSyncCompareCandidateStripOnEntry();

        std::array<CompareRole, 3> emptyRoles{};
        std::size_t emptyCount = 0u;
        for (CompareRole role : {CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3}) {
            const std::size_t index = CompareRoleIndex(role);
            if (!compareSession_.PaneImage()[index] && !compareSession_.PendingSourceByRole()[index]) emptyRoles[emptyCount++] = role;
        }
        const std::size_t fillCount = std::min(emptyCount, committedPaths.size());
        for (std::size_t i = 0; i < fillCount; ++i) {
            StartCompareLoadForRole(FileImageLoadSource(committedPaths[i]), emptyRoles[i], CompareLoadReason::ManualOpen);
            TouchCompareRoleMru(emptyRoles[i]);
        }

        std::size_t comparisonCount = 0u;
        for (CompareRole role : {CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3}) {
            const std::size_t index = CompareRoleIndex(role);
            if (compareSession_.PaneImage()[index] || compareSession_.PendingSourceByRole()[index]) ++comparisonCount;
        }
        if (comparisonCount >= 3u) SetCompareLayout(CompareLayout::FourGrid);
        else if (comparisonCount == 2u) SetCompareLayout(CompareLayout::ThreeColumns);
        else SetCompareLayout(CompareLayout::TwoVertical);

        const std::wstring original = CompareRoleNewestFilePath(CompareRole::Original);
        if (!original.empty()) {
            const auto originalDescriptor = fasticc::DescribeCompareFamilyPath(original);
            const bool sameFamilyAdded = std::any_of(committedPaths.begin(), committedPaths.begin() + fillCount,
                [&](const std::wstring& path) {
                    return fasticc::SameCompareFamily(originalDescriptor, fasticc::DescribeCompareFamilyPath(path));
                });
            if (sameFamilyAdded) ActivatePrefixCompareRule(original);
        }

        compareSession_.SetSyncOperations(settings_.compareDefaultSync);
        ResetCompareTransforms();
        LayoutToolbarButtons();
        UpdateToolbarState();
        InvalidateVisibleComparePanes();

        const bool empty = fillCount == 0u;
        const bool reportEmpty = autoCompareReportEmpty_;
        const bool rollbackEmpty = autoCompareRollbackEmptySession_;
        autoCompareReportEmpty_ = false;
        autoCompareRollbackEmptySession_ = false;
        if (empty && reportEmpty) {
            if (rollbackEmpty && workspaceMode_ == WorkspaceMode::Compare) ExitCompareWorkspace();
            ShowToast(result->workerAvailable ? L"没有找到可安全合并的 Qiewer 窗口" : L"无法启动窗口合并后台任务");
        } else if (result->skipped > 0u || result->closeFailed > 0u) {
            ShowToast(L"部分窗口未加入对比；未加入的窗口会继续保持打开");
        } else if (committedPaths.size() > fillCount) {
            ShowToast(L"已加入候补照片，可在排除当前照片后自动补位");
        }
    }

    void BeginAutoCompareFromOtherWindows(
        const std::vector<RunningImageWindowSnapshot>* validatedWindows = nullptr) {
        if (workspaceMode_ != WorkspaceMode::Compare || autoCompareTransferActive_) return;
        if (dirty_ || CurrentSourcePath().empty()) {
            if (autoCompareReportEmpty_) ShowToast(L"请先保存当前原图，再合并其他 Qiewer 窗口");
            autoCompareReportEmpty_ = false;
            autoCompareRollbackEmptySession_ = false;
            return;
        }

        struct WindowCandidate {
            HWND hwnd = nullptr;
            ULONGLONG activeTick = 0u;
            bool pinned = false;
            DWORD expectedPid = 0u;
            std::wstring expectedPath;
            FileIdentityRecord expectedIdentity{};
        };
        std::vector<WindowCandidate> windows;
        if (validatedWindows) {
            // The action snapshot was checked immediately before ToggleCompareMode.
            // The master is now in Compare, so Normal-only panel eligibility is
            // intentionally false; worker queries revalidate each source window.
            if (validatedWindows->size() < 2u || !validatedWindows->front().self ||
                validatedWindows->front().hwnd != hwnd_) {
                if (autoCompareReportEmpty_) ShowToast(L"图片窗口状态已变化，请重新对比");
                autoCompareReportEmpty_ = false;
                autoCompareRollbackEmptySession_ = false;
                return;
            }
            for (std::size_t i = 1u; i < validatedWindows->size(); ++i) {
                const auto& source = (*validatedWindows)[i];
                WindowCandidate item{};
                item.hwnd = source.hwnd;
                item.activeTick = source.activeTick;
                item.pinned = true;
                item.expectedPid = source.pid;
                item.expectedPath = source.path;
                item.expectedIdentity = source.identity;
                windows.push_back(std::move(item));
            }
        } else {
            struct EnumContext { HWND self; std::vector<WindowCandidate>* output; } context{hwnd_, &windows};
            EnumWindows([](HWND candidate, LPARAM raw) -> BOOL {
                auto* context = reinterpret_cast<EnumContext*>(raw);
                if (!context || candidate == context->self || !IsWindowVisible(candidate)) return TRUE;
                wchar_t className[64]{};
                if (GetClassNameW(candidate, className, static_cast<int>(std::size(className))) <= 0 ||
                    wcscmp(className, L"QiewerWindow") != 0) return TRUE;
                const ULONG_PTR protocol = reinterpret_cast<ULONG_PTR>(
                    GetPropW(candidate, kCompareProtocolPropertyName));
                if (protocol != static_cast<ULONG_PTR>(kCompareIpcVersion)) return TRUE;
                WindowCandidate item{};
                item.hwnd = candidate;
                item.activeTick = static_cast<ULONGLONG>(reinterpret_cast<ULONG_PTR>(
                    GetPropW(candidate, kCompareActiveTickPropertyName)));
                context->output->push_back(std::move(item));
                return TRUE;
            }, reinterpret_cast<LPARAM>(&context));
            std::sort(windows.begin(), windows.end(), [](const WindowCandidate& left, const WindowCandidate& right) {
                if (left.activeTick != right.activeTick) return left.activeTick > right.activeTick;
                return reinterpret_cast<UINT_PTR>(left.hwnd) < reinterpret_cast<UINT_PTR>(right.hwnd);
            });
        }

        std::unordered_set<std::wstring> seen;
        const auto rememberPath = [&](const std::wstring& path) {
            if (path.empty()) return false;
            return seen.insert(ToLower(std::filesystem::path(path).lexically_normal().wstring())).second;
        };
        for (CompareRole role : {CompareRole::Original, CompareRole::Compare1,
                CompareRole::Compare2, CompareRole::Compare3}) {
            rememberPath(compareSession_.PanePath()[CompareRoleIndex(role)]);
        }
        for (const auto& pending : compareSession_.PendingSourceByRole()) {
            if (pending && pending->kind == ImageLoadSourceKind::File) rememberPath(pending->path);
        }
        if (windows.empty()) return;
        // Visible panes remain capped at four. Extra running windows become
        // lightweight path-only candidates so exclusion can promote them later.
        for (CompareRole role : {CompareRole::Original, CompareRole::Compare1,
                CompareRole::Compare2, CompareRole::Compare3}) {
            const std::size_t index = CompareRoleIndex(role);
            if (compareSession_.PaneSourceKind()[index] == ImageLoadSourceKind::File &&
                !compareSession_.PanePath()[index].empty()) {
                compareSession_.AppendCandidate(compareSession_.PanePath()[index]);
            }
        }
        const std::size_t remainingCapacity = compareSession_.CandidatePool().size() >= kCompareCandidatePoolMaximumItems
            ? 0u : kCompareCandidatePoolMaximumItems - compareSession_.CandidatePool().size();
        if (remainingCapacity == 0u) {
            if (autoCompareReportEmpty_) ShowToast(L"对比候补池已满");
            autoCompareReportEmpty_ = false;
            autoCompareRollbackEmptySession_ = false;
            return;
        }

        if (!ArmOwnerCompletionTimer()) {
            ShowToast(L"无法启动窗口合并结果通知", fasticc::UiToastKind::WarningOrError);
            return;
        }
        const std::uint64_t generation = ++autoCompareIpcGeneration_;
        autoCompareTransferActive_ = true;
        BeginOverlayLease(fasticc::OverlayLeaseKind::UserExportAction, generation, L"正在合并其他 Qiewer 窗口…");
        UpdateToolbarState();
        InvalidateImageViewport();
        ReapAuxiliaryThreads();
        try {
            auto result = std::make_unique<AutoCompareIpcAsyncResult>();
            result->generation = generation;
            // Reserve before sending any command that can close another window.
            result->committed.reserve(std::min(remainingCapacity, windows.size()));
            auxiliaryThreads_.emplace_back(
                [this, windows = std::move(windows), seen = std::move(seen), generation, remainingCapacity,
                 result = std::move(result)]() mutable {
                    fasticc::PrepareCurrentThreadCrashDiagnostics();
                    CompareIpcWorkerWindowState workerState{};
                    HWND requester = CreateCompareIpcWorkerWindow(&workerState);
                    if (!requester) {
                        result->workerAvailable = false;
                    } else {
                        try {
                            std::uint64_t requestSequence = 0u;
                            for (const WindowCandidate& window : windows) {
                                if (result->committed.size() >= remainingCapacity) break;
                                if (shuttingDown_.load() ||
                                    generation != autoCompareIpcGeneration_.load()) break;
                                CompareTransferSnapshot snapshot{};
                                const std::uint64_t requestId = (generation << 32u) ^ (++requestSequence);
                                if (!QueryCompareWindowStateFromWorker(
                                        requester, workerState, window.hwnd, requestId, snapshot)) {
                                    ++result->skipped;
                                    continue;
                                }
                                if (window.pinned &&
                                    (snapshot.pid != window.expectedPid ||
                                     !SamePath(snapshot.path, window.expectedPath) ||
                                     !window.expectedIdentity.valid || !snapshot.identity.valid ||
                                     !SameFileIdentity(snapshot.identity, window.expectedIdentity))) {
                                    ++result->skipped;
                                    continue;
                                }
                                const std::wstring key = ToLower(
                                    std::filesystem::path(snapshot.path).lexically_normal().wstring());
                                if (key.empty() || !seen.insert(key).second) continue;
                                if (!SendCompareTransferCommandFromWorker(
                                        requester, snapshot.hwnd, kComparePrepareCopyData, snapshot)) {
                                    ++result->skipped;
                                    continue;
                                }
                                const FileIdentityRecord stillThere = QueryFileIdentity(
                                    snapshot.path, fasticc::FileIdentityQuerySite::Background);
                                if (shuttingDown_.load() || generation != autoCompareIpcGeneration_.load() ||
                                    !stillThere.valid || !SameFileIdentity(stillThere, snapshot.identity)) {
                                    SendCompareTransferCommandFromWorker(
                                        requester, snapshot.hwnd, kCompareCancelCopyData, snapshot);
                                    ++result->skipped;
                                    continue;
                                }
                                if (!SendCompareTransferCommandFromWorker(
                                        requester, snapshot.hwnd, kCompareCommitCopyData, snapshot)) {
                                    SendCompareTransferCommandFromWorker(
                                        requester, snapshot.hwnd, kCompareCancelCopyData, snapshot);
                                    ++result->closeFailed;
                                    continue;
                                }
                                result->committed.push_back(std::move(snapshot));
                            }
                        } catch (...) {
                            ++result->skipped;
                        }
                        DestroyWindow(requester);
                    }
                    {
                        std::lock_guard<std::mutex> lock(autoCompareCompletionMutex_);
                        if (shuttingDown_.load() || generation != autoCompareIpcGeneration_.load()) return;
                        autoCompareCompletion_ = std::move(result);
                    }
                    if (hwnd_ && !(ControlledGuiValidationMode() &&
                            GetEnvironmentVariableW(L"QIEWER_TEST_FAIL_COMPARE_COMPLETION_POST", nullptr, 0u)))
                        PostMessageW(hwnd_, kMessageAutoCompareIpcReady, 0, 0);
                });
        } catch (...) {
            autoCompareTransferActive_ = false;
            CancelOverlayLeasesOfKindWithRequestId(fasticc::OverlayLeaseKind::UserExportAction, generation);
            UpdateToolbarState();
            InvalidateImageViewport();
        }
    }


    void RollbackInitialCompareSession() {
        if (workspaceMode_ != WorkspaceMode::Compare) {
            compareSession_.SetInitialPopulatePending(false);
            edgeCompareInitialDropPending_ = false;
            return;
        }
        CancelAutoCompareTransfer();
        compareSession_.SetInitialPopulatePending(false);
        edgeCompareInitialDropPending_ = false;
        ResetCompareDropPreviewState();
        compareSession_.ClearAllPendingLoadsAndInvalidate();
        SetWorkspaceMode(WorkspaceMode::Normal);
        ClearComparePanes();
        if (currentImage_ && currentImage_->IsAnimated()) StartGifAnimation(true);
        LayoutToolbarButtons();
        UpdateToolbarState();
        UpdateTitle();
        InvalidateImagePresentation();
    }

    bool AdoptCompareFileAsCurrent(
        const std::wstring& path,
        const std::shared_ptr<DecodedImage>& image,
        ID2D1Bitmap* preparedBitmap,
        const FileIdentityRecord& knownIdentity) {
        if (path.empty() || !image || !preparedBitmap || workspaceMode_ != WorkspaceMode::Normal) {
            SafeRelease(preparedBitmap);
            return false;
        }
        const auto browseIndex = NavigationIndexForPath(path);
        const bool reuseBrowse = browseIndex && *browseIndex < files_.size() &&
            (folderBrowse_.HasExplicitInputSource() ||
                folderBrowse_.CompleteFolderProjectionPolicy() != fasticc::PathCasePolicy::Unknown) &&
            SameFileIdentity(knownIdentity, CachedFolderIdentity(path));
        RetireInitialPathForBrowseHandoff();
        CancelForegroundLoadOverlays();
        imageLoad_.AdvanceGeneration();
        imageLoad_.SetForegroundActive(false);
        imageLoad_.ClearForegroundQueue();
        ResetEditSession();
        transientSourceDisplayName_.clear();
        transientSourceFileSize_ = 0u;
        transientSourceFileSizeKnown_ = false;
        transientSourceFormat_.clear();
        currentClipboardEncodedBytes_.reset();
        imageCache_.SetCurrentCachePath(LogicalCacheKey(path));
        currentRawAliasPath_.clear();
        if (reuseBrowse) {
            currentIndex_ = *browseIndex;
        } else {
            ClearThumbnailBitmaps();
            ClearThumbnailImageCache();
            folderBrowse_.ClearCompanionIndex();
            photoAssets_.clear();
            folderBrowse_.ReplaceFolderFingerprints({});
            folderBrowse_.ClearExplicitInputSource();
            files_.assign(1u, path);
            InvalidateNormalThumbnailBrowserCandidateCache();
            sequenceSession_.ResetCandidateFlags(1u);
            currentIndex_ = 0u;
            ClearGpuFrameCache();
        }
        sequenceSession_.SetAvailability(false);
        sequenceSession_.ClearFrameCatalog();
        ResetEmbeddedAnimationSequenceState();
        ResetViewForNewImage();
        currentImage_ = image;
        currentImageMatchesSource_ = true;
        currentAnimationFrame_ = 0u;
        if (pendingDefaultView_) {
            ApplyConfiguredInitialView();
            pendingDefaultView_ = false;
        }
        ReleaseCurrentImagePresentation();
        bitmap_ = preparedBitmap;
        preparedBitmap = nullptr;
        diskBaselineImage_ = currentImage_;
        currentSourceInfoPath_.clear();
        // The compare decode worker already validated this exact source. Reuse its
        // identity so leaving Compare never performs a blocking stat on the UI thread.
        displayedSourceIdentity_ = knownIdentity.valid ? knownIdentity : CachedFolderIdentity(path);
        displayedSourceIdentityPath_ = displayedSourceIdentity_.valid ? path : std::wstring{};
        BeginImagePresentationEpoch(L"compare-exit");
        firstDrawPresentationSerial_ = presentationSerial_;
        imageReadyQpc_ = fasticc::QueryPerformanceTicks();
        firstDrawPending_ = true;
        RefreshCurrentImageFileInfo();
        RefreshSequenceAvailability();
        StartGifAnimation();
        if (!reuseBrowse) {
            const std::uint64_t scanGeneration = folderBrowse_.NextScanGeneration();
            folderBrowse_.SetPendingFolderPath(path);
            QueueFolderScan(path, scanGeneration);
        }
        QueueAdjacentPrefetch();
        QueueTemporaryGroupPrefetch();
        UpdateToolbarState();
        UpdateTitle();
        InvalidateImagePresentation();
        return true;
    }

    void ClearDirectCompareRecall() {
        compareSession_.ClearDirectRecall();
    }

    void RememberDirectCompareRecallBeforeExit() {
        if (!compareSession_.DirectRecallSession()) {
            ClearDirectCompareRecall();
            return;
        }
        const std::size_t originalIndex = CompareRoleIndex(CompareRole::Original);
        const auto& originalImage = compareSession_.PaneImage()[originalIndex];
        const std::wstring& originalPath = compareSession_.PanePath()[originalIndex];
        if (!originalImage || originalPath.empty() ||
            compareSession_.PaneSourceKind()[originalIndex] != ImageLoadSourceKind::File) {
            ClearDirectCompareRecall();
            return;
        }
        const FileIdentityRecord originalIdentity = compareSession_.PaneIdentity()[originalIndex];
        if (!originalIdentity.valid) {
            ClearDirectCompareRecall();
            return;
        }

        std::array<std::wstring, 3> paths{};
        std::array<FileIdentityRecord, 3> identities{};
        bool any = false;
        const std::array<CompareRole, 3> roles{
            CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3};
        for (std::size_t i = 0; i < roles.size(); ++i) {
            const std::size_t roleIndex = CompareRoleIndex(roles[i]);
            if (compareSession_.PaneSourceKind()[roleIndex] != ImageLoadSourceKind::File ||
                compareSession_.PanePath()[roleIndex].empty()) continue;
            const FileIdentityRecord identity = compareSession_.PaneIdentity()[roleIndex];
            if (!identity.valid) continue;
            paths[i] = compareSession_.PanePath()[roleIndex];
            identities[i] = identity;
            any = true;
        }
        if (!any) {
            ClearDirectCompareRecall();
            return;
        }
        compareSession_.CommitDirectRecall(
            originalImage, originalPath, originalIdentity, std::move(paths), identities,
            compareSession_.Layout(), compareSession_.RoleMru());
    }

    bool RestoreDirectCompareRecallIfEligible(const std::wstring& originalPath) {
        const fasticc::CompareDirectRecallSnapshot recall = compareSession_.SnapshotDirectRecall();
        if (!recall.valid || originalPath.empty()) return false;
        const FileIdentityRecord currentOriginalIdentity = displayedSourceIdentity_.valid &&
            SamePath(displayedSourceIdentityPath_, originalPath)
            ? displayedSourceIdentity_ : CachedFolderIdentity(originalPath);
        if (!recall.ownerImage || recall.ownerImage.get() != currentImage_.get() ||
            !SamePath(recall.ownerPath, originalPath) ||
            !recall.ownerIdentity.valid || !currentOriginalIdentity.valid ||
            !SameFileIdentity(recall.ownerIdentity, currentOriginalIdentity)) {
            ClearDirectCompareRecall();
            return false;
        }
        const std::array<CompareRole, 3> roles{
            CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3};
        std::size_t count = 0u;
        for (std::size_t i = 0; i < roles.size(); ++i) {
            if (recall.paths[i].empty()) continue;
            if (!recall.identities[i].valid) continue;
            // If the folder scan already knows this follower, reject a changed file
            // immediately. Otherwise do not touch disk on the UI thread: the compare
            // load worker validates identity around decode before committing pixels.
            const FileIdentityRecord currentIdentity = CachedFolderIdentity(recall.paths[i]);
            if (currentIdentity.valid &&
                !SameFileIdentity(recall.identities[i], currentIdentity)) {
                ClearDirectCompareRecall();
                return false;
            }
            ++count;
        }
        if (count == 0u) {
            ClearDirectCompareRecall();
            return false;
        }

        compareSession_.ConfigureLayout(recall.layout, recall.roleMru, BuildCompareLayoutRoles(recall.layout));
        RefreshCompareLayoutButtonVisuals();
        int firstPane = -1;
        for (std::size_t i = 0; i < roles.size(); ++i) {
            if (recall.paths[i].empty()) continue;
            StartCompareLoadForRole(
                FileImageLoadSource(recall.paths[i]), roles[i], CompareLoadReason::ManualOpen);
            if (firstPane < 0) firstPane = ComparePaneForRole(roles[i]);
        }
        if (firstPane >= 0) compareSession_.SetActivePane(firstPane);
        return true;
    }

    std::wstring CompareRoleNewestFilePath(CompareRole role) const {
        const std::size_t roleIndex = CompareRoleIndex(role);
        const auto& pending = compareSession_.PendingSourceByRole()[roleIndex];
        if (pending && pending->kind == ImageLoadSourceKind::File && !pending->path.empty()) {
            return pending->path;
        }
        return compareSession_.PanePath()[roleIndex];
    }

    const std::vector<std::wstring>& CompareFamilyFilesForParent(const std::filesystem::path& parent) const {
        return !compareFamilyDirectory_.empty() && SamePath(compareFamilyDirectory_,parent.wstring())
            ? compareFamilyDirectoryFiles_ : files_;
    }

    std::optional<std::wstring> FindCompareFamilyMember(
        const std::wstring& familyKey,
        const std::filesystem::path& parent,
        const std::wstring& excludePath,
        const std::optional<fasticc::CompareFamilyDescriptor>& desiredVariant,
        bool requireVariantMatch,
        const std::vector<std::wstring>& reservedPaths = {},
        const std::vector<std::wstring>* candidates = nullptr) const {
        if (familyKey.empty()) return std::nullopt;
        std::optional<std::wstring> best;
        int bestScore = std::numeric_limits<int>::min();
        for (const auto& candidate : candidates ? *candidates : CompareFamilyFilesForParent(parent)) {
            if ((!excludePath.empty() && SamePath(candidate, excludePath)) ||
                !IsCompareRasterPath(candidate)) continue;
            if (std::any_of(reservedPaths.begin(), reservedPaths.end(),
                    [&](const auto& reserved) { return SamePath(candidate, reserved); })) continue;
            const std::filesystem::path candidatePath(candidate);
            if (!SamePath(candidatePath.parent_path().wstring(), parent.wstring())) continue;
            const auto descriptor = fasticc::DescribeCompareFamilyPath(candidate);
            if (!descriptor.valid() || descriptor.familyKey != familyKey) continue;

            int score = 0;
            if (desiredVariant) {
                score = fasticc::CompareFamilyVariantMatchScore(*desiredVariant, descriptor);
                const bool exactRole = desiredVariant->variantKey == descriptor.variantKey;
                const bool exactOrdinal = desiredVariant->ordinal >= 0 &&
                    desiredVariant->ordinal == descriptor.ordinal;
                if (requireVariantMatch && !exactRole && !exactOrdinal) continue;
            } else {
                // Initial same-family pairing: original/base prefers the first real
                // variant; a variant prefers original/base.  This makes
                // __00_original pair with __01_v72 and a_final pair with a.
                if (descriptor.variantKey == L"original") score += 200;
                else score += 100;
                if (descriptor.ordinal >= 0) score += std::max(0, 80 - descriptor.ordinal);
            }
            if (!best || score > bestScore) {
                best = candidate;
                bestScore = score;
            }
        }
        return best;
    }

    std::optional<std::wstring> FindPrefixCompareCandidateForPath(
        const std::wstring& source,
        const std::optional<fasticc::CompareFamilyDescriptor>& desiredVariant = std::nullopt,
        bool requireVariantMatch = false) const {
        if (source.empty()) return std::nullopt;
        const std::filesystem::path sourcePath(source);
        const auto sourceDescriptor = fasticc::DescribeCompareFamilyPath(source);
        if (!sourceDescriptor.valid()) return std::nullopt;

        if (desiredVariant) {
            return FindCompareFamilyMember(
                sourceDescriptor.familyKey, sourcePath.parent_path(), source,
                desiredVariant, requireVariantMatch);
        }

        // No requested role yet. Use the same pure scorer as the gesture
        // preflight worker so synchronous and asynchronous compare entry can never
        // disagree about the preferred family member.
        return FindPrefixCompareCandidateInSnapshot(source, files_);
    }

    std::optional<std::wstring> FindPrefixCompareCandidate() const {
        return FindPrefixCompareCandidateForPath(CurrentSourcePath());
    }

    std::optional<std::wstring> FindAdjacentCompareFamilyBasePath(int direction) const {
        if (direction == 0) return std::nullopt;
        const std::wstring current = [&]() {
            const std::wstring newest = CompareRoleNewestFilePath(CompareRole::Original);
            return newest.empty() ? CurrentSourcePath() : newest;
        }();
        if (current.empty()) return std::nullopt;
        const auto currentDescriptor = fasticc::DescribeCompareFamilyPath(current);
        if (!currentDescriptor.valid()) return std::nullopt;
        const std::filesystem::path parent = std::filesystem::path(current).parent_path();
        const auto& familyFiles=CompareFamilyFilesForParent(parent);
        const auto& failedPath = compareSession_.FailedNavigationPath(CompareRoleIndex(CompareRole::Original));
        const auto failedPosition = failedPath.empty() ? familyFiles.end() :
            std::find_if(familyFiles.begin(), familyFiles.end(),
                [&](const std::wstring& path) { return SamePath(path, failedPath); });
        const bool useFailedAnchor = failedPosition != familyFiles.end() &&
            SamePath(std::filesystem::path(failedPath).parent_path().wstring(), parent.wstring());
        const std::wstring& anchor = useFailedAnchor ? failedPath : current;
        const auto anchorDescriptor = fasticc::DescribeCompareFamilyPath(anchor);

        std::ptrdiff_t currentPosition = -1;
        for (std::size_t i = 0; i < familyFiles.size(); ++i) {
            if (SamePath(familyFiles[i], anchor)) {
                currentPosition = static_cast<std::ptrdiff_t>(i);
                break;
            }
        }
        if (currentPosition < 0 && &familyFiles == &files_ && currentIndex_ < familyFiles.size()) {
            currentPosition = static_cast<std::ptrdiff_t>(currentIndex_);
        }
        if (currentPosition < 0) return std::nullopt;

        const std::ptrdiff_t step = direction < 0 ? -1 : 1;
        std::ptrdiff_t cursor = currentPosition + step;
        std::wstring nextFamily;
        while (cursor >= 0 && cursor < static_cast<std::ptrdiff_t>(familyFiles.size())) {
            const std::wstring& candidate = familyFiles[static_cast<std::size_t>(cursor)];
            if (!IsCompareRasterPath(candidate)) {
                cursor += step;
                continue;
            }
            const std::filesystem::path candidatePath(candidate);
            if (SamePath(candidatePath.parent_path().wstring(), parent.wstring())) {
                const auto descriptor = fasticc::DescribeCompareFamilyPath(candidate);
                if (descriptor.valid() && descriptor.familyKey != anchorDescriptor.familyKey) {
                    nextFamily = descriptor.familyKey;
                    break;
                }
            }
            cursor += step;
        }
        if (nextFamily.empty()) return std::nullopt;

        // Preserve the Original pane's current semantic variant across families.
        // E.g. __00_original stays __00_original, while a_final stays b_final.
        if (const auto sameVariant = FindCompareFamilyMember(
                nextFamily, parent, {}, currentDescriptor, true)) {
            return sameVariant;
        }

        // If that exact role is unavailable, prefer the family's original/base
        // representative, then fall back to the first member.  We never infer a
        // family by chopping at the first '-' or '_'.
        fasticc::CompareFamilyDescriptor originalRole;
        originalRole.familyKey = nextFamily;
        originalRole.variantKey = L"original";
        if (const auto representative = FindCompareFamilyMember(
                nextFamily, parent, {}, originalRole, false)) {
            return representative;
        }
        return std::nullopt;
    }

    struct CompareFamilyCandidateScan {
        std::wstring path;
        std::uint64_t generation=0;
        std::atomic_bool cancelled{false},finished{false};
        std::vector<std::wstring> files;
    };
    void StartCompareFamilyCandidateScan() {
        const auto& plan=compareSession_.FamilyNavigationPlan();
        if (!plan.active || !plan.needsCandidateScan || !ArmOwnerCompletionTimer()) {ResetCompareFamilyNavigationPlan();return;}
        try {
            auto scan=std::make_shared<CompareFamilyCandidateScan>();scan->path=plan.originalPath;
            scan->generation=compareSession_.LoadGenerationValue(CompareRoleIndex(CompareRole::Original));
            const bool preferRaster=settings_.preferRasterCompanion && !settings_.rawJpegGroupBrowse;
            ReapAuxiliaryThreads();
            auxiliaryThreads_.emplace_back([scan,preferRaster]{
                fasticc::PrepareCurrentThreadCrashDiagnostics();
                try {
                    const auto snapshot=fasticc::ScanImageFolderNavigationList(scan->path,preferRaster,fasticc::BrowseSortMode::NameAscending,
                        [&]{return scan->cancelled.load(std::memory_order_relaxed);});
                    if(snapshot.scanSucceeded && !snapshot.cancelled) scan->files=snapshot.files;
                } catch (...) {}
                scan->finished.store(true,std::memory_order_release);
            });
            compareFamilyCandidateScan_=std::move(scan);
        } catch (...) {ResetCompareFamilyNavigationPlan();}
    }
    void MaintainCompareFamilyCandidateScan() {
        const auto scan=compareFamilyCandidateScan_; if(!scan) return;
        const auto& plan=compareSession_.FamilyNavigationPlan();
        if(workspaceMode_!=WorkspaceMode::Compare || !plan.active || !plan.needsCandidateScan || !SamePath(scan->path,plan.originalPath) ||
            scan->generation!=compareSession_.LoadGenerationValue(CompareRoleIndex(CompareRole::Original))) {
            scan->cancelled.store(true,std::memory_order_relaxed);compareFamilyCandidateScan_.reset();return;
        }
        if(!scan->finished.load(std::memory_order_acquire)) return;
        compareFamilyCandidateScan_.reset();
        compareFamilyDirectory_=std::filesystem::path(plan.originalPath).parent_path().wstring();
        compareFamilyDirectoryFiles_=scan->files;
        auto followers=BuildTrackedComparisonSourcesForReplacementOriginal(plan.originalPath,plan.previousOriginal,&scan->files);
        if(compareSession_.SetFamilyNavigationCandidates(std::move(scan->files),std::move(followers))) StartNextCompareFamilyFollower();
        else ResetCompareFamilyNavigationPlan();
    }
    void ResetCompareFamilyNavigationPlan() {
        if(compareFamilyCandidateScan_) compareFamilyCandidateScan_->cancelled.store(true,std::memory_order_relaxed);
        compareFamilyCandidateScan_.reset();
        compareSession_.ResetFamilyNavigationPlan();
    }

    void CancelCompareFamilyNavigationPlan(bool cancelOriginal) {
        if (!compareSession_.FamilyNavigationPlan().active) {
            ResetCompareFamilyNavigationPlan();
            return;
        }
        std::optional<CompareRole> cancelRole = compareSession_.FamilyNavigationPlan().inFlightFollower;
        if (!cancelRole && cancelOriginal) cancelRole = CompareRole::Original;
        if (cancelRole) {
            const std::size_t roleIndex = CompareRoleIndex(*cancelRole);
            const auto pending = compareSession_.PendingSourceByRole()[roleIndex];
            const bool belongsToPlan = pending &&
                ((*cancelRole == CompareRole::Original &&
                  pending->kind == ImageLoadSourceKind::File &&
                  SamePath(pending->path, compareSession_.FamilyNavigationPlan().originalPath)) ||
                 (*cancelRole != CompareRole::Original &&
                  compareSession_.FamilyNavigationPlan().inFlightFollower == cancelRole));
            if (belongsToPlan) {
                compareSession_.InvalidateLoad(roleIndex);
                CancelCompareLoadIo(roleIndex);
                const int pane = ComparePaneForRole(*cancelRole);
                if (pane >= 0) InvalidateComparePane(pane);
            }
        }
        ResetCompareFamilyNavigationPlan();
    }

    void StartNextCompareFamilyFollower() {
        if (!compareSession_.FamilyNavigationPlan().active ||
            compareSession_.FamilyNavigationPlan().inFlightFollower.has_value()) return;
        if (!compareSession_.FollowNavigation()) {
            ResetCompareFamilyNavigationPlan();
            return;
        }
        const auto& plan=compareSession_.FamilyNavigationPlan();
        if(plan.needsCandidateScan) return;
        // Allocation remains B/C/D ordered. Execute a pane whose target is
        // currently vacant first, so later replacements can release paths.
        std::optional<std::size_t> preferred;
        for(std::size_t i=0;i<plan.followers.size();++i) {
            if(plan.completed[i] || !plan.followers[i]) continue;
            bool blocked=false;
            for(std::size_t j=0;j<compareSession_.PanePath().size();++j)
                if(j!=i && SamePath(plan.followers[i]->path,compareSession_.PanePath()[j])) blocked=true;
            if(!blocked) {preferred=i;break;}
        }
        const auto follower = compareSession_.BeginNextFamilyFollower(preferred);
        if (!follower) {
            ResetCompareFamilyNavigationPlan();
            return;
        }
        // Followers are automatic background synchronization even when A was
        // replaced from the F picker/drop/open path. Navigation reason keeps
        // them from stealing focus or opening their own thumbnail browser.
        const auto role = follower->first;
        auto source = follower->second;
        const auto roleIndex = CompareRoleIndex(role);
        std::vector<std::wstring> reserved;
        for (std::size_t i = 0; i < compareSession_.PanePath().size(); ++i) {
            if (i == roleIndex) continue;
            if (!compareSession_.PanePath()[i].empty()) reserved.push_back(compareSession_.PanePath()[i]);
            const auto& pending = compareSession_.PendingSourceByRole()[i];
            if (pending && pending->kind == ImageLoadSourceKind::File && !pending->path.empty())
                reserved.push_back(pending->path);
        }
        if (compareSession_.RoleFixed(role)) {
            compareSession_.CompleteFamilyFollower(role);
            StartNextCompareFamilyFollower();
            return;
        }
        if (std::any_of(reserved.begin(), reserved.end(),
                [&](const auto& path) { return SamePath(path, source.path); })) {
            // Another pane retained its path or its earlier load failed. Reuse
            // the planned variant scorer against the actual committed paths.
            const auto& original = compareSession_.FamilyNavigationPlan().originalPath;
            const auto family = fasticc::DescribeCompareFamilyPath(original);
            const auto variant = fasticc::DescribeCompareFamilyPath(compareSession_.PanePath()[roleIndex]);
            // Do not steal a target already assigned to a later follower.
            for(std::size_t i=0;i<plan.followers.size();++i)
                if(i!=roleIndex && !plan.completed[i] && plan.followers[i]) reserved.push_back(plan.followers[i]->path);
            const auto alternative = FindCompareFamilyMember(family.familyKey,
                std::filesystem::path(original).parent_path(), original,
                variant.valid() ? std::optional<fasticc::CompareFamilyDescriptor>(variant) : std::nullopt,
                variant.valid(),reserved,plan.candidatePaths.empty() ? nullptr : &plan.candidatePaths);
            if (!alternative || SamePath(*alternative, compareSession_.PanePath()[roleIndex])) {
                compareSession_.CompleteFamilyFollower(role);
                StartNextCompareFamilyFollower();
                return;
            }
            source = FileImageLoadSource(*alternative);
            if (!compareSession_.ReplaceInFlightFamilyFollower(role, source)) {
                ResetCompareFamilyNavigationPlan();
                return;
            }
        }
        StartCompareLoadForRole(source, role, CompareLoadReason::Navigation);
    }

    void AdvanceCompareFamilyNavigation(
        CompareRole role, bool success, const ImageLoadSource& source) {
        if (!compareSession_.FamilyNavigationPlan().active) return;
        if (role == CompareRole::Original) {
            if (source.kind != ImageLoadSourceKind::File ||
                !SamePath(source.path, compareSession_.FamilyNavigationPlan().originalPath)) return;
            if (!success) {
                ResetCompareFamilyNavigationPlan();
                return;
            }
            if (compareSession_.FamilyNavigationPlan().targetFileIndex < files_.size() &&
                SamePath(files_[compareSession_.FamilyNavigationPlan().targetFileIndex], source.path)) {
                // The directory index commits only after Original has both decoded
                // and obtained a GPU bitmap. Followers can never move the logical
                // current file ahead of what is actually visible in pane A.
                currentIndex_ = compareSession_.FamilyNavigationPlan().targetFileIndex;
            }
            if(compareSession_.FamilyNavigationPlan().needsCandidateScan) StartCompareFamilyCandidateScan();
            else StartNextCompareFamilyFollower();
            return;
        }
        if (!compareSession_.FamilyNavigationPlan().inFlightFollower ||
            *compareSession_.FamilyNavigationPlan().inFlightFollower != role) return;
        const std::size_t followerIndex = static_cast<std::size_t>(role);
        if (followerIndex < compareSession_.FamilyNavigationPlan().followers.size()) {
            const auto& expected = compareSession_.FamilyNavigationPlan().followers[followerIndex];
            if (expected && expected->kind == ImageLoadSourceKind::File &&
                source.kind == ImageLoadSourceKind::File &&
                !SamePath(expected->path, source.path)) return;
        }
        if (!compareSession_.CompleteFamilyFollower(role)) return;
        // Success and failure both advance the serial follower lane. A missing or
        // corrupt version must not block the remaining panes forever.
        StartNextCompareFamilyFollower();
    }

    void NavigateCompareFamily(int direction) {
        if (workspaceMode_ != WorkspaceMode::Compare || direction == 0) return;
        // One family transition is a transaction. Do not pile another Original
        // decode onto the same disk while the current transaction is unresolved.
        if (compareSession_.FamilyNavigationPlan().active) return;
        if (autoCompareTransferActive_ || dirty_) return;

        const std::wstring currentOriginal = [&]() {
            const std::wstring committed = compareSession_.PanePath()[CompareRoleIndex(CompareRole::Original)];
            return committed.empty() ? CurrentSourcePath() : committed;
        }();
        const auto nextBase = FindAdjacentCompareFamilyBasePath(direction);
        if (!nextBase) {
            ShowToast(direction < 0 ? L"已经是第一张原图组" : L"已经是最后一张原图组");
            return;
        }
        if (SamePath(*nextBase, currentOriginal)) {
            compareSession_.SetFailedNavigationPath(CompareRoleIndex(CompareRole::Original), {});
            return;
        }

        std::size_t targetIndex = std::numeric_limits<std::size_t>::max();
        for (std::size_t i = 0u; i < files_.size(); ++i) {
            if (SamePath(files_[i], *nextBase)) {
                targetIndex = i;
                break;
            }
        }
        // A cross-directory compare owns its own candidate list; the normal
        // browse cursor must not be moved into that unrelated list.
        auto followers = BuildTrackedComparisonSourcesForReplacementOriginal(*nextBase);
        compareSession_.BeginFamilyNavigationPlan(*nextBase, targetIndex, std::move(followers));

        // Original gets the only decode slot first. Followers begin serially only
        // after pane A has committed, avoiding four Interactive decoders competing
        // for the same disk/CPU and causing a late repaint of the already-visible A.
        StartCompareLoadForRole(
            FileImageLoadSource(*nextBase), CompareRole::Original, CompareLoadReason::Navigation);
        compareSession_.SetActivePane(std::max(0, ComparePaneForRole(CompareRole::Original)));
        ActivateModeGuidance();
    }

    void CompletePendingPrefixCompareAfterFolderScan() {
        if (!compareSession_.PendingPrefixAfterFolderScan()) return;
        compareSession_.ClearPendingPrefixAfterFolderScan();
        if (workspaceMode_ != WorkspaceMode::Compare) return;
        const CompareRole role = CompareRole::Compare1;
        const std::size_t roleIndex = CompareRoleIndex(role);
        const bool roleAlreadyOccupied = compareSession_.PaneBitmap()[roleIndex] != nullptr ||
            compareSession_.PaneImage()[roleIndex] != nullptr || !compareSession_.PanePath()[roleIndex].empty() ||
            compareSession_.PendingSourceByRole()[roleIndex].has_value();
        if (roleAlreadyOccupied) return;
        const auto prefixCandidate = FindPrefixCompareCandidate();
        if (prefixCandidate) {
            ActivatePrefixCompareRule(compareSession_.PanePath()[CompareRoleIndex(CompareRole::Original)]);
            StartCompareLoadForRole(
                FileImageLoadSource(*prefixCandidate), role, CompareLoadReason::ManualOpen);
            compareSession_.SetActivePane(std::max(0, ComparePaneForRole(role)));
            return;
        }
        BeginAutoCompareFromOtherWindows();
    }

    void ExitCompareWorkspace() {
        if (workspaceMode_ != WorkspaceMode::Compare) return;
        CancelCompareSmoothZoom(false);
        pendingContextExport_ = {};
        if (autoCompareTransferActive_) {
            ShowToast(L"正在合并其他 Qiewer 窗口，请稍候");
            return;
        }

        D2D1_RECT_F compareExitStartRect{};
        compareSession_.ClearPendingPrefixAfterFolderScan();
        CancelRightCompareCandidatePreparation();
        // There is only one compare-session behavior: whatever currently occupies
        // the Original role becomes the normal browsing source on exit. Reuse the
        // already decoded image/texture instead of decoding it from disk again.
        CancelAutoCompareTransfer();
        compareSession_.SetInitialPopulatePending(false);
        edgeCompareInitialDropPending_ = false;
        ResetCompareDropPreviewState();
        const std::size_t originalIndex = CompareRoleIndex(CompareRole::Original);
        const fasticc::ComparePaneSnapshot originalSnapshot = compareSession_.SnapshotPane(originalIndex);
        const std::shared_ptr<DecodedImage> originalImage = originalSnapshot.image;
        const std::wstring originalPath = originalSnapshot.path;
        const std::wstring originalDisplayName = originalSnapshot.displayName;
        const ImageLoadSourceKind originalSourceKind = originalSnapshot.sourceKind;
        const auto originalClipboardBytes = originalSnapshot.clipboardBytes;
        const FileIdentityRecord originalIdentity = originalSnapshot.identity;
        const std::wstring previousNormalPath = currentIndex_ < files_.size() ? files_[currentIndex_] : std::wstring{};
        const bool sameUnderlyingNormal = originalImage && originalImage == currentImage_ &&
            ((originalSourceKind == ImageLoadSourceKind::File && !originalPath.empty() &&
                LogicalCacheKey(previousNormalPath) == LogicalCacheKey(originalPath) &&
                (!originalIdentity.valid || !displayedSourceIdentity_.valid ||
                    SameFileIdentity(originalIdentity, displayedSourceIdentity_))) ||
             (originalSourceKind == ImageLoadSourceKind::Clipboard && previousNormalPath.empty()));
        const int originalPane = ComparePaneForRole(CompareRole::Original);
        if (originalImage && originalPane >= 0) {
            const auto paneRects = ComparePaneRects();
            compareExitStartRect = ComparePaneDestination(
                *originalImage, paneRects[static_cast<std::size_t>(originalPane)], originalPane);
        }
        ID2D1Bitmap* adoptedBitmap = compareSession_.PaneBitmap()[originalIndex];
        const std::size_t adoptedFrame = compareAnimation_[originalIndex].bitmap == adoptedBitmap
            ? compareAnimation_[originalIndex].frame : 0u;
        if (adoptedBitmap) adoptedBitmap->AddRef();
        D2dTiledPresentation adoptedTiledPresentation;
        if (!sameUnderlyingNormal && compareTiledPresentation_[originalIndex].Matches(originalImage.get())) {
            adoptedTiledPresentation = std::move(compareTiledPresentation_[originalIndex]);
        }
        RememberDirectCompareRecallBeforeExit();
        compareSession_.SetDirectRecallSession(false);
        SetWorkspaceMode(WorkspaceMode::Normal);
        ClearComparePanes();

        if (sameUnderlyingNormal) {
            SafeRelease(adoptedBitmap);
            if (currentImage_ && currentImage_->IsAnimated()) StartGifAnimation(true);
        } else if (originalImage && adoptedBitmap) {
            if (originalSourceKind == ImageLoadSourceKind::File && !originalPath.empty()) {
                if (AdoptCompareFileAsCurrent(originalPath, originalImage, adoptedBitmap, originalIdentity)) {
                    adoptedBitmap = nullptr;
                    normalTiledPresentation_ = std::move(adoptedTiledPresentation);
                } else {
                    adoptedBitmap = nullptr;
                }
            } else {
                ImageLoadSource clipboardSource;
                clipboardSource.kind = ImageLoadSourceKind::Clipboard;
                clipboardSource.displayName = originalDisplayName.empty() ? L"剪贴板图片" : originalDisplayName;
                clipboardSource.displayFormat = L"BMP";
                clipboardSource.encodedBytes = originalClipboardBytes;
                if (!AdoptClipboardImageAsCurrent(clipboardSource, originalImage, adoptedBitmap)) {
                    SafeRelease(adoptedBitmap);
                } else {
                    adoptedBitmap = nullptr;
                    normalTiledPresentation_ = std::move(adoptedTiledPresentation);
                }
            }
        } else {
            SafeRelease(adoptedBitmap);
        }
        if (originalSourceKind == ImageLoadSourceKind::File && IsPreviewCoreHdrPath(originalPath)) {
            // A Compare rendition is tone-mapped. Resume the source's regular
            // PreviewCore presentation and observation capability on exit.
            LoadCurrent();
        }
        if (!sameUnderlyingNormal && originalImage && currentImage_ == originalImage && currentImage_->IsAnimated()) {
            currentAnimationFrame_ = adoptedFrame;
            StartGifAnimation(true);
        }
        if (workspaceMode_ == WorkspaceMode::Normal &&
            compareExitStartRect.right > compareExitStartRect.left && bitmap_) {
            StartNormalRectVisualAnimation(compareExitStartRect, kCompareModeVisualDurationMs);
        }
        CancelCropMode(false);
        LayoutToolbarButtons();
        UpdateToolbarState();
        UpdateTitle();
        InvalidateVisibleComparePanes();
        RestoreThumbnailCompareReturn();
    }

    void ToggleCompareMode() {
        EnsureCompareControls();
        if (workspaceMode_ == WorkspaceMode::Compare) {
            ExitCompareWorkspace();
            return;
        }
        if (IsPreviewCoreTexturePath(CurrentSourcePath())) {
            ShowToast(kPreviewCoreTextureCompareReason);
            return;
        }
        if (!CanStartBrowseCompare()) return;
        compareSession_.ClearAllPendingLoadsAndInvalidate();
        CompareEntryRequest request;
        request.autoFill = CompareEntryAutoFillPolicy::RecallPrefixOrWindows;
        request.directRecallSession = true;
        request.initialLayout = CompareLayout::TwoVertical;
        request.roleMru = {CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3};
        request.roleOrder = BuildCompareLayoutRoles(CompareLayout::TwoVertical);
        EnterCompareWorkspace(request);
    }

    void EnsureCompareThumbnailDirectory() {
        if (workspaceMode_ != WorkspaceMode::Compare) return;
        PrepareThumbnailBrowserForSource(compareSession_.PanePath()[CompareRoleIndex(CompareRole::Original)]);
    }

    void ApplyVerifiedThumbnailSave(const std::wstring& path, const FileIdentityRecord& identity,
        const DecodedImage* rendered) {
        const auto directory = std::filesystem::path(path).parent_path().lexically_normal().wstring();
        if (!normalThumbnailBrowseOverrideActive_ || !SamePath(directory, normalThumbnailBrowseCommittedDirectory_) ||
            BrowseContentKindForPath(path) != BrowseContentKind::Image2D) return;

        const auto key = LogicalCacheKey(path);
        const auto found = std::find_if(normalThumbnailBrowseFiles_.begin(), normalThumbnailBrowseFiles_.end(),
            [&](const std::wstring& listed) { return LogicalCacheKey(listed) == key; });
        if (found == normalThumbnailBrowseFiles_.end()) {
            const auto position = std::find_if(normalThumbnailBrowseFiles_.begin(), normalThumbnailBrowseFiles_.end(),
                [&](const std::wstring& listed) { return CompareBrowseNaturalFileNames(path, listed) < 0; });
            normalThumbnailBrowseFiles_.insert(position, path);
        }
        UpsertPublishedBrowsePath(path, identity, folderBrowse_.CompleteFolderProjectionPolicy(), false);
        fasticc::ThumbnailFileMetadata metadata{};
        metadata.fileSize = identity.fileSize;
        metadata.modified = (static_cast<std::uint64_t>(identity.lastWrite.dwHighDateTime) << 32u) |
            identity.lastWrite.dwLowDateTime;
        metadata.created = (static_cast<std::uint64_t>(identity.creationTime.dwHighDateTime) << 32u) |
            identity.creationTime.dwLowDateTime;
        if (rendered && rendered->width && rendered->height) {
            metadata.width = rendered->width;
            metadata.height = rendered->height;
            metadata.dimensionsKnown = true;
            metadata.dimensionsProbed = true;
        }
        folderBrowse_.UpsertThumbnailMetadata(key, metadata);
        CancelThumbnailDimensionProbes();
        InvalidateNormalThumbnailBrowserCandidateCache();
        normalThumbnailBrowserState_.prefetchPending = true;
    }

    void PrepareThumbnailBrowserForSource(const std::wstring& sourcePath) {
        if (sourcePath.empty()) return;
        const auto directory = std::filesystem::path(sourcePath).parent_path().lexically_normal().wstring();
        if (directory.empty()) return;
        const bool changedTarget = !SamePath(directory, folderBrowse_.ThumbnailDirectory());
        folderBrowse_.InitializeThumbnailNavigation(
            directory, settings_.thumbnailRecentFolders, settings_.thumbnailFrequentFolders);
        folderBrowse_.SetThumbnailSort(static_cast<fasticc::ThumbnailSortMode>(
            std::clamp(settings_.thumbnailSortMode, 0, 18)));
        if (!SamePath(directory, folderBrowse_.ThumbnailDirectory())) {
            folderBrowse_.NavigateThumbnailDirectory(directory, true);
            PersistThumbnailFolderLists();
        }
        if (changedTarget) SyncThumbnailSidebarToDirectory(directory);
        EnsureThumbnailDirectorySnapshot(directory);
    }

    void EnsureThumbnailDirectorySnapshot(const std::wstring& directory) {
        using ScanKind = fasticc::FolderBrowseRuntime::ScanKind;
        if (HasCurrentDeferredFolderScan() &&
            SamePath(directory, std::filesystem::path(folderBrowse_.DeferredFolderScanPath()).parent_path().wstring())) {
            KillTimer(hwnd_, kStartupFolderScanDelayTimerId);
            DispatchDeferredFolderScan();
            if (!folderBrowse_.FolderScanPending()) CompletePendingPrefixCompareAfterFolderScan();
        }
        const bool hasSnapshot = normalThumbnailBrowseOverrideActive_ &&
            SamePath(directory, normalThumbnailBrowseCommittedDirectory_);
        const bool pending = folderBrowse_.FolderScanPending();
        const bool samePendingDirectory = pending && SamePath(directory,
            std::filesystem::path(folderBrowse_.PendingFolderPath()).parent_path().wstring());
        if (samePendingDirectory &&
            (folderBrowse_.PendingScanKind() != ScanKind::ThumbnailRecursive || hasSnapshot)) return;
        if (!hasSnapshot || (pending && !samePendingDirectory)) QueueThumbnailDirectoryScan(directory);
    }

    void ResumeThumbnailDirectoryAfterOrdinaryScan(const std::wstring& path) {
        if (workspaceMode_ != WorkspaceMode::Compare &&
            !(workspaceMode_ == WorkspaceMode::Normal && normalThumbnailBrowserState_.visible &&
              !normalThumbnailBrowserState_.closing)) return;
        const std::wstring directory = std::filesystem::path(path).parent_path().lexically_normal().wstring();
        if (!directory.empty() && SamePath(directory, folderBrowse_.ThumbnailDirectory())) {
            EnsureThumbnailDirectorySnapshot(directory);
        }
    }

    struct CompareFlipItem {
        std::wstring path;
        std::optional<CompareRole> loadedRole;
    };

    std::vector<CompareFlipItem> BuildCompareSingleFlipItems() const {
        std::vector<CompareFlipItem> items;
        const auto appendUnique = [&](const std::wstring& path, std::optional<CompareRole> role) {
            if (!path.empty()) {
                for (auto& existing : items) {
                    if (!existing.path.empty() && SamePath(existing.path, path)) {
                        if (!existing.loadedRole && role) existing.loadedRole = role;
                        return;
                    }
                }
            } else if (role) {
                for (const auto& existing : items) {
                    if (existing.loadedRole == role) return;
                }
            } else {
                return;
            }
            items.push_back(CompareFlipItem{path, role});
        };

        const auto candidates = compareSession_.VisibleCandidates();
        for (const auto& path : candidates) {
            if (path.empty()) continue;
            std::optional<CompareRole> role = CompareAnyRoleForPath(path);
            if (!role) role = ComparePendingRoleForPath(path);
            appendUnique(path, role);
        }
        for (CompareRole role : {CompareRole::Original, CompareRole::Compare1,
                                 CompareRole::Compare2, CompareRole::Compare3}) {
            const std::size_t index = CompareRoleIndex(role);
            if (!compareSession_.PaneImage()[index] && !compareSession_.PendingSourceByRole()[index]) continue;
            const std::wstring path = compareSession_.PaneSourceKind()[index] == ImageLoadSourceKind::File
                ? compareSession_.PanePath()[index] : std::wstring{};
            appendUnique(path, role);
        }
        return items;
    }

    std::size_t ResolveCompareSingleFlipCurrentIndex(const std::vector<CompareFlipItem>& items) const {
        if (items.empty()) return 0u;
        const CompareRole frontRole = CompareRoleAtPane(0);
        const std::size_t frontIndex = CompareRoleIndex(frontRole);
        const std::wstring frontPath = compareSession_.PaneSourceKind()[frontIndex] == ImageLoadSourceKind::File
            ? compareSession_.PanePath()[frontIndex] : std::wstring{};
        for (std::size_t i = 0u; i < items.size(); ++i) {
            if (!frontPath.empty() && !items[i].path.empty() && SamePath(items[i].path, frontPath)) return i;
            if (items[i].loadedRole == frontRole && compareSession_.PaneImage()[frontIndex]) return i;
        }
        return std::min(compareSession_.SingleFlipIndex(), items.size() - 1u);
    }

    void SelectCompareSingleFlipItem(std::size_t targetIndex, const std::vector<CompareFlipItem>& items) {
        if (workspaceMode_ != WorkspaceMode::Compare || items.empty() || targetIndex >= items.size()) return;
        CancelCompareSmoothZoom(false);
        CancelCompareDetailUpgradesForInteraction();
        const std::size_t currentStorage = CompareStorageIndexForPane(0);
        const float lockedZoom = compareSession_.ZoomFactor()[currentStorage];
        const float lockedU = compareSession_.CenterU()[currentStorage];
        const float lockedV = compareSession_.CenterV()[currentStorage];
        compareSession_.ApplyTransformToAllRoles(lockedZoom, lockedU, lockedV);
        const auto& target = items[targetIndex];
        compareSession_.SetSingleFlipIndex(targetIndex);
        if (target.loadedRole && compareSession_.PaneImage()[CompareRoleIndex(*target.loadedRole)]) {
            compareSession_.SetSingleFlipFrontRole(*target.loadedRole);
            compareSession_.SetActivePane(0);
            MaybeUpgradeComparePane(0);
            RefreshCompareInspectionStateAfterMutation();
            InvalidateVisibleComparePanes();
            if (CompareCandidateStripVisible() && !compareCandidateStripCollapsed_) {
                InvalidateCompareCandidateStripVisuals();
            }
            return;
        }
        CompareRole slotRole = CompareRole::Compare1;
        for (auto it = compareSession_.RoleMru().rbegin(); it != compareSession_.RoleMru().rend(); ++it) {
            if (IsComparisonRole(*it)) {
                slotRole = *it;
                break;
            }
        }
        compareSession_.SetSingleFlipFrontRole(slotRole);
        compareSession_.SetActivePane(0);
        if (!target.path.empty()) {
            StartCompareLoadForRole(FileImageLoadSource(target.path), slotRole, CompareLoadReason::Navigation);
        }
        if (CompareCandidateStripVisible() && !compareCandidateStripCollapsed_) {
            InvalidateCompareCandidateStripVisuals();
        }
        InvalidateVisibleComparePanes();
    }

    void NavigateCompareSingleFlip(int direction) {
        if (workspaceMode_ != WorkspaceMode::Compare || direction == 0) return;
        if (autoCompareTransferActive_ || compression_.busy) return;
        const auto items = BuildCompareSingleFlipItems();
        if (items.size() <= 1u) return;
        const std::size_t current = ResolveCompareSingleFlipCurrentIndex(items);
        const std::size_t next = fasticc::WrapBrowseIndex(current, items.size(), direction);
        if (next == current) return;
        SelectCompareSingleFlipItem(next, items);
    }

    void SetCompareLayout(CompareLayout layout) {
        if (workspaceMode_ != WorkspaceMode::Compare || autoCompareTransferActive_) return;
        ResetCompareDropPreviewState();
        CancelCompareSmoothZoom(false);
        // A layout change is a viewport interaction. Never carry an explicit Full
        // decode across the geometry change or let a late result upload a huge
        // texture into the newly arranged panes.
        CancelCompareDetailUpgradesForInteraction();
        DemoteCompareDetailToInteractiveProxiesForGesture();
        PauseSpeculativePrefetchForViewportInteraction();
        ArmViewportInteractionSettle(140u);
        CompareRole activeRole = compareSession_.RoleMru()[0];
        if (compareSession_.ActivePane() >= 0 && compareSession_.ActivePane() < ComparePaneCount()) {
            activeRole = CompareRoleAtPane(compareSession_.ActivePane());
        }
        const std::size_t previousActiveIndex = CompareRoleIndex(activeRole);
        const float carriedZoom = compareSession_.ZoomFactor()[previousActiveIndex];
        const float carriedU = compareSession_.CenterU()[previousActiveIndex];
        const float carriedV = compareSession_.CenterV()[previousActiveIndex];
        if (layout == CompareLayout::SingleFlip) {
            compareCurtainActive_ = false;
            compareCurtainDragging_ = false;
            CompareRole initialRole = activeRole;
            if (!compareSession_.PaneImage()[CompareRoleIndex(initialRole)]) {
                for (int pane = 0; pane < ComparePaneCount(); ++pane) {
                    const CompareRole candidate = CompareRoleAtPane(pane);
                    if (compareSession_.PaneImage()[CompareRoleIndex(candidate)]) {
                        initialRole = candidate;
                        break;
                    }
                }
            }
            std::array<CompareRole, 4> flipOrder = compareSession_.RoleOrder();
            const auto found = std::find(flipOrder.begin(), flipOrder.end(), initialRole);
            if (found != flipOrder.end() && found != flipOrder.begin()) {
                std::rotate(flipOrder.begin(), found, found + 1);
            }
            compareSession_.ApplyLayout(CompareLayout::SingleFlip, flipOrder);
            compareSession_.ApplyTransformToAllRoles(carriedZoom, carriedU, carriedV);
            compareSession_.SetSingleFlipIndex(
                ResolveCompareSingleFlipCurrentIndex(BuildCompareSingleFlipItems()));
            compareSession_.SetActivePane(0);
            for (CompareRole role : {CompareRole::Original, CompareRole::Compare1,
                                     CompareRole::Compare2, CompareRole::Compare3}) {
                const std::size_t idx = CompareRoleIndex(role);
                if (compareSession_.PaneSourceKind()[idx] == ImageLoadSourceKind::File &&
                    !compareSession_.PanePath()[idx].empty()) {
                    compareSession_.RestoreOrAppendCandidate(compareSession_.PanePath()[idx]);
                }
            }
            compareCandidateStripOpen_ = true;
            compareCandidateStripCollapsed_ = false;
            QueueCompareCandidateStripPrefetch();
        } else {
            // Snapshot the visible roles only when layout changes. Re-clicking the active
            // layout must preserve directional edge-drop ordering instead of flipping
            // Original/Compare1 back to the default left/top arrangement.
            compareSession_.ApplyLayout(layout, BuildCompareLayoutRoles(layout));
            // Hidden roles keep image, pending load, generation and pane-local transform.
            int activePane = ComparePaneForRole(activeRole);
            if (activePane < 0) activePane = ComparePaneForRole(compareSession_.RoleMru()[0]);
            if (activePane < 0) activePane = ComparePaneForRole(CompareRole::Original);
            compareSession_.SetActivePane(std::max(0, activePane));
            if (compareSession_.SyncOperations()) {
                const auto visible = CompareVisibleStorageIndices();
                const std::size_t preferredPeer = CompareStorageIndexForPane(
                    std::clamp(compareSession_.ActivePane(), 0, ComparePaneCount() - 1));
                for (std::size_t i = 0u; i < visible.second; ++i) {
                    if (visible.first[i] == preferredPeer) continue;
                    compareSession_.SyncPaneViewFromPeer(
                        visible.first[i], visible.first, visible.second, preferredPeer);
                }
            }
        }
        RefreshCompareLayoutButtonVisuals();
        if (layout == CompareLayout::SingleFlip) {
            UpdateToolbarState();
            LayoutToolbarButtons();
            InvalidateCompareCandidateStripVisuals();
        }
        for (int pane = 0; pane < ComparePaneCount(); ++pane) {
            MaybeUpgradeComparePane(pane);
        }
        RefreshCompareInspectionStateAfterMutation();
        if (ViewportThumbnailBrowserActive()) EnsureThumbnailSearchEdit();
        LayoutThumbnailSearchEdit();
        InvalidateVisibleComparePanes();
    }

    void SwitchHiddenComparePaneRole(int pane, CompareRole targetRole) {
        if (workspaceMode_ != WorkspaceMode::Compare ||
            autoCompareTransferActive_ || compareSession_.Layout() == CompareLayout::FourGrid ||
            pane < 0 || pane >= ComparePaneCount() || !IsComparisonRole(targetRole)) {
            return;
        }
        CancelCompareDetailUpgradesForInteraction();
        DemoteCompareDetailToInteractiveProxiesForGesture();
        PauseSpeculativePrefetchForViewportInteraction();
        ArmViewportInteractionSettle(120u);
        const CompareRole currentRole = CompareRoleAtPane(pane);
        if (!IsComparisonRole(currentRole) || currentRole == targetRole) return;

        int targetSlot = -1;
        for (int slot = 0; slot < static_cast<int>(compareSession_.RoleOrder().size()); ++slot) {
            if (compareSession_.RoleOrder()[static_cast<std::size_t>(slot)] == targetRole) {
                targetSlot = slot;
                break;
            }
        }
        // Only hidden Compare roles are valid switch targets. The 4-pane layout
        // already exposes B/C/D simultaneously and therefore has nothing to switch.
        // Original is never moved.
        if (targetSlot < ComparePaneCount() || targetSlot < 0) return;

        compareSession_.SwapRoleOrderSlots(static_cast<std::size_t>(pane), static_cast<std::size_t>(targetSlot));
        TouchCompareRoleMru(targetRole);
        compareSession_.SetActivePane(pane);
        MaybeUpgradeComparePane(pane);
        RefreshCompareInspectionStateAfterMutation();
        if (colorSamplerActive_ || compareDifferencePreviewActive_) InvalidateVisibleComparePanes();
        else InvalidateComparePane(pane);
    }

#include "split_ui.inc"
#include "collage_ui.inc"

    void StartCompareLoadWorker(std::size_t roleIndex) {
        compareSession_.LoadThreads()[roleIndex] = std::thread([this, roleIndex]() {
            fasticc::PrepareCurrentThreadCrashDiagnostics();
            fasticc::ScopedTaskPriority taskPriority(fasticc::TaskPriority::Interactive);
            const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            IWICImagingFactory* factory = nullptr;
            CoCreateInstance(
                CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                IID_PPV_ARGS(&factory));
            for (;;) {
                CompareLoadRequest request;
                if (!compareSession_.WaitTakeLoadRequest(roleIndex, request)) break;
                const auto cancelled = [this, &request, roleIndex]() {
                    return request.ticket.cancellation.IsCancelled() ||
                        shuttingDown_.load(std::memory_order_acquire) ||
                        !compareSession_.IsLoadGenerationCurrent(roleIndex, request.generation);
                };
                bool handedOff = false;
                try {
                    auto result = std::unique_ptr<CompareAsyncResult>(
                        new (std::nothrow) CompareAsyncResult());
                    if (result) {
                        result->generation = request.generation;
                        result->path = request.source.path;
                        result->source = request.source;
                        result->roleIndex = static_cast<int>(roleIndex);
                        result->dropFeedback = request.dropFeedback;
                        result->loadReason = request.loadReason;
                        result->ticket = request.ticket;
                        result->result = factory ? S_OK : E_FAIL;
                        const bool proof = request.loadReason == static_cast<std::uint8_t>(CompareLoadReason::CmykProof);
                        if (proof) result->proofMonitorProfile = request.monitorProfilePath;
                        try {
                            if (SUCCEEDED(result->result) && !cancelled()) {
                                if (request.source.kind == ImageLoadSourceKind::File) {
                                    const FileIdentityRecord before = QueryFileIdentity(
                                        request.source.path, fasticc::FileIdentityQuerySite::DecodeBefore);
                                    if (!before.valid || cancelled()) {
                                        result->result = E_FAIL;
                                    } else {
                                        if (proof) {
                                            result->result = DecodeCmykProof(factory, request.source.path,
                                                request.maximumEdge, request.monitorProfilePath, result->image, cancelled);
                                        } else {
                                            // Visible pane replacements use the interactive decode budget.
                                            result->result = DecodeComparePath(factory, request.source.path,
                                                request.monitorProfilePath, result->image, request.maximumEdge,
                                                cancelled, request.fitWidth, request.fitHeight);
                                        }
                                        if (SUCCEEDED(result->result) && result->image && !cancelled()) {
                                            const FileIdentityRecord after = QueryFileIdentity(
                                                request.source.path, fasticc::FileIdentityQuerySite::DecodeAfter);
                                            if (after.valid && SameFileIdentity(before, after)) {
                                                result->identity = after;
                                            } else {
                                                result->result = HRESULT_FROM_WIN32(ERROR_RETRY);
                                                result->image.reset();
                                            }
                                        }
                                    }
                                } else if (request.source.encodedBytes) {
                                    result->result = DecodeWithWicMemory(
                                        factory, *request.source.encodedBytes, request.monitorProfilePath, false,
                                        result->image, request.maximumEdge, false, cancelled);
                                } else {
                                    result->result = E_INVALIDARG;
                                }
                            }
                        } catch (...) {
                            result->result = E_FAIL;
                            result->image.reset();
                        }
                        if (!cancelled() && compareSession_.DeliverLoadIfCurrent(
                                roleIndex, request.generation, request.ticket, [this, &result]() {
                                    const auto publication = compareLoadMailbox_.PublishRetained(std::move(result),
                                        [this](std::uintptr_t id) {
                                            return !(ControlledGuiValidationMode() &&
                                                GetEnvironmentVariableW(L"QIEWER_TEST_FAIL_COMPARE_LOAD_POST", nullptr, 0u)) &&
                                                hwnd_ && PostMessageW(
                                                    hwnd_, kMessageCompareImageReady, 0, static_cast<LPARAM>(id));
                                        });
                                    return publication.id != 0u;
                                })) {
                            handedOff = true;
                        }
                    }
                } catch (...) {
                    handedOff = false;
                }
                // Every current request reaches the UI as success/failure/cancel.
                // The owner timer settles the exact ticket if even mailbox
                // admission failed, without waiting for a synchronous UI send.
                if (!handedOff && !cancelled() &&
                    compareSession_.CanCommitLoad(roleIndex, request.generation, request.ticket)) {
                    compareSession_.Async().RecordDeliveryFailure(
                        roleIndex, fasticc::CompareAsyncLane::Load, std::move(request.ticket));
                }
            }
            ClearWorkerColorContextCache();
            SafeRelease(factory);
            if (SUCCEEDED(com)) CoUninitialize();
        });
    }

    bool EnsureCompareLoadWorkerStarted(std::size_t roleIndex) {
        if (roleIndex >= compareSession_.LoadThreads().size()) return false;
        std::lock_guard<std::mutex> startLock(workerStartMutex_);
        ReapFinishedThread(compareSession_.LoadThreads()[roleIndex]);
        if (compareSession_.LoadThreads()[roleIndex].joinable()) return true;
        try {
            compareSession_.ResumeLoadWorkers();
            StartCompareLoadWorker(roleIndex);
            return compareSession_.LoadThreads()[roleIndex].joinable();
        } catch (...) {
            return false;
        }
    }

    void CancelCompareLoadIo(std::optional<std::size_t> roleIndex = std::nullopt) {
        if (roleIndex.has_value()) {
            const std::size_t index = *roleIndex;
            if (index < compareSession_.LoadThreads().size() && compareSession_.LoadThreads()[index].joinable()) {
                CancelSynchronousIo(compareSession_.LoadThreads()[index].native_handle());
            }
            return;
        }
        for (std::thread& worker : compareSession_.LoadThreads()) {
            if (worker.joinable()) CancelSynchronousIo(worker.native_handle());
        }
    }

    void RequestCompareLoadWorkersStop() {
        compareSession_.RequestLoadWorkersStop();
        CancelCompareLoadIo();
    }

    void StopCompareLoadWorkers() {
        RequestCompareLoadWorkersStop();
        for (std::thread& worker : compareSession_.LoadThreads()) {
            if (worker.joinable()) worker.join();
        }
    }

    std::vector<std::wstring> VisibleCompareSessionPaths() const {
        std::vector<std::wstring> paths;
        const auto visible = CompareVisibleStorageIndices();
        paths.reserve(visible.second);
        for (std::size_t i = 0; i < visible.second; ++i) {
            const std::size_t index = visible.first[i];
            if (index < compareSession_.PanePath().size() && !compareSession_.PanePath()[index].empty()) {
                paths.push_back(compareSession_.PanePath()[index]);
            }
        }
        return paths;
    }

    void TrimCompareSessionCache() {
        const std::size_t totalBudget = std::max<std::size_t>(
            96u * 1024u * 1024u, MaximumCacheBytes() * 34u / 100u);
        const std::size_t nativeBudget = std::max<std::size_t>(
            64u * 1024u * 1024u, totalBudget * 82u / 100u);
        std::wstring activePath;
        const int activePane = compareSession_.ActivePane();
        if (activePane >= 0 && activePane < ComparePaneCount()) {
            const std::size_t index = CompareStorageIndexForPane(activePane);
            if (index < compareSession_.PanePath().size()) activePath = compareSession_.PanePath()[index];
        }
        compareSession_.TrimSessionCache(
            nativeBudget, totalBudget, activePath, VisibleCompareSessionPaths());
    }

    bool NativeDecodeAdmissionAvailable(
        const std::wstring& path,
        const std::shared_ptr<DecodedImage>& image,
        UINT requestedMaximumEdge = 0u) const noexcept {
        if (!image) return false;
        const std::uint64_t sourceWidth = image->sourceWidth != 0u ? image->sourceWidth : image->width;
        const std::uint64_t sourceHeight = image->sourceHeight != 0u ? image->sourceHeight : image->height;
        if (sourceWidth == 0u || sourceHeight == 0u || sourceWidth > UINT_MAX || sourceHeight > UINT_MAX) return false;
        std::uint64_t width = sourceWidth;
        std::uint64_t height = sourceHeight;
        if (requestedMaximumEdge > 0u) {
            const std::uint64_t sourceEdge = std::max(sourceWidth, sourceHeight);
            if (requestedMaximumEdge < sourceEdge) {
                width = std::max<std::uint64_t>(1ull, (sourceWidth * requestedMaximumEdge + sourceEdge - 1u) / sourceEdge);
                height = std::max<std::uint64_t>(1ull, (sourceHeight * requestedMaximumEdge + sourceEdge - 1u) / sourceEdge);
            }
        }
        if (height > (std::numeric_limits<std::uint64_t>::max)() / width) return false;
        const std::uint64_t pixels = width * height;
        if (pixels > (std::numeric_limits<std::uint64_t>::max)() / 4ull) return false;
        const std::uint64_t targetBytes = pixels * 4ull;
        const std::wstring ext = ToLower(std::filesystem::path(path).extension().wstring());
        // Combined peak budget: decode buffer + working sRGB + optional monitor
        // display buffer + GPU presentation upload.
        std::uint64_t multiplier = 3ull;
        if (ext == L".png" || ext == L".tif" || ext == L".tiff" ||
            ext == L".avif" || ext == L".heic" || ext == L".heif") multiplier = 4ull;
        if (image->sourceCmyk) {
            // In-place CMYK->sRGB avoids a second full working buffer during ICC,
            // so budget intermediate/working + display/GPU upload + scratch.
            multiplier = std::max<std::uint64_t>(multiplier, 4ull);
        }
        if (targetBytes > (std::numeric_limits<std::uint64_t>::max)() / multiplier) return false;
        std::uint64_t estimatedPeak = targetBytes * multiplier;
        // Progressive CMYK JPEGs retain full-resolution DCT coefficient planes
        // inside libjpeg while decoding even reduced-scale IDCT outputs.
        if (image->sourceCmyk && fasticc::IsJpegFamilyExtension(path) &&
            fasticc::FastJpegDecoderAvailable()) {
            fasticc::JpegDecodeTraits traits{};
            if (fasticc::ProbeJpegDecodeTraits(path, traits) && traits.progressive && traits.cmyk &&
                sourceHeight <= (std::numeric_limits<std::uint64_t>::max)() / sourceWidth) {
                const std::uint64_t srcPixels = sourceWidth * sourceHeight;
                const std::uint64_t coeffBytes = srcPixels <= (std::numeric_limits<std::uint64_t>::max)() / 8ull
                    ? srcPixels * 8ull : (std::numeric_limits<std::uint64_t>::max)();
                const std::uint64_t decodePeak = coeffBytes <= (std::numeric_limits<std::uint64_t>::max)() - targetBytes
                    ? coeffBytes + targetBytes : (std::numeric_limits<std::uint64_t>::max)();
                estimatedPeak = std::max(estimatedPeak, decodePeak);
            }
        }
        MEMORYSTATUSEX memory{};
        memory.dwLength = sizeof(memory);
        if (ControlledGuiValidationMode() && controlledTotalPhysBytes_ != 0u &&
            controlledAvailablePhysBytes_ != 0u) {
            memory.ullTotalPhys = controlledTotalPhysBytes_;
            memory.ullAvailPhys = controlledAvailablePhysBytes_;
        } else if (!GlobalMemoryStatusEx(&memory) || memory.ullAvailPhys == 0u) return true;
        const std::uint64_t reserve = std::max<std::uint64_t>(
            256ull * 1024ull * 1024ull, memory.ullTotalPhys / 16ull);
        return memory.ullAvailPhys > reserve && estimatedPeak <= memory.ullAvailPhys - reserve;
    }

    struct CompareNativeUpload {
        std::size_t roleIndex = 0u;
        std::uint64_t generation = 0u;
        fasticc::UiAsyncTicket ticket;
        std::shared_ptr<DecodedImage> proxy;
        std::shared_ptr<DecodedImage> native;
        FileIdentityRecord identity;
        FileIdentityRecord folderIdentity;
        ID2D1RenderTarget* target = nullptr;
        Microsoft::WRL::ComPtr<ID2D1Bitmap> bitmap;
        D2dTiledPresentation tiles;
        std::vector<fasticc::TiledPresentationTile> layout;
        UINT uploadedRows = 0u;
    };

    void CancelCompareNativeUpload() noexcept {
        KillTimer(hwnd_, kCompareNativeUploadTimerId);
        compareNativeUpload_.reset();
    }

    void FailCompareNativePresentation(std::size_t index, int pane, HRESULT hr) {
        compareSession_.SetUpgradeState(index, fasticc::CompareUpgradeState::Failed);
        compareSession_.ClearReadyNativeImage(index);
        compareSession_.SetActualSizePending(index, false);
        fasticc::AppendDiagnosticLog(L"COMPARE_UPGRADE",
            L"Native presentation failed; keeping proxy role=" + std::to_wstring(index) +
                L" hr=" + std::to_wstring(static_cast<unsigned long>(hr)));
        FinalizeCompareThumbnailBrowserCloseIfReady(pane);
    }

    void CommitCompareNativePresentation(std::size_t index, int pane,
        const std::shared_ptr<DecodedImage>& native, ID2D1Bitmap* bitmap, D2dTiledPresentation tiles) {
        if (compareSession_.PaneBitmap()[index] && compareSession_.CaptureInteractiveProxyFromPane(index)) {
            compareSession_.InteractiveProxyBitmap()[index] = compareSession_.PaneBitmap()[index];
            compareSession_.InteractiveProxyBitmap()[index]->AddRef();
        }
        ReleaseComparePanePresentation(index);
        compareSession_.PaneBitmap()[index] = bitmap;
        compareTiledPresentation_[index] = std::move(tiles);
        compareSession_.CommitPaneImage(index, native);
        compareSession_.ClearReadyNativeImage(index);
        compareSession_.SetUpgradeState(index, fasticc::CompareUpgradeState::Ready);
        compareSession_.SetActualSizePending(index, false);
        RefreshCompareInspectionStateAfterMutation();
        FinalizeCompareThumbnailBrowserCloseIfReady(pane);
        if (colorSamplerActive_ || compareDifferencePreviewActive_) InvalidateVisibleComparePanes();
        else InvalidateComparePane(pane);
    }

    void StepCompareNativeUpload() {
        if (!compareNativeUpload_) return;
        auto& upload = *compareNativeUpload_;
        const auto index = upload.roleIndex;
        const int pane = ComparePaneForRole(static_cast<CompareRole>(index));
        if (workspaceMode_ != WorkspaceMode::Compare || shuttingDown_.load() ||
            !compareSession_.CanCommitUpgrade(index, upload.generation, upload.ticket) ||
            compareSession_.PaneImage()[index] != upload.proxy ||
            compareSession_.ReadyNativeImage()[index] != upload.native || upload.target != renderTarget_) {
            CancelCompareNativeUpload();
            if (!shuttingDown_.load()) ScheduleNextCompareNativeWarmup();
            return;
        }
        if (pane < 0) {
            // The role still owns its decoded pixels. Drop only staged GPU work.
            CancelCompareNativeUpload();
            ScheduleNextCompareNativeWarmup();
            return;
        }
        if (windowMinimized_ || windowMoveSizeActive_ || compareCurtainDragging_ || compareSession_.Panning() ||
            imageCache_.IsViewportPrefetchPaused()) return;

        if (compareSession_.PaneSourceKind()[index] == ImageLoadSourceKind::File) {
            const auto& paneIdentity = compareSession_.PaneIdentity()[index];
            const auto observedIdentity = CachedFolderIdentity(compareSession_.PanePath()[index]);
            if ((paneIdentity.valid && !SameFileIdentity(paneIdentity, upload.identity)) ||
                (observedIdentity.valid && !SameFileIdentity(observedIdentity, upload.identity) &&
                 !SameFileIdentity(observedIdentity, upload.folderIdentity))) {
                CancelCompareNativeUpload();
                FailCompareNativePresentation(index, pane, HRESULT_FROM_WIN32(ERROR_RETRY));
                ScheduleNextCompareNativeWarmup();
                return;
            }
        }

        const auto& image = *upload.native;
        fasticc::ScopedPerformanceStage timing(fasticc::PerformanceStage::D2dUpload, L"reason=compare-native-turn");
        const auto started = fasticc::QueryPerformanceTicks();
        bool complete = false;
        do {
            const HRESULT hr = AdvanceD2dPreviewUpload(image, upload.bitmap.Get(), upload.tiles,
                upload.layout, upload.uploadedRows, complete);
            if (FAILED(hr)) {
                CancelCompareNativeUpload();
                FailCompareNativePresentation(index, pane, hr);
                ScheduleNextCompareNativeWarmup();
                return;
            }
        } while (!complete && HasCooperativeUploadTurnBudget(started));
        if (!complete) return;

        auto finished = std::move(upload);
        CancelCompareNativeUpload();
        if (fasticc::VerboseDiagnosticsEnabled()) {
            fasticc::AppendDiagnosticLogVerbose(L"COMPARE_UPGRADE",
                L"upload=commit role=" + std::to_wstring(index) + L" qpc=" +
                    std::to_wstring(fasticc::QueryPerformanceTicks()));
        }
        CommitCompareNativePresentation(index, pane, finished.native, finished.bitmap.Detach(),
            std::move(finished.tiles));
        ScheduleNextCompareNativeWarmup();
    }

    bool PresentCachedCompareNative(int pane) {
        if (!IsCompareVisualMode() || pane < 0 || pane >= ComparePaneCount() ||
            windowMinimized_ || compareSession_.Panning() || imageCache_.IsViewportPrefetchPaused()) return false;
        const std::size_t index = CompareStorageIndexForPane(pane);
        if (compareNativeUpload_) return compareNativeUpload_->roleIndex == index;
        const auto& current = compareSession_.PaneImage()[index];
        if (!current || (!current->displayProxy && !current->fromRawPreview)) {
            if (current) compareSession_.SetUpgradeState(index, fasticc::CompareUpgradeState::Ready);
            return false;
        }

        std::shared_ptr<DecodedImage> native = compareSession_.ReadyNativeImage()[index];
        FileIdentityRecord nativeIdentity = compareSession_.ReadyNativeIdentity()[index];
        const std::wstring path = compareSession_.PanePath()[index];
        if (!native && compareSession_.PaneSourceKind()[index] == ImageLoadSourceKind::File && !path.empty()) {
            FileIdentityRecord identity = compareSession_.PaneIdentity()[index];
            if (!identity.valid) identity = CachedFolderIdentity(path);
            const fasticc::CompareSessionCacheLookup cached =
                compareSession_.LookupSessionImage(path, identity, true);
            if (cached.native) {
                native = cached.image;
                nativeIdentity = cached.identity;
            }
        }
        if (!native || native->displayProxy || native->fromRawPreview) return false;
        if (current->IsAnimated() && !native->IsAnimated()) return false;
        if (compareSession_.PaneSourceKind()[index] == ImageLoadSourceKind::File) {
            const FileIdentityRecord& paneIdentity = compareSession_.PaneIdentity()[index];
            if (paneIdentity.valid && (!nativeIdentity.valid || !SameFileIdentity(paneIdentity, nativeIdentity))) {
                compareSession_.ClearReadyNativeImage(index);
                compareSession_.SetUpgradeState(index, fasticc::CompareUpgradeState::Idle);
                return false;
            }
        }

        const auto pixelsCount = static_cast<std::uint64_t>(native->width) * native->height;
        const bool cooperative = workspaceMode_ == WorkspaceMode::Compare && !blackWhitePreview_ &&
            !native->IsAnimated() && !native->animationSource &&
            pixelsCount >= (8ull * 1024u * 1024u) / 4u;
        if (cooperative) {
            if (compareSession_.UpgradeState()[index] == fasticc::CompareUpgradeState::Decoding ||
                compareSession_.UpgradeState()[index] == fasticc::CompareUpgradeState::Queued) return true;
            CompareNativeUpload upload;
            upload.roleIndex = index;
            upload.proxy = current;
            upload.native = native;
            upload.identity = nativeIdentity;
            upload.folderIdentity = CachedFolderIdentity(path);
            upload.generation = compareSession_.UpgradeGenerationValue(index);
            upload.ticket = compareSession_.ReadyNativeTicket(index);
            const auto& pixels = native->displayPixels.empty() ? native->srgbPixels : native->displayPixels;
            HRESULT hr = EnsureRenderTarget();
            if (SUCCEEDED(hr) && renderTarget_ && native->width <= UINT_MAX / 4u &&
                pixelsCount <= pixels.size() / 4u) {
                upload.target = renderTarget_;
                if (RequiresTiledD2dPresentation(*native)) {
                    hr = PrepareCooperativeD2dTiles(native, upload.tiles, upload.layout, &upload.bitmap)
                        ? S_OK : E_FAIL;
                } else {
                    hr = CreateEmptyD2dUploadBitmap(*native, &upload.bitmap);
                }
                if (SUCCEEDED(hr) && upload.bitmap &&
                    SetTimer(hwnd_, kCompareNativeUploadTimerId, 0u, nullptr) != 0u) {
                    if (!compareSession_.CanCommitUpgrade(index, upload.generation, upload.ticket)) {
                        auto request = compareSession_.BeginUpgradeRequest(index, LogicalCacheKey(path).DisplayPath());
                        upload.generation = request.generation;
                        upload.ticket = std::move(request.ticket);
                    }
                    compareSession_.SetReadyNativeImage(index, native, nativeIdentity, upload.ticket);
                    compareSession_.SetUpgradeState(index, fasticc::CompareUpgradeState::Ready);
                    compareNativeUpload_.emplace(std::move(upload));
                    if (fasticc::VerboseDiagnosticsEnabled()) {
                        fasticc::AppendDiagnosticLogVerbose(L"COMPARE_UPGRADE",
                            L"upload=begin role=" + std::to_wstring(index) + L" qpc=" +
                                std::to_wstring(fasticc::QueryPerformanceTicks()) + L" path=" + path);
                    }
                    return true;
                }
            }
            FailCompareNativePresentation(index, pane, FAILED(hr) ? hr : E_FAIL);
            return false;
        }

        ID2D1Bitmap* replacementBitmap = nullptr;
        D2dTiledPresentation replacementTiledPresentation;
        const HRESULT bitmapHr = PrepareD2dPresentation(
            native, &replacementBitmap, replacementTiledPresentation);
        if (FAILED(bitmapHr) || !replacementBitmap) {
            SafeRelease(replacementBitmap);
            FailCompareNativePresentation(index, pane, bitmapHr);
            return false;
        }
        CommitCompareNativePresentation(index, pane, native, replacementBitmap, std::move(replacementTiledPresentation));
        return true;
    }

    void ScheduleNextCompareNativeWarmup() {
        if (!IsCompareVisualMode() || compareNativeUpload_ || compareSession_.AnyUpgradeInFlight() ||
            compareSession_.FamilyNavigationPlan().active) return;
        const auto visible = CompareVisibleStorageIndices();
        for (std::size_t i = 0; i < visible.second; ++i) {
            const std::size_t index = visible.first[i];
            if (index < compareSession_.PendingSourceByRole().size() &&
                compareSession_.PendingSourceByRole()[index].has_value()) return;
        }
        const int activePane = std::clamp(compareSession_.ActivePane(), 0, ComparePaneCount() - 1);
        const auto tryPane = [&](int pane) -> bool {
            if (pane < 0 || pane >= ComparePaneCount()) return false;
            const std::size_t index = CompareStorageIndexForPane(pane);
            const auto& image = compareSession_.PaneImage()[index];
            if (!image || (!image->displayProxy && !image->fromRawPreview)) return false;
            if (compareSession_.QualityIntent()[index] == fasticc::CompareQualityIntent::ProxyAcceptable ||
                compareSession_.UpgradeState()[index] == fasticc::CompareUpgradeState::Failed) return false;
            MaybeUpgradeComparePane(pane);
            return compareNativeUpload_ || compareSession_.AnyUpgradeInFlight() ||
                (compareSession_.PaneImage()[index] && !compareSession_.PaneImage()[index]->displayProxy &&
                 !compareSession_.PaneImage()[index]->fromRawPreview);
        };
        if (tryPane(activePane) && (compareNativeUpload_ || compareSession_.AnyUpgradeInFlight())) return;
        for (int pane = 0; pane < ComparePaneCount(); ++pane) {
            if (pane == activePane) continue;
            if (tryPane(pane) && (compareNativeUpload_ || compareSession_.AnyUpgradeInFlight())) return;
        }
    }

    void StartCompareLoadForRole(
        const ImageLoadSource& source,
        CompareRole role,
        CompareLoadReason reason) {
        if (workspaceMode_ != WorkspaceMode::Compare || !source.Valid()) return;
        if (source.kind == ImageLoadSourceKind::File && IsPreviewCoreTexturePath(source.path)) {
            if (reason != CompareLoadReason::Navigation) {
                ShowToast(kPreviewCoreTextureCompareReason);
            }
            return;
        }
        if (source.kind == ImageLoadSourceKind::File &&
            BrowseContentKindForPath(source.path) != BrowseContentKind::Image2D) return;
        const std::size_t roleIndex = CompareRoleIndex(role);
        if (IsComparisonRole(role) && reason != CompareLoadReason::Navigation && reason != CompareLoadReason::CmykProof &&
            compareSession_.FamilyNavigationPlan().active) CancelCompareFamilyNavigationPlan(false);
        const auto& familyPlan = compareSession_.FamilyNavigationPlan();
        if (familyPlan.inFlightFollower == role) {
            const auto& expected = familyPlan.followers[roleIndex];
            if (reason != CompareLoadReason::Navigation || !expected ||
                source.kind != ImageLoadSourceKind::File || !SamePath(source.path, expected->path)) {
                CancelCompareFamilyNavigationPlan(false);
            }
        }
        const bool proof = reason == CompareLoadReason::CmykProof;
        if (!proof && source.kind == ImageLoadSourceKind::File) {
            compareSession_.AppendCandidate(source.path);
            if (CompareCandidateStripVisible() && !compareCandidateStripCollapsed_) {
                QueueCompareCandidateStripPrefetch();
            }
        }
        const int visiblePane = ComparePaneForRole(role);
        if (visiblePane >= 0) {
            // Background family followers must never steal the pane the user is
            // operating. Only explicit replacement actions change active focus.
            if (reason != CompareLoadReason::Navigation && !proof) compareSession_.SetActivePane(visiblePane);
            // Thumbnail selection stays visually owned by the selected cell
            // until the replacement pane has actually committed. Hiding the
            // browser here exposed the previous large bitmap during decode and was
            // the remaining Compare F flash / occasional empty-pane chain.
            if (reason == CompareLoadReason::Thumbnail) {
                if (source.kind == ImageLoadSourceKind::File && !source.path.empty()) {
                    BeginCompareThumbnailBrowserSelection(visiblePane, source.path);
                } else {
                    CloseCompareThumbnailBrowser(visiblePane, false);
                }
            }
        }
        ReapAuxiliaryThreads();
        const std::wstring sourceIdentity = source.kind == ImageLoadSourceKind::File
            ? ToLower(std::filesystem::path(source.path).lexically_normal().wstring())
            : std::wstring{};
        const fasticc::CompareLoadStart loadStart =
            compareSession_.BeginLoadRequest(roleIndex, source, reason, sourceIdentity);
        if (!ViewportThumbnailBrowserActive()) CloseThumbnailPopupPanels(false);
        LayoutThumbnailSearchEdit();
        const std::uint64_t generation = loadStart.generation;
        const fasticc::UiAsyncTicket ticket = loadStart.ticket;
        // A role replacement invalidates any older detail/proxy upgrade for that role.
        // The session owns the generation/cancellation bookkeeping; ViewerApp only
        // interrupts the Windows I/O handle for the superseded worker.
        if (!proof) {
            if (compareNativeUpload_ && compareNativeUpload_->roleIndex == roleIndex) {
                CancelCompareNativeUpload();
                compareSession_.ClearReadyNativeImage(roleIndex);
            }
            CancelCompareDetailUpgradeIo(roleIndex);
        }

        // Compare-session cache is checked before touching the decoder. Revisited
        // files prefer their retained proxy for immediate presentation; Native is
        // then recovered from the same session cache without a second decode.
        if (!proof && source.kind == ImageLoadSourceKind::File) {
            const FileIdentityRecord currentIdentity = CachedFolderIdentity(source.path);
            const fasticc::CompareSessionCacheLookup cached =
                compareSession_.LookupSessionImage(source.path, currentIdentity, false);
            if (cached.image && (!cached.image->animationSource || cached.image->IsAnimated())) {
                auto cachedResult = std::make_unique<CompareAsyncResult>();
                cachedResult->generation = generation;
                cachedResult->path = source.path;
                cachedResult->source = source;
                cachedResult->result = S_OK;
                cachedResult->image = cached.image;
                cachedResult->identity = cached.identity;
                cachedResult->roleIndex = static_cast<int>(roleIndex);
                cachedResult->dropFeedback = reason == CompareLoadReason::Drop;
                cachedResult->loadReason = static_cast<std::uint8_t>(reason);
                cachedResult->ticket = ticket;
                HandleCompareImageReady(cachedResult.release());
                return;
            }
        }

        if (!ArmOwnerCompletionTimer() || !EnsureCompareLoadWorkerStarted(roleIndex)) {
            compareSession_.ClearPendingLoad(roleIndex);
            if (proof) {
                ShowToast(L"无法启动 CMYK 打样", fasticc::UiToastKind::WarningOrError);
                return;
            }
            if (reason == CompareLoadReason::Navigation && source.kind == ImageLoadSourceKind::File) {
                compareSession_.SetFailedNavigationPath(roleIndex, source.path);
            }
            if (compareSession_.FamilyNavigationPlan().active) {
                AdvanceCompareFamilyNavigation(role, false, source);
            }
            if (reason == CompareLoadReason::Navigation &&
                compareNavigationFeedbackRoleIndex_ == static_cast<int>(roleIndex)) {
                navigationAwaitingNewFrame_ = false;
                RefreshUiFeedbackTicker();
            }
            const bool initialPopulateFailure = compareSession_.InitialPopulatePending() &&
                role == CompareRole::Compare1;
            if (initialPopulateFailure) RollbackInitialCompareSession();
            if (visiblePane >= 0 && reason == CompareLoadReason::Thumbnail) {
                FinalizeCompareThumbnailBrowserCloseIfReady(visiblePane, true);
            }
            if (reason == CompareLoadReason::Exclusion) {
                if (source.kind == ImageLoadSourceKind::File) compareSession_.ExcludeCandidate(source.path);
                ContinueCompareExclusionReplacement(role, visiblePane);
                return;
            }
            ShowCenteredMessageBox(hwnd_, L"无法启动对比图片加载任务。", L"Qiewer", MB_OK | MB_ICONERROR);
            return;
        }
        // Decode only what the visible pane can use for the first frame. The
        // previous 2560px fixed proxy made compare entry unnecessarily slow while
        // the pane itself is usually much smaller.
        std::uint32_t initialEdge = fasticc::kMaximumInteractivePreviewEdge;
        UINT fitWidth = 0u, fitHeight = 0u;
        if (visiblePane >= 0) {
            const auto paneRects = ComparePaneRects();
            if (visiblePane < static_cast<int>(paneRects.size())) {
                const D2D1_RECT_F paneRect = paneRects[static_cast<std::size_t>(visiblePane)];
                const float demand = std::max(
                    paneRect.right - paneRect.left, paneRect.bottom - paneRect.top);
                initialEdge = static_cast<std::uint32_t>(std::clamp(
                    std::ceil(demand * 1.45f), 960.0f,
                    static_cast<float>(fasticc::kMaximumInteractivePreviewEdge)));
                if (compareSession_.Layout() == CompareLayout::TwoHorizontal && !compareCurtainActive_) {
                    fitWidth = static_cast<UINT>(std::clamp(
                        std::ceil((paneRect.right - paneRect.left) * 1.45f), 1.0f,
                        static_cast<float>(initialEdge)));
                    fitHeight = static_cast<UINT>(std::clamp(
                        std::ceil((paneRect.bottom - paneRect.top) * 1.45f), 1.0f,
                        static_cast<float>(initialEdge)));
                }
            }
        }

        // Interrupt the old role read before publishing the replacement request.
        // Publishing first can make CancelSynchronousIo hit the new request instead.
        CancelCompareLoadIo(roleIndex);
        compareSession_.PublishLoadRequest(roleIndex, CompareLoadRequest{
            generation,
            roleIndex,
            source,
            monitorProfilePath_,
            initialEdge,
            reason == CompareLoadReason::Drop,
            static_cast<std::uint8_t>(reason),
            ticket,
            fitWidth,
            fitHeight});
    }

    void StartCompareLoad(
        const std::wstring& path,
        int pane = -1,
        CompareLoadReason reason = CompareLoadReason::ManualOpen) {
        if (workspaceMode_ != WorkspaceMode::Compare || path.empty()) return;
        if (BrowseContentKindForPath(path) != BrowseContentKind::Image2D) {
            ShowToast(L"对比仅支持 2D 图片");
            return;
        }
        if (autoCompareTransferActive_) {
            ShowToast(L"正在接入其他 Qiewer 窗口，请稍候");
            return;
        }
        CompareRole role = compareSession_.RoleMru()[0];
        if (pane >= 0) {
            if (pane >= ComparePaneCount()) return;
            role = CompareRoleAtPane(pane);
        } else {
            bool found = false;
            for (int candidatePane = 0; candidatePane < ComparePaneCount(); ++candidatePane) {
                const CompareRole candidateRole = CompareRoleAtPane(candidatePane);
                if (!IsComparisonRole(candidateRole)) continue;
                if (!compareSession_.PaneImage()[CompareRoleIndex(candidateRole)]) {
                    role = candidateRole;
                    found = true;
                    break;
                }
            }
            if (!found) role = compareSession_.RoleMru()[0];
        }
        RequestReplaceCompareRole(role, FileImageLoadSource(path), reason);
    }

    void HandleCompareLoadTerminal(std::size_t roleIndex, std::uint64_t generation) {
        if (workspaceMode_ != WorkspaceMode::Compare || roleIndex >= 4u ||
            generation == 0u || !compareSession_.IsLoadGenerationCurrent(roleIndex, generation)) return;
        const auto pending = compareSession_.TakePendingLoad(roleIndex);
        if (!pending) return;
        const CompareRole role = static_cast<CompareRole>(roleIndex);
        const CompareLoadReason reason = pending->reason;
        if (reason == CompareLoadReason::CmykProof) {
            ShowToast(L"CMYK 打样中断，请重试", fasticc::UiToastKind::WarningOrError);
            return;
        }
        if (reason == CompareLoadReason::Navigation && pending->source.kind == ImageLoadSourceKind::File) {
            compareSession_.SetFailedNavigationPath(roleIndex, pending->source.path);
        }
        if (compareSession_.FamilyNavigationPlan().active) {
            AdvanceCompareFamilyNavigation(role, false, pending->source);
        }
        if (reason == CompareLoadReason::Navigation &&
            compareNavigationFeedbackRoleIndex_ == static_cast<int>(roleIndex)) {
            navigationAwaitingNewFrame_ = false;
            RefreshUiFeedbackTicker();
        }
        const int pane = ComparePaneForRole(role);
        if (pane >= 0 && reason == CompareLoadReason::Thumbnail) {
            FinalizeCompareThumbnailBrowserCloseIfReady(pane, true);
        }
        if (compareSession_.InitialPopulatePending() && role == CompareRole::Compare1) {
            RollbackInitialCompareSession();
        }
        if (reason == CompareLoadReason::Exclusion) {
            if (pending->source.kind == ImageLoadSourceKind::File) compareSession_.ExcludeCandidate(pending->source.path);
            ContinueCompareExclusionReplacement(role, pane);
            return;
        }
        if (pane >= 0) InvalidateComparePane(pane);
        UpdateToolbarState();
        ShowToast(L"对比图片加载任务中断，请重试", fasticc::UiToastKind::WarningOrError);
    }

    void HandleCompareImageReady(CompareAsyncResult* rawResult) {
        std::unique_ptr<CompareAsyncResult> result(rawResult);
        if (!result || workspaceMode_ != WorkspaceMode::Compare || result->roleIndex < 0 || result->roleIndex >= 4) return;
        const std::size_t roleIndex = static_cast<std::size_t>(result->roleIndex);
        if (!compareSession_.CanCommitLoad(roleIndex, result->generation, result->ticket)) return;
        const auto reason = static_cast<CompareLoadReason>(result->loadReason);
        std::vector<fasticc::ComparePendingWheelEvent> pendingWheelEvents;
        if (reason != CompareLoadReason::CmykProof) {
            pendingWheelEvents = compareSession_.TakePendingLoadWheelEvents(
                roleIndex, result->generation, result->source);
        }
        compareSession_.ClearPendingLoad(roleIndex);
        if (reason == CompareLoadReason::CmykProof) {
            CommitCompareCmykProof(roleIndex, *result);
            return;
        }
        const bool success = SUCCEEDED(result->result) && result->image;
        const bool edgeInitialDrop = edgeCompareInitialDropPending_ &&
            roleIndex == CompareRoleIndex(CompareRole::Compare1);
        if (!success) {
            if (reason == CompareLoadReason::Navigation && result->source.kind == ImageLoadSourceKind::File) {
                compareSession_.SetFailedNavigationPath(roleIndex, result->source.path);
            }
            const CompareRole failedRole = static_cast<CompareRole>(roleIndex);
            if (compareSession_.FamilyNavigationPlan().active) {
                AdvanceCompareFamilyNavigation(failedRole, false, result->source);
            }
            const int failedPane = ComparePaneForRole(static_cast<CompareRole>(roleIndex));
            if (failedPane >= 0) FinalizeCompareThumbnailBrowserCloseIfReady(failedPane, true);
            if (result->loadReason == static_cast<std::uint8_t>(CompareLoadReason::Navigation) &&
                compareNavigationFeedbackRoleIndex_ == static_cast<int>(roleIndex)) {
                navigationAwaitingNewFrame_ = false;
                RefreshUiFeedbackTicker();
            }
            const bool initialPopulateFailure = compareSession_.InitialPopulatePending() &&
                roleIndex == CompareRoleIndex(CompareRole::Compare1);
            if (edgeInitialDrop) edgeCompareInitialDropPending_ = false;
            if (initialPopulateFailure) RollbackInitialCompareSession();
            if (result->loadReason == static_cast<std::uint8_t>(CompareLoadReason::Exclusion)) {
                if (result->source.kind == ImageLoadSourceKind::File) compareSession_.ExcludeCandidate(result->source.path);
                ContinueCompareExclusionReplacement(failedRole, failedPane);
                return;
            }
            if (reason == CompareLoadReason::Navigation) {
                fasticc::AppendDiagnosticLogVerbose(L"COMPARE_NAVIGATION_FAILED",
                    L"hr=" + std::to_wstring(static_cast<long>(result->result)) + L" path=" + result->source.path);
                ShowToast(L"图片加载失败，当前窗格已保留，可继续切图", fasticc::UiToastKind::WarningOrError);
            } else if (reason == CompareLoadReason::FormatSwitch) {
                ShowToast(L"同组图片加载失败，已保留当前窗格", fasticc::UiToastKind::WarningOrError);
            } else {
                fasticc::AppendDiagnosticLogVerbose(L"COMPARE_LOAD_FAILED",
                    L"hr=" + std::to_wstring(static_cast<long>(result->result)) + L" path=" + result->source.path);
                const std::wstring name = result->source.kind == ImageLoadSourceKind::File
                    ? std::filesystem::path(result->source.path).filename().wstring() : L"剪贴板图片";
                ShowToast(L"无法解码「" + name + L"」，请检查文件是否完整且可读取", fasticc::UiToastKind::WarningOrError);
            }
            return;
        }
        const CompareRole role = static_cast<CompareRole>(roleIndex);
        EnsureRenderTarget();
        ID2D1Bitmap* replacementBitmap = nullptr;
        D2dTiledPresentation replacementTiledPresentation;
        const auto uploadStarted = fasticc::QueryPerformanceTicks();
        const HRESULT bitmapHr = PrepareD2dPresentation(
            result->image, &replacementBitmap, replacementTiledPresentation);
        if (fasticc::VerboseDiagnosticsEnabled()) {
            fasticc::AppendDiagnosticLogVerbose(L"COMPARE_LOAD_UPLOAD",
                L"role=" + std::to_wstring(roleIndex) +
                L" begin=" + std::to_wstring(uploadStarted) +
                L" end=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
                L" width=" + std::to_wstring(result->image->width) +
                L" height=" + std::to_wstring(result->image->height) + L" path=" + result->path);
        }
        if (FAILED(bitmapHr) || !replacementBitmap) {
            SafeRelease(replacementBitmap);
            if (reason == CompareLoadReason::Navigation && result->source.kind == ImageLoadSourceKind::File) {
                compareSession_.SetFailedNavigationPath(roleIndex, result->source.path);
            }
            if (compareSession_.FamilyNavigationPlan().active) {
                AdvanceCompareFamilyNavigation(role, false, result->source);
            }
            if (result->loadReason == static_cast<std::uint8_t>(CompareLoadReason::Navigation) &&
                compareNavigationFeedbackRoleIndex_ == static_cast<int>(roleIndex)) {
                navigationAwaitingNewFrame_ = false;
                RefreshUiFeedbackTicker();
            }
            const bool initialPopulateFailure = compareSession_.InitialPopulatePending() &&
                roleIndex == CompareRoleIndex(CompareRole::Compare1);
            if (initialPopulateFailure) RollbackInitialCompareSession();
            const int failedPane = ComparePaneForRole(static_cast<CompareRole>(roleIndex));
            if (failedPane >= 0) FinalizeCompareThumbnailBrowserCloseIfReady(failedPane, true);
            if (result->loadReason == static_cast<std::uint8_t>(CompareLoadReason::Exclusion)) {
                if (result->source.kind == ImageLoadSourceKind::File) compareSession_.ExcludeCandidate(result->source.path);
                ContinueCompareExclusionReplacement(role, failedPane);
                return;
            }
            if (reason == CompareLoadReason::Navigation) {
                ShowToast(L"图片无法显示，当前窗格已保留，可继续切图", fasticc::UiToastKind::WarningOrError);
            } else if (reason == CompareLoadReason::FormatSwitch) {
                ShowToast(L"同组图片无法显示，已保留当前窗格", fasticc::UiToastKind::WarningOrError);
            } else {
                ShowCenteredMessageBox(hwnd_, L"对比图片太大或无法创建显示纹理。", L"Qiewer", MB_OK | MB_ICONWARNING);
            }
            return;
        }

        // Commit only after both decode and GPU bitmap creation succeeded. A failed
        // replacement must leave the previous pane (especially Original) intact.
        compareCmykProof_[roleIndex] = {};
        ReleaseComparePanePresentation(roleIndex);
        SafeRelease(compareSession_.InteractiveProxyBitmap()[roleIndex]);
        compareSession_.ClearInteractiveProxyImage(roleIndex);
        compareSession_.PaneBitmap()[roleIndex] = replacementBitmap;
        compareTiledPresentation_[roleIndex] = std::move(replacementTiledPresentation);
        if (result->image->displayProxy || result->image->fromRawPreview) {
            compareSession_.SetInteractiveProxyImage(roleIndex, result->image);
            compareSession_.InteractiveProxyBitmap()[roleIndex] = replacementBitmap;
            compareSession_.InteractiveProxyBitmap()[roleIndex]->AddRef();
        }
        FileIdentityRecord paneIdentity{};
        if (result->source.kind == ImageLoadSourceKind::File) {
            paneIdentity = result->identity.valid
                ? result->identity : CachedFolderIdentity(result->source.path);
        }
        compareSession_.CommitLoadedPane(roleIndex, result->image, result->source, paneIdentity);
        if (compareSession_.SyncOperations() || compareSession_.Layout() == CompareLayout::SingleFlip) {
            const auto visible = CompareVisibleStorageIndices();
            const std::size_t preferredPeer = (compareSession_.ActivePane() >= 0 &&
                compareSession_.ActivePane() < ComparePaneCount())
                ? CompareStorageIndexForPane(compareSession_.ActivePane())
                : CompareRoleIndex(CompareRole::Original);
            compareSession_.SyncPaneViewFromPeer(roleIndex, visible.first, visible.second, preferredPeer);
        }
        ReplayPendingCompareWheelEvents(
            ComparePaneForRole(role), pendingWheelEvents,
            compareSession_.SyncOperations() || compareSession_.Layout() == CompareLayout::SingleFlip);
        if (result->source.kind == ImageLoadSourceKind::File && paneIdentity.valid) {
            compareSession_.StoreSessionImage(result->source.path, result->image, paneIdentity);
            TrimCompareSessionCache();
        }
        if (role == CompareRole::Original &&
            result->source.kind == ImageLoadSourceKind::File && !result->source.path.empty()) {
            for (std::size_t i = 0u; i < files_.size(); ++i) {
                if (SamePath(files_[i], result->source.path)) {
                    // The browse cursor follows what pane A actually committed,
                    // never a merely requested or failed replacement.
                    currentIndex_ = i;
                    break;
                }
            }
        }
        // Pane replacement itself is intentionally instantaneous. Compare browsing
        // uses the same orange metadata-band feedback as normal browsing; moving or
        // fading the photo made the content appear to jump relative to the other pane.
        if (result->loadReason == static_cast<std::uint8_t>(CompareLoadReason::Navigation) &&
            compareNavigationFeedbackRoleIndex_ == static_cast<int>(roleIndex)) {
            navigationAwaitingNewFrame_ = false;
            compareNavigationDrawMetricPending_[roleIndex] = true;
            RefreshUiFeedbackTicker();
        }
        // Replacing a pane must not discard the synchronized viewport. CommitLoadedPane
        // preserves the synchronized transform, while an unsynchronized pane resets to Fit.
        const int pane = ComparePaneForRole(role);
        if (pane >= 0) {
            if (result->dropFeedback) StartCompareDropFeedback(pane);
        }
        if (role == CompareRole::Compare1 && compareSession_.InitialPopulatePending()) {
            compareSession_.SetInitialPopulatePending(false);
        }
        if (edgeInitialDrop) {
            edgeCompareInitialDropPending_ = false;
            BeginEdgeCompareIncomingFade(role);
        }
        if (compareSession_.FamilyNavigationPlan().active) {
            AdvanceCompareFamilyNavigation(role, true, result->source);
        }
        if (result->loadReason == static_cast<std::uint8_t>(CompareLoadReason::Exclusion)) {
            ShowToast(L"已排除当前照片并补入候补", fasticc::UiToastKind::ActionSuccess);
        }
        ScheduleNextCompareNativeWarmup();
        if (result->source.kind == ImageLoadSourceKind::File && !result->source.path.empty()) {
            const std::wstring originalPath = CompareRoleNewestFilePath(CompareRole::Original);
            if (role == CompareRole::Original && compareSession_.PrefixRuleActive()) {
                ActivatePrefixCompareRule(result->source.path);
            } else if (!compareSession_.PrefixRuleActive() && !originalPath.empty() &&
                       !SamePath(originalPath, result->source.path) &&
                       fasticc::SameCompareFamily(
                           fasticc::DescribeCompareFamilyPath(originalPath),
                           fasticc::DescribeCompareFamilyPath(result->source.path))) {
                // Any explicit/manual same-family comparison is enough to expose the
                // version display. This keeps edge-drop, pane picker and OLE drop
                // consistent with startup/shell-created version comparisons.
                ActivatePrefixCompareRule(originalPath);
            }
        }
        RefreshCompareInspectionStateAfterMutation();
        if (pane >= 0) FinalizeCompareThumbnailBrowserCloseIfReady(pane, false);
        UpdateToolbarState();
        if (role == CompareRole::Original) UpdateTitle();
        if (colorSamplerActive_ || compareDifferencePreviewActive_) InvalidateVisibleComparePanes();
        else if (pane >= 0) InvalidateComparePane(pane);
        if (pane >= 0) InvalidateSiblingCompareThumbnailBrowsers(pane);
        if (CompareCandidateStripVisible() && !compareCandidateStripCollapsed_) {
            InvalidateCompareCandidateStripVisuals();
        }
    }

    void SettleCompareUpgradeDeliveryFailures(bool closing = false) {
        bool settledAny = false;
        for (std::size_t index = 0u; index < 4u; ++index) {
            if (!compareSession_.SettleUpgradeDeliveryFailure(index)) continue;
            settledAny = true;
            if (!closing && !shuttingDown_.load(std::memory_order_acquire)) {
                const int pane = ComparePaneForRole(static_cast<CompareRole>(index));
                if (pane >= 0) FinalizeCompareThumbnailBrowserCloseIfReady(pane);
            }
        }
        if (settledAny && !closing && !shuttingDown_.load(std::memory_order_acquire)) {
            ScheduleNextCompareNativeWarmup();
        }
    }

    void QueueComparePaneUpgrade(int pane, UINT maximumEdge) {
        if (shuttingDown_.load(std::memory_order_acquire)) return;
        if (!IsCompareVisualMode() || pane < 0 || pane >= ComparePaneCount()) return;
        const std::size_t index = CompareStorageIndexForPane(pane);
        const auto& image = compareSession_.PaneImage()[index];
        const std::wstring path = compareSession_.PanePath()[index];
        const ImageLoadSourceKind sourceKind = compareSession_.PaneSourceKind()[index];
        const auto clipboardBytes = compareSession_.PaneClipboardBytes()[index];
        if (!image || !image->displayProxy) return;
        if (sourceKind == ImageLoadSourceKind::File && path.empty()) return;
        if (sourceKind == ImageLoadSourceKind::Clipboard && (!clipboardBytes || clipboardBytes->empty())) return;
        if (!ArmOwnerCompletionTimer()) {
            FailCompareNativePresentation(index, pane, E_FAIL);
            return;
        }
        // pending means "not yet dispatched", not "retry until success". Consume
        // it before spawning the worker so layout/paint/timer paths cannot queue
        // the same source-resolution decode again while this request is running.
        const std::wstring profile = monitorProfilePath_;
        const FileIdentityRecord expectedIdentity = sourceKind == ImageLoadSourceKind::File
            ? compareSession_.PaneIdentity()[index] : FileIdentityRecord{};
        const std::wstring sourceIdentity = sourceKind == ImageLoadSourceKind::File
            ? ToLower(std::filesystem::path(path).lexically_normal().wstring())
            : L"#clipboard-detail:" + std::to_wstring(compareSession_.UpgradeGenerationValue(index) + 1u);
        const fasticc::CompareUpgradeStart upgradeStart =
            compareSession_.BeginUpgradeRequest(index, sourceIdentity);
        const std::uint64_t generation = upgradeStart.generation;
        const fasticc::UiAsyncTicket ticket = upgradeStart.ticket;
        ReapCompareUpgradeThreads();
        try {
            auto pending = std::make_unique<CompareAsyncResult>();
            CompareUpgradeThreadEntry entry;
            entry.roleIndex = index;
            entry.worker = std::thread(
                [this, generation, index, path, profile, maximumEdge, sourceKind, clipboardBytes, ticket, expectedIdentity,
                 result = std::move(pending)]() mutable {
                    fasticc::PrepareCurrentThreadCrashDiagnostics();
                    fasticc::ScopedTaskPriority priority(fasticc::TaskPriority::Interactive);
                    HRESULT com = E_FAIL;
                    IWICImagingFactory* factory = nullptr;
                    const auto cancelled = [this, generation, index, ticket]() {
                        return shuttingDown_.load() || index >= 4u ||
                            !compareSession_.IsUpgradeGenerationCurrent(index, generation) ||
                            ticket.cancellation.IsCancelled();
                    };
                    try {
                        result->generation = generation;
                        result->path = path;
                        result->roleIndex = static_cast<int>(index);
                        result->fullResolution = maximumEdge == 0u;
                        result->source.kind = sourceKind;
                        result->source.path = path;
                        result->source.encodedBytes = clipboardBytes;
                        result->ticket = ticket;
                        auto heavyOperationLock = AcquireHeavyOperation(fasticc::HeavyAdmissionLane::CompareDetail, cancelled);
                        if (!heavyOperationLock.owns_lock()) {
                            if (!cancelled()) compareSession_.RecordUpgradeDeliveryFailure(index, ticket);
                            return;
                        }
                        if (cancelled()) return;
                        MarkControlledHeavyBusiness(fasticc::HeavyAdmissionLane::CompareDetail, true);
                        com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                        result->result = CoCreateInstance(
                            CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                            IID_PPV_ARGS(&factory));
                        if (SUCCEEDED(result->result) && factory && !cancelled()) {
                            if (sourceKind == ImageLoadSourceKind::File) {
                                const FileIdentityRecord before = QueryFileIdentity(
                                    path, fasticc::FileIdentityQuerySite::DecodeBefore);
                                if (!before.valid || (expectedIdentity.valid &&
                                    !SameFileIdentity(before, expectedIdentity))) {
                                    result->identity = before;
                                    result->result = HRESULT_FROM_WIN32(ERROR_RETRY);
                                } else {
                                    result->result = DecodeComparePath(
                                        factory, path, profile, result->image, maximumEdge, cancelled);
                                    const FileIdentityRecord after = cancelled()
                                        ? FileIdentityRecord{} : QueryFileIdentity(
                                            path, fasticc::FileIdentityQuerySite::DecodeAfter);
                                    result->identity = after.valid ? after : before;
                                    if (SUCCEEDED(result->result) && (!after.valid ||
                                        !SameFileIdentity(before, after) ||
                                        (expectedIdentity.valid && !SameFileIdentity(expectedIdentity, after)))) {
                                        result->image.reset();
                                        result->result = HRESULT_FROM_WIN32(ERROR_RETRY);
                                    }
                                }
                            } else {
                                result->result = DecodeWithWicMemory(
                                    factory, *clipboardBytes, profile, false,
                                    result->image, maximumEdge, false, cancelled);
                            }
                        }
                    } catch (...) {
                        result->result = E_FAIL;
                        result->image.reset();
                        fasticc::AppendDiagnosticLog(
                            L"COMPARE_UPGRADE",
                            L"detail worker exception; keeping previous proxy path=" + path);
                    }
                    ClearWorkerColorContextCache();
                    SafeRelease(factory);
                    if (SUCCEEDED(com)) CoUninitialize();
                    if (!cancelled() && compareSession_.DeliverUpgradeIfCurrent(
                            index, generation, ticket, [this, &result]() {
                                return !(ControlledGuiValidationMode() &&
                                    GetEnvironmentVariableW(L"QIEWER_TEST_FAIL_COMPARE_UPGRADE_POST", nullptr, 0u) != 0u) &&
                                    hwnd_ && IsWindow(hwnd_) && PostMessageW(
                                    hwnd_, kMessageCompareDetailReady, 0,
                                    reinterpret_cast<LPARAM>(result.get()));
                            })) result.release();
                    else if (!cancelled()) compareSession_.RecordUpgradeDeliveryFailure(index, ticket);
                });
            compareSession_.UpgradeThreads().push_back(std::move(entry));
            compareSession_.SetUpgradeState(index, fasticc::CompareUpgradeState::Decoding);
        } catch (...) {
            compareSession_.InvalidateUpgrade(index);
            FailCompareNativePresentation(index, pane, E_FAIL);
            if (!OwnerCompletionTransportActive()) StopOwnerCompletionTimer();
        }
    }


    void MaybeUpgradeComparePane(int pane) {
        if (!IsCompareVisualMode() || pane < 0 || pane >= ComparePaneCount()) return;
        if (windowMinimized_ || compareSession_.Panning() || imageCache_.IsViewportPrefetchPaused()) return;
        const std::size_t index = CompareStorageIndexForPane(pane);
        const auto& image = compareSession_.PaneImage()[index];
        if (!image) return;
        if (!image->displayProxy && !image->fromRawPreview) {
            compareSession_.SetUpgradeState(index, fasticc::CompareUpgradeState::Ready);
            return;
        }
        if (compareSession_.QualityIntent()[index] == fasticc::CompareQualityIntent::ProxyAcceptable ||
            compareSession_.UpgradeState()[index] == fasticc::CompareUpgradeState::Failed) return;
        if (image->fromRawPreview && RawFullDecodeKnownUnavailable(compareSession_.PanePath()[index])) {
            compareSession_.SetActualSizePending(index, false);
            compareSession_.SetUpgradeState(index, fasticc::CompareUpgradeState::Failed);
            return;
        }
        if (PresentCachedCompareNative(pane)) return;
        if (compareNativeUpload_ || compareSession_.AnyUpgradeInFlight() ||
            compareSession_.UpgradeState()[index] == fasticc::CompareUpgradeState::Failed) return;
        if (!NativeDecodeAdmissionAvailable(compareSession_.PanePath()[index], image)) {
            // Keep intent intact. A later memory-pressure change or explicit 100%
            // request can retry admission without losing the desired quality state.
            compareSession_.SetUpgradeState(index, fasticc::CompareUpgradeState::Idle);
            return;
        }
        QueueComparePaneUpgrade(pane, 0u);
    }

    void HandleCompareDetailReady(CompareAsyncResult* rawResult) {
        std::unique_ptr<CompareAsyncResult> result(rawResult);
        if (!result || !IsCompareVisualMode() || result->roleIndex < 0 || result->roleIndex >= 4) return;
        const std::size_t index = static_cast<std::size_t>(result->roleIndex);
        const bool sameSource = result->source.kind == ImageLoadSourceKind::Clipboard
            ? (compareSession_.PaneSourceKind()[index] == ImageLoadSourceKind::Clipboard &&
                result->source.encodedBytes &&
                result->source.encodedBytes == compareSession_.PaneClipboardBytes()[index])
            : SamePath(result->path, compareSession_.PanePath()[index]);
        if (!compareSession_.CanCommitUpgrade(index, result->generation, result->ticket) || !sameSource) return;

        const CompareRole role = static_cast<CompareRole>(index);
        const int pane = ComparePaneForRole(role);
        if (FAILED(result->result) || !result->image) {
            const bool identityChanged = result->source.kind == ImageLoadSourceKind::File &&
                result->result == HRESULT_FROM_WIN32(ERROR_RETRY) && result->identity.valid &&
                (!compareSession_.PaneIdentity()[index].valid ||
                 !SameFileIdentity(compareSession_.PaneIdentity()[index], result->identity));
            if (identityChanged && !result->path.empty()) {
                // The file changed while Full was being produced. Reject the stale
                // pixels and refresh this pane through the normal proxy-first load
                // path; a stable replacement can then re-enter Native warm-up.
                compareSession_.SetUpgradeState(index, fasticc::CompareUpgradeState::Idle);
                compareSession_.SetActualSizePending(index, false);
                StartCompareLoadForRole(
                    FileImageLoadSource(result->path), static_cast<CompareRole>(index),
                    CompareLoadReason::ManualOpen);
                return;
            }
            compareSession_.SetUpgradeState(index, fasticc::CompareUpgradeState::Failed);
            compareSession_.SetActualSizePending(index, false);
            ScheduleNextCompareNativeWarmup();
            return;
        }

        if (result->source.kind == ImageLoadSourceKind::File) {
            const FileIdentityRecord paneIdentity = compareSession_.PaneIdentity()[index];
            if (!result->identity.valid || (paneIdentity.valid && !SameFileIdentity(paneIdentity, result->identity))) {
                compareSession_.SetUpgradeState(index, fasticc::CompareUpgradeState::Failed);
                compareSession_.SetActualSizePending(index, false);
                ScheduleNextCompareNativeWarmup();
                return;
            }
        }
        const auto& current = compareSession_.PaneImage()[index];
        if (current && current->IsAnimated() && (!result->image->IsAnimated() || result->image->displayProxy)) {
            compareSession_.SetUpgradeState(index, fasticc::CompareUpgradeState::Failed);
            compareSession_.SetActualSizePending(index, false);
            ScheduleNextCompareNativeWarmup();
            return;
        }
        if (result->source.kind == ImageLoadSourceKind::File) {
            compareSession_.StoreSessionImage(result->path, result->image, result->identity);
            TrimCompareSessionCache();
        }

        // Decode completion and presentation are separate. Retain the Native result
        // even if the user is mid-gesture; the settle timer performs the atomic
        // bitmap swap later without repeating decode work.
        compareSession_.SetReadyNativeImage(index, result->image, result->identity, result->ticket);
        compareSession_.SetUpgradeState(index, fasticc::CompareUpgradeState::Ready);
        if (pane >= 0 && !windowMinimized_ && !compareSession_.Panning() &&
            !imageCache_.IsViewportPrefetchPaused()) {
            (void)PresentCachedCompareNative(pane);
        }
        ScheduleNextCompareNativeWarmup();
    }

    bool HeavyImageOperationWithinBudget(
        UINT width, UINT height, double workingPlanes, std::wstring* reason = nullptr) const noexcept {
        if (reason) reason->clear();
        if (width == 0u || height == 0u || !(workingPlanes > 0.0)) return false;
        const long double pixelBytes = static_cast<long double>(width) * height * 4.0L;
        const long double required = pixelBytes * workingPlanes + 128.0L * 1024.0L * 1024.0L;
        if (required > 6.0L * 1024.0L * 1024.0L * 1024.0L) {
            if (reason) *reason = L"图片尺寸过大，完整质量处理预计需要超过 6 GB 工作内存。";
            return false;
        }
        MEMORYSTATUSEX status{};
        status.dwLength = sizeof(status);
        if (GlobalMemoryStatusEx(&status) && status.ullAvailPhys > 0u) {
            const long double safeBudget = std::max<long double>(
                512.0L * 1024.0L * 1024.0L,
                static_cast<long double>(status.ullAvailPhys) * 0.68L);
            if (required > safeBudget) {
                if (reason) {
                    const auto requiredMiB = static_cast<unsigned long long>(required / (1024.0L * 1024.0L));
                    const auto availableMiB = static_cast<unsigned long long>(status.ullAvailPhys / (1024ull * 1024ull));
                    *reason = L"当前可用内存不足以安全完成完整质量处理。预计需要约 " +
                        std::to_wstring(requiredMiB) + L" MB，可用约 " +
                        std::to_wstring(availableMiB) + L" MB。";
                }
                return false;
            }
        }
        return true;
    }

    std::pair<UINT, UINT> SourceDimensionsForImage(const DecodedImage& image) const noexcept {
        return {image.sourceWidth == 0u ? image.width : image.sourceWidth,
            image.sourceHeight == 0u ? image.height : image.sourceHeight};
    }

    std::pair<UINT, UINT> ResolveDisplayedOutputDimensions() const noexcept {
        if (!currentImage_) return {0u, 0u};
        const auto source = editWorkspaceRuntime_.RecipeSourceImage()
            ? SourceDimensionsForImage(*editWorkspaceRuntime_.RecipeSourceImage())
            : SourceDimensionsForImage(*currentImage_);
        if (editWorkspaceRuntime_.RecipeSourceImage() && !editWorkspaceRuntime_.Recipe().Empty()) {
            const fasticc::RecipeDimensions output = fasticc::ResolveEditRecipeDimensions(
                source.first, source.second, editWorkspaceRuntime_.Recipe());
            if (output.width > 0u && output.height > 0u) {
                return {output.width, output.height};
            }
        }
        if (currentImage_->outputWidth > 0u && currentImage_->outputHeight > 0u) {
            return {currentImage_->outputWidth, currentImage_->outputHeight};
        }
        return source;
    }

    struct PngLosslessInfo {
        bool valid = false;
        bool customColorProfile = false;
        bool taggedSrgb = false;
        bool hasExifChunk = false;
        bool animated = false;
        bool hasPhysChunk = false;
        std::uint32_t physX = 0u;
        std::uint32_t physY = 0u;
        std::uint8_t physUnit = 0u;
        std::uint8_t bitDepth = 0u;
        std::uint8_t colorType = 0u;
    };

    static std::uint32_t ReadBigEndian32(const unsigned char* bytes) noexcept {
        return (static_cast<std::uint32_t>(bytes[0]) << 24u) |
            (static_cast<std::uint32_t>(bytes[1]) << 16u) |
            (static_cast<std::uint32_t>(bytes[2]) << 8u) |
            static_cast<std::uint32_t>(bytes[3]);
    }

    bool ReadPngLosslessInfo(const std::wstring& path, PngLosslessInfo& info) const {
        info = {};
        std::ifstream stream(std::filesystem::path(path), std::ios::binary);
        if (!stream) return false;
        unsigned char signature[8]{};
        stream.read(reinterpret_cast<char*>(signature), sizeof(signature));
        static constexpr unsigned char kPngSignature[8] = {137u, 80u, 78u, 71u, 13u, 10u, 26u, 10u};
        if (!stream || std::memcmp(signature, kPngSignature, sizeof(signature)) != 0) return false;
        bool sawIhdr = false;
        bool sawSrgb = false;
        bool sawGamma = false;
        bool sawChrm = false;
        bool sawIcc = false;
        bool sawIend = false;
        for (std::size_t chunkIndex = 0; chunkIndex < 100000u && stream; ++chunkIndex) {
            unsigned char header[8]{};
            stream.read(reinterpret_cast<char*>(header), sizeof(header));
            if (!stream) break;
            const std::uint32_t length = ReadBigEndian32(header);
            if (length > 256u * 1024u * 1024u) return false;
            const char type[5] = {static_cast<char>(header[4]), static_cast<char>(header[5]),
                static_cast<char>(header[6]), static_cast<char>(header[7]), 0};
            if (std::strcmp(type, "IHDR") == 0) {
                if (length != 13u) return false;
                unsigned char ihdr[13]{};
                stream.read(reinterpret_cast<char*>(ihdr), sizeof(ihdr));
                if (!stream) return false;
                info.bitDepth = ihdr[8];
                info.colorType = ihdr[9];
                sawIhdr = true;
                stream.seekg(4, std::ios::cur); // CRC
                continue;
            }
            if (std::strcmp(type, "iCCP") == 0) sawIcc = true;
            else if (std::strcmp(type, "sRGB") == 0) sawSrgb = true;
            else if (std::strcmp(type, "gAMA") == 0) sawGamma = true;
            else if (std::strcmp(type, "cHRM") == 0) sawChrm = true;
            else if (std::strcmp(type, "eXIf") == 0) info.hasExifChunk = true;
            else if (std::strcmp(type, "acTL") == 0) info.animated = true;
            else if (std::strcmp(type, "pHYs") == 0) {
                if (length != 9u) return false;
                unsigned char phys[9]{};
                stream.read(reinterpret_cast<char*>(phys), sizeof(phys));
                if (!stream) return false;
                info.hasPhysChunk = true;
                info.physX = ReadBigEndian32(phys);
                info.physY = ReadBigEndian32(phys + 4);
                info.physUnit = phys[8];
                stream.seekg(4, std::ios::cur); // CRC
                if (!stream) return false;
                continue;
            }
            const std::streamoff skip = static_cast<std::streamoff>(length) + 4; // payload + CRC
            stream.seekg(skip, std::ios::cur);
            if (!stream) return false;
            if (std::strcmp(type, "IEND") == 0) {
                sawIend = true;
                break;
            }
        }
        info.valid = sawIhdr && sawIend;
        info.taggedSrgb = sawSrgb;
        info.customColorProfile = sawIcc || ((sawGamma || sawChrm) && !sawSrgb);
        // This lightweight pass only feeds UI/semantic checks. The isolated PNG
        // worker performs the authoritative CRC/order/safe-to-copy validation
        // before any native re-encode is accepted.
        return info.valid;
    }

    // This wire record is deliberately POD.  The isolated PNG worker returns
    // the identity it read from its CREATE_NEW creator handle through an
    // inherited mapping; a FileIdentityRecord cannot cross that boundary
    // because it owns std::wstring state.
    struct PngWorkerIdentityWire {
        std::uint64_t fileSize = 0u;
        FILETIME lastWrite{};
        DWORD volumeSerialNumber = 0u;
        std::uint64_t fileIndex = 0u;
        std::int64_t changeTime = 0;
        std::uint32_t hasStableFileId = 0u;
        std::uint32_t hasChangeTime = 0u;
        std::uint32_t valid = 0u;
    };

    struct PngWorkerResultMapping {
        std::uint32_t magic = 0u;
        std::uint32_t version = 0u;
        volatile LONG completed = 0;
        LONG result = static_cast<LONG>(E_FAIL);
        PngWorkerIdentityWire outputIdentity{};
    };

    static constexpr std::uint32_t kPngWorkerResultMappingMagic = 0x504E4757u; // PNGW
    static constexpr std::uint32_t kPngWorkerResultMappingVersion = 1u;

    static PngWorkerIdentityWire ToPngWorkerIdentityWire(
        const FileIdentityRecord& identity) noexcept {
        PngWorkerIdentityWire wire{};
        wire.fileSize = identity.fileSize;
        wire.lastWrite = identity.lastWrite;
        wire.volumeSerialNumber = identity.volumeSerialNumber;
        wire.fileIndex = identity.fileIndex;
        wire.changeTime = identity.changeTime;
        wire.hasStableFileId = identity.hasStableFileId ? 1u : 0u;
        wire.hasChangeTime = identity.hasChangeTime ? 1u : 0u;
        wire.valid = identity.valid ? 1u : 0u;
        return wire;
    }

    static FileIdentityRecord FromPngWorkerIdentityWire(
        const PngWorkerIdentityWire& wire) noexcept {
        FileIdentityRecord identity{};
        identity.fileSize = wire.fileSize;
        identity.lastWrite = wire.lastWrite;
        identity.volumeSerialNumber = wire.volumeSerialNumber;
        identity.fileIndex = wire.fileIndex;
        identity.changeTime = wire.changeTime;
        identity.hasStableFileId = wire.hasStableFileId != 0u;
        identity.hasChangeTime = wire.hasChangeTime != 0u;
        identity.valid = wire.valid != 0u;
        return identity;
    }

    bool VerifyPngPixelsExact(
        const std::wstring& path,
        const DecodedImage& expected,
        IWICImagingFactory* factory,
        const std::function<bool()>& cancelled) const {
        if (!factory || expected.width == 0u || expected.height == 0u || expected.srgbPixels.empty()) return false;
        IWICBitmapDecoder* decoder = nullptr;
        IWICBitmapFrameDecode* frame = nullptr;
        IWICFormatConverter* converter = nullptr;
        HRESULT hr = factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
            WICDecodeMetadataCacheOnDemand, &decoder);
        if (SUCCEEDED(hr)) hr = decoder->GetFrame(0, &frame);
        UINT width = 0u, height = 0u;
        if (SUCCEEDED(hr)) hr = frame->GetSize(&width, &height);
        if (SUCCEEDED(hr) && (width != expected.width || height != expected.height)) hr = E_FAIL;
        if (SUCCEEDED(hr)) hr = factory->CreateFormatConverter(&converter);
        if (SUCCEEDED(hr)) {
            hr = converter->Initialize(frame, GUID_WICPixelFormat32bppPBGRA,
                WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom);
        }
        constexpr UINT kRowsPerChunk = 32u;
        std::vector<BYTE> rows;
        if (SUCCEEDED(hr)) {
            try {
                rows.resize(static_cast<std::size_t>(width) * kRowsPerChunk * 4u);
            } catch (...) {
                hr = E_OUTOFMEMORY;
            }
        }
        for (UINT y = 0u; SUCCEEDED(hr) && y < height; y += kRowsPerChunk) {
            if (cancelled && cancelled()) { hr = HRESULT_FROM_WIN32(ERROR_CANCELLED); break; }
            const UINT rowCount = std::min<UINT>(kRowsPerChunk, height - y);
            const UINT stride = width * 4u;
            const UINT bytes = stride * rowCount;
            WICRect rect{0, static_cast<INT>(y), static_cast<INT>(width), static_cast<INT>(rowCount)};
            hr = converter->CopyPixels(&rect, stride, bytes, rows.data());
            if (FAILED(hr)) break;
            const BYTE* source = expected.srgbPixels.data() + static_cast<std::size_t>(y) * stride;
            if (std::memcmp(rows.data(), source, bytes) != 0) hr = E_FAIL;
        }
        SafeRelease(converter);
        SafeRelease(frame);
        SafeRelease(decoder);
        return SUCCEEDED(hr);
    }

    bool VerifyPngAlphaExact(
        const std::wstring& path,
        const DecodedImage& expected,
        IWICImagingFactory* factory,
        const std::function<bool()>& cancelled) const {
        if (!factory || expected.width == 0u || expected.height == 0u || expected.srgbPixels.empty()) return false;
        IWICBitmapDecoder* decoder = nullptr;
        IWICBitmapFrameDecode* frame = nullptr;
        IWICFormatConverter* converter = nullptr;
        HRESULT hr = factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
            WICDecodeMetadataCacheOnDemand, &decoder);
        if (SUCCEEDED(hr)) hr = decoder->GetFrame(0, &frame);
        UINT width = 0u, height = 0u;
        if (SUCCEEDED(hr)) hr = frame->GetSize(&width, &height);
        if (SUCCEEDED(hr) && (width != expected.width || height != expected.height)) hr = E_FAIL;
        if (SUCCEEDED(hr)) hr = factory->CreateFormatConverter(&converter);
        if (SUCCEEDED(hr)) {
            hr = converter->Initialize(frame, GUID_WICPixelFormat32bppPBGRA,
                WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom);
        }
        constexpr UINT kRowsPerChunk = 32u;
        std::vector<BYTE> rows;
        if (SUCCEEDED(hr)) {
            try { rows.resize(static_cast<std::size_t>(width) * kRowsPerChunk * 4u); }
            catch (...) { hr = E_OUTOFMEMORY; }
        }
        for (UINT y = 0u; SUCCEEDED(hr) && y < height; y += kRowsPerChunk) {
            if (cancelled && cancelled()) { hr = HRESULT_FROM_WIN32(ERROR_CANCELLED); break; }
            const UINT rowCount = std::min<UINT>(kRowsPerChunk, height - y);
            const UINT stride = width * 4u;
            const UINT bytes = stride * rowCount;
            WICRect rect{0, static_cast<INT>(y), static_cast<INT>(width), static_cast<INT>(rowCount)};
            hr = converter->CopyPixels(&rect, stride, bytes, rows.data());
            if (FAILED(hr)) break;
            const BYTE* source = expected.srgbPixels.data() + static_cast<std::size_t>(y) * stride;
            const std::size_t pixels = static_cast<std::size_t>(width) * rowCount;
            for (std::size_t index = 0u; index < pixels; ++index) {
                if (rows[index * 4u + 3u] != source[index * 4u + 3u]) {
                    hr = E_FAIL;
                    break;
                }
            }
        }
        SafeRelease(converter);
        SafeRelease(frame);
        SafeRelease(decoder);
        return SUCCEEDED(hr);
    }

    bool EncodePerceptualPngCandidate(
        const std::wstring& outputPath,
        const DecodedImage& source,
        int quality,
        const std::wstring& metadataSource,
        IWICImagingFactory* factory,
        const std::function<bool()>& cancelled,
        fasticc::PngPerceptualStats* stats,
        std::uint64_t* fileBytes,
        unsigned int densityDpi = 0u,
        FileIdentityRecord* stagedIdentity = nullptr) {
        if (stagedIdentity) *stagedIdentity = {};
        FileIdentityRecord ownedIdentity{};
        if (!factory || outputPath.empty() || source.width == 0u || source.height == 0u) return false;
        if (cancelled && cancelled()) return false;
        DecodedImage quantized;
        fasticc::PngPerceptualStats localStats;
        if (!fasticc::ApplyPngPerceptualQuantization(
                source, quality, quantized, &localStats)) return false;
        const HRESULT hr = EncodeImageToFile(
            outputPath, GUID_ContainerFormatPng, quantized, 100,
            metadataSource, factory, false, densityDpi, &ownedIdentity);
        if (FAILED(hr) || (cancelled && cancelled())) {
            fasticc::FileCommitTransaction::DeleteOwnedFile(outputPath, ownedIdentity);
            return false;
        }
        const GUID expected = GUID_ContainerFormatPng;
        const bool requireAlpha = HasMeaningfulAlpha(source);
        if (!VerifySavedImageFile(outputPath, source.width, source.height,
                requireAlpha, &expected, factory) ||
            !VerifyPngAlphaExact(outputPath, quantized, factory, cancelled) ||
            (std::clamp(quality, 1, 100) == 100 &&
             !VerifyPngPixelsExact(outputPath, quantized, factory, cancelled))) {
            fasticc::FileCommitTransaction::DeleteOwnedFile(outputPath, ownedIdentity);
            return false;
        }
        const FileIdentityRecord identity = ownedIdentity;
        if (!identity.valid || identity.fileSize == 0u) {
            fasticc::FileCommitTransaction::DeleteOwnedFile(outputPath, ownedIdentity);
            return false;
        }
        if (stagedIdentity) *stagedIdentity = ownedIdentity;
        if (stats) *stats = localStats;
        if (fileBytes) *fileBytes = identity.fileSize;
        return true;
    }

    std::wstring CompressionFinalPath(const std::wstring& source, bool png) const {
        std::filesystem::path path(source);
        const std::wstring wanted = png ? L".png" : L".jpg";
        const std::wstring current = ToLower(path.extension().wstring());
        if ((png && current == L".png") || (!png && fasticc::IsJpegFamilyExtension(current))) {
            return source;
        }
        path.replace_extension(wanted);
        return path.wstring();
    }

    std::wstring CompressionCopyFinalPath(
        const std::wstring& source,
        const std::wstring& compressedPath) const {
        const std::filesystem::path sourcePath(source);
        const std::wstring extension = std::filesystem::path(compressedPath).extension().wstring();
        if (sourcePath.empty() || extension.empty()) return {};
        return BuildUniqueEditedPath(sourcePath.parent_path().wstring(), source, L"_compressed", extension.c_str());
    }

    static std::wstring CurrentExecutablePathForWorker() {
        std::vector<wchar_t> buffer(32768, L'\0');
        const DWORD length = GetModuleFileNameW(
            nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0u || length >= buffer.size()) return {};
        return std::wstring(buffer.data(), length);
    }

    static std::wstring QuoteWorkerArgument(const std::wstring& value) {
        // Windows filenames cannot contain a literal quote. Wrapping each path is
        // therefore sufficient and keeps spaces/Unicode intact for CreateProcess.
        return L"\"" + value + L"\"";
    }

    static HRESULT RunIsolatedPngReencode(
        const std::wstring& sourcePath,
        const std::wstring& outputPath,
        const std::function<bool()>& cancelled,
        FileIdentityRecord* outIdentity = nullptr) {
        if (outIdentity) *outIdentity = {};
        if (sourcePath.empty() || outputPath.empty()) return E_INVALIDARG;
        if (cancelled && cancelled()) return HRESULT_FROM_WIN32(ERROR_CANCELLED);

        constexpr ULONGLONG kPngWorkerTimeoutMs = 120000u;
        {
            HRESULT workerHr = E_FAIL;
            FileIdentityRecord mediaIdentity{};
            const auto mediaStatus = fasticc::ipc::mediaworker::MediaWorkerClient::Shared().ReencodePngLossless(
                sourcePath, outputPath, static_cast<int>(kPngWorkerTimeoutMs),
                workerHr, &mediaIdentity, cancelled);
            const bool fallbackToLegacy =
                mediaStatus == fasticc::ipc::mediaworker::CallStatus::Disabled ||
                (mediaStatus == fasticc::ipc::mediaworker::CallStatus::WorkerUnavailable &&
                 !fasticc::ipc::mediaworker::MediaWorkerClient::WorkerExecutableAvailable());
            if (!fallbackToLegacy) {
                if (SUCCEEDED(workerHr) && mediaStatus == fasticc::ipc::mediaworker::CallStatus::Success) {
                    if (outIdentity) *outIdentity = std::move(mediaIdentity);
                    return workerHr;
                }
                if (mediaStatus == fasticc::ipc::mediaworker::CallStatus::Cancelled) {
                    return HRESULT_FROM_WIN32(ERROR_CANCELLED);
                }
                if (mediaStatus == fasticc::ipc::mediaworker::CallStatus::Timeout) {
                    return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
                }
                return FAILED(workerHr) ? workerHr : E_FAIL;
            }
        }

        const std::wstring executable = CurrentExecutablePathForWorker();
        if (executable.empty()) return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);

        SECURITY_ATTRIBUTES mappingSecurity{};
        mappingSecurity.nLength = sizeof(mappingSecurity);
        mappingSecurity.bInheritHandle = TRUE;
        HANDLE resultMappingHandle = CreateFileMappingW(
            INVALID_HANDLE_VALUE, &mappingSecurity, PAGE_READWRITE, 0u,
            static_cast<DWORD>(sizeof(PngWorkerResultMapping)), nullptr);
        if (!resultMappingHandle) return HRESULT_FROM_WIN32(GetLastError());
        auto* resultMapping = static_cast<PngWorkerResultMapping*>(MapViewOfFile(
            resultMappingHandle, FILE_MAP_READ | FILE_MAP_WRITE, 0u, 0u,
            sizeof(PngWorkerResultMapping)));
        if (!resultMapping) {
            const HRESULT mapError = HRESULT_FROM_WIN32(GetLastError());
            CloseHandle(resultMappingHandle);
            return mapError;
        }
        *resultMapping = PngWorkerResultMapping{};
        resultMapping->magic = kPngWorkerResultMappingMagic;
        resultMapping->version = kPngWorkerResultMappingVersion;

        // Deliberately inherit only the result mapping. The child opens all
        // input/output paths itself and receives no parent file or process
        // handle that could become an accidental authority.
        HANDLE inheritedHandles[] = {resultMappingHandle};
        fasticc::ipc::BoundedProcessLaunchOptions launchOptions{};
        launchOptions.applicationPath = executable.c_str();
        launchOptions.commandLine =
            QuoteWorkerArgument(executable) +
            L" --qiewer-png-worker " +
            QuoteWorkerArgument(sourcePath) + L" " +
            QuoteWorkerArgument(outputPath) + L" " +
            std::to_wstring(reinterpret_cast<std::uintptr_t>(resultMappingHandle));
        launchOptions.inheritedHandles = inheritedHandles;
        launchOptions.inheritedHandleCount = std::size(inheritedHandles);
        launchOptions.priorityClass = BELOW_NORMAL_PRIORITY_CLASS;
        launchOptions.enableEcoQos = true;
        launchOptions.jobLimitFlags =
            JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
        launchOptions.activeProcessLimit = 1u;
        launchOptions.processMemoryLimitBytes = fasticc::ipc::kPngWorkerMemoryLimitBytes;
        launchOptions.requireJobObject = true;

        fasticc::ipc::BoundedProcessHandles launched{};
        DWORD launchError = ERROR_SUCCESS;
        if (!fasticc::ipc::LaunchBoundedChildProcess(launchOptions, launched, &launchError)) {
            const HRESULT processError = HRESULT_FROM_WIN32(
                launchError != ERROR_SUCCESS ? launchError : ERROR_GEN_FAILURE);
            UnmapViewOfFile(resultMapping);
            CloseHandle(resultMappingHandle);
            return processError;
        }

        HRESULT result = E_FAIL;
        const ULONGLONG workerStartTick = GetTickCount64();
        for (;;) {
            const DWORD wait = WaitForSingleObject(launched.process, 40u);
            if (wait == WAIT_OBJECT_0) {
                DWORD exitCode = 0u;
                if (GetExitCodeProcess(launched.process, &exitCode)) {
                    result = static_cast<HRESULT>(exitCode);
                } else {
                    result = HRESULT_FROM_WIN32(GetLastError());
                }
                break;
            }
            if (wait == WAIT_FAILED) {
                result = HRESULT_FROM_WIN32(GetLastError());
                break;
            }
            if (cancelled && cancelled()) {
                if (launched.job) TerminateJobObject(launched.job, static_cast<UINT>(ERROR_CANCELLED));
                else TerminateProcess(launched.process, static_cast<UINT>(ERROR_CANCELLED));
                WaitForSingleObject(launched.process, 1000u);
                result = HRESULT_FROM_WIN32(ERROR_CANCELLED);
                break;
            }
            if (GetTickCount64() - workerStartTick >= kPngWorkerTimeoutMs) {
                if (launched.job) TerminateJobObject(launched.job, static_cast<UINT>(ERROR_TIMEOUT));
                else TerminateProcess(launched.process, static_cast<UINT>(ERROR_TIMEOUT));
                WaitForSingleObject(launched.process, 1000u);
                result = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
                break;
            }
        }
        CloseHandle(launched.thread);
        CloseHandle(launched.process);
        if (launched.job) CloseHandle(launched.job);

        if (SUCCEEDED(result)) {
            const bool mappingComplete =
                resultMapping->magic == kPngWorkerResultMappingMagic &&
                resultMapping->version == kPngWorkerResultMappingVersion &&
                resultMapping->completed != 0;
            if (!mappingComplete) {
                result = E_FAIL;
            } else {
                result = static_cast<HRESULT>(resultMapping->result);
            }
        }
        if (SUCCEEDED(result)) {
            const FileIdentityRecord identity =
                FromPngWorkerIdentityWire(resultMapping->outputIdentity);
            if (!identity.valid || !identity.hasStableFileId || identity.fileSize == 0u) {
                result = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
            } else if (outIdentity) {
                *outIdentity = identity;
            }
        }
        if (FAILED(result) && outIdentity && outIdentity->valid) {
            // Only an identity already returned by the creator handle can
            // authorize cleanup after the child has exited.  Unknown paths
            // are intentionally left untouched for diagnosis.
            fasticc::FileCommitTransaction::DeleteOwnedFile(outputPath, *outIdentity);
            *outIdentity = {};
        }
        UnmapViewOfFile(resultMapping);
        CloseHandle(resultMappingHandle);
        return result;
    }

    static std::shared_ptr<DecodedImage> ResizeForCustomCompression(
        IWICImagingFactory* factory,
        const DecodedImage& source,
        UINT targetWidth,
        UINT targetHeight,
        const std::function<bool()>& cancelled) {
        if (!factory || source.width == 0u || source.height == 0u ||
            targetWidth == 0u || targetHeight == 0u || source.srgbPixels.empty()) return nullptr;
        if (targetWidth == source.width && targetHeight == source.height) {
            auto copy = std::make_shared<DecodedImage>();
            copy->width = source.width; copy->height = source.height;
            copy->sourceWidth = source.width; copy->sourceHeight = source.height;
            copy->srgbPixels = source.srgbPixels;
            return copy;
        }
        const std::uint64_t sourceStride64 = static_cast<std::uint64_t>(source.width) * 4ull;
        const std::uint64_t sourceBytes64 = sourceStride64 * source.height;
        if (sourceStride64 > UINT_MAX || sourceBytes64 > UINT_MAX || sourceBytes64 > source.srgbPixels.size()) return nullptr;
        IWICBitmap* bitmap = nullptr;
        IWICBitmapScaler* scaler = nullptr;
        HRESULT hr = factory->CreateBitmapFromMemory(
            source.width, source.height, GUID_WICPixelFormat32bppPBGRA,
            static_cast<UINT>(sourceStride64), static_cast<UINT>(sourceBytes64),
            const_cast<BYTE*>(source.srgbPixels.data()), &bitmap);
        if (SUCCEEDED(hr)) hr = factory->CreateBitmapScaler(&scaler);
        const WICBitmapInterpolationMode interpolation =
            (targetWidth > source.width || targetHeight > source.height)
                ? WICBitmapInterpolationModeCubic
                : WICBitmapInterpolationModeFant;
        if (SUCCEEDED(hr)) hr = scaler->Initialize(bitmap, targetWidth, targetHeight, interpolation);
        auto output = std::make_shared<DecodedImage>();
        output->width = targetWidth;
        output->height = targetHeight;
        output->sourceWidth = targetWidth;
        output->sourceHeight = targetHeight;
        if (SUCCEEDED(hr)) hr = CopyPixelsToVector(scaler, targetWidth, targetHeight, output->srgbPixels, cancelled);
        SafeRelease(scaler);
        SafeRelease(bitmap);
        if (FAILED(hr) || output->srgbPixels.empty()) return nullptr;
        return output;
    }


    void StartCompression() {
        const bool forceJpeg = forceQuickCompressionJpeg_;
        forceQuickCompressionJpeg_ = false;
        const std::wstring callerSource = CurrentSourcePath();
        const std::uint64_t callerGen = imageLoad_.CurrentGeneration();
        const std::uint64_t callerContentRev = contentMutationRevision_;
        const bool callerDirty = dirty_;
        const bool drained = DrainUndeliveredCompression();
        if (shuttingDown_.load(std::memory_order_acquire)) return;
        if (drained) {
            if (workspaceMode_ == WorkspaceMode::CompressionCompare) return;
            if (imageLoad_.CurrentGeneration() != callerGen ||
                contentMutationRevision_ != callerContentRev ||
                dirty_ != callerDirty ||
                !SamePath(CurrentSourcePath(), callerSource)) {
                ShowToast(L"当前图片状态已变化，请重试压缩");
                return;
            }
        }
        if (!IsCurrentImageReadyForEditing() || workspaceMode_ != WorkspaceMode::Normal || dirty_ ||
            IsRawExtension(CurrentSourcePath()) || IsCropMode() || compression_.busy) return;
        if (!CurrentOperationGate().CanReplaceSource().allowed) return;
        const std::wstring sourcePath = CurrentSourcePath();
        if (sourcePath.empty() || !currentImage_) return;
        const FileIdentityRecord identity = QueryFileIdentity(sourcePath);
        if (!identity.valid) {
            ShowCenteredMessageBox(hwnd_,
                L"无法确认原文件状态，压缩已取消。",
                L"Qiewer", MB_OK | MB_ICONWARNING);
            return;
        }
        const std::uint64_t sourceBytes = identity.fileSize;
        const std::wstring sourceExtension = ToLower(std::filesystem::path(sourcePath).extension().wstring());
        const bool sourceIsPng = sourceExtension == L".png";
        const bool sourceIsJpeg = fasticc::IsJpegFamilyExtension(sourceExtension);
        const int quickJpegQuality = std::clamp(settings_.quickJpegQuality, 1, 100);
        const int quickPngQuality = std::clamp(settings_.quickPngQuality, 1, 100);
        PngLosslessInfo sourcePngInfo;
        if (sourceExtension == L".apng") {
            ShowToast(L"当前文件是动画 PNG，暂不进行静态压缩");
            return;
        }
        if (sourceIsPng) {
            if (!ReadPngLosslessInfo(sourcePath, sourcePngInfo)) {
                ShowCenteredMessageBox(hwnd_, L"无法读取 PNG 文件结构，原文件未修改。",
                    L"Qiewer", MB_OK | MB_ICONWARNING);
                return;
            }
            if (sourcePngInfo.animated) {
                ShowToast(L"当前 PNG 包含动画数据，暂不进行静态压缩");
                return;
            }
        }
        // Only after animation safety has passed may the static compression
        // comparison begin. This prevents a brief/static transition for APNG.
        BeginCompressionCompareTransition(sourcePath, currentImage_, sourceBytes, true);
        compressionComparePreparationActive_ = true;
        bool png = sourceIsPng && !forceJpeg;
        if (!sourceIsPng && !sourceIsJpeg) {
            png = HasMeaningfulAlpha(*currentImage_);
            const std::wstring targetDescription = png
                ? (L"PNG Q" + std::to_wstring(quickPngQuality) + L"（保留透明）")
                : (L"JPEG Q" + std::to_wstring(quickJpegQuality) + L"（有损）");
            const std::wstring prompt = L"当前文件格式为 " + DisplayFormatName(sourcePath) +
                L"。\n\n“快速压缩”需要先转换为 " + targetDescription +
                L" 新文件。对比界面的按钮会说明如何处理原图。“创建副本”始终保留原图。";
            if (!ConfirmCompressionPrompt(hwnd_, prompt)) {
                ExitCompressionCompareTransition();
                return;
            }
        }
        const std::wstring finalPath = CompressionFinalPath(sourcePath, png);
        const std::wstring temporary = BuildSiblingTemporaryPath(sourcePath, png ? L".png" : L".jpg");
        const std::shared_ptr<DecodedImage> sourceProxy = currentImage_;
        const auto sourceDimensions = SourceDimensionsForImage(*sourceProxy);
        const UINT sourceLongEdge = std::max(sourceDimensions.first, sourceDimensions.second);
        // Compression comparison is a quality-inspection view. The normal 2560 px
        // interactive proxy is visibly too soft when the user zooms in, so use a
        // much larger matched proxy for both original and compressed panes.
        const UINT previewEdge = std::min<UINT>(std::max<UINT>(4096u, sourceLongEdge), 8192u);
        std::wstring budgetReason;
        const double compressionPlanes = (sourceIsPng && png) ? 1.5 :
            (IsPsdExtension(sourcePath) ? 6.0 : 4.5);
        if (!HeavyImageOperationWithinBudget(
                sourceDimensions.first, sourceDimensions.second, compressionPlanes, &budgetReason)) {
            ShowCenteredMessageBox(hwnd_, budgetReason.c_str(), L"Qiewer", MB_OK | MB_ICONWARNING);
            ExitCompressionCompareTransition();
            return;
        }
        // Compression changes storage, not photographic metadata. Always keep
        // descriptive metadata and color tagging regardless of the user's edit-save
        // metadata preference; otherwise a "lossless" PNG compression could become
        // smaller simply by silently stripping DPI/EXIF information.
        if (!ArmOwnerCompletionTimer()) {
            ExitCompressionCompareTransition();
            ShowToast(L"无法启动压缩结果通知", fasticc::UiToastKind::WarningOrError);
            return;
        }
        const std::wstring profile = monitorProfilePath_;
        const std::uint64_t generation = ++compressionGeneration_;
        compression_.Clear();
        compression_.sourcePath = sourcePath;
        compression_.sourceIdentity = identity;
        compression_.sourceBytes = sourceBytes;
        compression_.finalPath = finalPath;
        compressionPendingTemporaryPath_ = temporary;
        compression_.busy = true;
        BeginOverlayLease(fasticc::OverlayLeaseKind::UserExportAction, compressionGeneration_.load(), L"正在压缩并生成对比预览…");
        // The pane transition has already started before any conversion prompt.
        // Keep it intact and simply upgrade its byte metadata for the worker.
        compareSession_.SetPaneFileMetadata(0u, sourceBytes, true);
        compressionComparePreparationActive_ = false;
        UpdateToolbarState();
        ReapAuxiliaryThreads();
        try {
            auto pending = std::make_unique<CompressionAsyncResult>();
            auxiliaryThreads_.emplace_back(
                [this, generation, sourcePath, temporary, sourceProxy, sourceBytes, identity, png,
                 sourceIsPng, sourcePngInfo, quickJpegQuality, quickPngQuality, profile, previewEdge, sourceDimensions,
                 result = std::move(pending)]() mutable {
                    try {
                    fasticc::PrepareCurrentThreadCrashDiagnostics();
                    fasticc::ScopedTaskPriority priority(fasticc::TaskPriority::Background);
                    result->generation = generation;
                    result->sourcePath = sourcePath;
                    result->temporaryPath = temporary;
                    result->sourceBytes = sourceBytes;
                    result->sourceIdentity = identity;
                    result->png = png;
                    result->outputWidth = sourceDimensions.first;
                    result->outputHeight = sourceDimensions.second;
                    const auto cancelled = [this, generation]() {
                        return shuttingDown_.load() || compressionGeneration_.load() != generation;
                    };
                    auto heavyOperationLock = AcquireHeavyOperation(fasticc::HeavyAdmissionLane::Compression, cancelled);
                    if (heavyOperationLock.owns_lock() && !cancelled()) MarkControlledHeavyBusiness(fasticc::HeavyAdmissionLane::Compression, true);
                    const HRESULT com = heavyOperationLock.owns_lock() && !cancelled()
                        ? CoInitializeEx(nullptr, COINIT_MULTITHREADED) : HRESULT_FROM_WIN32(ERROR_CANCELLED);
                    IWICImagingFactory* factory = nullptr;
                    HRESULT hr = heavyOperationLock.owns_lock() && !cancelled() ? CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                        IID_PPV_ARGS(&factory)) : HRESULT_FROM_WIN32(ERROR_CANCELLED);
                    try {
                        std::shared_ptr<DecodedImage> encodeSource = sourceProxy;
                        const bool needsFullSource = sourceProxy &&
                            (sourceProxy->displayProxy || sourceDimensions.first > sourceProxy->width ||
                             sourceDimensions.second > sourceProxy->height);
                        if (cancelled()) {
                            result->error = L"操作已取消。";
                        } else if (!factory) {
                            result->error = L"无法初始化压缩解码器。";
                        } else if (needsFullSource) {
                            std::wstring memoryReason;
                            const double planes = IsPsdExtension(sourcePath) ? 6.0 : 4.5;
                            if (!HeavyImageOperationWithinBudget(
                                    sourceDimensions.first, sourceDimensions.second, planes, &memoryReason)) {
                                result->error = memoryReason;
                            } else {
                                std::shared_ptr<DecodedImage> fullSource;
                                const HRESULT decodeHr = DecodePath(factory, sourcePath, L"", fullSource,
                                    0u, false, false, cancelled);
                                if (FAILED(decodeHr) || !fullSource || fullSource->displayProxy) {
                                    result->error = L"无法取得完整分辨率源图，压缩已取消，原文件未修改。";
                                } else {
                                    // No monitor conversion is requested above, so a full source
                                    // carries only the authoritative sRGB plane.
                                    encodeSource = std::move(fullSource);
                                }
                            }
                        }

                        if (result->error.empty() && encodeSource && !cancelled()) {
                            if (png) {
                                fasticc::FileCommitTransaction::DeleteOwnedFile(temporary, result->stagedIdentity);
                                if (quickPngQuality == 100 && sourceIsPng) {
                                    hr = RunIsolatedPngReencode(sourcePath, temporary, cancelled, &result->stagedIdentity);
                                    if (FAILED(hr)) {
                                        if (hr == HRESULT_FROM_WIN32(ERROR_TIMEOUT)) {
                                            result->error = L"PNG 无损压缩超时，原文件未修改。";
                                        } else if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
                                            result->error = L"操作已取消。";
                                        } else if (hr == WINCODEC_ERR_UNSUPPORTEDOPERATION ||
                                                   hr == WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT) {
                                            result->noSavings = true;
                                            result->noSavingsReason =
                                                L"当前 PNG 的像素格式或特殊结构无法安全无损重写，已保留原图";
                                        } else {
                                            wchar_t code[24]{};
                                            swprintf_s(code, L"0x%08X", static_cast<unsigned int>(hr));
                                            result->error = L"PNG Q100 无损编码失败（" + std::wstring(code) +
                                                L"），原文件未修改。";
                                        }
                                    }
                                } else {
                                    fasticc::PngPerceptualStats pngStats;
                                    std::uint64_t pngBytes = 0u;
                                    if (!EncodePerceptualPngCandidate(
                                            temporary, *encodeSource, quickPngQuality, sourcePath, factory,
                                            cancelled, &pngStats, &pngBytes, 0u, &result->stagedIdentity)) {
                                        if (cancelled()) result->error = L"操作已取消。";
                                        else result->error = L"PNG 感知压缩失败，原文件未修改。";
                                    } else {
                                        result->compressedBytes = pngBytes;
                                    }
                                }
                                result->jpegQuality = 0;
                                result->pngQuality = quickPngQuality;
                            } else {
                                fasticc::FileCommitTransaction::DeleteOwnedFile(temporary, result->stagedIdentity);
                                fasticc::FastJpegEncodeOptions options;
                                options.quality = quickJpegQuality;
                                options.progressive = true;
                                options.optimizeHuffman = true;
                                options.chroma444 = false;
                                options.metadataSource = sourcePath;
                                std::wstring encodeError;
                                bool ok = fasticc::EncodeJpegFast(
                                    temporary, *encodeSource, options, cancelled, &encodeError, &result->stagedIdentity);
                                if (!ok && !cancelled()) {
                                    hr = EncodeImageToFile(temporary, GUID_ContainerFormatJpeg, *encodeSource,
                                        quickJpegQuality, sourcePath, factory, false, 0u, &result->stagedIdentity);
                                    ok = SUCCEEDED(hr);
                                }
                                if (!ok) {
                                    fasticc::FileCommitTransaction::DeleteOwnedFile(temporary, result->stagedIdentity);
                                    result->error = encodeError.empty()
                                        ? (L"JPEG 质量 " + std::to_wstring(quickJpegQuality) + L" 压缩失败。")
                                        : encodeError;
                                } else {
                                    result->jpegQuality = quickJpegQuality;
                                }
                            }

                            if (result->error.empty() && !result->noSavings && !cancelled()) {
                                const GUID expected = png ? GUID_ContainerFormatPng : GUID_ContainerFormatJpeg;
                                const UINT expectedWidth = sourceIsPng ? sourceDimensions.first : encodeSource->width;
                                const UINT expectedHeight = sourceIsPng ? sourceDimensions.second : encodeSource->height;
                                const bool requireAlpha = png && HasMeaningfulAlpha(*encodeSource);
                                const bool verifyNormalizedSrgb = !(png && quickPngQuality == 100 && sourceIsPng);
                                bool savedFileValid = VerifySavedImageFile(
                                    temporary, expectedWidth, expectedHeight,
                                    requireAlpha, &expected, factory, false, verifyNormalizedSrgb);
                                if (!savedFileValid && !png && !cancelled()) {
                                    // libjpeg is the fast path, but some real camera/editor
                                    // metadata combinations can produce a JPEG that WIC refuses
                                    // to reopen even though encoding itself reported success.
                                    // Retry through the existing WIC writer, then apply the same
                                    // decode/container/dimension validation before accepting it.
                                    fasticc::FileCommitTransaction::DeleteOwnedFile(temporary, result->stagedIdentity);
                                    hr = EncodeImageToFile(
                                        temporary, GUID_ContainerFormatJpeg, *encodeSource,
                                        quickJpegQuality, sourcePath, factory, false, 0u, &result->stagedIdentity);
                                    savedFileValid = SUCCEEDED(hr) && VerifySavedImageFile(
                                        temporary, expectedWidth, expectedHeight,
                                        false, &expected, factory);
                                }
                                if (!savedFileValid) {
                                    result->error = L"压缩文件校验失败，原文件未修改。";
                                } else if (png && quickPngQuality < 100 &&
                                           !VerifyPngAlphaExact(temporary, *encodeSource, factory, cancelled)) {
                                    result->error = L"PNG 压缩结果的 Alpha 与原图不一致，原文件未修改。";
                                } else if (png && quickPngQuality == 100 && !sourceIsPng &&
                                           !VerifyPngPixelsExact(temporary, *encodeSource, factory, cancelled)) {
                                    result->error = L"PNG Q100 未通过逐像素无损校验，原文件未修改。";
                                } else if (png && quickPngQuality == 100 && sourceIsPng) {
                                    PngLosslessInfo candidateInfo;
                                    if (!ReadPngLosslessInfo(temporary, candidateInfo) ||
                                        candidateInfo.bitDepth != sourcePngInfo.bitDepth ||
                                        candidateInfo.colorType != sourcePngInfo.colorType ||
                                        candidateInfo.taggedSrgb != sourcePngInfo.taggedSrgb ||
                                        candidateInfo.customColorProfile != sourcePngInfo.customColorProfile ||
                                        candidateInfo.hasExifChunk != sourcePngInfo.hasExifChunk ||
                                        candidateInfo.animated != sourcePngInfo.animated ||
                                        candidateInfo.hasPhysChunk != sourcePngInfo.hasPhysChunk ||
                                        candidateInfo.physX != sourcePngInfo.physX ||
                                        candidateInfo.physY != sourcePngInfo.physY ||
                                        candidateInfo.physUnit != sourcePngInfo.physUnit) {
                                        result->noSavings = true;
                                        result->noSavingsReason = L"PNG Q100 候选改变了像素格式或颜色/元数据解释，已保留原图";
                                    }
                                }
                            }
                        }

                        // Check the encoded file size before allocating an 8192 px
                        // comparison proxy. PNGs that are already as compact as the WIC
                        // encoder can make them should finish as a cheap successful no-op.
                        if (result->error.empty() && !result->noSavings && !cancelled()) {
                            const FileIdentityRecord compressed = QueryFileIdentity(temporary);
                            if (!compressed.valid) result->error = L"无法读取压缩后的文件大小。";
                            else result->compressedBytes = compressed.fileSize;
                        }
                        if (result->error.empty() && !result->noSavings && sourceBytes > 0u && result->compressedBytes >= sourceBytes) {
                            if (png) {
                                // A valid PNG that cannot be made smaller is a successful no-op,
                                // not an encoder failure. Keep the original and avoid a pointless
                                // comparison page.
                                result->noSavings = true;
                                result->noSavingsReason = L"当前图片已经接近最佳压缩状态，压缩结果未变小，已保留原图";
                            } else {
                                result->error = L"当前文件已经足够紧凑；重新压缩不会减小文件大小。";
                            }
                        }

                        const std::shared_ptr<DecodedImage> comparisonSource = encodeSource
                            ? encodeSource : sourceProxy;
                        if (png && sourceIsPng && result->error.empty() && !result->noSavings &&
                            comparisonSource && !cancelled()) {
                            result->sourcePreview = fasticc::BuildPreviewProxy(
                                *comparisonSource, previewEdge, cancelled, false);
                            if (!result->sourcePreview) result->sourcePreview = comparisonSource;
                        }

                        // For normal camera files (<= 8192 px long edge), reuse the
                        // authoritative full-resolution pixels that were already decoded
                        // for encoding instead of entropy-decoding the original a second
                        // time just to build the left comparison pane. BuildPreviewProxy
                        // is a straight copy at this size, so the left side remains the
                        // real original pixels rather than the 2560 px browsing proxy.
                        if ((!sourceIsPng || !png) && result->error.empty() && !result->noSavings && encodeSource && !cancelled() &&
                            !encodeSource->displayProxy &&
                            std::max(encodeSource->width, encodeSource->height) <= previewEdge) {
                            result->sourcePreview = fasticc::BuildPreviewProxy(
                                *encodeSource, previewEdge, cancelled, false);
                            if (result->sourcePreview) {
                                const HRESULT profileHr = ConvertSrgbPixelsForMonitor(
                                    factory,
                                    result->sourcePreview->width,
                                    result->sourcePreview->height,
                                    result->sourcePreview->srgbPixels,
                                    profile,
                                    result->sourcePreview->displayPixels);
                                if (FAILED(profileHr)) {
                                    result->sourcePreview->displayPixels =
                                        result->sourcePreview->srgbPixels;
                                }
                            }
                        }
                        encodeSource.reset();
                        if (result->error.empty() && !result->noSavings && !result->preview && !cancelled()) {
                            HRESULT sourcePreviewHr = S_OK;
                            // Images larger than the 8192 px inspection ceiling still
                            // use the same decoder scaling path on both sides.
                            if (!result->sourcePreview) {
                                sourcePreviewHr = DecodePath(
                                    factory, sourcePath, profile, result->sourcePreview,
                                    previewEdge, false, true, cancelled);
                            }
                            const HRESULT candidatePreviewHr = DecodePath(
                                factory, temporary, profile, result->preview,
                                previewEdge, false, true, cancelled);
                            if (FAILED(sourcePreviewHr) || !result->sourcePreview ||
                                FAILED(candidatePreviewHr) || !result->preview) {
                                result->error = L"压缩成功，但无法生成同分辨率对比预览。";
                            }
                        }
                    } catch (const std::bad_alloc&) {
                        result->error = L"内存不足，无法压缩当前图片。";
                    } catch (...) {
                        result->error = L"压缩过程中发生异常。";
                    }
                    if (result->error.empty() && !result->noSavings && !cancelled() &&
                        !SameFileIdentity(identity, QueryFileIdentity(sourcePath))) {
                        result->error = L"原文件在压缩过程中发生变化，本次结果已取消。";
                    }
                    if (!result->error.empty() || result->noSavings || cancelled()) fasticc::FileCommitTransaction::DeleteOwnedFile(temporary, result->stagedIdentity);
                    ClearWorkerColorContextCache();
                    SafeRelease(factory);
                    if (SUCCEEDED(com)) CoUninitialize();
                    const auto publication = ControlledN09AdmissionAllowed()
                        ? compressionMailbox_.PublishRetained(
                            std::move(result), [this](std::uintptr_t id) {
                                return ControlledN09PostAllowed() && hwnd_ && IsWindow(hwnd_) && PostMessageW(
                                    hwnd_, kMessageCompressionReady, 0, static_cast<LPARAM>(id));
                            })
                        : fasticc::UiPayloadMailbox<CompressionAsyncResult>::PublishResult{};
                    if (!publication.posted) {
                        if (publication.id == 0u && result) {
                            if (!result->temporaryPath.empty()) fasticc::FileCommitTransaction::DeleteOwnedFile(result->temporaryPath, result->stagedIdentity);
                            result.reset();
                        }
                        if (!SignalUiTerminalMessage(
                                kMessageCompressionTerminal,
                                static_cast<WPARAM>(generation),
                                static_cast<LPARAM>(publication.id)) &&
                            publication.id == 0u) {
                            compressionTerminalFallbackGeneration_.store(generation);
                        }
                    }
                    } catch (...) {
                        if (result && !result->temporaryPath.empty()) {
                            fasticc::FileCommitTransaction::DeleteOwnedFile(result->temporaryPath, result->stagedIdentity);
                        }
                        if (!shuttingDown_.load(std::memory_order_acquire) &&
                            compressionGeneration_.load(std::memory_order_acquire) == generation) {
                            if (!SignalUiTerminalMessage(
                                    kMessageCompressionTerminal,
                                    static_cast<WPARAM>(generation), 0)) {
                                compressionTerminalFallbackGeneration_.store(generation);
                            }
                        }
                    }
                });
        } catch (...) {
            ++compressionGeneration_;
            compression_.Clear();
            if (!compressionPendingTemporaryPath_.empty()) {
                compressionPendingTemporaryPath_.clear();
            }
            CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::UserExportAction);
            if (workspaceMode_ == WorkspaceMode::CompressionCompare) ExitCompressionCompareTransition();
            else UpdateToolbarState();
            if (!OwnerCompletionTransportActive()) StopOwnerCompletionTimer();
            ShowCenteredMessageBox(hwnd_, L"无法启动压缩后台任务。", L"Qiewer", MB_OK | MB_ICONERROR);
        }
    }

    struct CompressionPreviewUpload {
        struct Pane {
            Microsoft::WRL::ComPtr<ID2D1Bitmap> bitmap;
            D2dTiledPresentation tiles;
            std::vector<fasticc::TiledPresentationTile> layout;
            UINT rows = 0u;
        };
        std::unique_ptr<CompressionAsyncResult> result;
        std::array<Pane, 2> panes;
        ID2D1RenderTarget* target = nullptr;
        std::size_t nextPane = 0u;
    };

    void RetireCompressionPreviewUpload() noexcept {
        KillTimer(hwnd_, kCompressionPreviewUploadTimerId);
        compressionPreviewUpload_.reset();
    }

    void FailCompressionPreviewUpload() {
        CancelCompression();
        ShowToast(L"无法显示压缩对比，已保留原图", fasticc::UiToastKind::WarningOrError);
    }

    void FinishCompressionPreview(CompressionPreviewUpload upload) {
        auto& result = upload.result;
        if (!SamePath(result->sourcePath, CurrentSourcePath()) ||
            !SameFileIdentity(result->sourceIdentity, QueryFileIdentity(result->sourcePath)) ||
            !SameFileIdentity(result->stagedIdentity, QueryFileIdentity(result->temporaryPath))) {
            FailCompressionPreviewUpload();
            return;
        }
        compression_.busy = false;
        CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::UserExportAction);
        EnsureCompressionControls();
        // Custom mode compares the exact crop/resize baseline against the encoded
        // file, so the left pane has no meaningful on-disk byte size of its own.
        compareSession_.CommitPaneFilePreview(
            0u, result->sourcePath, result->sourcePreview, result->custom ? 0u : result->sourceBytes, !result->custom);
        compareSession_.CommitPaneFilePreview(
            1u, result->temporaryPath, result->preview, result->compressedBytes, true);
        for (std::size_t pane = 0u; pane < upload.panes.size(); ++pane) {
            ReleaseComparePanePresentation(pane);
            compareSession_.PaneBitmap()[pane] = upload.panes[pane].bitmap.Detach();
            compareTiledPresentation_[pane] = std::move(upload.panes[pane].tiles);
        }
        ResetCompareTransforms();
        if (!compareEnterVisualActive_) StartCompressionResultRevealAnimation();
        LayoutToolbarButtons();
        UpdateToolbarState();
        UpdateTitle();
        InvalidateRect(hwnd_, nullptr, FALSE);
        if (!result->qualityWarning.empty()) ShowToast(result->qualityWarning, fasticc::UiToastKind::WarningOrError);
        if (fasticc::VerboseDiagnosticsEnabled())
            fasticc::AppendDiagnosticLogVerbose(L"COMPRESSION_COMPARE", L"preview-ready path=" + result->sourcePath);
    }

    void StepCompressionPreviewUpload() {
        if (!compressionPreviewUpload_) return;
        auto& upload = *compressionPreviewUpload_;
        if (shuttingDown_.load() || workspaceMode_ != WorkspaceMode::CompressionCompare ||
            upload.result->generation != compressionGeneration_.load()) {
            RetireCompressionPreviewUpload();
            return;
        }
        if (upload.target != renderTarget_) {
            FailCompressionPreviewUpload();
            return;
        }
        if (windowMinimized_ || windowMoveSizeActive_ || compareSession_.Panning()) return;
        const auto started = fasticc::QueryPerformanceTicks();
        {
            fasticc::ScopedPerformanceStage timing(fasticc::PerformanceStage::D2dUpload,
                L"reason=compression-preview-turn");
            do {
                auto& pane = upload.panes[upload.nextPane];
                const auto& image = upload.nextPane == 0u ? *upload.result->sourcePreview : *upload.result->preview;
                bool complete = false;
                const HRESULT hr = AdvanceD2dPreviewUpload(image, pane.bitmap.Get(), pane.tiles,
                    pane.layout, pane.rows, complete);
                if (FAILED(hr)) {
                    FailCompressionPreviewUpload();
                    return;
                }
                if (complete) ++upload.nextPane;
            } while (upload.nextPane < upload.panes.size() && HasCooperativeUploadTurnBudget(started));
        }
        if (upload.nextPane == upload.panes.size()) {
            auto finished = std::move(upload);
            RetireCompressionPreviewUpload();
            FinishCompressionPreview(std::move(finished));
        }
    }

    void HandleCompressionReady(CompressionAsyncResult* rawResult) {
        std::unique_ptr<CompressionAsyncResult> result(rawResult);
        if (!result) return;
        const bool currentGeneration = result->generation == compressionGeneration_.load();
        if (currentGeneration) {
            std::uint64_t expectedFallback = result->generation;
            compressionTerminalFallbackGeneration_.compare_exchange_strong(expectedFallback, 0u);
        }
        const bool currentSource = SamePath(result->sourcePath, CurrentSourcePath());
        const bool sourceUnchanged =
            SameFileIdentity(result->sourceIdentity, QueryFileIdentity(result->sourcePath));
        if (!currentGeneration || !currentSource || !sourceUnchanged) {
            if (!result->temporaryPath.empty()) fasticc::FileCommitTransaction::DeleteOwnedFile(result->temporaryPath, result->stagedIdentity);
            if (currentGeneration) {
                if (!compressionPendingTemporaryPath_.empty()) {
                        compressionPendingTemporaryPath_.clear();
                }
                compression_.Clear();
                CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::UserExportAction);
                if (workspaceMode_ == WorkspaceMode::CompressionCompare) ExitCompressionCompareTransition();
                else { UpdateToolbarState(); InvalidateRect(hwnd_, nullptr, FALSE); }
                if (currentSource && !sourceUnchanged) {
                    ShowCenteredMessageBox(hwnd_,
                        L"原文件在压缩过程中发生变化，本次结果已取消。",
                        L"Qiewer", MB_OK | MB_ICONWARNING);
                }
            }
            return;
        }
        if (result->noSavings && result->error.empty()) {
            CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::UserExportAction);
            const std::wstring noSavingsReason = result->noSavingsReason.empty()
                ? L"无损压缩后未变小，已保留原图"
                : result->noSavingsReason;
            const bool offerJpeg = !result->custom && result->png &&
                HasExtension(result->sourcePath, {L".png"}) &&
                currentImage_ && !currentImage_->IsAnimated() &&
                !HasMeaningfulAlpha(*currentImage_);
            compression_.Clear();
            compressionPendingTemporaryPath_.clear();
            if (workspaceMode_ == WorkspaceMode::CompressionCompare) ExitCompressionCompareTransition();
            else { UpdateToolbarState(); InvalidateRect(hwnd_, nullptr, FALSE); }
            if (offerJpeg && ConfirmPngToJpegPrompt(
                    hwnd_, noSavingsReason, std::clamp(settings_.quickJpegQuality, 1, 100))) {
                forceQuickCompressionJpeg_ = true;
                StartCompression();
            } else if (!offerJpeg) {
                ShowToast(noSavingsReason);
            }
            return;
        }
        if (!result->error.empty() || !result->sourcePreview || !result->preview) {
            CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::UserExportAction);
            if (!result->temporaryPath.empty()) fasticc::FileCommitTransaction::DeleteOwnedFile(result->temporaryPath, result->stagedIdentity);
            compression_.Clear();
            compressionPendingTemporaryPath_.clear();
            if (workspaceMode_ == WorkspaceMode::CompressionCompare) ExitCompressionCompareTransition();
            else { UpdateToolbarState(); InvalidateRect(hwnd_, nullptr, FALSE); }
            const std::wstring message = result->error.empty() ? L"压缩失败，原文件未修改。" : result->error;
            ShowCenteredMessageBox(hwnd_, message.c_str(), L"Qiewer", MB_OK | MB_ICONWARNING);
            return;
        }
        compressionPendingTemporaryPath_.clear();
        compression_.temporaryPath = result->temporaryPath;
        compression_.sourceBytes = result->sourceBytes;
        compression_.sourceIdentity = result->sourceIdentity;
        compression_.stagedIdentity = result->stagedIdentity;
        compression_.candidateBytes = result->compressedBytes;
        compression_.jpegQuality = result->jpegQuality;
        compression_.pngQuality = result->pngQuality;
        compression_.pngColorCount = result->pngColorCount;
        compression_.outputWidth = result->outputWidth;
        compression_.outputHeight = result->outputHeight;
        compression_.custom = result->custom;
        ExitColorSamplerForExclusiveWorkspace();
        // The left pane was installed before the worker started so its enter
        // motion is never blocked by encoding. Keep that geometry alive; only
        // replace its preview baseline and fill the previously empty right pane.
        if (workspaceMode_ != WorkspaceMode::CompressionCompare) {
            BeginCompressionCompareTransition(result->sourcePath, result->sourcePreview,
                result->custom ? 0u : result->sourceBytes, !result->custom);
        }
        CompressionPreviewUpload upload;
        upload.result = std::move(result);
        if (FAILED(EnsureRenderTarget()) || !renderTarget_) {
            FailCompressionPreviewUpload();
            return;
        }
        upload.target = renderTarget_;
        const auto pixels = [](const auto& image) {
            return static_cast<std::uint64_t>(image->width) * image->height;
        };
        const bool cooperative = !blackWhitePreview_ &&
            std::max(pixels(upload.result->sourcePreview), pixels(upload.result->preview)) >= 2u * 1024u * 1024u;
        for (std::size_t index = 0u; index < upload.panes.size(); ++index) {
            auto& pane = upload.panes[index];
            const auto& image = index == 0u ? upload.result->sourcePreview : upload.result->preview;
            const auto& prepared = image->displayPixels.empty() ? image->srgbPixels : image->displayPixels;
            HRESULT hr = E_INVALIDARG;
            if (!cooperative) {
                hr = PrepareD2dPresentation(image, &pane.bitmap, pane.tiles);
            } else if (image->width && image->height && image->width <= UINT_MAX / 4u &&
                pixels(image) <= prepared.size() / 4u) {
                hr = RequiresTiledD2dPresentation(*image)
                    ? (PrepareCooperativeD2dTiles(image, pane.tiles, pane.layout, &pane.bitmap) ? S_OK : E_FAIL)
                    : CreateEmptyD2dUploadBitmap(*image, &pane.bitmap);
            }
            if (FAILED(hr) || !pane.bitmap) {
                FailCompressionPreviewUpload();
                return;
            }
        }
        if (!cooperative) {
            FinishCompressionPreview(std::move(upload));
            return;
        }
        if (SetTimer(hwnd_, kCompressionPreviewUploadTimerId, 0u, nullptr) == 0u) {
            FailCompressionPreviewUpload();
            return;
        }
        compressionPreviewUpload_.emplace(std::move(upload));
        // Drive cooperative upload through the UI feedback ticker as well so
        // 60 Hz overlay-lease paints cannot starve low-priority WM_TIMER ticks.
        RefreshUiFeedbackTicker();
        StepCompressionPreviewUpload();
    }

    void HandleCompressionTerminal(std::uint64_t generation) {
        if (generation != compressionGeneration_.load()) return;
        compressionTerminalFallbackGeneration_.compare_exchange_strong(generation, 0u);
        if (compressionPreviewUpload_) {
            FailCompressionPreviewUpload();
            return;
        }
        if (!compressionPendingTemporaryPath_.empty()) {
            compressionPendingTemporaryPath_.clear();
        }
        compression_.Clear();
        CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::UserExportAction);
        if (workspaceMode_ == WorkspaceMode::CompressionCompare) ExitCompressionCompareTransition();
        else UpdateToolbarState();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    void CancelCompression() {
        ++compressionGeneration_;
        heavyDiskIoMutex_.NotifyCancel();
        RetireCompressionPreviewUpload();
        CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::UserExportAction);
        if (!compressionPendingTemporaryPath_.empty()) {
            compressionPendingTemporaryPath_.clear();
        }
        if (!compression_.temporaryPath.empty()) fasticc::FileCommitTransaction::DeleteOwnedFile(compression_.temporaryPath, compression_.stagedIdentity);
        compression_.Clear();
        ExitCompressionCompareTransition();
    }

    void ConfirmCompression() {
        CommitCompressionResult(false);
    }

    void CreateCompressionCopy() {
        CommitCompressionResult(true);
    }

    void CommitCompressionResult(bool createCopy) {
        if (workspaceMode_ != WorkspaceMode::CompressionCompare || compression_.busy ||
            compression_.temporaryPath.empty() ||
            compression_.sourcePath.empty() || compression_.finalPath.empty()) return;
        const std::wstring source = compression_.sourcePath;
        const std::wstring temporary = compression_.temporaryPath;
        const std::wstring finalPath = createCopy
            ? CompressionCopyFinalPath(source, compression_.finalPath)
            : compression_.finalPath;
        if (finalPath.empty()) return;
        const FileIdentityRecord stagedIdentity = compression_.stagedIdentity;
        if (!SameFileIdentity(compression_.sourceIdentity, QueryFileIdentity(source))) {
            fasticc::FileCommitTransaction::DeleteOwnedFile(temporary, stagedIdentity);
            compression_.Clear();
            ClearComparePanes();
            SetWorkspaceMode(WorkspaceMode::Normal);
            LayoutToolbarButtons();
            UpdateToolbarState();
            InvalidateRect(hwnd_, nullptr, FALSE);
            ShowCenteredMessageBox(hwnd_,
                L"原文件在压缩过程中发生变化，本次结果已取消。",
                L"Qiewer", MB_OK | MB_ICONWARNING);
            return;
        }
        const std::shared_ptr<DecodedImage> preCommitImage = currentImage_;
        const FileIdentityRecord expectedSourceIdentity = compression_.sourceIdentity;
        const bool replaceSourceAfterFormatChange = !createCopy && CompressionSaveRequestsRecycle(source, finalPath);
        const bool canRecycleSource = replaceSourceAfterFormatChange &&
            fasticc::OperationGate::NativeRecycleAvailable();
        const bool requiresSourceCheckpoint = !createCopy &&
            (SamePath(source, finalPath) || canRecycleSource);
        FileIdentityRecord backupIdentity = expectedSourceIdentity;
        const std::wstring undoBackup = requiresSourceCheckpoint
            ? CreateUndoBackup(source, &backupIdentity, &expectedSourceIdentity)
            : std::wstring{};
        if (requiresSourceCheckpoint && undoBackup.empty()) {
            ShowCenteredMessageBox(
                hwnd_,
                L"无法建立压缩前的撤销备份；为避免覆盖后无法恢复，本次确认已取消。",
                L"Qiewer", MB_OK | MB_ICONERROR);
            return;
        }
        if (!backupIdentity.valid) {
            DeleteUndoBackupFile(undoBackup);
            ShowCenteredMessageBox(hwnd_,
                L"原文件在建立撤销备份后发生变化，本次结果已取消。",
                L"Qiewer", MB_OK | MB_ICONWARNING);
            return;
        }

        bool committed = false;
        bool sourceRemovedByCommit = false;
        FileIdentityRecord outputIdentity;
        std::wstring error;
        if (SamePath(source, finalPath)) {
            committed = ReplaceOriginalFile(
                source, temporary, false, &error, &backupIdentity, nullptr, &stagedIdentity);
        } else {
            FileCommitActivity commitActivity(activeFileCommitCount_, fileCommitActivityRevision_, shuttingDown_, fileCommitAdmissionMutex_);
            const fasticc::FileCommitPublishResult publish = commitActivity.Allowed()
                ? fasticc::FileCommitTransaction::PublishNew(temporary, finalPath, &stagedIdentity)
                : fasticc::FileCommitPublishResult{};
            if (!publish.committed) {
                error = publish.error;
            } else {
                committed = true;
                outputIdentity = publish.committedIdentity;
                // A format-changing Save follows the existing source-retention
                // preference. Create Copy always leaves the captured source alone.
                if (createCopy || !replaceSourceAfterFormatChange) {
                    // The final summary reports both files without a failure dialog.
                } else if (!fasticc::OperationGate::NativeRecycleAvailable()) {
                    error = std::wstring(L"压缩文件已保存，原文件已保留：") +
                        fasticc::OperationGate::NativeRecycleUnavailableReason();
                } else if (!SameFileIdentity(backupIdentity, QueryFileIdentity(source))) {
                    error = L"压缩文件已生成，但原文件随后发生变化；两份文件均已保留。";
                } else if (!MovePathToRecycleBin(source, backupIdentity)) {
                    error = L"压缩文件已生成；原文件未能移入回收站，原文件或撤销备份已保留。";
                } else {
                    sourceRemovedByCommit = true;
                }
            }
        }
        if (!committed) {
            DeleteUndoBackupFile(undoBackup);
            if (!error.empty()) ShowCenteredMessageBox(hwnd_, error.c_str(), L"Qiewer", MB_OK | MB_ICONERROR);
            return;
        }
        const auto formatLabel = [](const std::wstring& path) {
            const auto extension = std::filesystem::path(path).extension().wstring();
            return extension.empty() ? std::wstring(L"未知格式") : extension;
        };
        const auto dimensions = compression_.outputWidth && compression_.outputHeight
            ? std::to_wstring(compression_.outputWidth) + L" × " + std::to_wstring(compression_.outputHeight)
            : std::wstring(L"尺寸未知");
        const std::wstring compressionSummary = (createCopy ? L"压缩副本已创建：" : L"压缩文件已保存：") + finalPath +
            L"\n输入：" + formatLabel(source) + L"  " +
            FormatFileSize(compression_.sourceBytes) +
            L"\n输出：" + formatLabel(finalPath) + L"  " +
            FormatFileSize(compression_.candidateBytes) + L"  " +
            dimensions +
            (compression_.candidateBytes < compression_.sourceBytes
                ? L"\n文件体积已减小。" : L"\n文件体积未减小。") +
            (createCopy ? L"\n原文件已保留。" : SamePath(source, finalPath)
                ? L"\n原件已由本次结果替换，可使用现有撤销。"
                : sourceRemovedByCommit ? L"\n原文件已回收。" : L"\n原文件已保留。");
        if (!createCopy) {
            InstallDiskCommitUndoBoundary(
                preCommitImage, undoBackup, source,
                SamePath(source, finalPath) ? std::wstring{} : finalPath,
                !SamePath(source, finalPath), sourceRemovedByCommit);
        }
        compression_.temporaryPath.clear();
        ++compressionGeneration_;
        ClearComparePanes();
        SetWorkspaceMode(WorkspaceMode::Normal);
        InvalidateCachedPath(source);
        InvalidateCachedPath(finalPath);
        if (!SamePath(source, finalPath) && !files_.empty() && currentIndex_ < files_.size()) {
            if (!ApplyVerifiedBrowseChange(source,
                    sourceRemovedByCommit ? std::vector<std::wstring>{source} : std::vector<std::wstring>{},
                    {{finalPath, outputIdentity}}, finalPath)) {
                files_[currentIndex_] = finalPath;
                folderBrowse_.SetPendingFolderPath(finalPath);
                QueueFolderScan(finalPath, folderBrowse_.NextScanGeneration());
            }
        }
        compression_.Clear();
        RefreshCurrentImageFileInfo();
        LayoutToolbarButtons();
        UpdateToolbarState();
        LoadCurrent();
        if (!error.empty()) ShowCenteredMessageBox(hwnd_, error.c_str(), L"Qiewer", MB_OK | MB_ICONWARNING);
        ShowToast(compressionSummary,
            createCopy ? fasticc::UiToastKind::ActionSuccess : fasticc::UiToastKind::Undoable);
    }

    std::shared_ptr<DecodedImage> BuildInvertedImage(const DecodedImage& source) {
        const auto& sourcePixels = source.srgbPixels.empty() ? source.displayPixels : source.srgbPixels;
        const std::uint64_t required = static_cast<std::uint64_t>(source.width) * source.height * 4ull;
        if (source.width == 0u || source.height == 0u || required > sourcePixels.size() ||
            required > std::numeric_limits<std::size_t>::max()) return nullptr;
        auto result = std::make_shared<DecodedImage>();
        result->width = source.width;
        result->height = source.height;
        result->sourceWidth = source.sourceWidth;
        result->sourceHeight = source.sourceHeight;
        result->usedEmbeddedIcc = source.usedEmbeddedIcc;
        result->ignoredBrokenIcc = source.ignoredBrokenIcc;
        result->fromRawPreview = source.fromRawPreview;
        result->fromPsdPreview = source.fromPsdPreview;
        result->sequenceProxy = source.sequenceProxy;
        result->displayProxy = source.displayProxy;
        // Copy only the authoritative sRGB plane. The old copy-constructor path
        // duplicated srgbPixels + displayPixels and could add hundreds of MiB.
        result->srgbPixels = sourcePixels;
        std::vector<BYTE>& pixels = result->srgbPixels;
        for (std::size_t offset = 0; offset + 3u < pixels.size(); offset += 4u) {
            const BYTE alpha = pixels[offset + 3u];
            if (alpha == 0u) continue;
            for (std::size_t channel = 0u; channel < 3u; ++channel) {
                const unsigned int straight = alpha == 255u ? pixels[offset + channel] :
                    std::min(255u, (static_cast<unsigned int>(pixels[offset + channel]) * 255u + alpha / 2u) / alpha);
                pixels[offset + channel] = static_cast<BYTE>(((255u - straight) * alpha + 127u) / 255u);
            }
        }
        return result;
    }

    void DisarmFlipToggle() {
        flipToggleArmed_ = false;
        flipToggleHorizontal_ = false;
        flipToggleResultImage_.reset();
        flipToggleUndoDepth_ = 0u;
        flipToggleRecipeRevision_ = 0u;
        flipToggleDirty_ = false;
        flipToggleImageMatchesSource_ = false;
    }

    void ArmFlipToggle(bool horizontal) {
        flipToggleArmed_ = true;
        flipToggleHorizontal_ = horizontal;
        flipToggleResultImage_ = currentImage_;
        flipToggleUndoDepth_ = undoStack_.size();
        flipToggleRecipeRevision_ = editWorkspaceRuntime_.Recipe().revision;
        flipToggleDirty_ = dirty_;
        flipToggleImageMatchesSource_ = currentImageMatchesSource_;
    }

    void DisarmInvertToggle() {
        invertToggleArmed_ = false;
        invertToggleUndoDepth_ = 0u;
        invertToggleRecipeRevision_ = 0u;
        invertToggleContentRevision_ = 0u;
        invertToggleLoadGeneration_ = 0u;
        invertToggleSourcePath_.clear();
        invertToggleDirty_ = false;
    }

    void InvertCurrentImage() {
        if (CaptureControlledInputAction(L"Invert")) return;
        if (workspaceMode_ != WorkspaceMode::Normal || IsCropMode()) return;
        const auto mutation = CurrentOperationGate().CanMutateImage();
        if (!mutation.allowed) {
            ShowToast(OperationGateReason(mutation.block));
            return;
        }

        if (!editWorkspaceRuntime_.Session().Active() && !EnsureQuickRasterEditSession()) return;
        if (!editWorkspaceRuntime_.Session().Active() ||
            !SamePath(editWorkspaceRuntime_.SourcePath(), CurrentSourcePath())) return;
        InvalidateSourceReplacementCommitAuthority(L"InvertCurrentImage");
        editWorkspaceRuntime_.Session().State().color.invert =
            !CurrentEditSessionState().color.invert;
        editWorkspaceRuntime_.Session().Checkpoint(L"反相");
        dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges();
        RefreshEditSessionPreview();
        UpdateToolbarState();
        UpdateTitle();
        InvalidateImageViewport();
    }

    void ApplyDetectedEditors(const fasticc::DetectedEditors& detected) {
        const auto validExecutable = [](const std::wstring& executable) {
            if (executable.empty()) return false;
            const DWORD attributes = GetFileAttributesW(executable.c_str());
            return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
        };
        const auto repairSlot = [&](std::wstring& slot, const std::wstring& detectedPath) {
            if (!validExecutable(slot) && validExecutable(detectedPath)) slot = detectedPath;
        };
        repairSlot(settings_.staticImageEditorExecutable, detected.photoshop);
        repairSlot(settings_.psdEditorExecutable, detected.photoshop);
        const std::wstring rawDetected = validExecutable(detected.lightroom) ? detected.lightroom : detected.photoshop;
        repairSlot(settings_.rawEditorExecutable, rawDetected);
        repairSlot(settings_.aiEditorExecutable, detected.illustrator);
        settings_.editorAutoDetectionCompleted = true;
        QueueSettingsSave();
    }

    void RetirePendingExternalEditDetection(std::uint64_t requestId = 0u) {
        if (requestId != 0u && pendingExternalEditDetectionRequestId_ != requestId) return;
        pendingExternalEditRequestPath_.clear();
        pendingExternalEditLoadGeneration_ = 0u;
        pendingExternalEditContentRevision_ = 0u;
        pendingExternalEditIdentity_ = {};
        pendingExternalEditDetectionRequestId_ = 0u;
    }

    void HandleEditorDetectionTerminal(std::uint64_t requestId) {
        if (requestId == 0u) return;
        auto expected = requestId;
        if (!editorDetectionActiveRequestId_.compare_exchange_strong(
                expected, 0u, std::memory_order_acq_rel)) return;
        expected = requestId;
        editorDetectionTerminalFallbackRequest_.compare_exchange_strong(
            expected, 0u, std::memory_order_acq_rel);
        editorAutoDetectionStarted_ = false;
        const bool feedbackActive = editorDetectionFeedbackActive_;
        editorDetectionFeedbackActive_ = false;
        CancelOverlayLeasesOfKindWithRequestId(
            fasticc::OverlayLeaseKind::EditorDetection, requestId);
        if (feedbackActive) UpdateToolbarState();
        if (deferredEditorDetection_ && deferredEditorDetection_->requestId == requestId) {
            deferredEditorDetection_.reset();
        }
        // Detection failure/undelivered completion retires the launch intent;
        // it must not open a picker or start an external process.
        RetirePendingExternalEditDetection(requestId);
    }

    void ApplyDeferredEditorDetection() {
        if (!deferredEditorDetection_) return;
        EditorDetectionAsyncResult result = std::move(*deferredEditorDetection_);
        deferredEditorDetection_.reset();
        const std::uint64_t activeRequestId =
            editorDetectionActiveRequestId_.load(std::memory_order_acquire);
        if (result.requestId == 0u ||
            result.requestId != activeRequestId) {
            RetirePendingExternalEditDetection(result.requestId);
            return;
        }
        if (result.failed) {
            HandleEditorDetectionTerminal(result.requestId);
            return;
        }
        CompleteEditorDetection(result.detected, result.requestId);
    }

    void CompleteEditorDetection(
        const fasticc::DetectedEditors& detected,
        std::uint64_t requestId = 0u) {
        const std::uint64_t effectiveRequestId = requestId != 0u
            ? requestId : editorDetectionActiveRequestId_.load(std::memory_order_acquire);
        if (effectiveRequestId == 0u) return;
        auto expected = effectiveRequestId;
        if (!editorDetectionActiveRequestId_.compare_exchange_strong(
                expected, 0u, std::memory_order_acq_rel)) return;
        expected = effectiveRequestId;
        editorDetectionTerminalFallbackRequest_.compare_exchange_strong(
            expected, 0u, std::memory_order_acq_rel);
        editorAutoDetectionStarted_ = false;
        const bool feedbackActive = editorDetectionFeedbackActive_;
        editorDetectionFeedbackActive_ = false;
        CancelOverlayLeasesOfKindWithRequestId(
            fasticc::OverlayLeaseKind::EditorDetection, effectiveRequestId);
        if (feedbackActive) UpdateToolbarState();
        if (editorDetectionRequestId_.load(std::memory_order_acquire) != effectiveRequestId) {
            RetirePendingExternalEditDetection(effectiveRequestId);
            return;
        }
        if (shuttingDown_.load(std::memory_order_acquire)) {
            RetirePendingExternalEditDetection(effectiveRequestId);
            return;
        }
        ApplyDetectedEditors(detected);
        const bool ownsPendingIntent =
            pendingExternalEditDetectionRequestId_ == effectiveRequestId;
        const std::wstring path = pendingExternalEditRequestPath_;
        const std::uint64_t loadGeneration = pendingExternalEditLoadGeneration_;
        const std::uint64_t contentRevision = pendingExternalEditContentRevision_;
        const FileIdentityRecord pendingIdentity = pendingExternalEditIdentity_;
        RetirePendingExternalEditDetection(effectiveRequestId);
        const bool current = ownsPendingIntent && !path.empty() && !shuttingDown_.load() &&
            SamePath(path, CurrentSourcePath()) &&
            loadGeneration == imageLoad_.CurrentGeneration() &&
            contentRevision == contentMutationRevision_ &&
            pendingIdentity.valid && displayedSourceIdentity_.valid &&
            SamePath(displayedSourceIdentityPath_, path) &&
            SameFileIdentity(pendingIdentity, displayedSourceIdentity_);
        if (current) LaunchExternalEditorAfterDetection(path);
    }

    template <typename Mailbox, typename ReadyFn, typename TerminalFn>
    bool DrainUndeliveredN09Channel(
        Mailbox& mailbox,
        std::atomic<std::uint64_t>& fallbackGeneration,
        const std::atomic<std::uint64_t>& currentGeneration,
        ReadyFn&& handleReady,
        TerminalFn&& handleTerminal) {
        bool drained = false;
        while (auto undelivered = mailbox.TakeOldest()) {
            drained = true;
            handleReady(undelivered.release());
            if (shuttingDown_.load(std::memory_order_acquire)) return drained;
        }
        const auto terminal = fallbackGeneration.exchange(0u, std::memory_order_acq_rel);
        if (terminal != 0u && terminal == currentGeneration.load(std::memory_order_acquire)) {
            drained = true;
            handleTerminal(terminal);
        }
        return drained;
    }

    bool DrainUndeliveredClipboardCopy() {
        return DrainUndeliveredN09Channel(
            clipboardMailbox_, clipboardTerminalFallbackGeneration_, clipboardGeneration_,
            [this](ClipboardAsyncResult* r) { HandleClipboardReady(r); },
            [this](std::uint64_t g) { HandleClipboardTerminal(g); });
    }

    bool DrainUndeliveredClipboardPaste() {
        return DrainUndeliveredN09Channel(
            clipboardPasteMailbox_, clipboardPasteTerminalFallbackGeneration_, clipboardPasteGeneration_,
            [this](ClipboardPasteAsyncResult* r) { HandleClipboardPasteReady(r); },
            [this](std::uint64_t g) { HandleClipboardPasteTerminal(g); });
    }

    bool DrainUndeliveredCompression() {
        return DrainUndeliveredN09Channel(
            compressionMailbox_, compressionTerminalFallbackGeneration_, compressionGeneration_,
            [this](CompressionAsyncResult* r) { HandleCompressionReady(r); },
            [this](std::uint64_t g) { HandleCompressionTerminal(g); });
    }

    bool DrainUndeliveredExternalEditPrepare() {
        return DrainUndeliveredN09Channel(
            externalEditPrepareMailbox_, externalEditPrepareTerminalFallbackGeneration_, externalEditPrepareGeneration_,
            [this](ExternalEditPrepareAsyncResult* r) { HandleExternalEditPrepared(r); },
            [this](std::uint64_t g) { HandleExternalEditPrepareTerminal(g); });
    }

    bool DrainUndeliveredExternalEditWatch() {
        return DrainUndeliveredN09Channel(
            externalEditWatchMailbox_, externalEditWatchTerminalFallbackGeneration_, externalEditWatchGeneration_,
            [this](ExternalEditWatchAsyncResult* r) { HandleExternalEditWatchReady(r); },
            [this](std::uint64_t g) { HandleExternalEditWatchTerminal(g); });
    }

    bool OwnerCompletionTransportActive() const noexcept {
        return shootingInfoReadPending_ || rawStatusReadPending_ || compareFamilyCandidateScan_ || advancedPreviewBrowsePending_ || advancedPreviewActivationPending_ ||
            modelRealtimeActivationPending_ || autoCompareTransferActive_ || chromaBusy_ || ocrBusy_ ||
            clipboardCopyBusy_ || clipboardMailbox_.PendingCount() != 0u ||
            clipboardTerminalFallbackGeneration_.load(std::memory_order_acquire) != 0u ||
            clipboardPasteBusy_ || clipboardPasteMailbox_.PendingCount() != 0u ||
            clipboardPasteTerminalFallbackGeneration_.load(std::memory_order_acquire) != 0u ||
            compression_.busy || compressionMailbox_.PendingCount() != 0u ||
            compressionTerminalFallbackGeneration_.load(std::memory_order_acquire) != 0u ||
            externalEditPrepareBusy_ || externalEditPrepareMailbox_.PendingCount() != 0u ||
            externalEditPrepareTerminalFallbackGeneration_.load(std::memory_order_acquire) != 0u ||
            externalEditWatchProbeBusy_ || externalEditWatchMailbox_.PendingCount() != 0u ||
            externalEditWatchTerminalFallbackGeneration_.load(std::memory_order_acquire) != 0u ||
            rightCompareCandidatePending_ || rightCompareCandidateMailbox_.PendingCount() != 0u ||
            rightCompareCandidateTerminal_.load(std::memory_order_acquire) != 0u ||
            compareLoadMailbox_.PendingCount() != 0u ||
            compareSession_.HasLoadDeliveryFailure() ||
            std::any_of(compareSession_.PendingSourceByRole().begin(),
                compareSession_.PendingSourceByRole().end(), [](const auto& source) { return source.has_value(); }) ||
            compareSession_.AnyUpgradeInFlight() ||
            compareSession_.HasUpgradeDeliveryFailure() ||
            runningImagePanelQueryActive_ || runningImagePanelActionBusy_ ||
            runningImagePanelMailbox_.PendingCount() != 0u ||
            runningImagePanelQueryTerminalFailure_.load(std::memory_order_acquire) != 0u ||
            runningImagePanelActionTerminalFailure_.load(std::memory_order_acquire) != 0u ||
            ocrPrepareMailbox_.PendingCount() != 0u || ocrResultMailbox_.PendingCount() != 0u ||
            ocrTerminalFailure_.load(std::memory_order_acquire) != 0u ||
            (pdfRuntime_.DocumentActive() && !pdfRuntime_.Session()) ||
            pdfCompletionProducersInFlight_.load(std::memory_order_acquire) != 0u ||
            cmykProofPending_ ||
            temporaryGroupExportBusy_ || temporaryGroupExportMailbox_.PendingCount() != 0u ||
            temporaryGroupExportTerminalFailure_.load(std::memory_order_acquire) ||
            pdfRuntime_.PageBusy() || pdfRuntime_.ExportBusy() || pdfRuntime_.PhotoshopBusy() ||
            pdfRuntime_.ThumbnailBatchBusy() || pdfRuntime_.SearchBusy() ||
            pdfOpenTerminalFailure_.load(std::memory_order_acquire) != 0u ||
            pdfPageTerminalFailure_.load(std::memory_order_acquire) != 0u ||
            pdfFileActionsInFlight_.load(std::memory_order_acquire) != 0u ||
            pdfExportMailbox_.PendingCount() != 0u || PdfMailboxAdmissionFallbackPending() ||
            pdfExportTerminalFailure_.load(std::memory_order_acquire) != 0u ||
            pdfPhotoshopTerminalFailure_.load(std::memory_order_acquire) != 0u ||
            aiPhotoshopInFlight_.load(std::memory_order_acquire) != 0u ||
            aiPhotoshopMailbox_.PendingCount() != 0u ||
            aiPhotoshopTerminalFailure_.load(std::memory_order_acquire) != 0u ||
            deletePhotoBusy_ || deletedAssetUndoBusy_ ||
            deletePhotoMailbox_.PendingCount() != 0u || deletedAssetUndoMailbox_.PendingCount() != 0u ||
            deletePhotoTerminalFailure_.load(std::memory_order_acquire) != 0u ||
            deletedAssetUndoTerminalFailure_.load(std::memory_order_acquire) != 0u ||
            splitDetectionRequest_ != 0u || splitExportRequest_ != 0u ||
            splitPreparing_ || splitExporting_ ||
            splitDetectionTerminal_.load(std::memory_order_acquire) != 0u ||
            splitExportTerminal_.load(std::memory_order_acquire) != 0u ||
            splitDetectionMailbox_.PendingCount() != 0u ||
            splitExportMailbox_.PendingCount() != 0u ||
            collageExporting_ ||
            collagePreviewMailbox_.PendingCount() != 0u ||
            collageExportMailbox_.PendingCount() != 0u ||
            editorDetectionActiveRequestId_.load(std::memory_order_acquire) != 0u ||
            editorDetectionTerminalFallbackRequest_.load(std::memory_order_acquire) != 0u ||
            editorDetectionMailbox_.PendingCount() != 0u ||
            recipeSave_.HasPending() ||
            recipeSaveMailbox_.PendingCount() != 0u ||
            recipeSave_.HasUndeliveredResults() ||
            recipeSave_.HasTerminalRecords() ||
            recipeFallbackTerminalPending_.load(std::memory_order_acquire);
    }

    void StopOwnerCompletionTimer() noexcept {
        if (!ownerCompletionTimerArmed_) return;
        if (hwnd_) KillTimer(hwnd_, kOwnerCompletionTimerId);
        ownerCompletionTimerArmed_ = false;
    }

    bool ArmOwnerCompletionTimer() noexcept {
        if (shuttingDown_.load(std::memory_order_acquire) ||
            !hwnd_ || !IsWindow(hwnd_)) {
            ownerCompletionTimerArmed_ = false;
            return false;
        }
        if (ownerCompletionTimerArmed_) return true;
        if (SetTimer(hwnd_, kOwnerCompletionTimerId,
                kOwnerCompletionTimerMs, nullptr) == 0u) {
            ownerCompletionTimerArmed_ = false;
            return false;
        }
        ownerCompletionTimerArmed_ = true;
        return true;
    }

    void MaintainOwnerCompletions() {
        if (shuttingDown_.load(std::memory_order_acquire)) {
            StopOwnerCompletionTimer();
            return;
        }
        MaintainShootingInfoRead();
        MaintainRawStatusRead();
        MaintainCompareFamilyCandidateScan();
        DrainRetainedPreviewCompletion();
        DrainAutoCompareCompletion();
        DrainChromaCompletion();
        while (auto result = compareLoadMailbox_.TakeOldest()) HandleCompareImageReady(result.release());
        for (std::size_t index = 0u; index < 4u; ++index) {
            const auto ticket = compareSession_.Async().TakeDeliveryFailure(index, fasticc::CompareAsyncLane::Load);
            const auto generation = compareSession_.LoadGenerationValue(index);
            if (ticket && compareSession_.CanCommitLoad(index, generation, *ticket))
                HandleCompareLoadTerminal(index, generation);
        }
        SettleCompareUpgradeDeliveryFailures(false);
        DrainRunningImagePanelResults(false);
        while (auto result = rightCompareCandidateMailbox_.TakeOldest())
            HandleRightCompareCandidateReady(result.release());
        const auto failedCandidate = rightCompareCandidateTerminal_.exchange(0u, std::memory_order_acq_rel);
        if (failedCandidate != 0u) HandleRightCompareCandidateTerminal(failedCandidate);
        while (auto result = ocrPrepareMailbox_.TakeOldest()) HandleOcrPrepared(result.release());
        while (auto result = ocrResultMailbox_.TakeOldest()) HandleOcrReady(result.release());
        const auto failedOcr = ocrTerminalFailure_.exchange(0u, std::memory_order_acq_rel);
        if (ocrBusy_ && failedOcr != 0u && failedOcr == ocrGeneration_.load()) {
            CancelOcr();
            UpdateTitle();
            InvalidateRect(hwnd_, nullptr, FALSE);
            ShowToast(L"OCR 任务中断，请重试", fasticc::UiToastKind::WarningOrError);
        }
        DrainSplitCompletions(false);
        DrainCollageCompletions(false);
        DrainEditorDetectionCompletions(false);
        DrainUndeliveredRecipeSaves(false);
        DrainUndeliveredClipboardCopy();
        DrainUndeliveredClipboardPaste();
        DrainUndeliveredCompression();
        DrainUndeliveredExternalEditPrepare();
        DrainUndeliveredExternalEditWatch();
        DrainCmykProof();
        while (auto result = temporaryGroupExportMailbox_.TakeOldest())
            HandleTemporaryGroupExportReady(result.release());
        if (temporaryGroupExportTerminalFailure_.exchange(false, std::memory_order_acq_rel)) {
            temporaryGroupExportBusy_ = false;
            ShowToast(L"选片篮导出结果无法投递；已完成文件保留，请检查目标文件夹", fasticc::UiToastKind::WarningOrError);
        }
        while (auto result = pdfExportMailbox_.TakeOldest()) HandlePdfReady(result.release());
        HandlePdfOpenTerminal(pdfOpenTerminalFailure_.exchange(0u, std::memory_order_acq_rel));
        HandlePdfPageTerminal(pdfPageTerminalFailure_.exchange(0u, std::memory_order_acq_rel));
        for (auto& result : TakePdfMailboxAdmissionFallbacks())
            if (result) HandlePdfReady(result.release());
        const auto failedPdfExport = pdfExportTerminalFailure_.exchange(0u, std::memory_order_acq_rel);
        if (failedPdfExport != 0u && failedPdfExport == pdfRuntime_.ExportGeneration()) {
            pdfRuntime_.SetExportBusy(false);
            CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::PdfAction);
            ShowToast(L"PDF 导出结果无法投递；已完成文件保留，请检查目标文件夹", fasticc::UiToastKind::WarningOrError);
        }
        const auto failedPdfPhotoshop = pdfPhotoshopTerminalFailure_.exchange(0u, std::memory_order_acq_rel);
        if (failedPdfPhotoshop != 0u && failedPdfPhotoshop == pdfRuntime_.PhotoshopGeneration()) {
            pdfRuntime_.SetPhotoshopBusy(false);
            CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::PdfAction);
            ShowToast(L"PDF 发送结果无法投递；暂存文件保留供检查", fasticc::UiToastKind::WarningOrError);
        }
        while (auto result = aiPhotoshopMailbox_.TakeOldest()) HandleAiPhotoshopReady(result.release());
        const auto failedAiPhotoshop = aiPhotoshopTerminalFailure_.exchange(0u, std::memory_order_acq_rel);
        if (failedAiPhotoshop != 0u && failedAiPhotoshop == aiElementEditGeneration_)
            ShowToast(L"AI 发送结果无法投递；暂存文件保留供检查", fasticc::UiToastKind::WarningOrError);
        if (!OwnerCompletionTransportActive()) StopOwnerCompletionTimer();
    }

    void DrainEditorDetectionCompletions(bool closing) {
        if (closing) StopOwnerCompletionTimer();
        if (editorDetectionDrainInProgress_ || editorDetectionMailboxClosed_) return;
        editorDetectionDrainInProgress_ = true;
        struct DrainGuard {
            bool& active;
            ~DrainGuard() { active = false; }
        } drainGuard{editorDetectionDrainInProgress_};
        if (closing) {
            const std::uint64_t activeRequestId = editorDetectionActiveRequestId_.exchange(
                0u, std::memory_order_acq_rel);
            editorDetectionMailboxClosed_ = true;
            editorDetectionMailbox_.Close();
            editorDetectionTerminalFallbackRequest_.store(0u, std::memory_order_release);
            deferredEditorDetection_.reset();
            editorAutoDetectionStarted_ = false;
            const bool feedbackActive = editorDetectionFeedbackActive_;
            editorDetectionFeedbackActive_ = false;
            if (activeRequestId != 0u) {
                CancelOverlayLeasesOfKindWithRequestId(
                    fasticc::OverlayLeaseKind::EditorDetection, activeRequestId);
            }
            if (feedbackActive) UpdateToolbarState();
            RetirePendingExternalEditDetection();
            return;
        }
        while (auto result = editorDetectionMailbox_.TakeOldest()) {
            HandleEditorsDetected(result.release());
        }
        const std::uint64_t terminal = editorDetectionTerminalFallbackRequest_.exchange(
            0u, std::memory_order_acq_rel);
        if (terminal != 0u) HandleEditorDetectionTerminal(terminal);
    }

    bool PostEditorDetectionTerminal(
        std::uint64_t requestId, std::uintptr_t payloadId) noexcept {
        const HWND owner = hwnd_;
        if ((ControlledGuiValidationMode() &&
             controlledEditorDetectionPostFailure_.load(std::memory_order_acquire)) ||
            !owner || shuttingDown_.load(std::memory_order_acquire) || !IsWindow(owner)) return false;
        return PostMessageW(
            owner, kMessageEditorsDetectedTerminal, static_cast<WPARAM>(requestId),
            static_cast<LPARAM>(payloadId)) != FALSE;
    }

    void StartEditorAutoDetection(bool force = false) {
        if ((!force && settings_.editorAutoDetectionCompleted) || editorAutoDetectionStarted_ ||
            editorDetectionMailboxClosed_ || shuttingDown_.load()) return;
        editorAutoDetectionStarted_ = true;
        const std::uint64_t requestId = editorDetectionRequestId_.fetch_add(
            1u, std::memory_order_acq_rel) + 1u;
        editorDetectionActiveRequestId_.store(requestId, std::memory_order_release);
        if (!ArmOwnerCompletionTimer()) {
            HandleEditorDetectionTerminal(requestId);
            ShowToast(L"无法启动编辑器检测任务：界面结果通道不可用。", fasticc::UiToastKind::WarningOrError);
            UpdateToolbarState();
            return;
        }
        const bool controlledEditorDetectionFailure =
            controlledEditorDetectionPostFailure_.load(std::memory_order_acquire) ||
            controlledEditorDetectionWorkerFailure_.load(std::memory_order_acquire);
        if (ControlledGuiValidationMode() && controlledEditorDetection_ &&
            !controlledEditorDetectionFailure) return;
        ReapAuxiliaryThreads();
        try {
            auxiliaryThreads_.emplace_back([this, force, requestId]() {
                std::unique_ptr<EditorDetectionAsyncResult> result;
                try {
                    fasticc::PrepareCurrentThreadCrashDiagnostics();
                    result = std::make_unique<EditorDetectionAsyncResult>();
                    result->requestId = requestId;
                    result->forced = force;
                    try {
                        if (ControlledGuiValidationMode() &&
                            controlledEditorDetectionWorkerFailure_.load(std::memory_order_acquire)) {
                            throw std::bad_alloc{};
                        }
                        result->detected = fasticc::DetectInstalledEditors([this, requestId]() {
                            return shuttingDown_.load(std::memory_order_acquire) ||
                                editorDetectionActiveRequestId_.load(std::memory_order_acquire) != requestId;
                        });
                    } catch (...) {
                        result->failed = true;
                    }
                    if (shuttingDown_.load(std::memory_order_acquire)) return;
                    const auto publication = editorDetectionMailbox_.PublishRetained(
                        std::move(result), [this](std::uintptr_t id) {
                            if (ControlledGuiValidationMode() &&
                                controlledEditorDetectionPostFailure_.load(std::memory_order_acquire)) {
                                return false;
                            }
                            return hwnd_ && IsWindow(hwnd_) && PostMessageW(
                                hwnd_, kMessageEditorsDetected, 0, static_cast<LPARAM>(id));
                        });
                    if (!publication.posted) {
                        if (publication.id == 0u && result) result.reset();
                        if (!PostEditorDetectionTerminal(requestId, publication.id) &&
                            publication.id == 0u &&
                            editorDetectionActiveRequestId_.load(std::memory_order_acquire) == requestId) {
                            editorDetectionTerminalFallbackRequest_.store(
                                requestId, std::memory_order_release);
                        }
                    }
                } catch (...) {
                    if (!shuttingDown_.load(std::memory_order_acquire) &&
                        editorDetectionActiveRequestId_.load(std::memory_order_acquire) == requestId) {
                        if (!PostEditorDetectionTerminal(requestId, 0u)) {
                            editorDetectionTerminalFallbackRequest_.store(
                                requestId, std::memory_order_release);
                        }
                    }
                }
            });
        } catch (...) {
            HandleEditorDetectionTerminal(requestId);
            if (!OwnerCompletionTransportActive()) StopOwnerCompletionTimer();
            UpdateToolbarState();
        }
    }

    void HandleEditorsDetected(EditorDetectionAsyncResult* rawResult) {
        std::unique_ptr<EditorDetectionAsyncResult> result(rawResult);
        if (!result || result->requestId == 0u ||
            result->requestId != editorDetectionActiveRequestId_.load(std::memory_order_acquire)) return;
        auto expected = result->requestId;
        editorDetectionTerminalFallbackRequest_.compare_exchange_strong(
            expected, 0u, std::memory_order_acq_rel);
        if (shuttingDown_.load(std::memory_order_acquire) || result->failed) {
            HandleEditorDetectionTerminal(result->requestId);
            return;
        }
        if (settingsDialogOpen_) {
            deferredEditorDetection_ = std::move(*result);
            return;
        }
        CompleteEditorDetection(result->detected, result->requestId);
    }

    std::wstring PreferredEditorForPath(const std::wstring& path) const {
        const auto valid = [](const std::wstring& executable) {
            const DWORD attributes = executable.empty() ? INVALID_FILE_ATTRIBUTES :
                GetFileAttributesW(executable.c_str());
            return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
        };
        if (IsAiExtension(path)) {
            return valid(settings_.aiEditorExecutable) ? settings_.aiEditorExecutable : std::wstring{};
        }
        if (IsPsdExtension(path)) {
            if (valid(settings_.psdEditorExecutable)) return settings_.psdEditorExecutable;
            if (valid(settings_.staticImageEditorExecutable)) return settings_.staticImageEditorExecutable;
            return {};
        }
        if (IsRawExtension(path)) {
            if (valid(settings_.rawEditorExecutable)) return settings_.rawEditorExecutable;
            if (valid(settings_.psdEditorExecutable)) return settings_.psdEditorExecutable;
            if (valid(settings_.staticImageEditorExecutable)) return settings_.staticImageEditorExecutable;
            return {};
        }
        if (valid(settings_.staticImageEditorExecutable)) return settings_.staticImageEditorExecutable;
        if (valid(settings_.psdEditorExecutable)) return settings_.psdEditorExecutable;
        return {};
    }

    std::wstring* EditorSettingSlotForPath(const std::wstring& path) {
        if (IsAiExtension(path)) return &settings_.aiEditorExecutable;
        if (IsPsdExtension(path)) return &settings_.psdEditorExecutable;
        if (IsRawExtension(path)) return &settings_.rawEditorExecutable;
        return &settings_.staticImageEditorExecutable;
    }

    static bool IsPhotoshopExecutable(const std::wstring& executable) {
        return ToLower(std::filesystem::path(executable).filename().wstring()) == L"photoshop.exe";
    }

    void StartWebpPhotoshopConversion(const std::wstring& path, const std::wstring& executable) {
        const std::wstring requestedPath = path;
        const std::wstring requestedExecutable = executable;
        const WorkspaceMode callerMode = workspaceMode_;
        const std::wstring callerSource = CurrentSourcePath();
        const std::uint64_t callerGen = imageLoad_.CurrentGeneration();
        const std::uint64_t callerContentRev = contentMutationRevision_;
        const bool callerDirty = dirty_;
        const std::uint64_t callerWatchGen = externalEditWatchGeneration_.load(std::memory_order_acquire);
        const bool drained = DrainUndeliveredExternalEditPrepare();
        if (shuttingDown_.load(std::memory_order_acquire)) return;
        if (drained && (workspaceMode_ != callerMode ||
                imageLoad_.CurrentGeneration() != callerGen ||
                contentMutationRevision_ != callerContentRev ||
                dirty_ != callerDirty ||
                !SamePath(CurrentSourcePath(), callerSource) ||
                !SamePath(requestedPath, CurrentSourcePath()) ||
                externalEditWatchGeneration_.load(std::memory_order_acquire) != callerWatchGen)) {
            if (externalEditWatchGeneration_.load(std::memory_order_acquire) == callerWatchGen) {
                ShowToast(L"当前图片或外编状态已变化，请重试");
            }
            return;
        }
        if (requestedPath.empty()) return;
        if (externalEditPrepareBusy_) {
            ShowToast(L"正在转换 WebP，请稍候");
            return;
        }
        const fasticc::OperationGateDecision externalGate = CurrentOperationGate().CanStartExternalEdit();
        if (!externalGate.allowed) {
            ShowToast(OperationGateReason(externalGate.block));
            return;
        }
        if (!ArmOwnerCompletionTimer()) {
            ShowToast(L"无法启动 WebP 转换结果通知", fasticc::UiToastKind::WarningOrError);
            return;
        }
        const std::filesystem::path sourcePath(requestedPath);
        const std::wstring outputPath = BuildUniqueEditedPath(
            sourcePath.parent_path().wstring(), requestedPath, L"", L".jpg");
        std::shared_ptr<DecodedImage> sourceImage;
        if (SamePath(requestedPath, CurrentSourcePath()) && currentImage_ && !currentImage_->displayProxy &&
            currentImage_->width == (currentImage_->sourceWidth ? currentImage_->sourceWidth : currentImage_->width) &&
            currentImage_->height == (currentImage_->sourceHeight ? currentImage_->sourceHeight : currentImage_->height)) {
            sourceImage = currentImage_;
        }
        const std::wstring profile = monitorProfilePath_;
        const fasticc::AppSettings saveSettings = settings_;
        const std::uint64_t generation = ++externalEditPrepareGeneration_;
        const std::uint64_t imageGeneration = imageLoad_.CurrentGeneration();
        const std::uint64_t contentRevision = contentMutationRevision_;
        const FileIdentityRecord sourceIdentity =
            displayedSourceIdentity_.valid && SamePath(displayedSourceIdentityPath_, requestedPath)
                ? displayedSourceIdentity_ : QueryFileIdentity(requestedPath);
        externalEditPrepareBusy_ = true;
        BeginOverlayLease(fasticc::OverlayLeaseKind::WebpConvert, generation, L"正在转换 WebP 为 JPEG…");
        UpdateToolbarState();
        InvalidateRect(hwnd_, nullptr, FALSE);
        ReapAuxiliaryThreads();
        try {
            auto pending = std::make_unique<ExternalEditPrepareAsyncResult>();
            auxiliaryThreads_.emplace_back(
                [this, generation, imageGeneration, contentRevision, sourceIdentity,
                 path = requestedPath, outputPath, executable = requestedExecutable,
                 profile, saveSettings, sourceImage, result = std::move(pending)]() mutable {
                    try {
                    fasticc::PrepareCurrentThreadCrashDiagnostics();
                    fasticc::ScopedTaskPriority taskPriority(fasticc::TaskPriority::Interactive);
                    result->generation = generation;
                    result->imageGeneration = imageGeneration;
                    result->contentRevision = contentRevision;
                    result->sourceIdentity = sourceIdentity;
                    result->sourcePath = path;
                    result->outputPath = outputPath;
                    result->executable = executable;
                    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                    IWICImagingFactory* factory = nullptr;
                    HRESULT hr = CoCreateInstance(
                        CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
                    const auto cancelled = [this, generation]() {
                        return shuttingDown_.load() || externalEditPrepareGeneration_.load() != generation;
                    };
                    try {
                        std::shared_ptr<DecodedImage> image = sourceImage;
                        if (SUCCEEDED(hr) && factory && !image && !cancelled()) {
                            hr = DecodeImageFile(factory, path, profile, image, 0u, false, false, cancelled);
                        }
                        auto heavyLock = SUCCEEDED(hr) && image
                            ? AcquireHeavyOperation(fasticc::HeavyAdmissionLane::WebpPrepare, cancelled)
                            : std::unique_lock<fasticc::CancellableMutex>{};
                        if (cancelled()) {
                            hr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
                        } else if (SUCCEEDED(hr) && image) {
                            MarkControlledHeavyBusiness(fasticc::HeavyAdmissionLane::WebpPrepare, false);
                            if (!SaveImageToChosenPath(
                                    *image, outputPath, GUID_ContainerFormatJpeg, path,
                                    &result->error, factory, &saveSettings, cancelled,
                                    nullptr, -1, false, 0u, {}, &result->outputIdentity)) {
                                hr = E_FAIL;
                            } else {
                                // SaveImageToChosenPath publishes with a non-replacing
                                // move, so the candidate name alone is never ownership
                                // evidence. Keep the result-owned output only after a
                                // successful identity capture; all later cleanup checks
                                // this identity before deleting.
                                if (!result->outputIdentity.valid) {
                                    result->outputPath.clear();
                                    result->error = L"转换文件已生成，但无法确认输出身份，未启动外部编辑器。";
                                    hr = E_FAIL;
                                } else {
                                    result->outputOwned = true;
                                }
                            }
                        } else if (SUCCEEDED(hr)) {
                            hr = E_FAIL;
                        }
                    } catch (...) {
                        hr = E_FAIL;
                    }
                    if (FAILED(hr) && result->error.empty() && hr != HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
                        wchar_t message[128]{};
                        swprintf_s(message, L"WebP 转换失败：0x%08X", static_cast<unsigned>(hr));
                        result->error = message;
                    }
                    ClearWorkerColorContextCache();
                    SafeRelease(factory);
                    if (SUCCEEDED(com)) CoUninitialize();
                    if (ControlledGuiValidationMode()) {
                        wchar_t delayText[16]{};
                        const DWORD length = GetEnvironmentVariableW(
                            L"QIEWER_TEST_WEBP_PREP_DELAY_MS", delayText,
                            static_cast<DWORD>(std::size(delayText)));
                        if (length > 0u && length < std::size(delayText)) {
                            const unsigned long delay = wcstoul(delayText, nullptr, 10);
                            Sleep(static_cast<DWORD>(std::min(delay, 3000ul)));
                        }
                    }
                    if (!cancelled()) {
                        const auto publication = ControlledN09AdmissionAllowed()
                            ? externalEditPrepareMailbox_.PublishRetained(
                                std::move(result), [this](std::uintptr_t id) {
                                    return ControlledN09PostAllowed() && hwnd_ && IsWindow(hwnd_) && PostMessageW(
                                        hwnd_, kMessageExternalEditPrepared, 0,
                                        static_cast<LPARAM>(id));
                                })
                            : fasticc::UiPayloadMailbox<ExternalEditPrepareAsyncResult>::PublishResult{};
                        if (!publication.posted) {
                            if (publication.id == 0u && result) {
                                DeleteOwnedExternalEditOutput(*result);
                                result.reset();
                            }
                            if (!SignalUiTerminalMessage(
                                    kMessageExternalEditPrepareTerminal,
                                    static_cast<WPARAM>(generation),
                                    static_cast<LPARAM>(publication.id)) &&
                                publication.id == 0u) {
                                externalEditPrepareTerminalFallbackGeneration_.store(generation);
                            }
                        }
                    } else if (result) {
                        DeleteOwnedExternalEditOutput(*result);
                    }
                } catch (...) {
                    // A worker-side allocation or adapter exception must still
                    // retire the owner request. The staging path is owned by
                    // this request until the UI accepts the result.
                    if (result) DeleteOwnedExternalEditOutput(*result);
                    if (!shuttingDown_.load(std::memory_order_acquire) &&
                        externalEditPrepareGeneration_.load(std::memory_order_acquire) == generation) {
                        if (!SignalUiTerminalMessage(
                                kMessageExternalEditPrepareTerminal,
                                static_cast<WPARAM>(generation), 0)) {
                            externalEditPrepareTerminalFallbackGeneration_.store(generation);
                        }
                    }
                    }
                });
        } catch (...) {
            externalEditPrepareBusy_ = false;
            CancelOverlayLeasesOfKindWithRequestId(fasticc::OverlayLeaseKind::WebpConvert, generation);
            if (!OwnerCompletionTransportActive()) StopOwnerCompletionTimer();
            ShowCenteredMessageBox(hwnd_, L"无法启动 WebP 转换任务。", L"Qiewer", MB_OK | MB_ICONWARNING);
            UpdateToolbarState();
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
    }

    void HandleExternalEditPrepared(ExternalEditPrepareAsyncResult* rawResult) {
        std::unique_ptr<ExternalEditPrepareAsyncResult> result(rawResult);
        if (!result) return;
        if (result->generation != externalEditPrepareGeneration_.load()) {
            DeleteOwnedExternalEditOutput(*result);
            return;
        }
        std::uint64_t expectedFallback = result->generation;
        externalEditPrepareTerminalFallbackGeneration_.compare_exchange_strong(expectedFallback, 0u);
        externalEditPrepareBusy_ = false;
        CancelOverlayLeasesOfKindWithRequestId(fasticc::OverlayLeaseKind::WebpConvert, result->generation);
        UpdateToolbarState();
        InvalidateRect(hwnd_, nullptr, FALSE);
        if (!result->error.empty() || result->outputPath.empty() || !result->outputOwned) {
            DeleteOwnedExternalEditOutput(*result);
            ShowCenteredMessageBox(hwnd_,
                result->error.empty() ? L"WebP 转换失败。" : result->error.c_str(),
                L"Qiewer", MB_OK | MB_ICONWARNING);
            return;
        }
        const FileIdentityRecord outputIdentity = QueryFileIdentity(
            result->outputPath, fasticc::FileIdentityQuerySite::WriteBoundary);
        if (!outputIdentity.valid || !SameFileIdentity(result->outputIdentity, outputIdentity)) {
            // The candidate may have been replaced after publication. It is no
            // longer ours to remove, so leave it in place and refuse to launch.
            result->outputOwned = false;
            ShowCenteredMessageBox(hwnd_,
                L"转换输出已被其他程序改变，未启动外部编辑器。",
                L"Qiewer", MB_OK | MB_ICONWARNING);
            return;
        }
        const FileIdentityRecord currentSourceIdentity = QueryFileIdentity(result->sourcePath);
        const bool sourceIdentityStillMatches = !result->sourceIdentity.valid ||
            (currentSourceIdentity.valid && SameFileIdentity(result->sourceIdentity, currentSourceIdentity));
        const bool launchAuthorityStillValid =
            result->imageGeneration == imageLoad_.CurrentGeneration() &&
            result->contentRevision == contentMutationRevision_ &&
            SamePath(result->sourcePath, CurrentSourcePath()) &&
            sourceIdentityStillMatches;

        SHChangeNotify(SHCNE_CREATE, SHCNF_PATHW, result->outputPath.c_str(), nullptr);
        if (!launchAuthorityStillValid) {
            fasticc::AppendDiagnosticLog(
                L"EXTERNAL_EDIT_STALE",
                L"prepared conversion discarded because launch authority is stale path=" +
                    result->sourcePath + L" output=" + result->outputPath);
            DeleteOwnedExternalEditOutput(*result);
            return;
        }

        ShowToast(L"已转换为 " + std::filesystem::path(result->outputPath).filename().wstring(),
            fasticc::UiToastKind::ActionSuccess);
        // Ownership transfers to the external editor/user once the result is
        // accepted by the UI; close/terminal cleanup must no longer remove it.
        result->outputOwned = false;
        LaunchExternalEditorResolved(result->outputPath, result->executable);
    }

    void HandleExternalEditPrepareTerminal(std::uint64_t generation) {
        if (generation != externalEditPrepareGeneration_.load()) return;
        externalEditPrepareTerminalFallbackGeneration_.compare_exchange_strong(generation, 0u);
        externalEditPrepareBusy_ = false;
        CancelOverlayLeasesOfKindWithRequestId(fasticc::OverlayLeaseKind::WebpConvert, generation);
        UpdateToolbarState();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    void LaunchExternalEditorResolved(const std::wstring& path, const std::wstring& executable) {
        if (path.empty() || executable.empty()) return;
        if (CaptureControlledInputAction(L"ExternalEditor")) {
            controlledEditorLaunchedExecutable_ = executable;
            return;
        }
        if (HasExtension(path, {L".webp"}) && IsPhotoshopExecutable(executable)) {
            StartWebpPhotoshopConversion(path, executable);
            return;
        }
        ++externalEditWatchGeneration_;
        externalEditWatchProbeBusy_ = false;
        externalEditWatchPath_ = path;
        // Do not synchronously query a NAS/removable file when the user clicks
        // Edit. Reuse the identity already captured by the display/load path.
        // If no reliable baseline exists, the first async return probe only
        // establishes it and does not force a spurious reload.
        externalEditWatchIdentity_ =
            displayedSourceIdentity_.valid && SamePath(displayedSourceIdentityPath_, path)
                ? displayedSourceIdentity_ : FileIdentityRecord{};
        if (!fasticc::LaunchEditor(hwnd_, executable, path)) {
            ShowCenteredMessageBox(hwnd_, L"无法用设置的编辑程序打开当前文件。", L"Qiewer", MB_OK | MB_ICONWARNING);
            ++externalEditWatchGeneration_;
            externalEditWatchProbeBusy_ = false;
            externalEditWatchPath_.clear();
            externalEditWatchIdentity_ = {};
        }
    }

    void LaunchExternalEditorAfterDetection(const std::wstring& path) {
        if (path.empty()) return;
        std::wstring executable = PreferredEditorForPath(path);
        if (executable.empty()) {
            std::wstring* slot = EditorSettingSlotForPath(path);
            executable = slot ? *slot : std::wstring{};
            if (!fasticc::BrowseForExecutable(hwnd_, executable)) return;
            if (slot) *slot = executable;
            QueueSettingsSave();
        }
        LaunchExternalEditorResolved(path, executable);
    }

    void RequestExternalEditorLaunch(const std::wstring& path) {
        if (path.empty()) return;
        std::wstring executable = PreferredEditorForPath(path);
        if (!executable.empty()) {
            LaunchExternalEditorResolved(path, executable);
            return;
        }
        // Adobe updates can move executables. Detection remains asynchronous;
        // never scan Program Files from the UI thread when the user clicks Edit.
        pendingExternalEditRequestPath_ = path;
        pendingExternalEditLoadGeneration_ = imageLoad_.CurrentGeneration();
        pendingExternalEditContentRevision_ = contentMutationRevision_;
        pendingExternalEditIdentity_ = SamePath(displayedSourceIdentityPath_, path)
            ? displayedSourceIdentity_ : FileIdentityRecord{};
        pendingExternalEditDetectionRequestId_ = 0u;
        const bool force = settings_.editorAutoDetectionCompleted;
        StartEditorAutoDetection(force);
        if (editorAutoDetectionStarted_) {
            pendingExternalEditDetectionRequestId_ =
                editorDetectionActiveRequestId_.load(std::memory_order_acquire);
            editorDetectionFeedbackActive_ = true;
            BeginOverlayLease(
                fasticc::OverlayLeaseKind::EditorDetection,
                pendingExternalEditDetectionRequestId_, L"正在检测可用编辑器…");
            UpdateToolbarState();
            return;
        }
        // Detection could not start (for example, thread allocation failed).
        // Retire the accepted launch intent rather than scanning synchronously,
        // opening a picker, or starting an external process after failure.
        RetirePendingExternalEditDetection();
    }

    bool StartAutoImageExport(
        const std::vector<std::wstring>& sourcePaths,
        const AutoImageExportRequestContext& requestContext) {
        const auto contextStillValid = [&](const std::wstring& expectedDirtyOriginal) -> bool {
            switch (requestContext.source) {
                case AutoImageExportRequestSource::NormalCanvasContextMenu:
                    return workspaceMode_ == WorkspaceMode::Normal &&
                        imageLoad_.CurrentGeneration() == requestContext.normalGeneration &&
                        (expectedDirtyOriginal.empty() || SamePath(CurrentSourcePath(), expectedDirtyOriginal));
                case AutoImageExportRequestSource::NormalThumbnailContextMenu:
                    return workspaceMode_ == WorkspaceMode::Normal &&
                        (expectedDirtyOriginal.empty() || SamePath(CurrentSourcePath(), expectedDirtyOriginal));
                case AutoImageExportRequestSource::ComparePaneContextMenu:
                case AutoImageExportRequestSource::CompareThumbnailContextMenu:
                    if (workspaceMode_ != WorkspaceMode::Compare || autoCompareTransferActive_) {
                        return false;
                    }
                    if (!expectedDirtyOriginal.empty() &&
                        !SamePath(compareSession_.PanePath()[CompareRoleIndex(CompareRole::Original)],
                                  expectedDirtyOriginal)) {
                        return false;
                    }
                    return true;
                case AutoImageExportRequestSource::CommandLine:
                    return true;
            }
            return false;
        };
        if (shuttingDown_.load(std::memory_order_acquire) || batchConversionDialogActive_ ||
            !contextStillValid(L"")) {
            return false;
        }
        const fasticc::OperationGateDecision exportGate = CurrentOperationGate().CanStartAutoImageExport();
        if (!exportGate.allowed) {
            ShowToast(OperationGateReason(exportGate.block));
            return false;
        }

        std::vector<std::wstring> validatedPaths;
        validatedPaths.reserve(sourcePaths.size());
        std::unordered_set<LogicalPathKey> seenKeys;
        for (const std::wstring& candidate : sourcePaths) {
            if (candidate.empty()) continue;
            const DWORD attributes = GetFileAttributesW(candidate.c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
                continue;
            }
            if (!IsAutoExportImageExtension(candidate)) continue;
            const LogicalPathKey key = LogicalCacheKey(candidate);
            if (key.empty() || !seenKeys.insert(key).second) continue;
            validatedPaths.push_back(candidate);
        }
        if (validatedPaths.empty()) {
            ShowToast(L"当前文件不支持导出图片或源文件无法访问");
            return false;
        }

        std::wstring dirtySourcePath;
        if (dirty_) {
            if (workspaceMode_ == WorkspaceMode::Compare) {
                dirtySourcePath = compareSession_.PanePath()[CompareRoleIndex(CompareRole::Original)];
            } else if (workspaceMode_ == WorkspaceMode::Normal) {
                dirtySourcePath = CurrentSourcePath();
            }
        }
        if (dirty_ && !dirtySourcePath.empty() &&
            std::any_of(validatedPaths.begin(), validatedPaths.end(), [&](const std::wstring& path) {
                return SamePath(path, dirtySourcePath);
            })) {
            const int choice = ShowCenteredMessageBox(
                hwnd_,
                L"当前图片有未保存的编辑修改。\n\n“导出图片”会直接对磁盘上的原始源文件执行完整解码导出，不包含当前未保存的编辑结果，也不会修改或丢弃您当前的编辑状态。\n\n是否继续导出磁盘上的原始源文件？\n（如需保存编辑结果，请先点“否”并使用软件内保存功能）",
                L"导出图片",
                MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
            if (choice != IDYES) return false;
            if (shuttingDown_.load(std::memory_order_acquire) || batchConversionDialogActive_ ||
                !CurrentOperationGate().CanStartAutoImageExport().allowed ||
                !contextStillValid(dirtySourcePath)) {
                return false;
            }
        }

        struct ScopedBatchDialogFlag {
            bool& active;
            explicit ScopedBatchDialogFlag(bool& flag) noexcept : active(flag) { active = true; }
            ~ScopedBatchDialogFlag() noexcept { active = false; }
        } dialogGuard(batchConversionDialogActive_);
        return RunAutoImageExportDialog(
            hwnd_, instance_ ? instance_ : GetModuleHandleW(nullptr), validatedPaths);
    }

    void EditCurrentImage(bool) {
        const std::wstring path = CurrentSourcePath();
        if (path.empty()) return;
        const fasticc::OperationGateDecision externalEditGate =
            CurrentOperationGate().CanStartExternalEdit();
        if (!externalEditGate.allowed) {
            ShowToast(OperationGateReason(externalEditGate.block));
            return;
        }

        if (dirty_) {
            const bool rememberedSessionChoice = sessionUnsavedEditsDefault_ != SessionUnsavedEditsDefault::Ask;
            bool rememberForSession = false;
            int choice = IDYES;
            if (!settings_.autoSaveEdits) {
                const std::wstring content = CurrentUnsavedEditsPromptSummary() +
                    L"\n保存后打开外部编辑器，或放弃修改并打开外部编辑器。";
                choice = PromptUnsavedEditsChoice(
                    L"当前图片有未保存的修改",
                    content.c_str(),
                    L"保存", L"放弃修改", L"取消",
                    rememberForSession);
            }
            if (choice == IDCANCEL || choice == 0) return;
            if (choice == IDYES) {
                const fasticc::ViewerSaveRequest saveRequest{
                    !settings_.autoSaveEdits && !rememberedSessionChoice,
                    MakePostCommitAction(
                        fasticc::EditCommitPostActionKind::OpenExternalEditor, path)};
                if (!SaveCurrentEdits(saveRequest)) return;
                if (rememberForSession) sessionUnsavedEditsDefault_ = SessionUnsavedEditsDefault::Save;
                if (recipeSave_.PendingCount() > 0u) {
                    ShowToast(L"保存完成后将打开外部编辑器");
                }
                return;
            } else if (choice == IDNO) {
                if (rememberForSession) sessionUnsavedEditsDefault_ = SessionUnsavedEditsDefault::Discard;
                ResetEditSession();
                InvalidateCachedPath(path);
                LoadCurrent();
            }
        }
        RequestExternalEditorLaunch(path);
    }

    void HandleExternalEditReturn() {
        const WorkspaceMode callerMode = workspaceMode_;
        const std::wstring callerSource = CurrentSourcePath();
        const std::uint64_t callerGen = imageLoad_.CurrentGeneration();
        const std::wstring callerWatchPath = externalEditWatchPath_;
        const bool drained = DrainUndeliveredExternalEditWatch();
        if (shuttingDown_.load(std::memory_order_acquire)) return;
        if (drained && (workspaceMode_ != callerMode ||
                imageLoad_.CurrentGeneration() != callerGen ||
                !SamePath(CurrentSourcePath(), callerSource) ||
                !SamePath(externalEditWatchPath_, callerWatchPath))) {
            return;
        }
        if (!settings_.autoRefreshExternalChanges || externalEditWatchProbeBusy_) return;
        if (externalEditWatchPath_.empty() || dirty_ || workspaceMode_ != WorkspaceMode::Normal ||
            imageLoad_.IsForegroundActive() || compression_.busy) return;
        if (!SamePath(externalEditWatchPath_, CurrentSourcePath())) return;
        if (!ArmOwnerCompletionTimer()) return;

        // File identity can block for seconds on sleeping NAS/removable media.
        // Foreground activation only schedules the probe; UI restoration is never
        // coupled to filesystem response time.
        const std::wstring path = externalEditWatchPath_;
        const std::uint64_t generation = ++externalEditWatchGeneration_;
        externalEditWatchProbeBusy_ = true;
        ReapAuxiliaryThreads();
        try {
            auxiliaryThreads_.emplace_back([this, path, generation]() {
                std::unique_ptr<ExternalEditWatchAsyncResult> result;
                try {
                    result = std::make_unique<ExternalEditWatchAsyncResult>();
                    fasticc::PrepareCurrentThreadCrashDiagnostics();
                    fasticc::ScopedTaskPriority priority(fasticc::TaskPriority::Background);
                    result->generation = generation;
                    result->path = path;
                    result->identity = QueryFileIdentity(
                        path, fasticc::FileIdentityQuerySite::Background);
                    if (shuttingDown_.load(std::memory_order_acquire) ||
                        externalEditWatchGeneration_.load(std::memory_order_acquire) != generation) {
                        return;
                    }
                    const auto publication = ControlledN09AdmissionAllowed()
                        ? externalEditWatchMailbox_.PublishRetained(
                            std::move(result), [this](std::uintptr_t id) {
                                return ControlledN09PostAllowed() && hwnd_ && IsWindow(hwnd_) && PostMessageW(
                                    hwnd_, kMessageExternalEditWatchReady, 0,
                                    static_cast<LPARAM>(id));
                            })
                        : fasticc::UiPayloadMailbox<ExternalEditWatchAsyncResult>::PublishResult{};
                    if (!publication.posted) {
                        if (!SignalUiTerminalMessage(
                                kMessageExternalEditWatchTerminal,
                                static_cast<WPARAM>(generation),
                                static_cast<LPARAM>(publication.id)) &&
                            publication.id == 0u) {
                            externalEditWatchTerminalFallbackGeneration_.store(generation);
                        }
                    }
                } catch (...) {
                    if (!shuttingDown_.load(std::memory_order_acquire) &&
                        externalEditWatchGeneration_.load(std::memory_order_acquire) == generation) {
                        if (!SignalUiTerminalMessage(
                                kMessageExternalEditWatchTerminal,
                                static_cast<WPARAM>(generation), 0)) {
                            externalEditWatchTerminalFallbackGeneration_.store(generation);
                        }
                    }
                }
            });
        } catch (...) {
            externalEditWatchProbeBusy_ = false;
            if (!OwnerCompletionTransportActive()) StopOwnerCompletionTimer();
        }
    }

    void HandleExternalEditWatchReady(ExternalEditWatchAsyncResult* rawResult) {
        std::unique_ptr<ExternalEditWatchAsyncResult> result(rawResult);
        if (!result || result->generation != externalEditWatchGeneration_.load()) return;
        std::uint64_t expectedFallback = result->generation;
        externalEditWatchTerminalFallbackGeneration_.compare_exchange_strong(expectedFallback, 0u);
        externalEditWatchProbeBusy_ = false;
        if (shuttingDown_.load() || !settings_.autoRefreshExternalChanges ||
            dirty_ || workspaceMode_ != WorkspaceMode::Normal || imageLoad_.IsForegroundActive() ||
            compression_.busy || !SamePath(result->path, externalEditWatchPath_) ||
            !SamePath(result->path, CurrentSourcePath())) {
            return;
        }
        if (!result->identity.valid) return;
        if (!externalEditWatchIdentity_.valid) {
            externalEditWatchIdentity_ = result->identity;
            return;
        }
        if (SameFileIdentity(result->identity, externalEditWatchIdentity_)) return;
        externalEditWatchIdentity_ = result->identity;
        InvalidateCachedPath(result->path);
        ResetEditSession();
        LoadCurrent();
        ShowToast(L"图片已更新", fasticc::UiToastKind::ActionSuccess);
    }

    void HandleExternalEditWatchTerminal(std::uint64_t generation) {
        if (generation != externalEditWatchGeneration_.load()) return;
        externalEditWatchTerminalFallbackGeneration_.compare_exchange_strong(generation, 0u);
        externalEditWatchProbeBusy_ = false;
    }

    bool OperationAvailable(UINT id, std::wstring* reason = nullptr) const {
        if (pdfRuntime_.DocumentActive() && id != kOperationOcr) {
            if (reason) *reason = L"PDF 文档浏览仅支持 OCR；页面编辑请使用“发送到 Photoshop”。";
            return false;
        }

        const auto reject = [&](const wchar_t* text) {
            if (reason) *reason = text;
            return false;
        };
        if (ocrOverlay_.UsesSplitWorkspace()) return reject(L"请先关闭文字识别分栏。");
        if (IsCompareVisualMode() || workspaceMode_ == WorkspaceMode::Compare ||
            workspaceMode_ == WorkspaceMode::CompressionCompare) {
            return reject(workspaceMode_ == WorkspaceMode::CompressionCompare
                ? L"请先退出压缩对比。" : L"请先退出对比模式。");
        }
        if (IsChromaMode()) return reject(L"请先完成或退出抠像模式。");
        if (IsCropMode()) return reject(L"请先完成或取消裁剪缩放。");
        if (IsRedactMode()) return reject(L"请先退出或取消批注打码。");
        if (SequenceActive()) return reject(L"请先退出序列帧模式。");
        if (workspaceMode_ != WorkspaceMode::Normal) return reject(L"请先退出当前功能后再操作。");
        if (id == kOperationCollage) {
            if (dirty_) return reject(L"请先保存或撤销当前编辑，再进入拼合图片。 ");
            if (compression_.busy) return reject(L"正在压缩当前图片，请稍候。 ");
            if (clipboardPasteBusy_) return reject(L"正在粘贴剪贴板图片，请稍候。 ");
            if (imageLoad_.IsForegroundActive()) return reject(L"图片仍在加载，请稍候。 ");
            if (folderBrowse_.FolderRefreshInProgress()) return reject(L"正在刷新当前文件夹，请稍候。 ");
            return true;
        }
        if (id == kOperationCompare && IsPreviewCoreTexturePath(CurrentSourcePath())) {
            return reject(kPreviewCoreTextureCompareReason);
        }
        if (CurrentHdrBrowse2D()) {
            if (id == kOperationCompare) return CanStartBrowseCompare();
            if (id != kOperationOcr) return reject(L"当前 HDR 图片以只读方式浏览。");
            if (ocrBusy_ || compression_.busy || imageLoad_.IsForegroundActive() ||
                !displayedSourceIdentity_.valid) return reject(L"当前图片尚未准备好进行文字识别。");
            return true;
        }
        if (!currentImage_ || !bitmap_) return reject(L"当前没有可操作的图片。");
        if (clipboardPasteBusy_) return reject(L"正在粘贴剪贴板图片，请稍候。");
        if (imageLoad_.IsForegroundActive()) return reject(L"图片仍在加载，请稍候。");
        if (folderBrowse_.FolderRefreshInProgress()) return reject(L"正在刷新当前文件夹，请稍候。");
        if (id == kOperationCompare) {
            if (compression_.busy) return reject(L"正在压缩当前图片，请稍候。 ");
            return CanStartBrowseCompare();
        }
        if (currentImage_->IsAnimated()) return reject(L"动画图片当前不支持此操作。 ");
        const bool currentAiDocument = IsAiExtension(CurrentSourcePath());
        const bool canEditOrUpgrade = IsCurrentImageReadyForEditing() ||
            (!currentAiDocument && currentImageMatchesSource_ && currentImage_->displayProxy);
        switch (id) {
            case kOperationRedact:
                if (compression_.busy) return reject(L"正在压缩当前图片，请稍候。 ");
                if (!canEditOrUpgrade) return reject(L"当前图片尚未准备好进行批注打码。 ");
                return true;
            case kOperationInvert:
                if (compression_.busy) return reject(L"正在压缩当前图片，请稍候。 ");
                if (!canEditOrUpgrade) return reject(L"当前图片尚未准备好进行反相。 ");
                return true;
            case kOperationChroma:
                if (compression_.busy) return reject(L"正在压缩当前图片，请稍候。 ");
                if (!canEditOrUpgrade) return reject(L"当前图片尚未准备好进行抠像。 ");
                return true;
            case kOperationSplit:
                {
                    std::wstring sourceReason;
                    if (!SplitSourceHasVerifiablePixelDimensions(&sourceReason))
                        return reject(sourceReason.c_str());
                }
                if (compression_.busy) return reject(L"正在压缩当前图片，请稍候。 ");
                if (dirty_) return reject(L"请先保存或撤销当前编辑，再进入切割图片。 ");
                if (!canEditOrUpgrade) return reject(L"当前图片加载完成后才可以进入切割图片。 ");
                return true;
            case kOperationCompress: {
                if (compression_.busy) return reject(L"正在压缩当前图片，请稍候。 ");
                if (dirty_) return reject(L"请先保存或撤销当前编辑，再使用压缩功能。 ");
                const std::wstring path = CurrentSourcePath();
                if (path.empty()) return reject(L"当前图片没有可写入的源文件。 ");
                if (IsRawExtension(path)) {
                    return reject(L"仅 RAW 照片不压缩：避免把 RAW 内嵌预览误当作完整图像导出。 ");
                }
                if (IsAiExtension(path)) {
                    return reject(L"AI 是矢量文档，Qiewer 只显示预览，不压缩源文件。 ");
                }
                if (!canEditOrUpgrade) return reject(L"图片加载完成后才可以压缩。 ");
                return true;
            }
            case kOperationOcr:
                if (ocrBusy_) return reject(L"正在进行文字识别，请稍候。 ");
                if (compression_.busy) return reject(L"正在压缩当前图片，请稍候。 ");
                if (!currentImage_ || !bitmap_ || imageLoad_.IsForegroundActive()) {
                    return reject(L"当前图片尚未准备好进行文字识别。 ");
                }
                return true;
            default:
                return false;
        }
    }

    void HideOperationReasonTooltip() {
        if (hwnd_) KillTimer(hwnd_, kOperationTooltipHoverTimerId);
        pendingOperationTooltipText_.clear();
        pendingOperationTooltipMenuId_ = 0u;
        if (tooltipWindow_ && operationReasonToolAdded_) SendMessageW(tooltipWindow_, TTM_POP, 0, 0);
        operationHoverMenuId_ = 0u;
    }

    void ActivatePendingOperationReasonTooltip() {
        KillTimer(hwnd_, kOperationTooltipHoverTimerId);
        if (modeGuidancePopupOpen_ || modeGuidancePopupAnimating_ ||
            !tooltipWindow_ || !contextPopupWindow_ || pendingOperationTooltipText_.empty() ||
            pendingOperationTooltipMenuId_ == 0u || pendingOperationTooltipMenuId_ != operationHoverMenuId_ ||
            contextPopupHover_ < 0 || !contextPopupOperationMode_) {
            pendingOperationTooltipText_.clear();
            pendingOperationTooltipMenuId_ = 0u;
            return;
        }
        operationDisabledReason_ = std::move(pendingOperationTooltipText_);
        pendingOperationTooltipText_.clear();
        pendingOperationTooltipMenuId_ = 0u;
        TOOLINFOW tool{};
        tool.cbSize = sizeof(tool);
        tool.uFlags = TTF_SUBCLASS;
        tool.hwnd = contextPopupWindow_;
        tool.uId = 1u;
        GetClientRect(contextPopupWindow_, &tool.rect);
        tool.lpszText = const_cast<LPWSTR>(operationDisabledReason_.c_str());
        if (!operationReasonToolAdded_ || operationReasonToolControl_ != contextPopupWindow_) {
            operationReasonToolAdded_ = SendMessageW(
                tooltipWindow_, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool)) != FALSE;
            operationReasonToolControl_ = operationReasonToolAdded_ ? contextPopupWindow_ : nullptr;
        } else {
            SendMessageW(tooltipWindow_, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&tool));
        }
        if (operationReasonToolAdded_) SendMessageW(tooltipWindow_, TTM_POPUP, 0, 0);
    }

    void ShowOperationReasonTooltip(const std::wstring& text) {
        if (modeGuidancePopupOpen_ || modeGuidancePopupAnimating_ ||
            !tooltipWindow_ || !contextPopupWindow_ || text.empty()) {
            HideOperationReasonTooltip();
            return;
        }
        if (hwnd_) KillTimer(hwnd_, kOperationTooltipHoverTimerId);
        if (operationReasonToolAdded_) SendMessageW(tooltipWindow_, TTM_POP, 0, 0);
        pendingOperationTooltipText_ = text;
        pendingOperationTooltipMenuId_ = operationHoverMenuId_;
        if (!hwnd_ || SetTimer(hwnd_, kOperationTooltipHoverTimerId, kTooltipHoverDelayMs, nullptr) == 0u) {
            pendingOperationTooltipText_.clear();
            pendingOperationTooltipMenuId_ = 0u;
        }
    }

    const wchar_t* OperationHelpText(UINT id) const noexcept {
        switch (id) {
            case kOperationRedact:
                return L"使用选框、套索或画笔，对区域应用红/绿/黑/白填充、自适应马赛克或快速模糊";
            case kOperationInvert:
                return fasticc::TooltipText(fasticc::TooltipId::Invert);
            case kOperationChroma:
                return fasticc::TooltipText(fasticc::TooltipId::Chroma);
            case kOperationCompare:
                return fasticc::TooltipText(fasticc::TooltipId::Compare);
            case kOperationSplit:
                return L"按长图、横图或宫格识别切线，并允许手动拖动、增加或删除切线";
            case kOperationCollage:
                return L"将多张图片拼合为长图、横图、规整宫格或智能自适应拼图";
            case kOperationCompress:
                return fasticc::TooltipText(fasticc::TooltipId::QuickCompression);
            case kOperationOcr:
                return L"识别当前图片中的文字";
            default:
                return L"";
        }
    }

    void HandleOperationMenuHover(UINT id, UINT flags) {
        if (flags == 0xFFFFu || (flags & MF_SEPARATOR) != 0u ||
            id < kOperationInvert || id > kOperationCollage) {
            HideOperationReasonTooltip();
            return;
        }
        if (operationHoverMenuId_ == id) return;
        operationHoverMenuId_ = id;
        std::wstring reason;
        if (!OperationAvailable(id, &reason)) {
            ShowOperationReasonTooltip(reason);
        } else {
            const wchar_t* help = OperationHelpText(id);
            if (help && *help) ShowOperationReasonTooltip(help);
            else HideOperationReasonTooltip();
        }
    }

    bool IsOperationMenuItemData(const OperationMenuItemData* data) const noexcept {
        return data && data->magic == kOperationMenuItemMagic;
    }

    bool MeasureOperationMenuItem(MEASUREITEMSTRUCT* item) {
        if (!item || item->CtlType != ODT_MENU) return false;
        const auto* data = reinterpret_cast<const OperationMenuItemData*>(item->itemData);
        if (!IsOperationMenuItemData(data)) return false;
        if (data->separator) {
            item->itemWidth = static_cast<UINT>(MulDiv(Ui(48), kOperationMenuScalePercent, 100));
            item->itemHeight = static_cast<UINT>(std::max(3, MulDiv(Ui(7), kOperationMenuScalePercent, 100)));
            return true;
        }
        SIZE extent{};
        HDC dc = GetDC(hwnd_);
        if (dc && data->text) {
            GetTextExtentPoint32W(dc, data->text, static_cast<int>(wcslen(data->text)), &extent);
        }
        if (dc) {
            ReleaseDC(hwnd_, dc);
        }
        const UINT dpi = hwnd_ ? GetDpiForWindow(hwnd_) : 96u;
        const int standardHeight = GetSystemMetricsForDpi(SM_CYMENU, dpi == 0u ? 96u : dpi);
        const int horizontalPadding = MulDiv(Ui(34), kOperationMenuScalePercent, 100);
        const int verticalPadding = MulDiv(Ui(8), kOperationMenuScalePercent, 100);
        // SIZE::cx/cy are Win32 LONG values. Normalize them before using the
        // standard-library min/max templates so MSVC does not have to deduce
        // one template type from both LONG and int.
        const int measuredTextWidth = static_cast<int>(extent.cx);
        const int measuredTextHeight = static_cast<int>(extent.cy);
        item->itemWidth = static_cast<UINT>(std::max(1, measuredTextWidth + horizontalPadding));
        item->itemHeight = static_cast<UINT>(std::max(
            measuredTextHeight + verticalPadding,
            MulDiv(std::max(1, standardHeight), kOperationMenuScalePercent, 100)));
        return true;
    }

    bool DrawOperationMenuItem(DRAWITEMSTRUCT* item) {
        if (!item || item->CtlType != ODT_MENU) return false;
        const auto* data = reinterpret_cast<const OperationMenuItemData*>(item->itemData);
        if (!IsOperationMenuItemData(data)) return false;
        const bool selected = (item->itemState & ODS_SELECTED) != 0u;
        const bool disabled = (item->itemState & (ODS_DISABLED | ODS_GRAYED)) != 0u;
        if (selected) {
            HBRUSH selectedBrush = CreateSolidBrush(RGB(190, 125, 61));
            FillRect(item->hDC, &item->rcItem, selectedBrush);
            DeleteObject(selectedBrush);
        } else {
            FillRect(item->hDC, &item->rcItem, GetSysColorBrush(COLOR_MENU));
        }
        if (data->separator) {
            const int y = (item->rcItem.top + item->rcItem.bottom) / 2;
            const int inset = MulDiv(Ui(12), kOperationMenuScalePercent, 100);
            HPEN pen = CreatePen(PS_SOLID, 1, GetSysColor(COLOR_3DSHADOW));
            HGDIOBJ oldPen = SelectObject(item->hDC, pen);
            MoveToEx(item->hDC, item->rcItem.left + inset, y, nullptr);
            LineTo(item->hDC, item->rcItem.right - inset, y);
            SelectObject(item->hDC, oldPen);
            DeleteObject(pen);
            return true;
        }

        const COLORREF textColor = disabled
            ? GetSysColor(COLOR_GRAYTEXT)
            : (selected ? RGB(248, 250, 248) : GetSysColor(COLOR_MENUTEXT));
        SetBkMode(item->hDC, TRANSPARENT);
        SetTextColor(item->hDC, textColor);
        RECT textRect = item->rcItem;
        const int inset = MulDiv(Ui(15), kOperationMenuScalePercent, 100);
        textRect.left += inset;
        textRect.right -= inset;
        DrawTextW(item->hDC, data->text ? data->text : L"", -1, &textRect,
            DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        return true;
    }

    static bool IsActionableInterruptedRecovery(const fasticc::FileCommitRecoveryRecord& record) {
        return record.hasJournal && !record.legacy && record.version == 2u &&
            record.state == fasticc::FileCommitRecoveryState::OriginalMoved &&
            record.originalPathMissing && !record.originalPath.empty() &&
            !record.recoveryPath.empty() && record.journalIdentity.valid &&
            record.journalIdentity.hasStableFileId && record.originalIdentity.valid &&
            record.originalIdentity.hasStableFileId && record.recoveryIdentity.valid &&
            record.recoveryIdentity.hasStableFileId;
    }

    bool CanApplyRecoveryScan(bool quiescent, std::uint64_t commitRevision) const {
        return quiescent && activeFileCommitCount_.load(std::memory_order_acquire) == 0u &&
            fileCommitActivityRevision_.load(std::memory_order_acquire) == commitRevision;
    }

    static bool HasVerifiedExplicitRecovery(const fasticc::FileCommitRecoveryRecord& record) {
        if (!record.hasMapping) return IsActionableInterruptedRecovery(record);
        const auto stable = [](const auto& identity) { return identity.valid && identity.hasStableFileId; };
        return !record.legacy && !record.originalPath.empty() && !record.recoveryPath.empty() &&
            record.mappingPath == record.recoveryPath + L".map" &&
            (record.state == fasticc::FileCommitRecoveryState::Prepared ||
             record.state == fasticc::FileCommitRecoveryState::OriginalMoved) &&
            stable(record.mappingIdentity) && stable(record.sourceIdentity) &&
            stable(record.checkpointIdentity) && stable(record.recoveryIdentity);
    }

    static const fasticc::FileCommitRecoveryRecord* FindNewRecoveryNoticeRecord(
        const std::vector<fasticc::FileCommitRecoveryRecord>& previous,
        const std::vector<fasticc::FileCommitRecoveryRecord>& current) {
        const auto sameIdentity = [](const auto& a, const auto& b) {
            return a.valid == b.valid && (!a.valid || SameFileIdentity(a, b));
        };
        const auto same = [&](const auto& a, const auto& b) {
            return a.originalPath == b.originalPath && a.recoveryPath == b.recoveryPath &&
                a.preparedPath == b.preparedPath && a.journalPath == b.journalPath &&
                a.mappingPath == b.mappingPath && a.state == b.state && a.version == b.version &&
                a.stage == b.stage && a.diagnostic == b.diagnostic && a.hasJournal == b.hasJournal &&
                a.hasMapping == b.hasMapping && a.legacy == b.legacy &&
                a.originalPathMissing == b.originalPathMissing &&
                sameIdentity(a.identity, b.identity) && sameIdentity(a.originalIdentity, b.originalIdentity) &&
                sameIdentity(a.recoveryIdentity, b.recoveryIdentity) &&
                sameIdentity(a.preparedIdentity, b.preparedIdentity) &&
                sameIdentity(a.checkpointIdentity, b.checkpointIdentity) &&
                sameIdentity(a.sourceIdentity, b.sourceIdentity) &&
                sameIdentity(a.mappingIdentity, b.mappingIdentity) &&
                sameIdentity(a.journalIdentity, b.journalIdentity);
        };
        const auto found = std::find_if(current.begin(), current.end(), [&](const auto& record) {
            return IsActionableInterruptedRecovery(record) && std::none_of(previous.begin(), previous.end(),
                [&](const auto& old) { return same(record, old); });
        });
        return found == current.end() ? nullptr : &*found;
    }

    void ReviewRecoveryRecords() {
        if (shuttingDown_.load() || deletedAssetUndoBusy_ || deletePhotoBusy_ ||
            activeFileCommitCount_.load(std::memory_order_acquire) != 0u) return;
        if (discoveredRecoveryRecords_.empty()) { ShowToast(L"当前没有恢复记录"); return; }
        // Discovery is read-only. User intent selects a record; the existing
        // deleted-Undo owner/executor performs the identity-bound copy.
        for (const auto& record : discoveredRecoveryRecords_) {
            const bool eligible = HasVerifiedExplicitRecovery(record) &&
                GetFileAttributesW(record.originalPath.c_str()) == INVALID_FILE_ATTRIBUTES &&
                (GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND);
            const std::wstring message = L"原位置：" + record.originalPath +
                L"\n恢复文件：" + record.recoveryPath + L"\n" + record.diagnostic +
                (eligible ? L"\n\n是否无覆盖恢复到原位置？恢复副本会保留。" :
                 L"\n\n当前记录无法安全恢复或原位置已占用；未覆盖或删除任何文件。");
            const int choice = ShowCenteredMessageBox(hwnd_, message.c_str(), L"Qiewer 文件恢复",
                eligible ? MB_YESNO | MB_DEFBUTTON2 | MB_ICONQUESTION : MB_OK | MB_ICONINFORMATION);
            if (!eligible || choice != IDYES) continue;
            DeletedAssetUndoRecord undo;
            undo.displayPath = record.originalPath;
            undo.wasCurrentNormalPhoto = true;
            undo.files.emplace_back(record.originalPath, record.recoveryPath);
            undo.backupIdentities.emplace_back(record.recoveryPath, record.recoveryIdentity);
            undo.discoveredRecovery = record;
            PushDeletedAssetUndoRecord(std::move(undo));
            UndoLastDeletedAsset();
            return;
        }
    }

    void ShowOperationsMenu() {
        if (!operationsButton_ || workspaceMode_ != WorkspaceMode::Normal) return;
        if (contextPopupWindow_ && IsWindowVisible(contextPopupWindow_) &&
            contextPopupOwnerButton_ == operationsButton_) {
            CloseContextPopup();
            return;
        }
        std::vector<ContextPopupItem> items;
        items.reserve(14u);
        const auto add = [&](UINT id, const wchar_t* text) {
            std::wstring reason;
            const bool enabled = OperationAvailable(id, &reason);
            items.push_back(ContextPopupItem{id, text, enabled, false});
        };
        add(kOperationCompare, L"对比");
        add(kOperationSplit, L"切割图片");
        add(kOperationCollage, L"拼合图片");
        items.push_back(ContextPopupItem{0u, L"", false, true});
        add(kOperationCompress, L"快速压缩");
        items.push_back(ContextPopupItem{kOperationBatchConvert, L"转换磁盘文件", true, false});
        items.push_back(ContextPopupItem{0u, L"", false, true});
        add(kOperationOcr, L"文字识别");
        if (!discoveredRecoveryRecords_.empty())
            items.push_back(ContextPopupItem{kContextRecoveryRecords, L"检查恢复记录", true, false});
        RECT button{};
        GetWindowRect(operationsButton_, &button);
        ShowRoundedContextPopup(std::move(items), button.left, button.top, true, true);
        if (contextPopupWindow_) contextPopupOwnerButton_ = operationsButton_;
    }

    void SwapCompareRoleContentForPromotion(CompareRole firstRole, CompareRole secondRole) {
        if (firstRole == secondRole) return;
        const std::size_t first = CompareRoleIndex(firstRole);
        const std::size_t second = CompareRoleIndex(secondRole);
        CancelCompareFamilyNavigationPlan(true);
        compareSession_.InvalidateLoadAndUpgradeForSwap(first);
        compareSession_.InvalidateLoadAndUpgradeForSwap(second);
        if (compareNativeUpload_ &&
            (compareNativeUpload_->roleIndex == first || compareNativeUpload_->roleIndex == second)) {
            CancelCompareNativeUpload();
        }
        CancelCompareLoadIo(first);
        CancelCompareLoadIo(second);
        CancelCompareDetailUpgradeIo(first);
        CancelCompareDetailUpgradeIo(second);
        compareSession_.SwapPaneBusinessState(first, second);
        std::swap(compareSession_.PaneBitmap()[first], compareSession_.PaneBitmap()[second]);
        std::swap(compareTiledPresentation_[first], compareTiledPresentation_[second]);
        std::swap(compareAnimation_[first], compareAnimation_[second]);
        std::swap(compareCmykProof_[first], compareCmykProof_[second]);
        std::swap(compareSession_.InteractiveProxyBitmap()[first], compareSession_.InteractiveProxyBitmap()[second]);
        compareSession_.SwapInteractiveProxyImages(first, second);
        std::swap(compareThumbnailBrowserStates_[first], compareThumbnailBrowserStates_[second]);
    }

    std::vector<std::wstring> VisibleCompareFilePaths() const {
        std::vector<std::wstring> paths;
        for (int pane = 0; pane < ComparePaneCount(); ++pane) {
            const CompareRole role = CompareRoleAtPane(pane);
            const std::size_t index = CompareRoleIndex(role);
            if (compareSession_.PaneSourceKind()[index] == ImageLoadSourceKind::File) {
                const std::wstring& path = compareSession_.PanePath()[index];
                if (!path.empty()) paths.push_back(path);
            }
            // A candidate already decoding into another visible role is reserved as
            // visible-in-flight. Exclusion must not select the same spare twice.
            if (const auto& pending = compareSession_.PendingSourceByRole()[index];
                pending && pending->kind == ImageLoadSourceKind::File && !pending->path.empty()) {
                paths.push_back(pending->path);
            }
        }
        return paths;
    }

    void FinishCompareExclusionWithoutSpare(CompareRole targetRole, int preferredPane) {
        if (workspaceMode_ != WorkspaceMode::Compare) return;
        const int oldPaneCount = ComparePaneCount();
        const int pane = preferredPane >= 0 ? preferredPane : ComparePaneForRole(targetRole);
        if (oldPaneCount <= 2) {
            CompareRole remainingRole = CompareRole::Original;
            bool foundRemaining = false;
            for (int otherPane = 0; otherPane < oldPaneCount; ++otherPane) {
                const CompareRole role = CompareRoleAtPane(otherPane);
                if (role == targetRole) continue;
                const std::size_t index = CompareRoleIndex(role);
                if (compareSession_.PaneImage()[index] || !compareSession_.PanePath()[index].empty()) {
                    remainingRole = role;
                    foundRemaining = true;
                    break;
                }
            }
            if (!foundRemaining) {
                ShowToast(L"没有可保留的对比图片");
                return;
            }
            if (remainingRole != CompareRole::Original) {
                SwapCompareRoleContentForPromotion(CompareRole::Original, remainingRole);
            }
            ExitCompareWorkspace();
            ShowToast(L"已排除当前照片", fasticc::UiToastKind::ActionSuccess);
            return;
        }

        CompareRole roleToRemove = targetRole;
        if (targetRole == CompareRole::Original) {
            CompareRole promoteRole = CompareRole::Compare1;
            bool foundPromote = false;
            for (int otherPane = 0; otherPane < oldPaneCount; ++otherPane) {
                const CompareRole role = CompareRoleAtPane(otherPane);
                if (role == CompareRole::Original) continue;
                const std::size_t index = CompareRoleIndex(role);
                if (compareSession_.PaneImage()[index] || !compareSession_.PanePath()[index].empty()) {
                    promoteRole = role;
                    foundPromote = true;
                    break;
                }
            }
            if (!foundPromote) return;
            SwapCompareRoleContentForPromotion(CompareRole::Original, promoteRole);
            roleToRemove = promoteRole;
        }
        ClearCompareRoleContent(roleToRemove);

        std::array<CompareRole, 4> newOrder{
            CompareRole::Original, CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3};
        std::size_t write = 1u;
        const auto oldOrder = compareSession_.RoleOrder();
        for (int oldPane = 0; oldPane < oldPaneCount && write < newOrder.size(); ++oldPane) {
            const CompareRole role = oldOrder[static_cast<std::size_t>(oldPane)];
            if (role == CompareRole::Original || role == roleToRemove) continue;
            const std::size_t index = CompareRoleIndex(role);
            if (!compareSession_.PaneImage()[index] && compareSession_.PanePath()[index].empty() &&
                !compareSession_.PendingSourceByRole()[index]) continue;
            newOrder[write++] = role;
        }
        for (CompareRole role : {CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3}) {
            if (write >= newOrder.size()) break;
            bool exists = false;
            for (std::size_t i = 0; i < write; ++i) if (newOrder[i] == role) exists = true;
            if (!exists) newOrder[write++] = role;
        }
        std::array<CompareRole, 3> newMru{newOrder[1], newOrder[2], newOrder[3]};
        compareSession_.SetRoleMru(newMru);
        const CompareLayout newLayout = oldPaneCount - 1 >= 3 ? CompareLayout::ThreeColumns : CompareLayout::TwoVertical;
        compareSession_.ApplyLayout(newLayout, newOrder);
        compareSession_.SetActivePane(std::clamp(pane, 0, oldPaneCount - 2));
        RefreshCompareLayoutButtonVisuals();
        RefreshCompareInspectionStateAfterMutation();
        LayoutToolbarButtons();
        UpdateToolbarState();
        UpdateTitle();
        InvalidateVisibleComparePanes();
        ShowToast(L"已排除当前照片", fasticc::UiToastKind::ActionSuccess);
    }

    void ContinueCompareExclusionReplacement(CompareRole targetRole, int preferredPane) {
        if (workspaceMode_ != WorkspaceMode::Compare) return;
        const std::size_t targetIndex = CompareRoleIndex(targetRole);
        if (targetIndex >= 4u || compareSession_.PendingSourceByRole()[targetIndex]) return;
        const std::vector<std::wstring> visiblePaths = VisibleCompareFilePaths();
        if (const auto spare = compareSession_.NextEligibleCandidate(visiblePaths)) {
            StartCompareLoadForRole(FileImageLoadSource(*spare), targetRole, CompareLoadReason::Exclusion);
            const int pane = ComparePaneForRole(targetRole);
            if (pane >= 0) compareSession_.SetActivePane(pane);
            return;
        }
        FinishCompareExclusionWithoutSpare(targetRole, preferredPane);
    }

    void ExcludeCompareContextPane() {
        if (workspaceMode_ != WorkspaceMode::Compare || compareContextPane_ < 0 ||
            compareContextPane_ >= ComparePaneCount() || autoCompareTransferActive_) return;
        const int pane = compareContextPane_;
        const CompareRole targetRole = CompareRoleAtPane(pane);
        const std::size_t targetIndex = CompareRoleIndex(targetRole);
        if (compareSession_.PendingSourceByRole()[targetIndex]) {
            ShowToast(L"该窗格正在替换图片，请稍候");
            return;
        }
        if (compareSession_.PaneSourceKind()[targetIndex] != ImageLoadSourceKind::File ||
            compareSession_.PanePath()[targetIndex].empty()) {
            ShowToast(L"当前内容不是可排除的文件图片");
            return;
        }
        const std::wstring excludedPath = compareSession_.PanePath()[targetIndex];
        compareSession_.ExcludeCandidate(excludedPath);
        ContinueCompareExclusionReplacement(targetRole, pane);
    }

    bool RevealPathInExplorer(const std::wstring& path) const {
        if (path.empty()) return false;
        const std::wstring parameters = L"/select,\"" + path + L"\"";
        return reinterpret_cast<INT_PTR>(ShellExecuteW(
            hwnd_, L"open", L"explorer.exe", parameters.c_str(), nullptr, SW_SHOWNORMAL)) > 32;
    }

    void ShowComparePaneContextMenu(int x, int y) {
        if (workspaceMode_ != WorkspaceMode::Compare || !IsCompareVisualMode()) return;
        if (autoCompareTransferActive_) {
            ShowToast(L"正在接入其他 Qiewer 窗口，请稍候");
            return;
        }
        POINT client{};
        if (x == -1 && y == -1) {
            const int activePane = std::clamp(compareSession_.ActivePane(), 0, ComparePaneCount() - 1);
            const auto rects = ComparePaneRects();
            const D2D1_RECT_F rect = rects[static_cast<std::size_t>(activePane)];
            client = POINT{
                static_cast<LONG>((rect.left + rect.right) * 0.5f),
                static_cast<LONG>((rect.top + rect.bottom) * 0.5f)};
            POINT screen = client;
            ClientToScreen(hwnd_, &screen);
            x = screen.x;
            y = screen.y;
        } else {
            client = POINT{x, y};
            ScreenToClient(hwnd_, &client);
        }
        const int pane = ComparePaneAtPoint(client.x, client.y);
        if (pane < 0 || pane >= ComparePaneCount()) return;
        const CompareRole role = CompareRoleAtPane(pane);
        const std::size_t index = CompareRoleIndex(role);
        if (IsComparisonRole(role)) TouchCompareRoleMru(role);

        // Freeze the pane, role, and real file path now. The rounded popup
        // dispatches its command asynchronously while the pointer moves.
        const ImageLoadSourceKind capturedSourceKind = compareSession_.PaneSourceKind()[index];
        const std::wstring capturedPanePath = compareSession_.PanePath()[index];
        const bool hasRealFile = capturedSourceKind == ImageLoadSourceKind::File && !capturedPanePath.empty();
        const bool hasLoadedImage = compareSession_.PaneImage()[index] != nullptr;
        const bool roleReplacementPending = compareSession_.PendingSourceByRole()[index].has_value();
        const fasticc::OperationGate contextOperationGate = CurrentOperationGate();
        const bool canAutoExportFormat = hasRealFile && IsAutoExportImageExtension(capturedPanePath);
        const bool canAutoExportNow = canAutoExportFormat && !roleReplacementPending &&
            contextOperationGate.CanStartAutoImageExport().allowed && !batchConversionDialogActive_;

        std::vector<ContextPopupItem> items;
        if (ComparePaneCount() >= 2) {
            items.push_back({kCompareContextAlignActive, L"对齐到活动窗", true, false});
            if (IsComparisonRole(role)) items.push_back({kCompareContextToggleFixed,
                compareSession_.RoleFixed(role) ? L"✓ 固定对照（点击切换为跟随原图组）" : L"✓ 跟随原图组（点击切换为固定对照）",
                !roleReplacementPending && !compareSession_.FamilyNavigationPlan().active, false});
            items.push_back({kCompareCurtainVertical,
                compareCurtainActive_ && compareCurtainVertical_ ? L"✓ 垂直幕帘" : L"垂直幕帘", true, false});
            items.push_back({kCompareCurtainHorizontal,
                compareCurtainActive_ && !compareCurtainVertical_ ? L"✓ 水平幕帘" : L"水平幕帘", true, false});
            if (compareCurtainActive_) items.push_back({kCompareCurtainExit, L"退出幕帘", true, false});
        }

        if (IsComparisonRole(role) && ComparePaneCount() < 4) {
            bool addedDivider = false;
            for (CompareRole candidate : {CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3}) {
                if (candidate == role || CompareRoleVisible(candidate)) continue;
                const std::size_t candidateIndex = CompareRoleIndex(candidate);
                if (!compareSession_.PaneImage()[candidateIndex] && !compareSession_.PendingSourceByRole()[candidateIndex]) continue;
                if (!addedDivider) {
                    items.push_back({0u, L"", false, true});
                    addedDivider = true;
                }
                items.push_back({CompareSwitchCommand(candidate),
                    std::wstring(L"切换到") + CompareRoleImageLabel(candidate), true, false});
            }
        }

        if (hasRealFile) {
            items.push_back({0u, L"", false, true});
            const std::wstring editTarget = fasticc::EditorExecutableDisplayName(PreferredEditorForPath(capturedPanePath));
            if (editTarget != L"未设置") {
                items.push_back({kCompareContextExternalEdit, L"用 " + editTarget + L" 打开",
                    contextOperationGate.CanStartExternalEdit().allowed, false});
            }
            if (canAutoExportFormat) {
                items.push_back({kCompareExportPaneImage, L"导出图片", canAutoExportNow, false});
            }
            if (CompareRawJpegCounterpart(index).has_value()) {
                items.push_back({kCompareContextRawJpegMember,
                    IsRawExtension(capturedPanePath) ? L"查看同组 JPG" : L"查看同组 RAW",
                    CanSwitchCompareFormat(index), false});
            }
            items.push_back({kCompareContextAddToCandidateStrip, L"加入对比临时区", !roleReplacementPending, false});
        }

        items.push_back({0u, L"", false, true});
        items.push_back({kCompareContextCopyImage, L"复制图片", hasLoadedImage, false});
        items.push_back({kCompareContextCopyOriginalFile, L"复制原文件", CanCopyFileAtPath(capturedPanePath), false});
        items.push_back({kCompareContextCopyPath, L"复制文件路径", hasRealFile, false});
        items.push_back({kCompareContextReveal, L"打开文件所在位置", hasRealFile, false});
        items.push_back({0u, L"", false, true});
        items.push_back({kComparePasteImage,
            role == CompareRole::Original ? L"粘贴并替换原图…" : L"粘贴图片",
            ClipboardImageAvailable(), false});

        if (hasRealFile) {
            items.push_back({0u, L"", false, true});
            items.push_back({kCompareExcludePane, L"排除当前照片", !roleReplacementPending, false});
            items.push_back({kCompareDeletePane, L"删除此照片", !roleReplacementPending, false});
        }

        ShowRoundedContextPopup(std::move(items), x, y, false, false, hasRealFile);
        if (contextPopupWindow_) {
            compareContextPane_ = pane;
            contextMenuTargetRole_ = role;
            PendingCompareContextTarget frozen{};
            frozen.armed = true;
            frozen.pane = pane;
            frozen.role = role;
            frozen.path = capturedPanePath;
            frozen.sourceKind = capturedSourceKind;
            pendingCompareContextTarget_ = std::move(frozen);
            if (canAutoExportNow) {
                PendingContextExportTarget target{};
                target.path = capturedPanePath;
                target.context.source = AutoImageExportRequestSource::ComparePaneContextMenu;
                target.context.comparePane = pane;
                target.context.compareRole = role;
                target.expectedCommandId = kCompareExportPaneImage;
                target.armed = true;
                pendingContextExport_ = std::move(target);
            }
        }
    }

    void DeleteCompareContextPane() {
        if (workspaceMode_ != WorkspaceMode::Compare || compareContextPane_ < 0 ||
            compareContextPane_ >= ComparePaneCount() || autoCompareTransferActive_) return;
        const int pane = compareContextPane_;
        const CompareRole role = CompareRoleAtPane(pane);
        const std::size_t index = CompareRoleIndex(role);
        const std::wstring path = compareSession_.PanePath()[index];
        compareContextPane_ = -1;
        if (role == CompareRole::Original && dirty_) {
            ShowCenteredMessageBox(hwnd_,
                L"当前原图有未保存的修改。请先退出对比，保存或放弃当前修改后，再删除原图。",
                L"Qiewer", MB_OK | MB_ICONWARNING);
            return;
        }
        if (compareSession_.PendingSourceByRole()[index]) {
            ShowToast(L"该窗格正在替换图片，请稍候");
            return;
        }
        DeletePhotoAsset(path, true, pane, role);
    }

    bool EmbeddedEditorImageRect(RECT& out) const {
        if (!currentImage_ || !bitmap_) return false;
        const D2D1_RECT_F destination = DestinationRect();
        out.left = static_cast<LONG>(std::lround(destination.left));
        out.top = static_cast<LONG>(std::lround(destination.top));
        out.right = static_cast<LONG>(std::lround(destination.right));
        out.bottom = static_cast<LONG>(std::lround(destination.bottom));
        return out.right > out.left && out.bottom > out.top;
    }

    bool AiElementEditActive() const noexcept {
        return aiElementEditWindow_ && qiewer::aiedit::IsWorkspace(aiElementEditWindow_);
    }

    void LayoutAiElementEdit() {
        if (!AiElementEditActive()) return;
        RECT rc{};
        if (!GetClientRect(hwnd_, &rc)) return;
        rc.top = std::min<LONG>(rc.bottom, CustomTitleBarHeightPx());
        qiewer::aiedit::Resize(aiElementEditWindow_, rc);
        RECT imageRect{};
        if (EmbeddedEditorImageRect(imageRect))
            qiewer::aiedit::SetHostImageRect(aiElementEditWindow_, imageRect);
        if (usingFlipModelPipeline_) SyncD2dCanvasRegion();
    }

    void EnterAiElementEdit() {
        if (AiElementEditActive()) {
            SetFocus(aiElementEditWindow_);
            return;
        }
        if (workspaceMode_ != WorkspaceMode::Normal || SequenceActive() ||
            advancedPreviewHost_.AdvancedActive() || PsdQuickEditActive()) {
            ShowToast(L"请先退出当前模式再编辑 AI");
            return;
        }
        const std::wstring path = CurrentSourcePath();
        if (path.empty() || !IsAiExtension(path)) {
            ShowToast(L"当前文件不是 AI");
            return;
        }
        const auto source = qiewer::aiedit::InspectAiDocument(path);
        if (!source.HasEmbeddedPdf()) {
            ShowToast(source.kind == qiewer::aiedit::AiDocumentKind::LegacyPostScript
                ? L"此 AI 没有可拆解的 PDF 兼容数据"
                : L"当前 AI 无法进入元素编辑工作区", fasticc::UiToastKind::WarningOrError);
            return;
        }
        CloseContextPopup();
        // Ready/commit: keep the complete browse frame untouched while the embedded
        // editor captures its entry preview and creates its child workspace.
        qiewer::aiedit::OpenOptions options;
        options.parent = hwnd_;
        options.instance = instance_;
        options.path = path;
        options.generation = imageLoad_.CurrentGeneration();
        options.hostImageRectValid = EmbeddedEditorImageRect(options.hostImageRect);
        options.animateEntry = settings_.uiAnimations;
        // AI editing must never present the single-image/XMP thumbnail as if it
        // were the editable document. The workspace reads Illustrator's PDF
        // compatibility data and paints only that parsed result. While the
        // worker opens the document, its explicit loading state is a more
        // honest hand-off than copying browse pixels into the editor.
        aiElementEditWindow_ = qiewer::aiedit::Open(options);
        if (!aiElementEditWindow_) {
            ShowToast(L"AI 元素工作区启动失败", fasticc::UiToastKind::WarningOrError);
            return;
        }
        // Commit the AI workspace as one visual frame. Open() creates the
        // native child hierarchy synchronously, so suppress its intermediate
        // paints while the host toolbar is hidden and the child is placed at
        // the final client geometry. Without this hand-off the old browsing
        // toolbar can remain composited underneath the enlarged AI surface.
        SendMessageW(aiElementEditWindow_, WM_SETREDRAW, FALSE, 0);
        aiElementEditGeneration_ = options.generation;
        toolbarAutoHideProgress_ = 1.0f;
        toolbarAutoHideTarget_ = 1.0f;
        toolbarAutoHideAnimating_ = false;
        LayoutAiElementEdit();
        LayoutToolbarButtons();
        UpdateToolbarState();
        // The parent owns the previous D2D frame. Clear it once at the mode
        // boundary, then synchronously present the already-laid-out AI child so
        // no stale browser toolbar or scaled snapshot survives below it.
        InvalidateRect(hwnd_, nullptr, FALSE);
        SendMessageW(aiElementEditWindow_, WM_SETREDRAW, TRUE, 0);
        SetWindowPos(aiElementEditWindow_, HWND_TOP, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        // This is the first visible frame for a hierarchy created hidden.
        // Repaint the workspace and every child control atomically; otherwise
        // WS_CLIPCHILDREN can preserve browse-frame pixels in child rectangles
        // that have not received their first paint yet.
        RedrawWindow(aiElementEditWindow_, nullptr, nullptr,
            RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN | RDW_UPDATENOW);
        SetFocus(aiElementEditWindow_);
        InvalidateToolbarPanel();
    }

    void HandleAiPhotoshopSend(qiewer::aiedit::PhotoshopSendRequest* rawRequest) {
        std::unique_ptr<qiewer::aiedit::PhotoshopSendRequest> request(rawRequest);
        if (!request) return;
        const auto retainTemporaryDirectory = [](const std::wstring& directory) {
            if (directory.empty()) return;
            fasticc::AppendDiagnosticLogVerbose(L"AI_EXPORT_RETAINED", directory);
        };
        if (request->generation != aiElementEditGeneration_ || request->paths.empty() ||
            shuttingDown_.load(std::memory_order_acquire)) {
            retainTemporaryDirectory(request->tempDirectory);
            return;
        }
        std::wstring photoshop = settings_.staticImageEditorExecutable;
        if (!IsPhotoshopExecutable(photoshop) || GetFileAttributesW(photoshop.c_str()) == INVALID_FILE_ATTRIBUTES)
            photoshop.clear();
        const std::uint64_t generation = request->generation;
        const std::wstring sourcePath = request->sourcePath;
        const std::wstring tempDirectory = request->tempDirectory;
        if (!ArmOwnerCompletionTimer()) {
            retainTemporaryDirectory(tempDirectory);
            ShowToast(L"无法启动 Photoshop 结果通知；暂存保留：" + tempDirectory, fasticc::UiToastKind::WarningOrError);
            return;
        }
        std::vector<std::wstring> paths = std::move(request->paths);
        ReapAuxiliaryThreads();
        aiPhotoshopInFlight_.fetch_add(1u, std::memory_order_acq_rel);
        try {
            auxiliaryThreads_.emplace_back([this, generation, sourcePath, tempDirectory,
                    paths = std::move(paths), photoshop = std::move(photoshop)]() mutable {
                fasticc::PrepareCurrentThreadCrashDiagnostics();
                struct InFlightGuard {
                    std::atomic<unsigned>& count;
                    ~InFlightGuard() noexcept { count.fetch_sub(1u, std::memory_order_acq_rel); }
                } inFlightGuard{aiPhotoshopInFlight_};
                bool published = false;
                try {
                    if (ControlledGuiValidationMode() &&
                        GetEnvironmentVariableW(L"QIEWER_TEST_FAIL_AI_PHOTOSHOP_WORKER", nullptr, 0u) != 0u) {
                        throw std::runtime_error("controlled-ai-photoshop-worker-failure");
                    }
                    auto result = std::make_unique<AiPhotoshopAsyncResult>();
                    result->generation = generation;
                    result->sourcePath = sourcePath;
                    result->tempDirectory = tempDirectory;
                    std::wstring resolved = photoshop;
                    if (resolved.empty()) resolved = fasticc::DetectInstalledEditors([this]{ return shuttingDown_.load(); }).photoshop;
                    if (shuttingDown_.load()) {
                        result->error = L"发送 Photoshop 已取消";
                    } else if (resolved.empty()) {
                        result->error = L"未检测到 Adobe Photoshop";
                    } else {
                        for (const auto& path : paths) {
                            if (shuttingDown_.load()) { result->error = L"发送 Photoshop 已取消"; break; }
                            if (!fasticc::LaunchEditor(hwnd_, resolved, path)) {
                                result->error = L"Photoshop 打开 AI 元素失败";
                                break;
                            }
                            result->launchedPaths.push_back(path);
                        }
                    }
                    if (!result->tempDirectory.empty()) {
                        fasticc::AppendDiagnosticLogVerbose(L"AI_EXPORT_RETAINED", result->tempDirectory);
                        if (!result->error.empty())
                            result->error += L"；暂存保留供检查：" + result->tempDirectory;
                    }
                    const auto publication = aiPhotoshopMailbox_.PublishRetained(std::move(result), [this](std::uintptr_t id) {
                        return PostMessageW(hwnd_, kMessageAiPhotoshopReady, 0, static_cast<LPARAM>(id)) != FALSE;
                    });
                    published = publication.id != 0u;
                } catch (...) {
                    if (!tempDirectory.empty()) {
                        try { fasticc::AppendDiagnosticLogVerbose(L"AI_EXPORT_RETAINED", tempDirectory); } catch (...) {}
                    }
                }
                if (!published && !shuttingDown_.load(std::memory_order_acquire)) {
                    auto recorded = aiPhotoshopTerminalFailure_.load(std::memory_order_acquire);
                    while (recorded < generation && !aiPhotoshopTerminalFailure_.compare_exchange_weak(
                            recorded, generation, std::memory_order_acq_rel)) {}
                }
            });
        } catch (...) {
            aiPhotoshopInFlight_.fetch_sub(1u, std::memory_order_acq_rel);
            if (!OwnerCompletionTransportActive()) StopOwnerCompletionTimer();
            retainTemporaryDirectory(tempDirectory);
            ShowToast(L"无法启动 Photoshop 发送任务；暂存保留：" + tempDirectory, fasticc::UiToastKind::WarningOrError);
        }
    }

    void HandleAiPhotoshopReady(AiPhotoshopAsyncResult* rawResult) {
        std::unique_ptr<AiPhotoshopAsyncResult> result(rawResult);
        if (!result) return;
        if (result->generation != aiElementEditGeneration_) {
            if (result->launchedPaths.empty() && !result->tempDirectory.empty()) {
                fasticc::AppendDiagnosticLogVerbose(L"AI_EXPORT_RETAINED", result->tempDirectory);
            }
            return;
        }
        if (!result->error.empty()) {
            ShowToast(L"已发送 " + std::to_wstring(result->launchedPaths.size()) + L" 个 AI 元素；" + result->error,
                fasticc::UiToastKind::WarningOrError);
            return;
        }
        ShowToast(L"已发送 " + std::to_wstring(result->launchedPaths.size()) + L" 个 AI 元素到 Photoshop",
            fasticc::UiToastKind::ActionSuccess);
    }

    bool PsdQuickEditActive() const noexcept {
        return psdQuickEditWindow_ && qiewer::psdedit::IsWorkspace(psdQuickEditWindow_);
    }

    void LayoutPsdQuickEdit() {
        if (!PsdQuickEditActive()) return;
        RECT rc{};
        if (!GetClientRect(hwnd_, &rc)) return;
        rc.top = std::min<LONG>(rc.bottom, CustomTitleBarHeightPx());
        qiewer::psdedit::Resize(psdQuickEditWindow_, rc);
        RECT imageRect{};
        if (EmbeddedEditorImageRect(imageRect))
            qiewer::psdedit::SetHostImageRect(psdQuickEditWindow_, imageRect);
        if (usingFlipModelPipeline_) SyncD2dCanvasRegion();
    }

    void PreparePsdEditorEntryPreview(
        qiewer::psdedit::OpenOptions& options,
        const FileIdentityRecord& sourceIdentity,
        std::vector<BYTE>& scaledPixels) const {
        if (!currentImageMatchesSource_ || !currentImage_ ||
            !SamePath(displayedSourceIdentityPath_, options.path) ||
            !SameFileIdentity(displayedSourceIdentity_, sourceIdentity)) return;

        const UINT width = currentImage_->width;
        const UINT height = currentImage_->height;
        const UINT edge = std::max(width, height);
        const std::uint64_t pixelCount = static_cast<std::uint64_t>(width) * height;
        if (!pixelCount || pixelCount > (std::numeric_limits<std::size_t>::max)() / 4u) return;
        const std::size_t bytes = static_cast<std::size_t>(pixelCount) * 4u;
        // The PSD editor composites and paints in sRGB without monitor ICC
        // transforms; pass working sRGB so exact-preview replacement does not
        // shift colors on custom-ICC monitors.
        const auto& pixels = currentImage_->srgbPixels;
        if (pixels.size() != bytes) return;

        // Open copies the borrowed premultiplied BGRA pixels. Reuse the
        // source buffer directly when it already fits the transition budget.
        if (edge <= qiewer::psdedit::kHostPreviewMaxEdge) {
            options.hostPreviewBgra = pixels.data();
            options.hostPreviewBytes = bytes;
            options.hostPreviewWidth = width;
            options.hostPreviewHeight = height;
            return;
        }

        const double scale = static_cast<double>(qiewer::psdedit::kHostPreviewMaxEdge) / edge;
        const UINT targetWidth = std::max<UINT>(1u, static_cast<UINT>(std::lround(width * scale)));
        const UINT targetHeight = std::max<UINT>(1u, static_cast<UINT>(std::lround(height * scale)));
        scaledPixels.resize(static_cast<std::size_t>(targetWidth) * targetHeight * 4u);
        for (UINT y = 0; y < targetHeight; ++y) {
            const auto sourceY = static_cast<std::size_t>(y) * height / targetHeight;
            for (UINT x = 0; x < targetWidth; ++x) {
                const auto sourceX = static_cast<std::size_t>(x) * width / targetWidth;
                std::memcpy(scaledPixels.data() + (static_cast<std::size_t>(y) * targetWidth + x) * 4u,
                    pixels.data() + (sourceY * width + sourceX) * 4u, 4u);
            }
        }
        options.hostPreviewBgra = scaledPixels.data();
        options.hostPreviewBytes = scaledPixels.size();
        options.hostPreviewWidth = targetWidth;
        options.hostPreviewHeight = targetHeight;
    }

    void EnterPsdQuickEdit() {
        if (PsdQuickEditActive()) {
            SetFocus(psdQuickEditWindow_);
            return;
        }
        if (workspaceMode_ != WorkspaceMode::Normal || SequenceActive() ||
            advancedPreviewHost_.AdvancedActive()) {
            ShowToast(L"请先退出当前模式再编辑 PSD");
            return;
        }
        const std::wstring path = CurrentSourcePath();
        if (path.empty() || !IsPsdExtension(path)) {
            ShowToast(L"当前文件不是 PSD/PSB");
            return;
        }
        CloseContextPopup();
        // Retain the Viewer frame and processing HUD until the layer list is ready.
        BeginOverlayLease(fasticc::OverlayLeaseKind::PsdEditPrepare, psdQuickEditGeneration_, L"正在准备 PSD 编辑…");
        RefreshUiFeedbackTicker();
        InvalidateRect(hwnd_, nullptr, FALSE);
        UpdateWindow(hwnd_);

        qiewer::psdedit::OpenOptions options;
        options.parent = hwnd_;
        options.instance = instance_;
        options.path = path;
        options.generation = imageLoad_.CurrentGeneration();
        options.hostImageRectValid = EmbeddedEditorImageRect(options.hostImageRect);
        options.animateEntry = settings_.uiAnimations;
        options.deferShowUntilReady = true;
        const auto compositeSourceIdentity = QueryFileIdentity(path, fasticc::FileIdentityQuerySite::DecodeBefore);
        std::vector<BYTE> scaledEntryPreview;
        PreparePsdEditorEntryPreview(options, compositeSourceIdentity, scaledEntryPreview);
        options.compositePreviewDecoder = [compositeSourceIdentity](const std::wstring& source, std::uint32_t edge,
                psdtext::RgbRaster& raster, std::string& note, const std::function<bool()>& cancelled) {
            if (cancelled && cancelled()) return false;
            const auto before = QueryFileIdentity(source, fasticc::FileIdentityQuerySite::DecodeBefore);
            if (!before.valid || !SameFileIdentity(compositeSourceIdentity, before)) return false;
            const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            IWICImagingFactory* factory = nullptr;
            CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
            std::shared_ptr<DecodedImage> decoded;
            HRESULT result = E_FAIL;
            try { if (factory) result = DecodePsdComposite(factory, source, L"", decoded, edge, false, cancelled); }
            catch (...) { result = E_FAIL; }
            SafeRelease(factory);
            ClearWorkerColorContextCache();
            if (SUCCEEDED(com)) CoUninitialize();
            if (FAILED(result) || !decoded || (cancelled && cancelled()) ||
                !SameFileIdentity(before, QueryFileIdentity(source, fasticc::FileIdentityQuerySite::DecodeAfter))) return false;
            const std::size_t pixels = static_cast<std::size_t>(decoded->width) * decoded->height;
            if (decoded->srgbPixels.size() != pixels * 4u) return false;
            raster.width = decoded->width; raster.height = decoded->height;
            raster.rgb.resize(pixels * 3u); raster.alpha.resize(pixels);
            bool opaque = true;
            for (std::size_t p = 0; p < pixels; ++p) {
                if ((p & 65535u) == 0u && cancelled && cancelled()) return false;
                const auto* bgra = decoded->srgbPixels.data() + p * 4u;
                auto* rgb = raster.rgb.data() + p * 3u;
                const unsigned alpha = bgra[3];
                // DecodedImage stores premultiplied sRGB; native RGB raster is straight.
                for (int c = 0; c < 3; ++c)
                    rgb[c] = alpha ? static_cast<std::uint8_t>(std::min(255u, (unsigned(bgra[2-c])*255u+alpha/2u)/alpha)) : 0u;
                raster.alpha[p] = static_cast<std::uint8_t>(alpha); opaque = opaque && alpha == 255u;
            }
            if (opaque) raster.alpha.clear();
            note = "host composite preview (sRGB)";
            fasticc::AppendDiagnosticLog(L"PSD_EDITOR_COMPOSITE", L"ready " + std::to_wstring(raster.width) + L"x" +
                std::to_wstring(raster.height) + L" source=" + source);
            return true;
        };
        psdQuickEditWindow_ = qiewer::psdedit::Open(options);
        if (!psdQuickEditWindow_) {
            CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::PsdEditPrepare);
            RefreshUiFeedbackTicker();
            InvalidateRect(hwnd_, nullptr, FALSE);
            ShowToast(L"PSD 编辑工作区启动失败", fasticc::UiToastKind::WarningOrError);
            return;
        }
        psdQuickEditGeneration_ = options.generation;
        psdQuickEditReloadAfterClose_ = false;
        psdQuickEditPendingReady_ = true;
        LayoutPsdQuickEdit();
        LayoutToolbarButtons();
        UpdateToolbarState();
        if (editorExitButton_ && IsWindow(editorExitButton_)) {
            SetWindowPos(editorExitButton_, HWND_TOP, 0, 0, 0, 0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW | SWP_NOACTIVATE);
        }
    }

    bool ModelContextMenuAvailable() const {
        return workspaceMode_ == WorkspaceMode::Normal && !normalThumbnailBrowserState_.visible &&
            CurrentBrowseContentIsModel() &&
            (advancedPreviewHost_.ActiveMode() == qiewer::preview::AdvancedPreviewMode::Model3D ||
                (modelStaticPreviewActive_ && !modelRealtimeActivationPending_));
    }

    std::vector<ContextPopupItem> BuildModelShadingMenuItems() const {
        const bool realtimeModel = !modelStaticPreviewActive_ &&
            advancedPreviewHost_.ActiveMode() == qiewer::preview::AdvancedPreviewMode::Model3D;
        const bool canRecompute = realtimeModel && advancedPreviewHost_.HasModelShadingTopology();
        const auto activeMode = realtimeModel
            ? advancedPreviewHost_.ModelShadingMode()
            : qiewer::preview::ModelShadingMode::Original;
        const std::uint16_t angleDeg = realtimeModel
            ? advancedPreviewHost_.ModelShadingAngleDeg()
            : qiewer::preview::kDefaultModelShadingAngleDeg;
        std::vector<ContextPopupItem> items;
        items.reserve(5u);
        items.push_back({kContextModelShadingAngle,
            L"平滑着色（" + std::to_wstring(angleDeg) + L"°）",
            canRecompute, false, activeMode == qiewer::preview::ModelShadingMode::Angle});
        items.push_back({kContextModelShadingFlat, L"平直着色", canRecompute, false,
            activeMode == qiewer::preview::ModelShadingMode::Flat});
        items.push_back({kContextModelShadingOriginal, L"原始着色", true, false,
            activeMode == qiewer::preview::ModelShadingMode::Original});
        items.push_back({0u, L"", false, true});
        items.push_back({kContextModelShadingAngleCustom, L"    设置平滑角度…（0–180°）", canRecompute, false});
        return items;
    }

    std::optional<std::uint16_t> PromptModelShadingAngleDeg(std::uint16_t currentDeg) {
        struct DialogState {
            HWND edit = nullptr;
            HWND okBtn = nullptr;
            HWND cancelBtn = nullptr;
            HWND hoveredBtn = nullptr;
            HFONT font = nullptr;
            HBRUSH bgBrush = nullptr;
            HBRUSH cardBrush = nullptr;
            UINT dpi = 96u;
            bool accepted = false;
            std::uint16_t angleDeg = qiewer::preview::kDefaultModelShadingAngleDeg;
            bool closed = false;
        } state{};
        state.angleDeg = std::min<std::uint16_t>(currentDeg, qiewer::preview::kMaxModelShadingAngleDeg);
        state.dpi = std::max<UINT>(96u, GetDpiForWindow(hwnd_));
        state.bgBrush = CreateSolidBrush(qiewer::editorshell::kPanelColor);
        state.cardBrush = CreateSolidBrush(qiewer::editorshell::kSurfaceCard);

        static constexpr wchar_t kClassName[] = L"QiewerShadingAngleDialog";
        const HINSTANCE hInst = GetModuleHandleW(nullptr);
        WNDCLASSEXW wc{};
        if (!GetClassInfoExW(hInst, kClassName, &wc)) {
            wc.cbSize = sizeof(wc);
            wc.lpfnWndProc = [](HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) -> LRESULT {
                auto* st = reinterpret_cast<DialogState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
                if (msg == WM_NCCREATE) {
                    const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
                    st = reinterpret_cast<DialogState*>(cs->lpCreateParams);
                    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
                    return TRUE;
                }
                if (!st) return DefWindowProcW(hwnd, msg, wParam, lParam);
                const auto s = [st](int px) { return MulDiv(px, static_cast<int>(st->dpi), 96); };
                switch (msg) {
                case WM_PAINT: {
                    PAINTSTRUCT ps{};
                    HDC dc = BeginPaint(hwnd, &ps);
                    RECT client{};
                    GetClientRect(hwnd, &client);
                    if (st->bgBrush) FillRect(dc, &client, st->bgBrush);
                    RECT card{s(14), s(14), client.right - s(14), s(84)};
                    qiewer::editorshell::PaintSmoothRoundRect(
                        dc, card, static_cast<float>(s(10)),
                        qiewer::editorshell::kPanelColor, true, qiewer::editorshell::kSurfaceCard,
                        true, qiewer::editorshell::kDividerColor,
                        std::max(1.0f, static_cast<float>(st->dpi) / 96.0f));
                    EndPaint(hwnd, &ps);
                    return 0;
                }
                case WM_CTLCOLORSTATIC: {
                    HDC hdc = reinterpret_cast<HDC>(wParam);
                    SetBkMode(hdc, TRANSPARENT);
                    SetTextColor(hdc, qiewer::editorshell::kTextPrimary);
                    return reinterpret_cast<INT_PTR>(st->cardBrush ? st->cardBrush : GetStockObject(WHITE_BRUSH));
                }
                case WM_CTLCOLOREDIT: {
                    HDC hdc = reinterpret_cast<HDC>(wParam);
                    SetBkMode(hdc, OPAQUE);
                    SetBkColor(hdc, qiewer::editorshell::kSurfaceCard);
                    SetTextColor(hdc, qiewer::editorshell::kTextPrimary);
                    return reinterpret_cast<INT_PTR>(st->cardBrush ? st->cardBrush : GetStockObject(WHITE_BRUSH));
                }
                case WM_DRAWITEM: {
                    const auto* draw = reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
                    if (!draw || draw->CtlType != ODT_BUTTON) break;
                    if (st->bgBrush) FillRect(draw->hDC, &draw->rcItem, st->bgBrush);
                    RECT rc = draw->rcItem;
                    InflateRect(&rc, -s(1), -s(1));
                    const bool primary = draw->CtlID == IDOK;
                    const bool pressed = (draw->itemState & ODS_SELECTED) != 0;
                    const bool hovered = st->hoveredBtn == draw->hwndItem;
                    const COLORREF fill = primary
                        ? (pressed ? qiewer::editorshell::kPrimarySubmitPress
                            : hovered ? qiewer::editorshell::kPrimarySubmitHover
                            : qiewer::editorshell::kPrimarySubmit)
                        : (pressed ? qiewer::editorshell::kBrandPressedFill
                            : hovered ? qiewer::editorshell::kBrandHoverFill
                            : qiewer::editorshell::kSurfaceCard);
                    const COLORREF border = primary
                        ? fill
                        : ((draw->itemState & ODS_FOCUS) ? qiewer::editorshell::kToolAccent
                            : hovered ? qiewer::editorshell::kToolSelectedBorder
                            : qiewer::editorshell::kControlBorder);
                    qiewer::editorshell::PaintSmoothRoundRect(
                        draw->hDC, rc, static_cast<float>(s(7)),
                        qiewer::editorshell::kPanelColor, true, fill, true, border,
                        std::max(1.0f, static_cast<float>(st->dpi) / 96.0f));
                    wchar_t label[32]{};
                    GetWindowTextW(draw->hwndItem, label, static_cast<int>(std::size(label)));
                    SetBkMode(draw->hDC, TRANSPARENT);
                    SetTextColor(draw->hDC, primary ? RGB(255, 255, 255) : qiewer::editorshell::kTextPrimary);
                    const HGDIOBJ oldFont = st->font ? SelectObject(draw->hDC, st->font) : nullptr;
                    DrawTextW(draw->hDC, label, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                    if (oldFont) SelectObject(draw->hDC, oldFont);
                    if ((draw->itemState & ODS_FOCUS) != 0) {
                        RECT focus = rc;
                        InflateRect(&focus, -s(3), -s(3));
                        DrawFocusRect(draw->hDC, &focus);
                    }
                    return TRUE;
                }
                case WM_MOUSEMOVE: {
                    POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                    HWND child = ChildWindowFromPointEx(hwnd, pt, CWP_SKIPINVISIBLE);
                    HWND next = (child == st->okBtn || child == st->cancelBtn) ? child : nullptr;
                    if (next != st->hoveredBtn) {
                        HWND prev = st->hoveredBtn;
                        st->hoveredBtn = next;
                        if (prev) InvalidateRect(prev, nullptr, FALSE);
                        if (next) InvalidateRect(next, nullptr, FALSE);
                    }
                    TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
                    TrackMouseEvent(&tme);
                    break;
                }
                case WM_MOUSELEAVE:
                    if (st->hoveredBtn) {
                        HWND prev = st->hoveredBtn;
                        st->hoveredBtn = nullptr;
                        InvalidateRect(prev, nullptr, FALSE);
                    }
                    break;
                case WM_COMMAND: {
                    const WORD id = LOWORD(wParam);
                    if (id == IDOK) {
                        wchar_t buf[32]{};
                        GetWindowTextW(st->edit, buf, static_cast<int>(std::size(buf)));
                        std::wstring text(buf);
                        const auto first = text.find_first_not_of(L" \t\r\n");
                        const auto last = text.find_last_not_of(L" \t\r\n");
                        bool valid = first != std::wstring::npos;
                        unsigned long parsed = 0;
                        if (valid) {
                            text = text.substr(first, last - first + 1);
                            for (wchar_t ch : text) {
                                if (ch < L'0' || ch > L'9') { valid = false; break; }
                            }
                        }
                        if (valid) {
                            try {
                                std::size_t pos = 0;
                                parsed = std::stoul(text, &pos, 10);
                                valid = (pos == text.size() && parsed <= qiewer::preview::kMaxModelShadingAngleDeg);
                            } catch (...) {
                                valid = false;
                            }
                        }
                        if (!valid) {
                            MessageBoxW(hwnd, L"请输入 0 到 180 之间的整数角度。", L"平滑着色角度", MB_OK | MB_ICONWARNING);
                            SetFocus(st->edit);
                            SendMessageW(st->edit, EM_SETSEL, 0, -1);
                            return 0;
                        }
                        st->angleDeg = static_cast<std::uint16_t>(parsed);
                        st->accepted = true;
                        st->closed = true;
                        DestroyWindow(hwnd);
                        return 0;
                    }
                    if (id == IDCANCEL) {
                        st->closed = true;
                        DestroyWindow(hwnd);
                        return 0;
                    }
                    break;
                }
                case WM_CLOSE:
                    st->closed = true;
                    DestroyWindow(hwnd);
                    return 0;
                case WM_NCDESTROY:
                    if (st->font) { DeleteObject(st->font); st->font = nullptr; }
                    if (st->bgBrush) { DeleteObject(st->bgBrush); st->bgBrush = nullptr; }
                    if (st->cardBrush) { DeleteObject(st->cardBrush); st->cardBrush = nullptr; }
                    st->closed = true;
                    break;
                default:
                    break;
                }
                return DefWindowProcW(hwnd, msg, wParam, lParam);
            };
            wc.hInstance = hInst;
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.hbrBackground = nullptr;
            wc.lpszClassName = kClassName;
            RegisterClassExW(&wc);
        }

        const UINT dpi = state.dpi;
        auto scale = [dpi](int px) { return MulDiv(px, static_cast<int>(dpi), 96); };
        const int clientW = scale(316);
        const int clientH = scale(140);
        RECT winRect{0, 0, clientW, clientH};
        const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
        const DWORD exStyle = WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT;
        AdjustWindowRectExForDpi(&winRect, style, FALSE, exStyle, dpi);
        const int winW = winRect.right - winRect.left;
        const int winH = winRect.bottom - winRect.top;

        RECT ownerRect{};
        GetWindowRect(hwnd_, &ownerRect);
        const int x = ownerRect.left + ((ownerRect.right - ownerRect.left) - winW) / 2;
        const int y = ownerRect.top + ((ownerRect.bottom - ownerRect.top) - winH) / 2;

        HWND dlg = CreateWindowExW(exStyle, kClassName, L"平滑着色角度", style, x, y, winW, winH,
            hwnd_, nullptr, hInst, &state);
        if (!dlg) {
            if (state.bgBrush) DeleteObject(state.bgBrush);
            if (state.cardBrush) DeleteObject(state.cardBrush);
            return std::nullopt;
        }

        state.font = CreateFontW(-scale(fasticc::UiTypography::body), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH | FF_DONTCARE, fasticc::UiTypography::family);
        HFONT font = state.font ? state.font : static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));

        HWND label = CreateWindowExW(0, L"STATIC", L"平滑夹角阈值（0–180°）：",
            WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE, scale(28), scale(24), scale(260), scale(20),
            dlg, nullptr, hInst, nullptr);
        state.edit = CreateWindowExW(0, L"EDIT", std::to_wstring(state.angleDeg).c_str(),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER | ES_AUTOHSCROLL,
            scale(28), scale(48), scale(260), scale(qiewer::editorshell::kInputHeight),
            dlg, nullptr, hInst, nullptr);
        state.cancelBtn = CreateWindowExW(0, L"BUTTON", L"取消",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            scale(140), scale(96), scale(76), scale(30),
            dlg, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDCANCEL)), hInst, nullptr);
        state.okBtn = CreateWindowExW(0, L"BUTTON", L"确定",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            scale(226), scale(96), scale(76), scale(30),
            dlg, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDOK)), hInst, nullptr);

        for (HWND ctrl : {label, state.edit, state.cancelBtn, state.okBtn}) {
            if (ctrl) SendMessageW(ctrl, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
        }
        if (state.edit) fasticc::EnableCenteredEditRoundedBorder(state.edit, qiewer::editorshell::kSurfaceCard);

        const bool ownerWasEnabled = IsWindowEnabled(hwnd_) != FALSE;
        if (ownerWasEnabled) EnableWindow(hwnd_, FALSE);
        ShowWindow(dlg, SW_SHOWNORMAL);
        SetFocus(state.edit);
        SendMessageW(state.edit, EM_LIMITTEXT, 3, 0);
        SendMessageW(state.edit, EM_SETSEL, 0, -1);

        MSG msg{};
        BOOL gm = FALSE;
        while (!state.closed && (gm = GetMessageW(&msg, nullptr, 0, 0)) > 0) {
            if (IsDialogMessageW(dlg, &msg)) continue;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (gm == 0) PostQuitMessage(static_cast<int>(msg.wParam));
        if (IsWindow(dlg)) DestroyWindow(dlg);
        if (ownerWasEnabled && IsWindow(hwnd_)) {
            EnableWindow(hwnd_, TRUE);
            SetForegroundWindow(hwnd_);
            SetFocus(hwnd_);
        }
        if (!state.accepted) return std::nullopt;
        return state.angleDeg;
    }

    bool HandleModelShadingCommand(UINT id) {
        if (!ModelContextMenuAvailable()) return true;
        const bool realtimeModel = !modelStaticPreviewActive_ &&
            advancedPreviewHost_.ActiveMode() == qiewer::preview::AdvancedPreviewMode::Model3D;
        if (id == kContextModelShadingOriginal) {
            if (realtimeModel &&
                advancedPreviewHost_.ModelShadingMode() != qiewer::preview::ModelShadingMode::Original) {
                if (!advancedPreviewHost_.SetModelShading(qiewer::preview::ModelShadingMode::Original)) {
                    ShowToast(L"暂时无法恢复原始着色，请重试", fasticc::UiToastKind::WarningOrError);
                }
                RefreshUiFeedbackTicker();
                InvalidateImageViewport();
            }
            return true;
        }
        if (!realtimeModel || !advancedPreviewHost_.HasModelShadingTopology()) return true;
        std::optional<qiewer::preview::ModelShadingMode> mode;
        std::uint16_t angleDeg = advancedPreviewHost_.ModelShadingAngleDeg();
        switch (id) {
        case kContextModelShadingFlat:
            mode = qiewer::preview::ModelShadingMode::Flat;
            break;
        case kContextModelShadingAngle:
            mode = qiewer::preview::ModelShadingMode::Angle;
            break;
        case kContextModelShadingAngleCustom: {
            const auto chosen = PromptModelShadingAngleDeg(angleDeg);
            if (!chosen) return true;
            mode = qiewer::preview::ModelShadingMode::Angle;
            angleDeg = *chosen;
            break;
        }
        default:
            return false;
        }
        if (!advancedPreviewHost_.SetModelShading(*mode, angleDeg)) {
            ShowToast(L"暂时无法切换模型着色，请重试", fasticc::UiToastKind::WarningOrError);
        }
        RefreshUiFeedbackTicker();
        InvalidateImageViewport();
        return true;
    }

    void ShowModelContextMenu(int x, int y) {
        const RECT canvas = ImageCanvasRect();
        if (x == -1 && y == -1) {
            POINT screen = ViewportCenterPoint();
            ClientToScreen(hwnd_, &screen);
            x = screen.x;
            y = screen.y;
        } else {
            POINT client{x, y};
            ScreenToClient(hwnd_, &client);
            if (!PtInRect(&canvas, client) || ToolbarPanelContainsPoint(client.x, client.y)) return;
        }
        ShowRoundedContextPopup(BuildModelShadingMenuItems(), x, y);
    }

    void ShowImageContextMenu(int x, int y) {
        if (pdfRuntime_.DocumentActive()) return;

        if (SequenceBufferingInteractionLocked() || imageLoad_.IsForegroundActive() ||
            clipboardPasteBusy_ || IsChromaMode()) return;
        if (workspaceMode_ != WorkspaceMode::Normal) return;
        const std::wstring path = CurrentSourcePath();
        const bool hasRealFile = !path.empty();
        const fasticc::OperationGate contextOperationGate = CurrentOperationGate();
        if (x == -1 && y == -1) {
            POINT point = ViewportCenterPoint();
            ClientToScreen(hwnd_, &point);
            x = point.x;
            y = point.y;
        } else {
            POINT client{x, y};
            ScreenToClient(hwnd_, &client);
            const RECT viewport = fitMode_ ? ImageFitViewportRect() : ImageCanvasRect();
            if (!PtInRect(&viewport, client)) return;
        }
        std::vector<ContextPopupItem> items;
        if (!currentImage_) {
            items.push_back({kContextPasteImage, L"粘贴图片", ClipboardImageAvailable() && !clipboardPasteBusy_, false});
            ShowRoundedContextPopup(std::move(items), x, y);
            return;
        }
        const std::wstring editTarget = hasRealFile
            ? fasticc::EditorExecutableDisplayName(PreferredEditorForPath(path)) : L"未设置";

        if (!lastEditCopyOutputPath_.empty()) {
            items.push_back({kContextRevealLastEditCopy, L"打开最近保存副本所在位置", true, false});
        }
        if (!lastSplitOutputPath_.empty()) {
            items.push_back({kContextOpenLastSplitOutput, L"打开最近导出的首张切片",
                contextOperationGate.CanNavigate().allowed, false});
        }
        if (hasRealFile && editTarget != L"未设置") {
            items.push_back({kContextEdit, L"用 " + editTarget + L" 打开",
                contextOperationGate.CanStartExternalEdit().allowed, false});
        }
        const bool canAutoExportFormat = hasRealFile && IsAutoExportImageExtension(path);
        if (canAutoExportFormat) {
            const bool canAutoExportNow =
                contextOperationGate.CanStartAutoImageExport().allowed && !batchConversionDialogActive_;
            items.push_back({kContextExportImage, L"导出图片", canAutoExportNow, false});
        }
        items.push_back({0u, L"", false, true});
        std::wstring ocrReason;
        const bool ocrAvailable = OperationAvailable(kOperationOcr, &ocrReason);
        items.push_back({kContextOcr, ocrBusy_ ? L"正在识别…" : L"文字识别",
            ocrAvailable && !ocrBusy_, false});
        if (hasRealFile) {
            std::wstring ext = std::filesystem::path(path).extension().wstring();
            std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t ch) {
                return static_cast<wchar_t>(std::towlower(ch));
            });
            const bool pbrBaseColorSource = ext == L".png" || ext == L".jpg" || ext == L".jpeg" ||
                ext == L".bmp" || ext == L".tif" || ext == L".tiff" || ext == L".webp" || ext == L".tga";
            items.push_back({kContextPbrUseCurrentAsBaseColor, L"作为 BaseColor 进入 PBR", pbrBaseColorSource, false});
        }
        items.push_back({0u, L"", false, true});
        items.push_back({kContextFitToWindow, L"适应窗口", !fitMode_, false});
        items.push_back({kContextActualSize, L"缩放到实际尺寸（100%）", true, false});
        items.push_back({kContextToggleViewLock,
            normalViewLockActive_ ? L"✓ 锁定当前比例" : L"锁定当前比例",
            normalViewLockActive_ || CanToggleNormalViewLock(), false});
        items.push_back({0u, L"", false, true});
        const bool canFlip = contextOperationGate.CanMutateImage().allowed;
        items.push_back({kContextFlipHorizontal, L"水平翻转", canFlip, false});
        items.push_back({kContextFlipVertical, L"垂直翻转", canFlip, false});
        if (RawJpegGroupNavigationActive() && folderBrowse_.OtherMember(currentIndex_)) {
            items.push_back({0u, L"", false, true});
            items.push_back({kContextRawJpegMember,
                IsRawExtension(path) ? L"查看同组 JPG" : L"查看同组 RAW", currentImageMatchesSource_, false});
        }
        if (StandaloneAnimationActive()) {
            items.push_back({0u, L"", false, true});
            items.push_back({kContextAnimationPlayPause, animationPaused_ ? L"播放动画（Space）" : L"暂停动画（Space）", true, false});
            items.push_back({kContextAnimationPrevFrame, L"上一帧（[）", true, false});
            items.push_back({kContextAnimationNextFrame, L"下一帧（]）", true, false});
            items.push_back({kContextAnimationExportFrame, L"导出当前帧 PNG", true, false});
        }
        items.push_back({0u, L"", false, true});
        items.push_back({kContextCopyImage, L"复制图片", CanCopyCurrentImage(), false});
        items.push_back({kContextCopyOriginalFile, L"复制原文件", CanCopyOriginalFile(), false});
        items.push_back({kContextCopyPath, L"复制文件路径", hasRealFile, false});
        items.push_back({kContextReveal, L"打开文件所在位置", hasRealFile, false});
        items.push_back({0u, L"", false, true});
        items.push_back({kContextPasteImage, L"粘贴图片", ClipboardImageAvailable() && !clipboardPasteBusy_, false});
        ShowRoundedContextPopup(std::move(items), x, y, false, false, hasRealFile);
        if (canAutoExportFormat && contextPopupWindow_) {
            PendingContextExportTarget target{};
            target.path = path;
            target.context.source = AutoImageExportRequestSource::NormalCanvasContextMenu;
            target.context.normalGeneration = imageLoad_.CurrentGeneration();
            target.expectedCommandId = kContextExportImage;
            target.armed = true;
            pendingContextExport_ = std::move(target);
        }
    }

    void ToggleFullscreen() {
        if (CaptureControlledInputAction(L"Fullscreen")) return;
        if (!fullscreen_) {
            windowedStyle_ = static_cast<DWORD>(GetWindowLongPtrW(hwnd_, GWL_STYLE));
            windowedExStyle_ = static_cast<DWORD>(GetWindowLongPtrW(hwnd_, GWL_EXSTYLE));
            GetWindowRect(hwnd_, &windowedRect_);

            MONITORINFO monitorInfo{};
            monitorInfo.cbSize = sizeof(monitorInfo);
            GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &monitorInfo);

            SetWindowLongPtrW(hwnd_, GWL_STYLE, windowedStyle_ & ~WS_OVERLAPPEDWINDOW);
            SetWindowPos(
                hwnd_,
                HWND_TOP,
                monitorInfo.rcMonitor.left,
                monitorInfo.rcMonitor.top,
                monitorInfo.rcMonitor.right - monitorInfo.rcMonitor.left,
                monitorInfo.rcMonitor.bottom - monitorInfo.rcMonitor.top,
                SWP_FRAMECHANGED | SWP_SHOWWINDOW);
            fullscreen_ = true;
            const MARGINS fsMargins{0, 0, 0, 0};
            DwmExtendFrameIntoClientArea(hwnd_, &fsMargins);
        } else {
            SetWindowLongPtrW(hwnd_, GWL_STYLE, windowedStyle_);
            SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, windowedExStyle_);
            fullscreen_ = false;
            const MARGINS normalMargins{0, 0, 1, 0};
            DwmExtendFrameIntoClientArea(hwnd_, &normalMargins);
            SetWindowPos(
                hwnd_,
                nullptr,
                windowedRect_.left,
                windowedRect_.top,
                windowedRect_.right - windowedRect_.left,
                windowedRect_.bottom - windowedRect_.top,
                SWP_FRAMECHANGED | SWP_NOZORDER | SWP_SHOWWINDOW);
        }
        SyncCustomTitleBarMetrics();
        if (usingFlipModelPipeline_) SyncD2dCanvasRegion();
        LayoutToolbarButtons();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    void HandleMonitorColorRefreshReady(MonitorColorRefreshAsyncResult* rawResult) {
        std::unique_ptr<MonitorColorRefreshAsyncResult> result(rawResult);
        if (!result || result->generation != monitorColorRefreshGeneration_.load() ||
            !monitorColorAsyncGate_.CanCommit(result->ticket) ||
            _wcsicmp(result->profilePath.c_str(), monitorProfilePath_.c_str()) != 0) {
            return;
        }
        if (windowMinimized_ || imageCache_.IsViewportPrefetchPaused() || zoomAnimating_ ||
            panning_ || compareSession_.Panning()) {
            // Color conversion is already off-thread, but swapping all visible D2D
            // textures is not. Drop this computed batch and regenerate once the
            // viewport settles instead of freezing a wheel/resize gesture.
            monitorColorRefreshDeferred_ = true;
            return;
        }
        monitorColorRefreshDeferred_ = false;
        for (auto& entry : result->entries) {
            if (!entry.image) continue;
            entry.image->displayPixels = std::move(entry.displayPixels);
            entry.image->displayColor = std::move(entry.displayColor);
            entry.image->animationDisplayFrames.clear();
            const auto owner = animationDisplayCacheOwner_.lock();
            if (owner.get() == entry.image.get()) {
                animationDisplayCacheOwner_.reset();
                animationDisplayFrameCache_.clear();
                animationDisplayFrameLru_.clear();
            }
        }
        ++animationColorWindowGeneration_;
        if (animationColorWindowThread_.joinable()) {
            CancelSynchronousIo(animationColorWindowThread_.native_handle());
        }
        imageCache_.RecalculateCpuBytes();
        TrimCacheLocked();

        // Swap the visible GPU resources only after all expensive ICC work has
        // finished off-thread. Until this point Qiewer keeps drawing the previous
        // monitor bitmap, avoiding a blank/frozen window while crossing displays.
        ClearThumbnailBitmaps();
        ClearThumbnailImageCache();
        ClearGpuFrameCache();
        ReloadBitmapsAfterDeviceLoss();
        ScheduleNextCompareNativeWarmup();
        QueueAdjacentPrefetch();
        QueueTemporaryGroupPrefetch();
    }

    void StartMonitorColorRefreshWorker() {
        monitorColorRefreshThread_ = std::thread([this]() {
            fasticc::PrepareCurrentThreadCrashDiagnostics();
            fasticc::ScopedTaskPriority priority(fasticc::TaskPriority::Background);
            const HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            IWICImagingFactory* factory = nullptr;
            CoCreateInstance(
                CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                IID_PPV_ARGS(&factory));
            for (;;) {
                MonitorColorRefreshRequest request;
                {
                    std::unique_lock<std::mutex> lock(monitorColorRefreshMutex_);
                    monitorColorRefreshCondition_.wait(lock, [this]() {
                        return stopMonitorColorRefreshWorker_ || monitorColorRefreshPending_.has_value();
                    });
                    if (stopMonitorColorRefreshWorker_) break;
                    request = std::move(*monitorColorRefreshPending_);
                    monitorColorRefreshPending_.reset();
                }
                try {
                    auto result = std::make_unique<MonitorColorRefreshAsyncResult>();
                    result->generation = request.generation;
                    result->ticket = request.ticket;
                    result->profilePath = request.profilePath;
                    result->entries.reserve(request.images.size());
                    const auto cancelled = [this, ticket = request.ticket, generation = request.generation]() {
                        return ticket.cancellation.IsCancelled() ||
                            shuttingDown_.load(std::memory_order_acquire) ||
                            monitorColorRefreshGeneration_.load(std::memory_order_acquire) != generation;
                    };
                    for (const auto& image : request.images) {
                        if (cancelled()) break;
                        MonitorColorRefreshEntry entry;
                        entry.image = image;
                        if (factory) {
                            std::vector<BYTE> converted;
                            const HRESULT hr = ConvertSrgbPixelsForMonitor(
                                factory, image->width, image->height, image->srgbPixels,
                                request.profilePath, converted, cancelled, &entry.displayColor);
                            if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) break;
                            if (SUCCEEDED(hr) && hr != S_FALSE && !converted.empty()) {
                                entry.displayPixels = std::move(converted);
                            }
                        }
                        result->entries.push_back(std::move(entry));
                    }
                    if (cancelled()) continue;
                    const HWND owner = hwnd_;
                    if (monitorColorAsyncGate_.DeliverIfCurrent(request.ticket, [&]() {
                            return owner && IsWindow(owner) && PostMessageW(
                                owner, kMessageMonitorColorRefreshReady, 0,
                                reinterpret_cast<LPARAM>(result.get()));
                        })) {
                        result.release();
                    }
                } catch (...) {
                    // Keep this lane alive. The last valid monitor bitmap remains
                    // usable and a later display change can retry conversion.
                }
            }
            ClearWorkerColorContextCache();
            SafeRelease(factory);
            if (SUCCEEDED(comHr)) CoUninitialize();
        });
    }

    bool EnsureMonitorColorRefreshWorkerStarted() {
        if (shuttingDown_.load(std::memory_order_acquire)) return false;
        std::lock_guard<std::mutex> startLock(workerStartMutex_);
        ReapFinishedThread(monitorColorRefreshThread_);
        if (monitorColorRefreshThread_.joinable()) return true;
        try {
            {
                std::lock_guard<std::mutex> lock(monitorColorRefreshMutex_);
                stopMonitorColorRefreshWorker_ = false;
            }
            StartMonitorColorRefreshWorker();
            return monitorColorRefreshThread_.joinable();
        } catch (...) {
            return false;
        }
    }

    void RequestMonitorColorRefreshWorkerStop() {
        monitorColorAsyncGate_.Cancel();
        {
            std::lock_guard<std::mutex> lock(monitorColorRefreshMutex_);
            stopMonitorColorRefreshWorker_ = true;
            monitorColorRefreshPending_.reset();
        }
        monitorColorRefreshCondition_.notify_all();
        if (monitorColorRefreshThread_.joinable()) {
            CancelSynchronousIo(monitorColorRefreshThread_.native_handle());
        }
    }

    void StopMonitorColorRefreshWorker() {
        RequestMonitorColorRefreshWorkerStop();
        if (monitorColorRefreshThread_.joinable()) monitorColorRefreshThread_.join();
    }

    void QueueMonitorColorRefresh(const std::wstring& profilePath) {
        std::vector<std::shared_ptr<DecodedImage>> images;
        std::unordered_set<DecodedImage*> seen;
        const auto add = [&](const std::shared_ptr<DecodedImage>& image) {
            if (image && !image->srgbPixels.empty() && seen.insert(image.get()).second) {
                images.push_back(image);
            }
        };
        add(currentImage_);
        for (const auto& image : compareSession_.PaneImage()) add(image);
        for (const auto& image : compareSession_.InteractiveProxyImage()) add(image);
        add(chromaPendingPreview_);
        for (const auto& image : temporaryGroupRuntime_.FallbackImagesSnapshot()) add(image);

        const std::uint64_t generation = ++monitorColorRefreshGeneration_;
        const fasticc::UiAsyncTicket ticket = monitorColorAsyncGate_.Begin(ToLower(profilePath));
        if (images.empty()) {
            {
                std::lock_guard<std::mutex> lock(monitorColorRefreshMutex_);
                monitorColorRefreshPending_.reset();
            }
            ClearThumbnailBitmaps();
            ClearThumbnailImageCache();
            ClearGpuFrameCache();
            InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        }
        if (!EnsureMonitorColorRefreshWorkerStarted()) return;
        // Cancel any profile-file I/O from the obsolete conversion before the
        // new request becomes visible to the persistent lane.
        if (monitorColorRefreshThread_.joinable()) {
            CancelSynchronousIo(monitorColorRefreshThread_.native_handle());
        }
        {
            std::lock_guard<std::mutex> lock(monitorColorRefreshMutex_);
            monitorColorRefreshPending_ = MonitorColorRefreshRequest{
                generation, ticket, profilePath, std::move(images)};
        }
        monitorColorRefreshCondition_.notify_one();
    }

    void ReloadForMonitorChange(bool force = false) {
        const HMONITOR monitor = MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST);
        const std::wstring newProfilePath = QueryMonitorProfilePath(hwnd_);
        const bool monitorChanged = monitor != currentMonitor_;
        const bool profileChanged = _wcsicmp(
            newProfilePath.c_str(), monitorProfilePath_.c_str()) != 0;
        if (!force && !monitorChanged && !profileChanged) return;
        if ((profileChanged || force) &&
            workspaceMode_ == WorkspaceMode::CompressionCompare && compression_.busy) {
            FailCompressionPreviewUpload();
        }

        currentMonitor_ = monitor;
        if (usingFlipModelPipeline_) {
            const bool monitorHdr = HostMonitorUsesAdvancedColorD2d(hwnd_);
            const float whiteScale = monitorHdr ? QueryMonitorSdrWhiteScaleD2d(hwnd_) : 1.0f;
            if (!monitorHdr) hdr16FLatchedOnMonitor_ = false;
            if (monitorHdr != swapChainIsHdr16F_ && (swapChainIsHdr16F_ || CurrentSwapChainShouldUseHdr16F())) {
                DiscardDeviceResources(false);
                PostMessageW(hwnd_, kMessageReloadBitmap, 0, 0);
            } else if (swapChainIsHdr16F_ && std::fabs(whiteScale - monitorSdrWhiteScale_) > 0.01f) {
                monitorSdrWhiteScale_ = whiteScale;
                UpdateHdrWhiteLevelMatrix();
                ClearCachedSolidBrushes();
            }
        }
        const bool restartForegroundLoad = imageLoad_.IsForegroundActive();
        const std::optional<ImageLoadSource> restartClipboardSource =
            clipboardPasteBusy_ ? normalClipboardPendingSource_ : std::optional<ImageLoadSource>{};
        const bool wasAutoCompareTransfer = autoCompareTransferActive_;
        const std::array<std::optional<ImageLoadSource>, 4> restartCompareSources =
            IsCompareVisualMode() && !wasAutoCompareTransfer
                ? compareSession_.PendingSourceByRole() : std::array<std::optional<ImageLoadSource>, 4>{};
        if (wasAutoCompareTransfer) CancelAutoCompareTransfer();
        if (restartForegroundLoad) {
            CancelForegroundLoadOverlays();
            imageLoad_.AdvanceGeneration();
            imageLoad_.ClearForegroundQueue();
        }
        if (restartClipboardSource && restartClipboardSource->Valid()) {
            ++clipboardPasteGeneration_;
            clipboardPasteBusy_ = false;
            normalClipboardPendingSource_.reset();
            CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::ClipboardPaste);
        }
        imageCache_.AdvancePrefetchEpoch();
        ++animationColorWindowGeneration_;
        if (animationColorWindowThread_.joinable()) {
            CancelSynchronousIo(animationColorWindowThread_.native_handle());
        }
        animationDisplayCacheOwner_.reset();
        animationDisplayFrameCache_.clear();
        animationDisplayFrameLru_.clear();
        SetThumbnailMonitorProfile(newProfilePath);
        if (workspaceMode_ == WorkspaceMode::Compare) {
            CancelCompareNativeUpload();
            compareSession_.ClearSessionCache();
            for (std::size_t index = 0; index < compareSession_.PaneImage().size(); ++index) {
                compareSession_.ClearReadyNativeImage(index);
                compareSession_.InvalidateUpgrade(index);
            }
            CancelCompareDetailUpgradeIo();
        }
        for (auto& item : runningImagePanelWindows_) {
            item.preview.reset();
            item.previewBitmap.reset();
        }
        imageCache_.ClearCpuAndPrefetchBookkeepingForContextChange();

        // ICC transforms can dominate a monitor switch for large/4-pane images.
        // Keep the old visible bitmap temporarily and rebuild display pixels on a
        // worker; the ready message swaps GPU resources atomically on the UI thread.
        if (editWorkspaceRuntime_.HasActiveSession() && workspaceMode_ == WorkspaceMode::Normal) {
            monitorColorAsyncGate_.Cancel();
            ++monitorColorRefreshGeneration_;
            editWorkspaceRuntime_.CancelPreviewRequest();
            editWorkspaceRuntime_.ClearRenderedPreviewCache();
            imageCache_.EraseGpuFramesIf(
                [](const LogicalPathKey& key, const fasticc::GpuFrameEntry&) {
                    return fasticc::EditWorkspaceRuntime::IsGpuPreviewKey(key.DisplayPath());
                }, [](ID2D1Bitmap* value) { SafeRelease(value); });
            RefreshEditSessionPreview();
        } else {
            QueueMonitorColorRefresh(newProfilePath);
        }

        if (restartForegroundLoad) {
            LoadCurrent();
        } else {
            QueueAdjacentPrefetch();
        }
        if (restartClipboardSource && restartClipboardSource->Valid() &&
            workspaceMode_ == WorkspaceMode::Normal) {
            StartNormalClipboardLoad(*restartClipboardSource);
        }
        if (workspaceMode_ == WorkspaceMode::Compare) {
            for (std::size_t roleIndex = 0; roleIndex < restartCompareSources.size(); ++roleIndex) {
                if (restartCompareSources[roleIndex] && restartCompareSources[roleIndex]->Valid()) {
                    StartCompareLoadForRole(
                        *restartCompareSources[roleIndex],
                        static_cast<CompareRole>(roleIndex),
                        CompareLoadReason::ManualOpen);
                }
            }
        }
    }

    void SyncOverlayPresentation(bool forceInvalidate = false) {
        const std::wstring reduced = overlayLeaseManager_.ReduceCurrentText();
        if (loadStatusOverlayText_ != reduced) {
            loadStatusOverlayText_ = reduced;
            UpdateTitle();
            InvalidateImageViewport();
        } else if (forceInvalidate) {
            InvalidateImageViewport();
        }
    }

    fasticc::OverlayLease BeginOverlayLease(
        fasticc::OverlayLeaseKind kind, std::uint64_t requestId, std::wstring text) {
        const fasticc::OverlayLease lease = overlayLeaseManager_.Begin(kind, requestId, std::move(text));
        SyncOverlayPresentation();
        return lease;
    }

    bool UpdateOverlayLease(const fasticc::OverlayLease& lease, std::wstring text) {
        const bool ok = overlayLeaseManager_.Update(lease, std::move(text));
        if (ok) SyncOverlayPresentation();
        return ok;
    }

    bool CompleteOverlayLease(const fasticc::OverlayLease& lease) {
        const bool ok = overlayLeaseManager_.Complete(lease);
        if (ok) SyncOverlayPresentation();
        return ok;
    }

    void CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind kind) {
        overlayLeaseManager_.CancelKind(kind);
        SyncOverlayPresentation();
    }

    void CancelOverlayLeasesOfKindWithRequestId(fasticc::OverlayLeaseKind kind, std::uint64_t requestId) {
        overlayLeaseManager_.CancelKindWithRequestId(kind, requestId);
        SyncOverlayPresentation();
    }

    void CompleteForegroundLoadOverlays(std::uint64_t generation) {
        for (const auto kind : {fasticc::OverlayLeaseKind::ForegroundLoad,
                 fasticc::OverlayLeaseKind::SequenceBuffering,
                 fasticc::OverlayLeaseKind::DirectNativeTest}) {
            CancelOverlayLeasesOfKindWithRequestId(kind, generation);
        }
    }

    void CompletePreviewQualitySequence(std::uint64_t sequence) {
        for (const auto& entry : overlayLeaseManager_.ActiveEntries()) {
            if (entry.lease.kind == fasticc::OverlayLeaseKind::PreviewQuality &&
                entry.lease.sequence == sequence) {
                const auto lease = entry.lease;
                CompleteOverlayLease(lease);
                return;
            }
        }
    }

    void CancelForegroundLoadOverlays() {
        for (const auto kind : {fasticc::OverlayLeaseKind::ForegroundLoad,
                 fasticc::OverlayLeaseKind::SequenceBuffering,
                 fasticc::OverlayLeaseKind::DirectNativeTest}) {
            CancelOverlayLeasesOfKind(kind);
        }
    }

    void ShutdownOverlayLeaseManager() {
        overlayLeaseManager_.Shutdown();
        SyncOverlayPresentation();
    }

    void UpdateAggregateRecipeSaveOverlay(unsigned int pendingCount, const std::wstring& specificText = {}) {
        if (pendingCount == 0u) {
            if (aggregateRecipeSaveLease_.Valid()) {
                const auto lease = aggregateRecipeSaveLease_;
                aggregateRecipeSaveLease_ = {};
                CompleteOverlayLease(lease);
            }
            return;
        }
        std::wstring text = specificText;
        if (text.empty()) {
            text = pendingCount > 1u
                ? (L"正在保存 (" + std::to_wstring(pendingCount) + L" 项)…")
                : L"正在后台生成完整质量保存结果…";
        }
        if (aggregateRecipeSaveLease_.Valid()) {
            UpdateOverlayLease(aggregateRecipeSaveLease_, std::move(text));
        } else {
            const auto lease = BeginOverlayLease(
                fasticc::OverlayLeaseKind::UserSaveAction, pendingCount, std::move(text));
            if (recipeSave_.PendingCount() != pendingCount || aggregateRecipeSaveLease_.Valid()) {
                CompleteOverlayLease(lease);
            } else {
                aggregateRecipeSaveLease_ = lease;
            }
        }
    }
    void UpdateTitle() {
        NavigationUiTrace uiTrace(L"UpdateTitle", navigationActiveSerial_, imageLoad_.CurrentGeneration());
        const auto displayName = [this](const std::wstring& name) {
            if (!fileDetailsHidden_) return name;
            const std::filesystem::path path(name);
            return path.has_extension() ? path.stem().wstring() : name;
        };
        if (IsCollageMode()) {
            const std::wstring title = L"拼合图片 (" + std::to_wstring(collageSession_.ItemCount()) + L" 张)  —  Qiewer";
            SetWindowTextW(hwnd_, title.c_str());
            return;
        }
        if (workspaceMode_ == WorkspaceMode::Compare) {
            const std::wstring name = CompareSourceDisplayName(CompareRoleIndex(CompareRole::Original));
            if (!name.empty()) {
                std::wstring title = displayName(name) + (dirty_ ? L" *" : L"");
                SetWindowTextW(hwnd_, title.c_str());
                return;
            }
        }
        if (files_.empty() || currentIndex_ >= files_.size()) {
            if (currentImage_ && !transientSourceDisplayName_.empty()) {
                std::wstring title = displayName(transientSourceDisplayName_) + (dirty_ ? L" *" : L"");
                SetWindowTextW(hwnd_, title.c_str());
            } else {
                SetWindowTextW(hwnd_, L"Qiewer");
            }
            return;
        }
        // While a navigation request is still showing the previous image, keep
        // its filename paired with those pixels. The logical target remains in
        // currentIndex_; the title advances when a matching frame commits.
        const std::wstring titlePath = navigationAwaitingNewFrame_ &&
            !displayedSourceIdentityPath_.empty()
            ? displayedSourceIdentityPath_ : files_[currentIndex_];
        const std::wstring filename = std::filesystem::path(titlePath).filename().wstring();
        std::wstring title = displayName(filename) + (dirty_ ? L" *" : L"");
        if (recipeSave_.HasFailedSaves()) {
            title += L"  [保存失败 " + std::to_wstring(recipeSave_.FailedSaveCount()) + L"]";
        }
        if (!saveStatusWarning_.empty()) title += L"  [" + saveStatusWarning_ + L"]";
        SetWindowTextW(hwnd_, title.c_str());
    }

    void SetErrorTitle(const std::wstring& message) {
        SetWindowTextW(hwnd_, (message + L"  —  Qiewer").c_str());
    }

    void PruneRawFailureCachesLocked(ULONGLONG now) {
        constexpr ULONGLONG kUnavailableTtlMs = 30ull * 60ull * 1000ull;
        constexpr std::size_t kMaximumEntries = 256u;
        for (auto it = rawFailureCache_.begin(); it != rawFailureCache_.end();) {
            const ULONGLONG tick = it->second.recordedTick;
            if (tick == 0u || now < tick ||
                now - tick > RawFailureTtlMs(it->second.kind)) {
                it = rawFailureCache_.erase(it);
            }
            else ++it;
        }
        for (auto it = rawFullUnavailable_.begin(); it != rawFullUnavailable_.end();) {
            const ULONGLONG tick = it->second.recordedTick;
            if (tick == 0u || now < tick || now - tick > kUnavailableTtlMs) it = rawFullUnavailable_.erase(it);
            else ++it;
        }
        auto trimOldest = [&](auto& cache) {
            while (cache.size() > kMaximumEntries) {
                auto victim = cache.end();
                ULONGLONG oldest = std::numeric_limits<ULONGLONG>::max();
                for (auto it = cache.begin(); it != cache.end(); ++it) {
                    if (victim == cache.end() || it->second.recordedTick < oldest) {
                        victim = it;
                        oldest = it->second.recordedTick;
                    }
                }
                if (victim == cache.end()) break;
                cache.erase(victim);
            }
        };
        trimOldest(rawFailureCache_);
        trimOldest(rawFullUnavailable_);
    }

    FileIdentityRecord FastFileIdentity(const std::wstring& path) const {
        const FileIdentityRecord cached = CachedFolderIdentity(path);
        return cached.valid ? cached : QueryFileIdentity(path);
    }

    bool HasUnchangedRawFailure(
        const std::wstring& path,
        bool backgroundPrefetch,
        HRESULT& result,
        RawFailureKind* kind = nullptr) {
        const FileIdentityRecord identity = FastFileIdentity(path);
        if (!identity.valid) return false;
        std::lock_guard<std::mutex> lock(rawFailureMutex_);
        const ULONGLONG now = GetTickCount64();
        PruneRawFailureCachesLocked(now);
        const auto found = rawFailureCache_.find(path);
        if (found == rawFailureCache_.end()) return false;
        if (!SameFileIdentity(found->second.identity, identity)) {
            rawFailureCache_.erase(found);
            return false;
        }
        if (!backgroundPrefetch && !found->second.fullAttempt) return false;
        result = found->second.result;
        if (kind) *kind = found->second.kind;
        return true;
    }

    void RecordRawFailure(
        const std::wstring& path,
        HRESULT result,
        RawFailureKind kind,
        bool fullAttempt) {
        const FileIdentityRecord identity = FastFileIdentity(path);
        if (!identity.valid) return;
        std::lock_guard<std::mutex> lock(rawFailureMutex_);
        const ULONGLONG now = GetTickCount64();
        rawFailureCache_[path] = RawFailureRecord{identity, result, kind, fullAttempt, now};
        PruneRawFailureCachesLocked(now);
    }

    void ClearRawFailure(const std::wstring& path) {
        std::lock_guard<std::mutex> lock(rawFailureMutex_);
        rawFailureCache_.erase(path);
    }

    bool RawFullDecodeKnownUnavailable(const std::wstring& path) {
        const FileIdentityRecord identity = FastFileIdentity(path);
        if (!identity.valid) return false;
        std::lock_guard<std::mutex> lock(rawFailureMutex_);
        const ULONGLONG now = GetTickCount64();
        PruneRawFailureCachesLocked(now);
        const auto found = rawFullUnavailable_.find(path);
        if (found == rawFullUnavailable_.end()) return false;
        if (!SameFileIdentity(found->second.identity, identity)) {
            rawFullUnavailable_.erase(found);
            return false;
        }
        return true;
    }

    void RecordRawFullUnavailable(const std::wstring& path) {
        const FileIdentityRecord identity = FastFileIdentity(path);
        if (!identity.valid) return;
        std::lock_guard<std::mutex> lock(rawFailureMutex_);
        const ULONGLONG now = GetTickCount64();
        rawFullUnavailable_[path] = RawUnavailableRecord{identity, now};
        PruneRawFailureCachesLocked(now);
    }

    void ClearRawFullUnavailable(const std::wstring& path) {
        std::lock_guard<std::mutex> lock(rawFailureMutex_);
        rawFullUnavailable_.erase(path);
    }

    HRESULT DecodeModelPreviewHostForCanvas(
        IWICImagingFactory* factory,
        const std::wstring& path,
        const std::wstring& monitorProfilePath,
        std::shared_ptr<DecodedImage>& output,
        UINT requestedEdge,
        const std::function<bool()>& shouldCancel) {
        wchar_t module[32768]{};
        const DWORD moduleLength = GetModuleFileNameW(nullptr, module, static_cast<DWORD>(std::size(module)));
        if (moduleLength == 0u || moduleLength >= std::size(module)) return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
        const std::filesystem::path host = std::filesystem::path(module).parent_path() / L"QiewerModelPreviewHost.exe";
        if (GetFileAttributesW(host.c_str()) == INVALID_FILE_ATTRIBUTES) return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
        wchar_t temp[MAX_PATH + 1]{};
        const DWORD tempLength = GetTempPathW(static_cast<DWORD>(std::size(temp)), temp);
        if (tempLength == 0u || tempLength >= std::size(temp)) return HRESULT_FROM_WIN32(GetLastError());
        const std::filesystem::path outputPath = std::filesystem::path(temp) /
            (L"qiewer_model_canvas_" + CreateUniqueTempToken() + L".bmp");
        DeleteFileW(outputPath.c_str());
        const UINT edge = std::clamp<UINT>(requestedEdge, 512u, 1600u);
        const auto quote = [](const std::wstring& value) { return L"\"" + value + L"\""; };
        fasticc::ipc::BoundedProcessLaunchOptions launchOptions{};
        launchOptions.applicationPath = host.c_str();
        launchOptions.commandLine = quote(host.wstring()) + L" " + quote(path) + L" " +
            quote(outputPath.wstring()) + L" " + std::to_wstring(edge);
        launchOptions.priorityClass = BELOW_NORMAL_PRIORITY_CLASS;
        launchOptions.enableEcoQos = true;
        launchOptions.jobLimitFlags =
            JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
        launchOptions.activeProcessLimit = 1u;
        launchOptions.processMemoryLimitBytes = fasticc::ipc::kModelPreviewHostMemoryLimitBytes;
        launchOptions.requireJobObject = true;

        fasticc::ipc::BoundedProcessHandles launched{};
        DWORD launchError = ERROR_SUCCESS;
        if (!fasticc::ipc::LaunchBoundedChildProcess(launchOptions, launched, &launchError)) {
            return HRESULT_FROM_WIN32(launchError != ERROR_SUCCESS ? launchError : ERROR_GEN_FAILURE);
        }
        HRESULT result = E_FAIL;
        const ULONGLONG started = GetTickCount64();
        for (;;) {
            const DWORD wait = WaitForSingleObject(launched.process, 40u);
            if (wait == WAIT_OBJECT_0) {
                DWORD code = 1u;
                if (GetExitCodeProcess(launched.process, &code) && code == 0u) result = S_OK;
                else result = HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
                break;
            }
            if (wait == WAIT_FAILED) { result = HRESULT_FROM_WIN32(GetLastError()); break; }
            if (shouldCancel && shouldCancel()) {
                if (launched.job) TerminateJobObject(launched.job, ERROR_CANCELLED);
                else TerminateProcess(launched.process, ERROR_CANCELLED);
                WaitForSingleObject(launched.process, 800u);
                result = HRESULT_FROM_WIN32(ERROR_CANCELLED);
                break;
            }
            if (GetTickCount64() - started >= 6000u) {
                if (launched.job) TerminateJobObject(launched.job, ERROR_TIMEOUT);
                else TerminateProcess(launched.process, ERROR_TIMEOUT);
                WaitForSingleObject(launched.process, 800u);
                result = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
                break;
            }
        }
        CloseHandle(launched.thread);
        CloseHandle(launched.process);
        if (launched.job) CloseHandle(launched.job);
        if (SUCCEEDED(result)) {
            result = DecodeImageFile(factory, outputPath.wstring(), monitorProfilePath, output,
                0u, false, false, shouldCancel);
            if (SUCCEEDED(result) && output) {
                output->displayProxy = true;
                output->maximumDecodedEdge = std::max(output->width, output->height);
                output->sourceWidth = output->width;
                output->sourceHeight = output->height;
            }
        }
        DeleteFileW(outputPath.c_str());
        return result;
    }

    void LogRawVisualDiagnostics(
        const std::wstring& path,
        const DecodedImage& image,
        const wchar_t* sourceKind,
        bool helperFallback = false) const {
        if (!fasticc::VerboseDiagnosticsEnabled() || image.width == 0u || image.height == 0u) return;
        const std::size_t pixelCount = static_cast<std::size_t>(image.width) * image.height;
        const std::size_t required = pixelCount * 4u;
        if (pixelCount == 0u || image.srgbPixels.size() < required) return;
        const std::size_t sampleStep = std::max<std::size_t>(1u, pixelCount / 4096u);
        std::uint64_t sampled = 0u;
        std::uint64_t nonBlack = 0u;
        std::uint64_t chromatic = 0u;
        std::uint64_t sumR = 0u, sumG = 0u, sumB = 0u;
        unsigned minLuma = 255u, maxLuma = 0u;
        for (std::size_t index = 0u; index < pixelCount; index += sampleStep) {
            const BYTE* pixel = image.srgbPixels.data() + index * 4u;
            const unsigned b = pixel[0], g = pixel[1], r = pixel[2];
            const unsigned maximum = std::max(r, std::max(g, b));
            const unsigned minimum = std::min(r, std::min(g, b));
            const unsigned luma = (54u * r + 183u * g + 19u * b) >> 8u;
            ++sampled;
            if (maximum > 4u) ++nonBlack;
            if (maximum - minimum > 4u) ++chromatic;
            sumR += r; sumG += g; sumB += b;
            minLuma = std::min(minLuma, luma);
            maxLuma = std::max(maxLuma, luma);
        }
        if (sampled == 0u) return;
        const std::wstring extension = ToLower(std::filesystem::path(path).extension().wstring());
        fasticc::AppendDiagnosticLogVerbose(
            L"RAW_VISUAL",
            L"ext=" + extension +
            L" source=" + std::wstring(sourceKind ? sourceKind : L"unknown") +
            L" width=" + std::to_wstring(image.width) +
            L" height=" + std::to_wstring(image.height) +
            L" sourceWidth=" + std::to_wstring(image.sourceWidth) +
            L" sourceHeight=" + std::to_wstring(image.sourceHeight) +
            L" preview=" + std::to_wstring(image.fromRawPreview ? 1 : 0) +
            L" helperFallback=" + std::to_wstring(helperFallback ? 1 : 0) +
            L" samples=" + std::to_wstring(sampled) +
            L" nonBlackPermille=" + std::to_wstring(nonBlack * 1000u / sampled) +
            L" chromaPermille=" + std::to_wstring(chromatic * 1000u / sampled) +
            L" meanR=" + std::to_wstring(sumR / sampled) +
            L" meanG=" + std::to_wstring(sumG / sampled) +
            L" meanB=" + std::to_wstring(sumB / sampled) +
            L" minLuma=" + std::to_wstring(minLuma) +
            L" maxLuma=" + std::to_wstring(maxLuma) +
            L" path=" + path);
    }

    static void ToneMapHdrPixel(const std::uint16_t* rgba, BYTE* bgra) {
        const auto tone = [](std::uint16_t half) {
            const float linear = std::max(0.0f, DirectX::PackedVector::XMConvertHalfToFloat(half));
            const float mapped = std::isinf(linear) ? 1.0f : linear / (1.0f + linear);
            return static_cast<BYTE>(std::lround(std::pow(mapped, 1.0f / 2.2f) * 255.0f));
        };
        bgra[0] = tone(rgba[2]);
        bgra[1] = tone(rgba[1]);
        bgra[2] = tone(rgba[0]);
        bgra[3] = 255u;
    }

    static void CopyHdrRunningPreview(const qiewer::preview::HdrImageData& source,
        UINT& width, UINT& height, BYTE* pixels) {
        if (source.empty() || source.width <= 0 || source.height <= 0) return;
        const double scale = std::min(1.0, static_cast<double>(kRunningPreviewEdge) /
            std::max(source.width, source.height));
        width = std::max(1u, static_cast<UINT>(source.width * scale));
        height = std::max(1u, static_cast<UINT>(source.height * scale));
        for (UINT y = 0u; y < height; ++y) {
            const auto sy = static_cast<std::size_t>(y) * source.height / height;
            for (UINT x = 0u; x < width; ++x) {
                const auto sx = static_cast<std::size_t>(x) * source.width / width;
                ToneMapHdrPixel(source.rgba16.data() + (sy * source.width + sx) * 4u,
                    pixels + (static_cast<std::size_t>(y) * width + x) * 4u);
            }
        }
    }

    HRESULT DecodePreviewCoreHdrRaster(
        IWICImagingFactory* factory,
        const std::wstring& path,
        const std::wstring& monitorProfilePath,
        std::shared_ptr<DecodedImage>& output,
        UINT maximumEdge,
        const std::function<bool()>& shouldCancel) {
        const bool initialCancelled = shouldCancel && shouldCancel();

        if (initialCancelled) {
            return HRESULT_FROM_WIN32(ERROR_CANCELLED);
        }

        fasticc::ipc::model3d::Browse2DReply workerReply;
        std::wstring workerError;
        const std::uint64_t workerGen =
            browse2dHdrGeneration_.fetch_add(1u, std::memory_order_relaxed) + 1u;
        const auto workerOutcome = maximumEdge == 0u
            ? browse2dHdrClient_.DecodeBrowse2D(path, workerGen, workerReply, workerError, shouldCancel)
            : browse2dHdrClient_.DecodeBrowse2DBounded(
                path, workerGen, maximumEdge, workerReply, workerError, shouldCancel);
        if (workerOutcome == fasticc::ipc::model3d::Browse2DTransportOutcome::Cancelled ||
            (shouldCancel && shouldCancel())) {
            return HRESULT_FROM_WIN32(ERROR_CANCELLED);
        }

        qiewer::preview::HdrImageData sourceStorage;
        int sourceWidth = 0;
        int sourceHeight = 0;
        if (workerOutcome == fasticc::ipc::model3d::Browse2DTransportOutcome::Completed) {
            if (workerReply.kind != fasticc::ipc::model3d::Browse2DPayloadKind::HdrHalfRgba ||
                workerReply.width == 0u || workerReply.height == 0u ||
                workerReply.hdrRgba16.empty()) {
                return E_FAIL;
            }
            sourceStorage.width = static_cast<int>(workerReply.width);
            sourceStorage.height = static_cast<int>(workerReply.height);
            sourceStorage.rgba16 = std::move(workerReply.hdrRgba16);
            sourceStorage.sourcePath = path;
            sourceStorage.explicitEquirectangular = workerReply.explicitEquirectangular;
            sourceStorage.suggestedEquirectangular = workerReply.suggestedEquirectangular;
            sourceWidth = static_cast<int>(workerReply.sourceWidth);
            sourceHeight = static_cast<int>(workerReply.sourceHeight);
        } else if (workerOutcome == fasticc::ipc::model3d::Browse2DTransportOutcome::Disabled ||
                   workerOutcome == fasticc::ipc::model3d::Browse2DTransportOutcome::WorkerExecutableMissing) {
            std::wstring label;
            std::wstring error;
            const bool loadOk = maximumEdge == 0u
                ? qiewer::preview::LoadHdrImage(path, sourceStorage, label, error, shouldCancel)
                : qiewer::preview::LoadHdrImageBounded(
                    path, maximumEdge, sourceStorage, sourceWidth, sourceHeight, label, error, shouldCancel);
            const bool loadCancelled = shouldCancel && shouldCancel();
            if (!loadOk || sourceStorage.empty() || sourceStorage.width <= 0 || sourceStorage.height <= 0) {
                return loadCancelled ? HRESULT_FROM_WIN32(ERROR_CANCELLED) : E_FAIL;
            }
        } else {
            return E_FAIL;
        }
        const qiewer::preview::HdrImageData& source = sourceStorage;

        const UINT width = static_cast<UINT>(source.width);
        const UINT height = static_cast<UINT>(source.height);
        auto image = std::make_shared<DecodedImage>();
        image->width = width;
        image->height = height;
        image->sourceWidth = static_cast<UINT>(sourceWidth > 0 ? sourceWidth : source.width);
        image->sourceHeight = static_cast<UINT>(sourceHeight > 0 ? sourceHeight : source.height);
        image->maximumDecodedEdge = std::max(width, height);
        image->displayProxy = width != image->sourceWidth || height != image->sourceHeight;
        try {
            image->srgbPixels.resize(static_cast<std::size_t>(width) * height * 4u);
        } catch (const std::bad_alloc&) {
            return E_OUTOFMEMORY;
        }

        // Match PreviewCore's HDR display transfer: max(c,0) -> c/(1+c) -> gamma 2.2.
        for (UINT y = 0u; y < height; ++y) {
            if ((y & 15u) == 0u && shouldCancel && shouldCancel()) {
                return HRESULT_FROM_WIN32(ERROR_CANCELLED);
            }
            const UINT sourceY = y;
            for (UINT x = 0u; x < width; ++x) {
                const UINT sourceX = x;
                const std::size_t sourceOffset = (static_cast<std::size_t>(sourceY) * source.width + sourceX) * 4u;
                const std::size_t outputOffset = (static_cast<std::size_t>(y) * width + x) * 4u;
                ToneMapHdrPixel(source.rgba16.data() + sourceOffset, image->srgbPixels.data() + outputOffset);
            }
        }
        if (factory) {
            const HRESULT profileHr = ConvertSrgbPixelsForMonitor(factory, width, height,
                image->srgbPixels, monitorProfilePath, image->displayPixels, shouldCancel);
            if (FAILED(profileHr) || image->displayPixels.empty()) image->displayPixels = image->srgbPixels;
        } else {
            image->displayPixels = image->srgbPixels;
        }
        if (shouldCancel && shouldCancel()) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
        output = std::move(image);
        return S_OK;
    }

    static bool IsPreviewCoreHdrPath(const std::wstring& path) {
        return HasExtension(path, {L".hdr", L".exr", L".pic"}) &&
            qiewer::integration::DecideBrowseRoute(path, false).route ==
                qiewer::integration::BrowseRoute::DeferredPreview2D;
    }

    bool ShouldUsePreviewCoreThumbnailFallback(
        const std::wstring& candidate, UINT maximumEdge) const {
        // This decoder backs both 192px thumbnail work and the 720px cold
        // navigation first-frame lane. Exact HDR/EXR presentation remains owned
        // by AdvancedPreviewHost; this path is only a cancellable display proxy.
        return maximumEdge > 0u && maximumEdge <= kFastBrowsePreviewEdge &&
            IsPreviewCoreHdrPath(candidate);
    }

    HRESULT DecodeComparePath(
        IWICImagingFactory* factory, const std::wstring& path,
        const std::wstring& monitorProfilePath, std::shared_ptr<DecodedImage>& output,
        UINT maximumEdge, const std::function<bool()>& shouldCancel,
        UINT fitWidth = 0u, UINT fitHeight = 0u) {
        if (IsPreviewCoreHdrPath(path)) {
            return DecodePreviewCoreHdrRaster(
                factory, path, monitorProfilePath, output, maximumEdge, shouldCancel);
        }
        if (maximumEdge != 0u && fitWidth != 0u && fitHeight != 0u &&
            fasticc::IsJpegFamilyExtension(path)) {
            fasticc::JpegDecodeTraits traits;
            if (fasticc::ProbeJpegDecodeTraits(path, traits) && !traits.cmyk) {
                return DecodePath(factory, path, monitorProfilePath, output, maximumEdge,
                    false, false, shouldCancel, {}, false, nullptr, fitWidth, fitHeight);
            }
        }
        return DecodePath(factory, path, monitorProfilePath, output, maximumEdge,
            false, false, shouldCancel);
    }

    HRESULT DecodePath(
        IWICImagingFactory* factory,
        const std::wstring& path,
        const std::wstring& monitorProfilePath,
        std::shared_ptr<DecodedImage>& output,
        UINT maximumEdge = 0,
        bool sequenceProxy = false,
        bool backgroundPrefetch = false,
        const std::function<bool()>& shouldCancel = {},
        const std::function<void(std::shared_ptr<DecodedImage>)>& onProgressiveDraft = {},
        bool foregroundPreview = false,
        fasticc::RawPreviewAuthority* rawAuthorityOut = nullptr,
        UINT fitViewportWidth = 0u,
        UINT fitViewportHeight = 0u,
        bool boundedFirstFrame = false,
        const std::function<bool()>& canSkipProgressiveDraft = {}) {
        if (rawAuthorityOut) *rawAuthorityOut = fasticc::RawPreviewAuthority::Unknown;
        const auto browseRoute = qiewer::integration::DecideBrowseRoute(path, false).route;
        if (ShouldUsePreviewCoreThumbnailFallback(path, maximumEdge)) {
            const HRESULT hr = DecodePreviewCoreHdrRaster(
                factory, path, monitorProfilePath, output, maximumEdge, shouldCancel);
            if (SUCCEEDED(hr) && output) output->displayProxy = true;
            return hr;
        }
        if (browseRoute ==
            qiewer::integration::BrowseRoute::ModelPlaceholder) {
            const UINT modelPreviewEdge = maximumEdge == 0u ? 1600u :
                std::clamp<UINT>(maximumEdge, 384u, 1600u);
            // File/F/Explorer thumbnails intentionally use the Shell provider,
            // which overlays the small FBX/OBJ/... type badge. The center canvas
            // renders through the companion host directly so it stays badge-free
            // and can request a substantially sharper preview.
            if (modelPreviewEdge <= kThumbnailPreviewEdge) {
                const HRESULT hr = DecodeShellThumbnail(factory, path, monitorProfilePath,
                    output, modelPreviewEdge, false, shouldCancel);
                if (SUCCEEDED(hr) && output) {
                    output->displayProxy = true;
                    output->maximumDecodedEdge = std::max(output->width, output->height);
                    output->sourceWidth = output->width;
                    output->sourceHeight = output->height;
                    return hr;
                }
            }
            return DecodeModelPreviewHostForCanvas(factory, path, monitorProfilePath,
                output, modelPreviewEdge, shouldCancel);
        }
        if (fasticc::IsPdfDocumentPath(path)) {
            if (shouldCancel && shouldCancel()) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
            const std::uint32_t edge = maximumEdge == 0u ? 2048u :
                std::clamp<std::uint32_t>(maximumEdge, 128u, 4096u);
            std::wstring pdfError;
            fasticc::PdfCancellationProbe pdfProbe(
                shouldCancel ? std::function<bool()>([shouldCancel]() { return shouldCancel(); })
                             : std::function<bool()>{});
            const bool rendered = fasticc::RenderPdfPagePreview(path, 0u, edge, output,
                pdfError, pdfProbe);
            if (!rendered || !output) {
                output.reset();
                return (pdfProbe() || (shouldCancel && shouldCancel()))
                    ? HRESULT_FROM_WIN32(ERROR_CANCELLED) : E_FAIL;
            }
            if (shouldCancel && shouldCancel()) {
                output.reset();
                return HRESULT_FROM_WIN32(ERROR_CANCELLED);
            }
            output->displayProxy = true;
            output->maximumDecodedEdge = std::max(output->width, output->height);
            return S_OK;
        }
        if (!IsRawExtension(path)) {
            const auto startedAt = GetTickCount64();
            fasticc::AppendDiagnosticLogVerbose(L"SOURCE_DECODE",
                L"edge=" + std::to_wstring(maximumEdge) + L" background=" +
                std::to_wstring(backgroundPrefetch ? 1 : 0) + L" path=" + path);
            const HRESULT decoded = DecodeImageFile(
                factory,
                path,
                monitorProfilePath,
                output,
                maximumEdge,
                sequenceProxy,
                backgroundPrefetch,
                shouldCancel,
                onProgressiveDraft,
                foregroundPreview,
                fitViewportWidth,
                fitViewportHeight, boundedFirstFrame, canSkipProgressiveDraft);
            fasticc::AppendDiagnosticLogVerbose(L"SOURCE_DECODE_DONE",
                L"elapsedMs=" + std::to_wstring(GetTickCount64() - startedAt) +
                L" hr=" + std::to_wstring(static_cast<long>(decoded)) + L" path=" + path);
            return decoded;
        }

        const bool fullResolutionRequest = maximumEdge == 0u && !backgroundPrefetch;
        if (fullResolutionRequest && !RawFullDecodeKnownUnavailable(path)) {
            const int fullTimeout = std::max(15000, rawForegroundTimeoutMs_.load() * 4);
            fasticc::AppendDiagnosticLog(
                L"RAW_FULL",
                L"decode begin timeout=" + std::to_wstring(fullTimeout) + L" path=" + path);
            fasticc::RawWorkerResult fullRaw =
                fasticc::DecodeRawFullIsolated(path, fullTimeout, shouldCancel);
            fasticc::AppendDiagnosticLog(
                L"RAW_FULL",
                L"decode end hr=" + std::to_wstring(static_cast<long long>(fullRaw.result)) +
                L" cancelled=" + std::to_wstring(fullRaw.cancelled ? 1 : 0) +
                L" timeout=" + std::to_wstring(fullRaw.timedOut ? 1 : 0) +
                L" bytes=" + std::to_wstring(fullRaw.encodedPreview.size()) + L" path=" + path);
            if (fullRaw.cancelled || (shouldCancel && shouldCancel())) {
                output.reset();
                return HRESULT_FROM_WIN32(ERROR_CANCELLED);
            }
            if (SUCCEEDED(fullRaw.result) && !fullRaw.encodedPreview.empty()) {
                const HRESULT fullHr = DecodeWithWicMemory(
                    factory, fullRaw.encodedPreview, monitorProfilePath, true, output,
                    0u, sequenceProxy, shouldCancel);
                if (SUCCEEDED(fullHr) && output && !output->srgbPixels.empty()) {
                    output->fromRawPreview = false;
                    output->displayProxy = false;
                    output->maximumDecodedEdge = 0u;
                    output->sourceWidth = output->width;
                    output->sourceHeight = output->height;
                    ClearRawFullUnavailable(path);
                    ClearRawFailure(path);
                    LogRawVisualDiagnostics(path, *output, L"full-developed", fullRaw.usedShellFallback);
                    return S_OK;
                }
            }
            // Cache only a stable codec-unavailable result. Timeouts and a
            // successfully rendered child whose temporary raster could not be
            // consumed are transient and remain retryable.
            if (!fullRaw.timedOut &&
                fullRaw.result == WINCODEC_ERR_COMPONENTNOTFOUND) {
                RecordRawFullUnavailable(path);
            }
        }

        HRESULT cachedFailure = E_FAIL;
        RawFailureKind cachedFailureKind = RawFailureKind::TransientProcessFailure;
        if (HasUnchangedRawFailure(path, backgroundPrefetch, cachedFailure, &cachedFailureKind)) {
            fasticc::AppendDiagnosticLog(
                backgroundPrefetch ? L"RAW_BG" : L"RAW_FG",
                L"failure-cache hit kind=" + std::wstring(RawFailureKindName(cachedFailureKind)) +
                L" ttlMs=" + std::to_wstring(RawFailureTtlMs(cachedFailureKind)) +
                L" hr=" + std::to_wstring(static_cast<long long>(cachedFailure)) +
                L" path=" + path);
            output.reset();
            return cachedFailure;
        }

        const UINT requestedEdge = maximumEdge == 0 ? 4096u : maximumEdge;
        const FileIdentityRecord rawIdentity = FastFileIdentity(path);
        const int timeout = backgroundPrefetch
            ? rawBackgroundTimeoutMs_.load()
            : fasticc::runtime::SelectRawForegroundTimeoutMs(
                rawForegroundTimeoutMs_.load(),
                rawIdentity.valid ? rawIdentity.fileSize : 0u,
                requestedEdge);
        const ULONGLONG rawPreviewStarted = GetTickCount64();
        fasticc::AppendDiagnosticLog(
            backgroundPrefetch ? L"RAW_BG" : L"RAW_FG",
            L"decode begin edge=" + std::to_wstring(requestedEdge) +
            L" timeout=" + std::to_wstring(timeout) +
            L" fileBytes=" + std::to_wstring(rawIdentity.valid ? rawIdentity.fileSize : 0u) +
            L" path=" + path);
        fasticc::RawWorkerResult raw;
        bool usedEmbeddedRawPreview = false;
        const bool orfPath = ToLower(std::filesystem::path(path).extension().wstring()) == L".orf";
        UINT embeddedPreviewEdge = 0u;
        UINT rawContainerOrientation = 0u;
        // Embedded JPEG extraction is plain file parsing and is safe in-process.
        // Prefer it before spawning the isolated RAW preview helper. A viewport
        // prefetch is allowed to use that helper when the embedded preview cannot
        // cover the requested viewport bound, but it still cannot enter RAW_FULL:
        // full development requires maximumEdge==0 && !backgroundPrefetch above.
        const bool extractedEmbedded = !(shouldCancel && shouldCancel()) &&
            fasticc::ExtractEmbeddedRawPreview(
                path, requestedEdge, raw.encodedPreview, shouldCancel,
                &embeddedPreviewEdge, &rawContainerOrientation) &&
            !raw.encodedPreview.empty();
        // Reuse any valid in-process embedded JPEG for non-ORF formats even when
        // smaller than requestedEdge: DecodeRawPreviewIsolated cannot produce a
        // larger embedded preview than in-process extraction, and spawning it
        // needlessly discards ValidatedEmbedded authority. ORF keeps the
        // embeddedPreviewEdge >= requestedEdge check so 160px ORF thumbnails
        // fall through to isolated LibRaw development.
        if (extractedEmbedded &&
            (!orfPath || embeddedPreviewEdge >= requestedEdge)) {
            raw.result = S_OK;
            usedEmbeddedRawPreview = true;
            raw.previewSource = fasticc::RawWorkerPreviewSource::EmbeddedJpeg;
            raw.containerOrientation = rawContainerOrientation;
        } else if (shouldCancel && shouldCancel()) {
            raw.cancelled = true;
            raw.result = HRESULT_FROM_WIN32(ERROR_CANCELLED);
        } else {
            raw = fasticc::DecodeRawPreviewIsolated(
                path,
                timeout,
                false,
                requestedEdge,
                rawCacheBytes_.load(),
                false,
                shouldCancel);
        }
        fasticc::AppendDiagnosticLog(
            backgroundPrefetch ? L"RAW_BG" : L"RAW_FG",
            L"decode end hr=" + std::to_wstring(static_cast<long long>(raw.result)) +
            L" cancelled=" + std::to_wstring(raw.cancelled ? 1 : 0) +
            L" timeout=" + std::to_wstring(raw.timedOut ? 1 : 0) +
            L" failureKind=" + std::to_wstring(static_cast<unsigned int>(raw.failureKind)) +
            L" embedded=" + std::to_wstring(usedEmbeddedRawPreview ? 1 : 0) +
            L" embeddedEdge=" + std::to_wstring(embeddedPreviewEdge) +
            L" edge=" + std::to_wstring(requestedEdge) +
            L" chosenTimeoutMs=" + std::to_wstring(timeout) +
            L" fileBytes=" + std::to_wstring(rawIdentity.valid ? rawIdentity.fileSize : 0u) +
            L" processCreateMs=" + std::to_wstring(raw.processCreateMs) +
            L" workerWaitMs=" + std::to_wstring(raw.workerWaitMs) +
            L" outputReadMs=" + std::to_wstring(raw.outputReadMs) +
            L" workerTotalMs=" + std::to_wstring(raw.totalElapsedMs) +
            L" persistentCacheHit=" + std::to_wstring(raw.persistentCacheHit ? 1 : 0) +
            L" elapsedMs=" + std::to_wstring(GetTickCount64() - rawPreviewStarted) +
            L" bytes=" + std::to_wstring(raw.encodedPreview.size()) + L" path=" + path);
        if (FAILED(raw.result) || raw.encodedPreview.empty()) {
            const HRESULT failure = raw.timedOut ? HRESULT_FROM_WIN32(ERROR_TIMEOUT) : raw.result;
            if (!raw.cancelled) {
                RawFailureKind failureKind = RawFailureKind::TransientProcessFailure;
                if (raw.timedOut) {
                    failureKind = RawFailureKind::TransientTimeout;
                } else if (raw.failureKind == fasticc::RawWorkerFailureKind::OutputFailure) {
                    failureKind = RawFailureKind::TransientOutputFailure;
                } else if (raw.failureKind == fasticc::RawWorkerFailureKind::StableUnsupported) {
                    failureKind = RawFailureKind::StableUnsupported;
                }
                RecordRawFailure(path, failure, failureKind, !backgroundPrefetch);
            }
            output.reset();
            return failure;
        }

        // RAW embedded previews are JPEGs in the common case. Send those bytes
        // through the same cancellable DCT-scaled libjpeg-turbo path as normal
        // camera JPEGs instead of re-entering synchronous WIC CopyPixels.
        HRESULT hr = E_FAIL;
        if (fasticc::FastJpegDecoderAvailable()) {
            fasticc::FastJpegDecodeResult fastJpeg;
            std::wstring fastError;
            if (fasticc::DecodeJpegFastMemory(
                    raw.encodedPreview, maximumEdge, shouldCancel, fastJpeg, &fastError, {},
                    fitViewportWidth, fitViewportHeight) &&
                !fastJpeg.bgraPixels.empty()) {
                auto fastImage = std::make_shared<DecodedImage>();
                fastImage->width = fastJpeg.width;
                fastImage->height = fastJpeg.height;
                fastImage->sourceWidth = fastJpeg.sourceWidth;
                fastImage->sourceHeight = fastJpeg.sourceHeight;
                fastImage->sequenceProxy = sequenceProxy;
                fastImage->fromRawPreview = true;
                if (!fastJpeg.iccProfile.empty()) {
                    std::vector<BYTE> converted;
                    const HRESULT iccHr = ConvertEmbeddedIccBgraToSrgb(
                        factory, fastJpeg.width, fastJpeg.height, fastJpeg.bgraPixels,
                        fastJpeg.iccProfile, converted, shouldCancel);
                    if (iccHr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return iccHr;
                    if (SUCCEEDED(iccHr) && !converted.empty()) {
                        fastImage->srgbPixels = std::move(converted);
                        fastImage->usedEmbeddedIcc = true;
                    } else {
                        fastImage->srgbPixels = std::move(fastJpeg.bgraPixels);
                        fastImage->ignoredBrokenIcc = true;
                    }
                } else if (fastJpeg.exifRgbColorSpace == 2u) {
                    std::vector<BYTE> converted;
                    const HRESULT exifColorHr = ConvertExifRgbBgraToSrgb(
                        factory, fastJpeg.width, fastJpeg.height, fastJpeg.bgraPixels,
                        fastJpeg.exifRgbColorSpace, converted, shouldCancel);
                    if (exifColorHr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return exifColorHr;
                    if (SUCCEEDED(exifColorHr) && !converted.empty()) {
                        fastImage->srgbPixels = std::move(converted);
                    } else {
                        fastImage->srgbPixels = std::move(fastJpeg.bgraPixels);
                    }
                } else {
                    fastImage->srgbPixels = std::move(fastJpeg.bgraPixels);
                }
                ReleaseVectorStorage(fastJpeg.bgraPixels);
                ReleaseVectorStorage(fastJpeg.cmykPixels);
                const bool isolatedEmbeddedJpeg = !usedEmbeddedRawPreview && !raw.usedShellFallback &&
                    raw.previewSource == fasticc::RawWorkerPreviewSource::EmbeddedJpeg;
                if ((usedEmbeddedRawPreview || isolatedEmbeddedJpeg) && fastJpeg.orientation == 1u) {
                    // Orientation was collected while the RAW container was already
                    // memory-mapped for embedded-preview discovery. Never reopen a
                    // CR2/CR3/ARW through an opaque WIC RAW codec on the first-frame
                    // path merely to read tag 0x0112.
                    const UINT candidateOrientation = raw.containerOrientation != 0u
                        ? raw.containerOrientation : rawContainerOrientation;
                    const UINT parsedOrientation =
                        candidateOrientation >= 1u && candidateOrientation <= 8u
                            ? candidateOrientation : 1u;
                    if (parsedOrientation != 1u &&
                        ApplyRawContainerOrientation(fastImage, parsedOrientation, shouldCancel)) {
                        fasticc::AppendDiagnosticLog(
                            L"RAW_ORIENTATION",
                            L"embedded=missing source=container-parser orientation=" +
                                std::to_wstring(parsedOrientation) + L" path=" + path);
                    } else if (rawContainerOrientation == 0u && fasticc::VerboseDiagnosticsEnabled()) {
                        fasticc::AppendDiagnosticLogVerbose(
                            L"RAW_ORIENTATION",
                            L"embedded=missing source=container-parser orientation=unknown-assume-1 path=" + path);
                    }
                    if (shouldCancel && shouldCancel()) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
                }
                if (maximumEdge > 0u &&
                    std::max(fastImage->width, fastImage->height) > maximumEdge) {
                    auto proxy = fasticc::BuildPreviewProxy(*fastImage, maximumEdge, shouldCancel);
                    if (!proxy) return shouldCancel && shouldCancel()
                        ? HRESULT_FROM_WIN32(ERROR_CANCELLED) : E_OUTOFMEMORY;
                    proxy->sourceWidth = fastImage->sourceWidth;
                    proxy->sourceHeight = fastImage->sourceHeight;
                    proxy->fromRawPreview = true;
                    proxy->sequenceProxy = sequenceProxy;
                    proxy->usedEmbeddedIcc = fastImage->usedEmbeddedIcc;
                    proxy->ignoredBrokenIcc = fastImage->ignoredBrokenIcc;
                    fastImage = std::move(proxy);
                }
                const bool sonyArwMonochromeEmbedded = (usedEmbeddedRawPreview || isolatedEmbeddedJpeg) &&
                    ToLower(std::filesystem::path(path).extension().wstring()) == L".arw" &&
                    IsConservativelyMonochromeBgra(fastImage->srgbPixels);
                if (sonyArwMonochromeEmbedded) {
                    // The NEX3-style all-neutral embedded JPEG is not sufficient
                    // authority for a color sensor. Ask the same isolated LibRaw
                    // authority for its bounded half-size draft, and only replace
                    // the embedded frame when that draft demonstrably contains color.
                    const fasticc::RawWorkerResult colorDraft =
                        fasticc::DecodeRawColorDraftIsolated(path, timeout, shouldCancel);
                    std::shared_ptr<DecodedImage> developedDraft;
                    const HRESULT draftHr = (!colorDraft.cancelled &&
                        SUCCEEDED(colorDraft.result) && !colorDraft.encodedPreview.empty())
                        ? DecodeWithWicMemory(factory, colorDraft.encodedPreview, monitorProfilePath,
                            true, developedDraft, maximumEdge, sequenceProxy, shouldCancel,
                            fitViewportWidth, fitViewportHeight)
                        : colorDraft.result;
                    if (SUCCEEDED(draftHr) && developedDraft &&
                        (!developedDraft->displayPixels.empty() ||
                         developedDraft->displayColor.state == fasticc::ColorState::DisplayPrepared) &&
                        HasMeaningfulBgraColor(developedDraft->srgbPixels)) {
                        developedDraft->fromRawPreview = true;
                        developedDraft->displayProxy = true;
                        developedDraft->maximumDecodedEdge = std::max(
                            developedDraft->width, developedDraft->height);
                        fasticc::AppendDiagnosticLog(
                            L"RAW_PREVIEW_COLOR_AUTHORITY",
                            L"embedded=grayscale authority=libraw-bounded-color-draft path=" + path);
                        ClearRawFailure(path);
                        LogRawVisualDiagnostics(path, *developedDraft, L"libraw-color-draft", false);
                        output = std::move(developedDraft);
                        if (rawAuthorityOut) *rawAuthorityOut = fasticc::RawPreviewAuthority::ValidatedLibRaw;
                        return S_OK;
                    }
                    if (colorDraft.cancelled || (shouldCancel && shouldCancel())) {
                        return HRESULT_FROM_WIN32(ERROR_CANCELLED);
                    }
                    fasticc::AppendDiagnosticLog(
                        L"RAW_PREVIEW_COLOR_AUTHORITY",
                        L"embedded=grayscale authority=embedded-retained reason=draft-not-color-or-unavailable path=" +
                            path);
                }
                const HRESULT displayHr = ConvertSrgbPixelsForMonitor(
                        factory, fastImage->width, fastImage->height, fastImage->srgbPixels,
                        monitorProfilePath, fastImage->displayPixels, shouldCancel, &fastImage->displayColor);
                if (FAILED(displayHr)) {
                    fastImage->displayPixels.clear();
                    if (shouldCancel && shouldCancel()) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
                }
                fastImage->displayProxy = true;
                fastImage->maximumDecodedEdge = std::max(fastImage->width, fastImage->height);
                output = std::move(fastImage);
                SetDiagDecodeRoute(usedEmbeddedRawPreview ? L"raw-embedded-fastjpeg" : L"raw-isolated-fastjpeg");
                ClearRawFailure(path);
                LogRawVisualDiagnostics(path, *output,
                    usedEmbeddedRawPreview ? L"embedded-preview" : L"isolated-preview",
                    raw.usedShellFallback);
                if (rawAuthorityOut) {
                    const bool trustedEmbedded = (usedEmbeddedRawPreview || isolatedEmbeddedJpeg) &&
                        !sonyArwMonochromeEmbedded &&
                        output->displayColor.state == fasticc::ColorState::DisplayPrepared;
                    const bool trustedDeveloped = !raw.usedShellFallback &&
                        (raw.previewSource == fasticc::RawWorkerPreviewSource::LibRawDeveloped ||
                         raw.previewSource == fasticc::RawWorkerPreviewSource::WicRawDeveloped) &&
                        output->displayColor.state == fasticc::ColorState::DisplayPrepared;
                    *rawAuthorityOut = trustedEmbedded
                        ? fasticc::RawPreviewAuthority::ValidatedEmbedded
                        : (trustedDeveloped
                            ? fasticc::RawPreviewAuthority::ValidatedLibRaw
                            : (raw.usedShellFallback
                                ? fasticc::RawPreviewAuthority::LegacyShell
                                : fasticc::RawPreviewAuthority::Unknown));
                }
                return S_OK;
            }
            if (fastJpeg.cancelled || (shouldCancel && shouldCancel())) {
                return HRESULT_FROM_WIN32(ERROR_CANCELLED);
            }
        }

        hr = DecodeWithWicMemory(
            factory,
            raw.encodedPreview,
            monitorProfilePath,
            false,
            output,
            maximumEdge,
            sequenceProxy,
            shouldCancel,
            fitViewportWidth,
            fitViewportHeight);
        if (FAILED(hr) || !output) {
            std::vector<BYTE> sanitized;
            if (StripAllJpegIccBlocks(raw.encodedPreview, sanitized)) {
                hr = DecodeWithWicMemory(
                    factory,
                    sanitized,
                    monitorProfilePath,
                    true,
                    output,
                    maximumEdge,
                    sequenceProxy,
                    shouldCancel,
                    fitViewportWidth,
                    fitViewportHeight);
            }
        }
        if (SUCCEEDED(hr) && output) {
            output->fromRawPreview = true;
            output->displayProxy = true;
            output->maximumDecodedEdge = std::max(output->width, output->height);
            ClearRawFailure(path);
            LogRawVisualDiagnostics(path, *output,
                usedEmbeddedRawPreview ? L"embedded-preview" : L"isolated-preview",
                raw.usedShellFallback);
            if (rawAuthorityOut) {
                const bool trustedDeveloped = !raw.usedShellFallback &&
                    (raw.previewSource == fasticc::RawWorkerPreviewSource::LibRawDeveloped ||
                     raw.previewSource == fasticc::RawWorkerPreviewSource::WicRawDeveloped) &&
                    output->displayColor.state == fasticc::ColorState::DisplayPrepared;
                // Only isolated LibRaw/WIC RAW development that already applied
                // container orientation and sRGB conversion is trusted here.
                // Raw embedded JPEGs falling through WIC keep Unknown authority.
                *rawAuthorityOut = trustedDeveloped
                    ? fasticc::RawPreviewAuthority::ValidatedLibRaw
                    : (raw.usedShellFallback
                        ? fasticc::RawPreviewAuthority::LegacyShell
                        : fasticc::RawPreviewAuthority::Unknown);
            }
            return S_OK;
        }
        RecordRawFailure(
            path, hr, RawFailureKind::TransientOutputFailure, !backgroundPrefetch);
        return hr;
    }

    void StartFastBrowseFeedbackWorker() {
        {
            std::lock_guard<std::mutex> lock(fastBrowseFeedbackMutex_);
            fastBrowseFeedbackStop_ = false;
            fastBrowseFeedbackPending_.reset();
            fastBrowseFeedbackActiveGeneration_.store(0u, std::memory_order_release);
            fastBrowseFeedbackAbortGeneration_.store(0u, std::memory_order_release);
            fastBrowseFeedbackPhase_.store(FastBrowseFeedbackPhase::Idle, std::memory_order_release);
        }
        fastBrowseFeedbackThread_ = std::thread([this]() {
            fasticc::PrepareCurrentThreadCrashDiagnostics();
            // During navigation this lane owns first-presentation feedback for the
            // newest target. Give its decode kernels Interactive task priority so
            // FastView outranks speculative/background work; keep the Win32 thread
            // itself at NORMAL so the UI/message thread is never starved. Final/full
            // quality still has lower display authority and cannot replace an
            // existing target frame outside the shared stable-presentation gate.
            fasticc::ScopedTaskPriority taskPriority(fasticc::TaskPriority::Interactive);
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);
            const HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            IWICImagingFactory* factory = nullptr;
            CoCreateInstance(
                CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
            try {
                for (;;) {
                    FastBrowseFeedbackRequest request;
                    {
                        std::unique_lock<std::mutex> lock(fastBrowseFeedbackMutex_);
                        fastBrowseFeedbackCondition_.wait(lock, [this]() {
                            return fastBrowseFeedbackStop_ || fastBrowseFeedbackPending_.has_value();
                        });
                        if (fastBrowseFeedbackStop_) break;
                        request = std::move(*fastBrowseFeedbackPending_);
                        fastBrowseFeedbackPending_.reset();
                        fastBrowseFeedbackActiveGeneration_.store(
                            request.generation, std::memory_order_release);
                        fastBrowseFeedbackAbortGeneration_.store(0u, std::memory_order_release);
                        fastBrowseFeedbackPhase_.store(
                            FastBrowseFeedbackPhase::CheapSample, std::memory_order_release);
                    }

                    struct ActiveFastBrowseGenerationScope {
                        std::atomic<std::uint64_t>& value;
                        explicit ActiveFastBrowseGenerationScope(
                            std::atomic<std::uint64_t>& target) noexcept : value(target) {}
                        ~ActiveFastBrowseGenerationScope() {
                            value.store(0u, std::memory_order_release);
                        }
                    } activeGeneration(fastBrowseFeedbackActiveGeneration_);
                    if (request.session == 0u || request.path.empty() ||
                        request.session != fastBrowseFeedbackSession_.load(std::memory_order_acquire)) {
                        continue;
                    }

                    auto result = std::unique_ptr<AsyncLoadResult>(new (std::nothrow) AsyncLoadResult());
                    if (!result) continue;
                    result->generation = request.generation;
                    result->contentRevision = request.contentRevision;
                    result->path = request.path;
                    result->fastBrowsePreview = true;
                    result->fastBrowseFeedbackOnly = true;
                    result->fastBrowseSession = request.session;
                    result->fastBrowseDirection = request.direction;
                    result->fastBrowseRequestedAt = request.requestedAt;

                    const auto cancelled = [this, session = request.session, generation = request.generation]() {
                        return shuttingDown_.load(std::memory_order_acquire) ||
                            session != fastBrowseFeedbackSession_.load(std::memory_order_acquire) ||
                            generation == fastBrowseFeedbackAbortGeneration_.load(std::memory_order_acquire);
                    };
                    struct FeedbackWorkTiming {
                        const FastBrowseFeedbackRequest& request;
                        std::atomic<std::uint64_t>& abortGeneration;
                        std::atomic<ULONGLONG>& abortAt;
                        ULONGLONG started = GetTickCount64();
                        bool enabled = fasticc::VerboseDiagnosticsEnabled();
                        ~FeedbackWorkTiming() {
                            if (!enabled) return;
                            try {
                            const auto ended = GetTickCount64();
                            const bool superseded = abortGeneration.load(std::memory_order_acquire) == request.generation;
                            const auto cancelledAt = abortAt.load(std::memory_order_relaxed);
                            fasticc::AppendDiagnosticLogVerbose(L"FAST_FEEDBACK_WORK",
                                L"generation=" + std::to_wstring(request.generation) +
                                L" session=" + std::to_wstring(request.session) +
                                L" queueMs=" + std::to_wstring(started >= request.requestedAt ? started - request.requestedAt : 0u) +
                                L" executeMs=" + std::to_wstring(ended - started) +
                                L" superseded=" + std::to_wstring(superseded ? 1 : 0) +
                                L" cancelRetireMs=" + std::to_wstring(superseded && ended >= cancelledAt ? ended - cancelledAt : 0u) +
                                L" path=" + request.path);
                            } catch (...) {
                                // Diagnostic allocation failure cannot change request execution.
                            }
                        }
                    } workTiming{request, fastBrowseFeedbackAbortGeneration_, fastBrowseFeedbackAbortAt_};
                    const FileIdentityRecord identityBefore = QueryFileIdentity(
                        request.path, fasticc::FileIdentityQuerySite::DecodeBefore);
                    const bool rawFastTarget = IsRawExtension(request.path);
                    const ULONGLONG fastStartedAt = GetTickCount64();

                    // Prefer Qiewer's clean cached pixels. Explorer's already-rendered
                    // cache entry is the next cheap source, but remains transient fast
                    // feedback and never becomes the final-quality current image.
                    if (!rawFastTarget) {
                        const auto cached = LookupThumbnailImage(LogicalCacheKey(request.path), identityBefore);
                        if (cached.image && cached.provenance == ThumbnailPixelProvenance::QiewerClean &&
                            !cached.alreadyBadged) {
                            result->image = cached.image;
                            result->result = S_OK;
                            result->decodeSource = L"qiewer-thumbnail-cache";
                            result->pixelProvenance = cached.provenance;
                            result->mayContainBakedBadge = cached.alreadyBadged;
                        }
                    }

                    try {
                        if (!result->image && factory && !cancelled() && !rawFastTarget &&
                            !ExplorerCachedThumbnailMayAlreadyContainBadge(request.path)) {
                            result->result = DecodeExplorerCachedThumbnail(
                                factory, request.path, request.monitorProfilePath, result->image,
                                kFastBrowsePreviewEdge, cancelled);
                            if (SUCCEEDED(result->result) && result->image) {
                                result->decodeSource = L"explorer-cache-only";
                                result->pixelProvenance = ThumbnailPixelProvenance::ExplorerCache;
                                result->mayContainBakedBadge = false;
                            }
                        }
                        if (!result->image && factory && !cancelled()) {
                            if (!IsRawExtension(request.path)) {
                                result->result = DecodeEmbeddedThumbnailForFastBrowse(
                                    factory, request.path, kFastBrowsePreviewEdge,
                                    result->image, cancelled);
                                if (SUCCEEDED(result->result) && result->image) {
                                    result->decodeSource = L"embedded-thumbnail";
                                    if (!result->image->srgbPixels.empty()) {
                                        const HRESULT profileHr = ConvertSrgbPixelsForMonitor(
                                            factory, result->image->width, result->image->height,
                                            result->image->srgbPixels, request.monitorProfilePath,
                                            result->image->displayPixels, cancelled);
                                        if (FAILED(profileHr) || result->image->displayPixels.empty()) {
                                            result->image->displayPixels = result->image->srgbPixels;
                                        }
                                    }
                                }
                            }
                            // Ordinary discrete navigation remains cache/thumbnail-only
                            // so it does not duplicate the foreground ViewportReady job.
                            // RAW keeps its cheap embedded-preview first frame here. All
                            // DeferredPreview2D formats stay cache/Explorer/embedded-only
                            // in this worker: PreviewCore is the single decode owner for
                            // HDR/PIC/EXR, including Radiance's bounded 720px first frame.
                            const auto feedbackRoute =
                                qiewer::integration::DecideBrowseRoute(request.path, true).route;
                            const bool deferredPreview2D =
                                feedbackRoute == qiewer::integration::BrowseRoute::DeferredPreview2D;
                            const bool boundedFirstFrameSupported =
                                request.firstFrameFallback && rawFastTarget;
                            const bool transientHeavy =
                                IsPsdExtension(request.path) ||
                                deferredPreview2D ||
                                (request.firstFrameFallback && !boundedFirstFrameSupported);
                            if (!result->image && !transientHeavy && !cancelled()) {
                                const bool gifFirstFrameOnly = HasExtension(request.path, {L".gif"});
                                fastBrowseFeedbackPhase_.store(
                                    FastBrowseFeedbackPhase::BoundedDecode, std::memory_order_release);
                                fasticc::AppendDiagnosticLogVerbose(
                                    L"FAST_BOUNDED_START",
                                    L"generation=" + std::to_wstring(request.generation) +
                                    L" path=" + request.path);
                                result->result = DecodePath(
                                    factory, request.path, request.monitorProfilePath,
                                    result->image, kFastBrowsePreviewEdge, false, gifFirstFrameOnly,
                                    cancelled, {}, true, &result->rawPreviewAuthority);
                                if (SUCCEEDED(result->result) && result->image) {
                                    result->decodeSource = rawFastTarget
                                        ? L"raw-bounded-first-frame"
                                        : (gifFirstFrameOnly ? L"animated-first-frame" : L"bounded-decode");
                                }
                                fastBrowseFeedbackPhase_.store(
                                    FastBrowseFeedbackPhase::CheapSample, std::memory_order_release);
                            }
                        }
                    } catch (const std::bad_alloc&) {
                        result->image.reset();
                        result->result = E_OUTOFMEMORY;
                    } catch (...) {
                        result->image.reset();
                        result->result = E_FAIL;
                    }

                    const FileIdentityRecord identityAfter = QueryFileIdentity(
                        request.path, fasticc::FileIdentityQuerySite::DecodeAfter);
                    result->identity = identityAfter.valid ? identityAfter : identityBefore;
                    if (SUCCEEDED(result->result) && identityBefore.valid && identityAfter.valid &&
                        !SameFileIdentity(identityBefore, identityAfter)) {
                        result->image.reset();
                        result->result = HRESULT_FROM_WIN32(ERROR_RETRY);
                    }
                    result->verifiedEmbeddedThumbnail = SUCCEEDED(result->result) &&
                        result->decodeSource == L"embedded-thumbnail" && identityBefore.valid &&
                        identityAfter.valid && SameFileIdentity(identityBefore, identityAfter);
                    const ULONGLONG fastElapsedMs = GetTickCount64() - fastStartedAt;
                    if (!cancelled() && rawFastTarget && result->image) {
                        fasticc::AppendDiagnosticLog(
                            L"RAW_FIRST_FRAME",
                            L"source=" + (result->decodeSource.empty() ? std::wstring(L"none") : result->decodeSource) +
                            L" size=" + std::to_wstring(result->image->width) + L"x" + std::to_wstring(result->image->height) +
                            L" sourceSize=" + std::to_wstring(result->image->sourceWidth) + L"x" +
                                std::to_wstring(result->image->sourceHeight) +
                            L" elapsedMs=" + std::to_wstring(fastElapsedMs) + L" path=" + request.path);
                    }
                    if (!cancelled() && fastElapsedMs >= 120u) {
                        fasticc::AppendDiagnosticLog(
                            L"NAV_FEEDBACK_SLOW",
                            L"elapsedMs=" + std::to_wstring(fastElapsedMs) +
                            L" source=" + (result->decodeSource.empty() ? std::wstring(L"none") : result->decodeSource) +
                            L" raw=" + std::to_wstring(rawFastTarget ? 1 : 0) +
                            L" hr=" + std::to_wstring(static_cast<long long>(result->result)) +
                            L" path=" + request.path);
                    }
                    if (!cancelled() && request.firstFrameFallback &&
                        (FAILED(result->result) || !result->image)) {
                        // Cheap cache/Explorer/embedded sources are exhausted.
                        // Tell the UI immediately so an exact in-flight background
                        // prefetch cannot monopolize first-frame authority.
                        if (hwnd_ && IsWindow(hwnd_)) {
                            PostMessageW(
                                hwnd_, kMessageNavigationFirstFrameUnavailable,
                                static_cast<WPARAM>(request.generation), 0);
                        }
                    }
                    if (cancelled()) continue;
                    if (FAILED(result->result) || !result->image) continue;
                    result->image->displayProxy = true;
                    result->image->maximumDecodedEdge = std::max(
                        result->image->width, result->image->height);
                    if (!hwnd_ || !IsWindow(hwnd_) || !PostMessageW(
                            hwnd_, kMessageAsyncImageReady, 0,
                            reinterpret_cast<LPARAM>(result.get()))) {
                        continue;
                    }
                    result.release();
                }
            } catch (...) {
                fasticc::AppendDiagnosticLog(
                    L"NAV_FEEDBACK", L"rapid-navigation feedback worker terminated unexpectedly");
            }
            ClearWorkerColorContextCache();
            SafeRelease(factory);
            if (SUCCEEDED(comHr)) CoUninitialize();
        });
    }

    bool EnsureFastBrowseFeedbackWorkerStarted() {
        if (shuttingDown_.load(std::memory_order_acquire)) return false;
        std::lock_guard<std::mutex> startLock(workerStartMutex_);
        if (fastBrowseFeedbackThread_.joinable() &&
            WaitForSingleObject(fastBrowseFeedbackThread_.native_handle(), 0u) == WAIT_OBJECT_0) {
            fastBrowseFeedbackThread_.join();
        }
        if (shuttingDown_.load(std::memory_order_acquire)) return false;
        if (fastBrowseFeedbackThread_.joinable()) return true;
        try {
            StartFastBrowseFeedbackWorker();
            return fastBrowseFeedbackThread_.joinable();
        } catch (...) {
            return false;
        }
    }

    void RequestFastBrowseFeedbackWorkerStop() {
        fastBrowseFeedbackSessionActive_ = false;
        fastBrowseFeedbackSession_.fetch_add(1u, std::memory_order_acq_rel);
        {
            std::lock_guard<std::mutex> lock(fastBrowseFeedbackMutex_);
            fastBrowseFeedbackStop_ = true;
            fastBrowseFeedbackPending_.reset();
        }
        fastBrowseFeedbackCondition_.notify_all();
        if (fastBrowseFeedbackThread_.joinable()) {
            CancelSynchronousIo(fastBrowseFeedbackThread_.native_handle());
        }
    }

    void StopFastBrowseFeedbackWorker() {
        RequestFastBrowseFeedbackWorkerStop();
        if (fastBrowseFeedbackThread_.joinable()) fastBrowseFeedbackThread_.join();
        fastBrowseFeedbackActiveGeneration_.store(0u, std::memory_order_release);
    }

    bool EnsureFolderScanWorkerStarted() {
        if (shuttingDown_.load(std::memory_order_acquire)) return false;
        std::lock_guard<std::mutex> startLock(workerStartMutex_);
        if (folderBrowse_.ScanWorkerJoinable() &&
            WaitForSingleObject(folderBrowse_.ScanWorkerNativeHandle(), 0u) == WAIT_OBJECT_0) {
            folderBrowse_.JoinScanWorker();
        }
        if (shuttingDown_.load(std::memory_order_acquire)) return false;
        if (folderBrowse_.ScanWorkerJoinable()) return true;
        try { StartFolderScanWorker(); return folderBrowse_.ScanWorkerJoinable(); }
        catch (...) { return false; }
    }

    bool EnsureUpgradeWorkerStarted() {
        if (shuttingDown_.load(std::memory_order_acquire)) return false;
        std::lock_guard<std::mutex> startLock(workerStartMutex_);
        if (imageLoad_.UpgradeWorkerJoinable() &&
            WaitForSingleObject(imageLoad_.UpgradeWorkerNativeHandle(), 0) == WAIT_OBJECT_0) {
            imageLoad_.JoinUpgradeWorker();
        }
        if (shuttingDown_.load(std::memory_order_acquire)) return false;
        if (imageLoad_.UpgradeWorkerJoinable()) return true;
        try { StartUpgradeWorker(); return imageLoad_.UpgradeWorkerJoinable(); }
        catch (...) { return false; }
    }

    bool EnsureLoadWorkersStarted() {
        if (shuttingDown_.load(std::memory_order_acquire)) return false;
        std::lock_guard<std::mutex> startLock(workerStartMutex_);
        for (std::size_t workerIndex = 0; workerIndex < imageLoad_.ForegroundWorkerCount(); ++workerIndex) {
            if (imageLoad_.ForegroundWorkerJoinable(workerIndex) &&
                WaitForSingleObject(imageLoad_.ForegroundWorkerNativeHandle(workerIndex), 0) == WAIT_OBJECT_0) {
                imageLoad_.JoinForegroundWorker(workerIndex);
            }
        }
        if (shuttingDown_.load(std::memory_order_acquire)) return false;
        constexpr std::size_t kLoadWorkerCount = 2u;
        const auto allReady = [&]() {
            return imageLoad_.ForegroundWorkersReady(kLoadWorkerCount);
        };
        if (allReady()) return true;
        try { StartLoadWorkers(); } catch (...) { return false; }
        return allReady();
    }

    bool EnsurePrefetchWorkersStarted() {
        if (shuttingDown_.load(std::memory_order_acquire)) return false;
        std::lock_guard<std::mutex> startLock(workerStartMutex_);
        for (std::thread& worker : imageCache_.PrefetchWorkerThreads()) ReapFinishedThread(worker);
        if (shuttingDown_.load(std::memory_order_acquire)) return false;
        const std::size_t expected = 1u + fasticc::runtime::kSequenceRasterPrefetchWorkerCount;
        const auto allReady = [&]() {
            return imageCache_.PrefetchWorkerThreads().size() >= expected &&
                std::all_of(imageCache_.PrefetchWorkerThreads().begin(), imageCache_.PrefetchWorkerThreads().begin() + expected,
                    [](const std::thread& worker) { return worker.joinable(); });
        };
        if (allReady()) return true;
        try { StartPrefetchWorker(); } catch (...) { return false; }
        return allReady();
    }

    void StartFolderScanWorker() {
        folderBrowse_.ResumeScanWorker();
        folderBrowse_.StartScanWorker([this]() {
            fasticc::PrepareCurrentThreadCrashDiagnostics();
            const bool backgroundMode = SetThreadPriority(
                GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN) != FALSE;
            std::uint64_t activeFolderGeneration = 0u;
            bool activeFolderRefresh = false;
            struct ThumbnailRecursiveIndexCacheEntry {
                std::wstring rootKey;
                std::vector<std::wstring> imageFiles;
                std::size_t approximateBytes = 0u;
                ULONGLONG lastUsedAt = 0u;
            };
            std::vector<ThumbnailRecursiveIndexCacheEntry> thumbnailRecursiveIndexCache;
            try {
                for (;;) {
                FolderScanRequest request;
                if (!folderBrowse_.WaitTakeLatestScan(request)) break;
                activeFolderGeneration = request.generation;
                activeFolderRefresh = request.refresh;

                if (request.invalidateThumbnailRecursiveSearchCacheRoot) {
                    const std::wstring rootKey = ToLower(
                        std::filesystem::path(request.path).parent_path().lexically_normal().wstring());
                    thumbnailRecursiveIndexCache.erase(
                        std::remove_if(thumbnailRecursiveIndexCache.begin(), thumbnailRecursiveIndexCache.end(),
                            [&](const ThumbnailRecursiveIndexCacheEntry& entry) { return entry.rootKey == rootKey; }),
                        thumbnailRecursiveIndexCache.end());
                }

                // Large folders get a filesystem-only first pass before the full
                // enrichment pass. This makes the browse list usable after one
                // cheap directory enumeration instead of waiting for PBR, sequence
                // and shell-order work. The full result remains authoritative.
                if (!request.refresh && !request.reconcile && !request.thumbnailOnly &&
                    !request.ticket.cancellation.IsCancelled()) {
                    const bool fastPassForeground = backgroundMode &&
                        SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_END) != FALSE;
                    try {
                        auto provisionalSnapshot = fasticc::ScanImageFolderNavigationList(
                            request.path,
                            request.preferRasterCompanion,
                            request.sortMode,
                            [this, ticket = request.ticket, generation = request.generation]() {
                                return ticket.cancellation.IsCancelled() || shuttingDown_.load() ||
                                    folderBrowse_.CurrentScanGeneration() != generation;
                            });
                        constexpr std::size_t kLargeFolderImmediateNavigationThreshold = 512u;
                        if (provisionalSnapshot.scanSucceeded &&
                            provisionalSnapshot.files.size() > kLargeFolderImmediateNavigationThreshold &&
                            !request.ticket.cancellation.IsCancelled() &&
                            request.generation == folderBrowse_.CurrentScanGeneration()) {
                            auto provisional = std::make_unique<FolderNavigationAsyncResult>();
                            provisional->generation = request.generation;
                            provisional->ticket = request.ticket;
                            provisional->snapshot = std::move(provisionalSnapshot);
                            const bool provisionalHandedOff = folderBrowse_.DeliverScanIfCurrent(
                                request.ticket,
                                [this, &provisional]() {
                                    return hwnd_ && IsWindow(hwnd_) && PostMessageW(
                                        hwnd_, kMessageFolderNavigationReady, 0,
                                        reinterpret_cast<LPARAM>(provisional.get()));
                                });
                            if (provisionalHandedOff) provisional.release();
                        }
                    } catch (...) {
                        // The fast pass is opportunistic. The authoritative full
                        // scan below still owns all error/terminal reporting.
                    }
                    if (fastPassForeground) {
                        SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
                    }
                }

                auto result = std::unique_ptr<FolderScanAsyncResult>(
                    new (std::nothrow) FolderScanAsyncResult());
                if (!result) {
                    if (!request.ticket.cancellation.IsCancelled() &&
                        request.generation == folderBrowse_.CurrentScanGeneration()) {
                        SignalUiTerminalMessage(
                            kMessageFolderScanTerminal,
                            static_cast<WPARAM>(request.generation),
                            static_cast<LPARAM>(request.refresh));
                    }
                    activeFolderGeneration = 0u;
                    continue;
                }
                result->generation = request.generation;
                result->ticket = request.ticket;
                result->refresh = request.refresh;
                result->reconcile = request.reconcile;
                result->postDeleteSelection = std::move(request.postDeleteSelection);
                result->thumbnailOnly = request.thumbnailOnly;
                result->thumbnailRecursiveSearch = request.thumbnailRecursiveSearch;
                result->thumbnailSearchQuery = request.thumbnailSearchQuery;
                try {
                    if (request.thumbnailRecursiveSearch) {
                        result->snapshot.requestedPath = request.path;
                        result->snapshot.scanSucceeded = true;
                        const std::filesystem::path root = std::filesystem::path(request.path).parent_path().lexically_normal();
                        const std::wstring rootKey = ToLower(root.wstring());
                        const std::wstring lowerQuery = ToLower(request.thumbnailSearchQuery);
                        const ULONGLONG now = GetTickCount64();
                        std::vector<std::wstring> recursiveBatchFiles;
                        std::vector<fasticc::FolderFileFingerprint> recursiveBatchFingerprints;
                        recursiveBatchFiles.reserve(kThumbnailRecursiveSearchBatchSize);
                        recursiveBatchFingerprints.reserve(kThumbnailRecursiveSearchBatchSize);
                        ULONGLONG recursiveBatchLastPostAt = now;
                        const auto publishRecursiveBatch = [&](bool force) {
                            if (recursiveBatchFiles.empty()) return;
                            const ULONGLONG batchNow = GetTickCount64();
                            if (!force && recursiveBatchFiles.size() < kThumbnailRecursiveSearchBatchSize &&
                                batchNow - recursiveBatchLastPostAt < kThumbnailRecursiveSearchBatchLatencyMs) return;
                            auto batch = std::make_unique<ThumbnailRecursiveSearchBatchAsyncResult>();
                            batch->generation = request.generation;
                            batch->ticket = request.ticket;
                            batch->requestedPath = request.path;
                            batch->query = request.thumbnailSearchQuery;
                            batch->files.swap(recursiveBatchFiles);
                            batch->fingerprints.swap(recursiveBatchFingerprints);
                            const HWND owner = hwnd_;
                            if (folderBrowse_.DeliverScanIfCurrent(request.ticket, [owner, &batch]() {
                                    return owner && IsWindow(owner) && PostMessageW(
                                        owner, kMessageThumbnailRecursiveSearchBatchReady, 0,
                                        reinterpret_cast<LPARAM>(batch.get()));
                                })) {
                                batch.release();
                            }
                            recursiveBatchLastPostAt = batchNow;
                        };

                        thumbnailRecursiveIndexCache.erase(
                            std::remove_if(thumbnailRecursiveIndexCache.begin(), thumbnailRecursiveIndexCache.end(),
                                [&](const ThumbnailRecursiveIndexCacheEntry& entry) {
                                    return now - entry.lastUsedAt > kThumbnailRecursiveSearchCacheTtlMs;
                                }),
                            thumbnailRecursiveIndexCache.end());

                        auto appendMatch = [&](const std::wstring& candidate) {
                            const std::wstring filename = ToLower(std::filesystem::path(candidate).filename().wstring());
                            if (filename.find(lowerQuery) == std::wstring::npos) return true;
                            WIN32_FILE_ATTRIBUTE_DATA data{};
                            if (!GetFileAttributesExW(candidate.c_str(), GetFileExInfoStandard, &data) ||
                                (data.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_DIRECTORY)) != 0u) return true;
                            result->snapshot.files.push_back(candidate);
                            fasticc::FolderFileFingerprint fingerprint;
                            fingerprint.path = candidate;
                            fingerprint.identity = QueryFileIdentity(
                                candidate, fasticc::FileIdentityQuerySite::Background);
                            fingerprint.logicalPathKey = fingerprint.identity.logicalPathKey;
                            ULARGE_INTEGER size{};
                            size.HighPart = data.nFileSizeHigh;
                            size.LowPart = data.nFileSizeLow;
                            fingerprint.fileSize = size.QuadPart;
                            ULARGE_INTEGER modified{};
                            modified.HighPart = data.ftLastWriteTime.dwHighDateTime;
                            modified.LowPart = data.ftLastWriteTime.dwLowDateTime;
                            ULARGE_INTEGER created{};
                            created.HighPart = data.ftCreationTime.dwHighDateTime;
                            created.LowPart = data.ftCreationTime.dwLowDateTime;
                            fingerprint.modified = modified.QuadPart;
                            fingerprint.created = created.QuadPart;
                            recursiveBatchFiles.push_back(candidate);
                            recursiveBatchFingerprints.push_back(fingerprint);
                            result->snapshot.fingerprints.push_back(std::move(fingerprint));
                            if (result->snapshot.files.size() >= 8192u) {
                                result->snapshot.truncated = true;
                                return false;
                            }
                            return true;
                        };

                        auto cached = std::find_if(thumbnailRecursiveIndexCache.begin(), thumbnailRecursiveIndexCache.end(),
                            [&](const ThumbnailRecursiveIndexCacheEntry& entry) { return entry.rootKey == rootKey; });
                        if (cached != thumbnailRecursiveIndexCache.end()) {
                            cached->lastUsedAt = now;
                            for (const auto& candidate : cached->imageFiles) {
                                if (request.ticket.cancellation.IsCancelled() || shuttingDown_.load() ||
                                    folderBrowse_.CurrentScanGeneration() != request.generation) {
                                    result->snapshot.cancelled = true;
                                    break;
                                }
                                if (!appendMatch(candidate)) break;
                                publishRecursiveBatch(false);
                            }
                        } else {
                            std::vector<std::wstring> indexFiles;
                            std::size_t indexBytes = 0u;
                            bool cacheable = true;
                            std::error_code recursiveError;
                            std::filesystem::recursive_directory_iterator iterator(
                                root, std::filesystem::directory_options::skip_permission_denied, recursiveError), end;
                            for (; !recursiveError && iterator != end; iterator.increment(recursiveError)) {
                                if (request.ticket.cancellation.IsCancelled() || shuttingDown_.load() ||
                                    folderBrowse_.CurrentScanGeneration() != request.generation) {
                                    result->snapshot.cancelled = true;
                                    break;
                                }
                                const std::wstring candidate = iterator->path().lexically_normal().wstring();
                                const DWORD attributes = GetFileAttributesW(candidate.c_str());
                                if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_HIDDEN) != 0u) {
                                    std::error_code dirError;
                                    if (iterator->is_directory(dirError) && !dirError) iterator.disable_recursion_pending();
                                    continue;
                                }
                                std::error_code typeError;
                                if (!iterator->is_regular_file(typeError) || typeError || !IsImageExtension(candidate)) continue;

                                if (cacheable) {
                                    const std::size_t candidateBytes = sizeof(std::wstring) +
                                        (candidate.size() + 1u) * sizeof(wchar_t);
                                    if (indexBytes + candidateBytes <= kThumbnailRecursiveSearchCacheMaxBytes) {
                                        indexFiles.push_back(candidate);
                                        indexBytes += candidateBytes;
                                    } else {
                                        cacheable = false;
                                        indexFiles.clear();
                                        indexBytes = 0u;
                                    }
                                }
                                if (!appendMatch(candidate)) {
                                    cacheable = false;
                                    break;
                                }
                                publishRecursiveBatch(false);
                            }

                            if (!result->snapshot.cancelled && cacheable) {
                                thumbnailRecursiveIndexCache.erase(
                                    std::remove_if(thumbnailRecursiveIndexCache.begin(), thumbnailRecursiveIndexCache.end(),
                                        [&](const ThumbnailRecursiveIndexCacheEntry& entry) { return entry.rootKey == rootKey; }),
                                    thumbnailRecursiveIndexCache.end());
                                std::size_t cacheBytes = 0u;
                                for (const auto& entry : thumbnailRecursiveIndexCache) cacheBytes += entry.approximateBytes;
                                while (!thumbnailRecursiveIndexCache.empty() &&
                                    (thumbnailRecursiveIndexCache.size() >= kThumbnailRecursiveSearchCacheMaxRoots ||
                                     cacheBytes + indexBytes > kThumbnailRecursiveSearchCacheMaxBytes)) {
                                    auto oldest = std::min_element(thumbnailRecursiveIndexCache.begin(), thumbnailRecursiveIndexCache.end(),
                                        [](const ThumbnailRecursiveIndexCacheEntry& left, const ThumbnailRecursiveIndexCacheEntry& right) {
                                            return left.lastUsedAt < right.lastUsedAt;
                                        });
                                    cacheBytes -= oldest->approximateBytes;
                                    thumbnailRecursiveIndexCache.erase(oldest);
                                }
                                if (indexBytes <= kThumbnailRecursiveSearchCacheMaxBytes) {
                                    thumbnailRecursiveIndexCache.push_back(ThumbnailRecursiveIndexCacheEntry{
                                        rootKey, std::move(indexFiles), indexBytes, now});
                                }
                            }
                        }
                        publishRecursiveBatch(true);
                        std::stable_sort(result->snapshot.files.begin(), result->snapshot.files.end(),
                            [](const std::wstring& left, const std::wstring& right) {
                                const int logical = StrCmpLogicalW(left.c_str(), right.c_str());
                                return logical != 0 ? logical < 0 : _wcsicmp(left.c_str(), right.c_str()) < 0;
                            });
                    } else result->snapshot = fasticc::ScanImageFolder(
                        request.path,
                        request.preferRasterCompanion,
                        request.includeCurrentIfMissing,
                        request.reconcile ? fasticc::BrowseSortMode::NameAscending : request.sortMode,
                        [this, ticket = request.ticket, generation = request.generation]() {
                            return ticket.cancellation.IsCancelled() || shuttingDown_.load() ||
                                folderBrowse_.CurrentScanGeneration() != generation;
                        });
                    if (result->snapshot.scanSucceeded && !request.thumbnailRecursiveSearch) {
                        result->recoveryScanCommitRevision = fileCommitActivityRevision_.load(std::memory_order_acquire);
                        if (activeFileCommitCount_.load(std::memory_order_acquire) == 0u) {
                            result->recoveryRecords = fasticc::FileCommitTransaction::DiscoverRecovery(
                                std::filesystem::path(request.path).parent_path().wstring());
                            const auto fallback = fasticc::FileCommitTransaction::DiscoverRecovery(
                                (std::filesystem::path(fasticc::SettingsFilePath()).parent_path() / L"Undo").wstring());
                            result->recoveryRecords.insert(result->recoveryRecords.end(), fallback.begin(), fallback.end());
                            result->recoveryScanQuiescent = CanApplyRecoveryScan(
                                true, result->recoveryScanCommitRevision);
                        }
                    }
                    if (result->snapshot.scanSucceeded) {
                        if (request.thumbnailOnly && !request.thumbnailRecursiveSearch) {
                            try {
                                const std::filesystem::path directory =
                                    std::filesystem::path(request.path).parent_path().lexically_normal();
                                const auto sortFolders = [](std::vector<std::wstring>& folders) {
                                    std::stable_sort(folders.begin(), folders.end(),
                                        [](const std::wstring& left, const std::wstring& right) {
                                            const std::wstring leftName = std::filesystem::path(left).filename().wstring();
                                            const std::wstring rightName = std::filesystem::path(right).filename().wstring();
                                            const int logical = StrCmpLogicalW(leftName.c_str(), rightName.c_str());
                                            return logical != 0 ? logical < 0 : _wcsicmp(left.c_str(), right.c_str()) < 0;
                                        });
                                };
                                const auto enumerateFolders = [&](const std::filesystem::path& parent,
                                                                  std::vector<std::wstring>& out) {
                                    std::error_code directoryError;
                                    for (std::filesystem::directory_iterator iterator(parent, directoryError), end;
                                         !directoryError && iterator != end; iterator.increment(directoryError)) {
                                        if (request.ticket.cancellation.IsCancelled() ||
                                            folderBrowse_.CurrentScanGeneration() != request.generation) break;
                                        std::error_code typeError;
                                        const bool isDirectory = iterator->is_directory(typeError);
                                        if (typeError) result->thumbnailFoldersIncomplete = true;
                                        if (!isDirectory || typeError) continue;
                                        const std::wstring candidatePath = iterator->path().lexically_normal().wstring();
                                        const DWORD attributes = GetFileAttributesW(candidatePath.c_str());
                                        if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_HIDDEN) != 0u) continue;
                                        const auto name = iterator->path().filename().wstring();
                                        if (name.empty() || name == L"." || name == L"..") continue;
                                        if (out.size() == 512u) {
                                            result->thumbnailFoldersTruncated = true;
                                            break;
                                        }
                                        out.push_back(candidatePath);
                                    }
                                    sortFolders(out);
                                    return directoryError;
                                };

                                const auto directoryError = enumerateFolders(directory, result->thumbnailDirectories);
                                if (directoryError) {
                                    result->snapshot.scanSucceeded = false;
                                    result->snapshot.errorCode = static_cast<DWORD>(directoryError.value());
                                }

                                // Build a Windows-Explorer-like navigation tree in the same worker.
                                // Each expanded ancestor owns the sibling rows at that depth; the
                                // current folder itself is highlighted but its entire child list is
                                // not dumped into a second "subfolders" section.
                                std::vector<std::filesystem::path> chain;
                                for (std::filesystem::path cursor = directory; !cursor.empty();) {
                                    chain.push_back(cursor);
                                    const std::filesystem::path parent = cursor.parent_path();
                                    if (parent.empty() || parent == cursor) break;
                                    cursor = parent.lexically_normal();
                                }
                                std::reverse(chain.begin(), chain.end());
                                if (chain.size() == 1u) {
                                    ThumbnailFolderTreeLevel level;
                                    level.parentPath = chain.front().wstring();
                                    level.folders = result->thumbnailDirectories;
                                    result->thumbnailTreeLevels.push_back(std::move(level));
                                } else {
                                    for (std::size_t i = 0u; i + 1u < chain.size(); ++i) {
                                        if (request.ticket.cancellation.IsCancelled() ||
                                            folderBrowse_.CurrentScanGeneration() != request.generation) break;
                                        ThumbnailFolderTreeLevel level;
                                        level.parentPath = chain[i].wstring();
                                        level.selectedChildPath = chain[i + 1u].wstring();
                                        if (enumerateFolders(chain[i], level.folders)) {
                                            result->thumbnailFoldersIncomplete = true;
                                        }
                                        result->thumbnailTreeLevels.push_back(std::move(level));
                                    }
                                }
                            } catch (...) {
                                result->snapshot.scanSucceeded = false;
                            }
                        }
                        result->normalizedFingerprints.reserve(result->snapshot.fingerprints.size());
                        for (const auto& fingerprint : result->snapshot.fingerprints) {
                            if (!fingerprint.logicalPathKey.empty()) result->normalizedFingerprints[fingerprint.logicalPathKey] = fingerprint;
                        }
                        result->rawRasterCompanionPaths.reserve(
                            result->snapshot.rawRasterCompanionPaths.size());
                        result->rasterCompanionByStem.reserve(
                            result->snapshot.rawRasterCompanionPaths.size());
                        const auto companionRank = [](const std::wstring& candidate) {
                            const std::wstring extension = ToLower(
                                std::filesystem::path(candidate).extension().wstring());
                            if (extension == L".jpg" || extension == L".jpeg") return 0;
                            if (extension == L".png") return 1;
                            if (extension == L".webp") return 2;
                            return 3;
                        };
                        for (const std::wstring& companion : result->snapshot.rawRasterCompanionPaths) {
                            const auto key = fasticc::MakeLogicalPathKey(companion, result->snapshot.capturedWorkingDirectory, result->snapshot.pathCasePolicy);
                            result->rawRasterCompanionPaths.insert(key);
                            const auto value = std::filesystem::path(companion);
                            const auto stem = fasticc::MakeLogicalPathKey((value.parent_path() / value.stem()).wstring(), result->snapshot.capturedWorkingDirectory, result->snapshot.pathCasePolicy);
                            const auto existing = result->rasterCompanionByStem.find(stem);
                            if (existing == result->rasterCompanionByStem.end() ||
                                companionRank(companion) < companionRank(existing->second)) {
                                result->rasterCompanionByStem[stem] = companion;
                            }
                        }
                        if (!request.refreshCacheBaselines.empty()) {
                            result->refreshChangedCachePaths.reserve(request.refreshCacheBaselines.size());
                            for (const auto& baseline : request.refreshCacheBaselines) {
                                if (request.ticket.cancellation.IsCancelled() ||
                                    shuttingDown_.load() ||
                                    folderBrowse_.CurrentScanGeneration() != request.generation) {
                                    break;
                                }
                                const FileIdentityRecord current = QueryFileIdentity(
                                    baseline.first, fasticc::FileIdentityQuerySite::Background);
                                if (!baseline.second.valid || !current.valid ||
                                    !SameFileIdentity(baseline.second, current)) {
                                    result->refreshChangedCachePaths.push_back(baseline.first);
                                }
                            }
                        }
                    }
                } catch (...) {
                    result->snapshot.requestedPath = request.path;
                }
                if (folderBrowse_.StopScanWorkerRequested()) {
                    activeFolderGeneration = 0u;
                    continue;
                }
                const bool handedOff = folderBrowse_.DeliverScanIfCurrent(
                    request.ticket,
                    [this, &result]() {
                        return hwnd_ && IsWindow(hwnd_) && PostMessageW(
                            hwnd_, kMessageFolderScanReady, 0,
                            reinterpret_cast<LPARAM>(result.get()));
                    });
                if (!handedOff) {
                    if (!request.ticket.cancellation.IsCancelled() &&
                        request.generation == folderBrowse_.CurrentScanGeneration() &&
                        folderBrowse_.CanCommitScan(request.ticket)) {
                        SignalUiTerminalMessage(
                            kMessageFolderScanTerminal,
                            static_cast<WPARAM>(request.generation),
                            static_cast<LPARAM>(request.refresh));
                    }
                    activeFolderGeneration = 0u;
                    continue;
                }
                result.release();
                activeFolderGeneration = 0u;
                }
            } catch (...) {
                // Unexpected worker termination is still a terminal UI state for
                // the currently owned scan; otherwise refresh/prefix navigation can
                // remain pending forever.
                if (activeFolderGeneration != 0u &&
                    activeFolderGeneration == folderBrowse_.CurrentScanGeneration()) {
                    SignalUiTerminalMessage(
                        kMessageFolderScanTerminal,
                        static_cast<WPARAM>(activeFolderGeneration),
                        static_cast<LPARAM>(activeFolderRefresh));
                }
            }
            if (backgroundMode) {
                SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_END);
            }
        });
    }

    void RequestFolderScanWorkerStop() {
        folderBrowse_.CancelScanAuthority();
        folderBrowse_.RequestScanWorkerStop();
        folderBrowse_.RequestOrderWorkerStop();
        if (folderBrowse_.ScanWorkerJoinable()) {
            CancelSynchronousIo(folderBrowse_.ScanWorkerNativeHandle());
        }
    }

    void StopFolderScanWorker() {
        RequestFolderScanWorkerStop();
        folderBrowse_.JoinScanWorker();
        folderBrowse_.JoinOrderWorker();
    }

    void ArmShutdownWatchdog() {
        if (shutdownWatchdogArmed_.exchange(true)) return;
        auto initialWait = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::seconds(12));
        auto commitWait = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::seconds(45));
        auto pollInterval = std::chrono::milliseconds(500);
        auto finalGrace = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::seconds(5));
        if (ControlledGuiValidationMode()) {
            const auto parseOverride = [](const wchar_t* name, std::chrono::milliseconds& target,
                                          unsigned long minMs, unsigned long maxMs) {
                wchar_t text[32]{};
                const DWORD len = GetEnvironmentVariableW(name, text, static_cast<DWORD>(std::size(text)));
                if (len > 0u && len < std::size(text)) {
                    wchar_t* end = nullptr;
                    const unsigned long value = wcstoul(text, &end, 10);
                    if (end != text && *end == L'\0') {
                        target = std::chrono::milliseconds(std::clamp(value, minMs, maxMs));
                    }
                }
            };
            parseOverride(L"QIEWER_TEST_WATCHDOG_INITIAL_WAIT_MS", initialWait, 10ul, 12000ul);
            parseOverride(L"QIEWER_TEST_WATCHDOG_COMMIT_WAIT_MS", commitWait, 10ul, 45000ul);
            parseOverride(L"QIEWER_TEST_WATCHDOG_POLL_MS", pollInterval, 5ul, 500ul);
            parseOverride(L"QIEWER_TEST_WATCHDOG_GRACE_MS", finalGrace, 10ul, 5000ul);
        }
        try {
            shutdownWatchdogThread_ = std::thread([this, initialWait, commitWait, pollInterval, finalGrace]() {
                fasticc::PrepareCurrentThreadCrashDiagnostics();
                std::unique_lock<std::mutex> lock(shutdownWatchdogMutex_);
                const auto stopped = [this]() {
                    return shutdownWatchdogStop_ ||
                        gViewerShutdownCompleted.load(std::memory_order_acquire);
                };
                // Normal shutdown gets a generous window. Five seconds was too
                // aggressive for slow filesystems/decoder teardown and could turn
                // a safe close into a forced process kill.
                if (shutdownWatchdogCondition_.wait_for(
                        lock, initialWait, stopped)) {
                    return;
                }
                lock.unlock();

                bool loggedCommitWait = false;
                // Never force-kill in the middle of an atomic file publication, but
                // the following deadlines are diagnostic intervals, never authority to kill.
                const auto commitDeadline = std::chrono::steady_clock::now() + commitWait;
                while (!gViewerShutdownCompleted.load(std::memory_order_acquire) &&
                       activeFileCommitCount_.load(std::memory_order_acquire) > 0u &&
                       std::chrono::steady_clock::now() < commitDeadline) {
                    if (!loggedCommitWait) {
                        fasticc::AppendDiagnosticLog(
                            L"SHUTDOWN",
                            L"watchdog waiting up to 45s for an atomic file commit to reach a safe boundary");
                        loggedCommitWait = true;
                    }
                    std::unique_lock<std::mutex> waitLock(shutdownWatchdogMutex_);
                    if (shutdownWatchdogCondition_.wait_for(
                            waitLock, pollInterval, stopped)) {
                        return;
                    }
                }
                if (activeFileCommitCount_.load(std::memory_order_acquire) > 0u) {
                    const std::size_t cancelledHandles = CancelShutdownSynchronousIoFromSnapshot();
                    fasticc::AppendDiagnosticLog(
                        L"SHUTDOWN",
                        L"atomic file commit exceeded the 45s shutdown safety budget; snapshotHandles=" +
                            std::to_wstring(cancelledHandles));
                }
                if (gViewerShutdownCompleted.load(std::memory_order_acquire)) return;

                // Once no file transaction is active, allow a final bounded grace
                // period for worker joins/COM teardown before emitting a stalled-close
                // diagnostic. Outstanding file/recovery responsibility is retained.
                {
                    std::unique_lock<std::mutex> waitLock(shutdownWatchdogMutex_);
                    if (shutdownWatchdogCondition_.wait_for(
                            waitLock, finalGrace, stopped)) {
                        return;
                    }
                }
                if (!gViewerShutdownCompleted.load(std::memory_order_acquire)) {
                    const wchar_t* activeStep = shutdownStepName_.load(std::memory_order_acquire);
                    const ULONGLONG stepStart = shutdownStepStartedAtMs_.load(std::memory_order_acquire);
                    const ULONGLONG stepElapsed = stepStart > 0u ? (GetTickCount64() - stepStart) : 0u;
                    fasticc::AppendDiagnosticLog(
                        L"SHUTDOWN",
                        L"watchdog observed stalled shutdown without forced exit; phase=" +
                            std::to_wstring(shutdownPhase_.load(std::memory_order_acquire)) +
                            L"; step=" + std::wstring(activeStep ? activeStep : L"unknown") +
                            L"; stepElapsedMs=" + std::to_wstring(stepElapsed) +
                            L"; activeFileCommits=" +
                            std::to_wstring(activeFileCommitCount_.load(std::memory_order_acquire)) +
                            L"; cancelPasses=" +
                            std::to_wstring(shutdownWatchdogCancelPasses_.load(std::memory_order_acquire)));
                    // This is the user's application, not an owned worker.
                    // Never terminate it while a file/recovery operation may
                    // still be outstanding. A stalled close remains diagnosable
                    // instead of risking truncation of the only source object.
                    return;
                }
            });
        } catch (...) {
            shutdownWatchdogArmed_.store(false, std::memory_order_release);
        }
    }

    struct StableFullResolutionViewSnapshot {
        std::uint64_t generation = 0u;
        std::uint64_t interactionRevision = 0u;
        std::wstring path;
        bool fitMode = true;
        float actualZoom = 1.0f;
        float zoomTarget = 1.0f;
        float panX = 0.0f;
        float panY = 0.0f;
        D2D1_POINT_2F zoomAnchorImage{};
        RECT viewport{};
    };

    StableFullResolutionViewSnapshot CaptureStableFullResolutionViewSnapshot() const {
        StableFullResolutionViewSnapshot snapshot;
        snapshot.generation = imageLoad_.CurrentGeneration();
        snapshot.interactionRevision = fullResolutionViewInteractionRevision_;
        snapshot.path = CurrentSourcePath();
        snapshot.fitMode = fitMode_;
        snapshot.actualZoom = actualZoom_;
        snapshot.zoomTarget = zoomTarget_;
        snapshot.panX = panX_;
        snapshot.panY = panY_;
        snapshot.zoomAnchorImage = zoomAnchorImage_;
        snapshot.viewport = ImageCanvasRect();
        return snapshot;
    }

    static bool SameStableFullResolutionView(
        const StableFullResolutionViewSnapshot& left,
        const StableFullResolutionViewSnapshot& right) {
        constexpr float kViewEpsilon = 0.0001f;
        const auto sameFloat = [kViewEpsilon](float a, float b) {
            return std::fabs(a - b) <= kViewEpsilon;
        };
        return left.generation == right.generation &&
            left.interactionRevision == right.interactionRevision &&
            SamePath(left.path, right.path) &&
            left.fitMode == right.fitMode &&
            sameFloat(left.actualZoom, right.actualZoom) &&
            sameFloat(left.zoomTarget, right.zoomTarget) &&
            sameFloat(left.panX, right.panX) &&
            sameFloat(left.panY, right.panY) &&
            sameFloat(left.zoomAnchorImage.x, right.zoomAnchorImage.x) &&
            sameFloat(left.zoomAnchorImage.y, right.zoomAnchorImage.y) &&
            EqualRect(&left.viewport, &right.viewport) != FALSE;
    }

    bool PendingFullResolutionMatchesCurrent() const {
        return pendingFullResolutionResult_ &&
            pendingFullResolutionResult_->generation == imageLoad_.CurrentGeneration() &&
            pendingFullResolutionResult_->contentRevision == contentMutationRevision_ &&
            !files_.empty() && currentIndex_ < files_.size() &&
            SamePath(pendingFullResolutionResult_->path, files_[currentIndex_]);
    }

    bool PendingFullResolutionHasNativeDetail() const noexcept {
        if (pendingForeground_.qualityResult && IsCurrentPendingForeground()) {
            const auto& image = pendingForeground_.qualityResult->image;
            if (image && !image->displayProxy && !image->fromRawPreview) return true;
        }
        return PendingFullResolutionMatchesCurrent() && pendingFullResolutionResult_->image &&
            !pendingFullResolutionResult_->image->displayProxy &&
            !pendingFullResolutionResult_->image->fromRawPreview;
    }

    static std::pair<int, std::uint64_t> StablePresentationQuality(
        const AsyncLoadResult& result) noexcept {
        if (!result.image) return {0, 0u};
        const bool native = !result.image->displayProxy && !result.image->fromRawPreview;
        const std::uint64_t pixels = static_cast<std::uint64_t>(result.image->width) *
            static_cast<std::uint64_t>(result.image->height);
        return {native ? 2 : 1, pixels};
    }

    bool PendingRecipePreviewMatchesCurrent() const {
        return pendingRecipePreviewResult_ &&
            pendingRecipePreviewResult_->generation == editWorkspaceRuntime_.CurrentRecipePreviewGeneration() &&
            pendingRecipePreviewResult_->loadGeneration == imageLoad_.CurrentGeneration() &&
            pendingRecipePreviewResult_->recipeRevision == editWorkspaceRuntime_.Recipe().revision &&
            editWorkspaceRuntime_.RecipeSourceImage() && !editWorkspaceRuntime_.Recipe().Empty() &&
            SamePath(pendingRecipePreviewResult_->path, CurrentSourcePath());
    }

    bool HasPendingStableFullResolutionCommit() const noexcept {
        return pendingFullResolutionResult_ || pendingRecipePreviewResult_ ||
            (pendingForeground_.active && pendingForeground_.qualityResult);
    }

    bool IsStageAPresentationCurrent() const noexcept {
        if (!currentImage_) return false;
        return currentPresentationIsFastFeedback_ ||
            currentImage_->progressiveDraft ||
            currentImage_->firstFrameOnly ||
            currentImage_->psdEmbeddedResource ||
            (currentImage_->displayProxy && !currentImage_->fromRawPreview &&
             !RasterReadyForViewport(currentImage_));
    }

    bool IsStageBViewportClarityUpgrade(const AsyncLoadResult& result) const noexcept {
        if (!result.image || !IsStageAPresentationCurrent()) return false;
        if (result.backgroundUpgrade) {
            return result.viewportQualityUpgrade && !result.idleDetailCache;
        }
        return true;
    }

    bool ShouldStableGateQualityReplacement(const AsyncLoadResult& result) const noexcept {
        if (!result.image || result.stableCommitApproved || result.fastBrowseFeedbackOnly) return false;
        if (workspaceMode_ != WorkspaceMode::Normal || SequenceActive()) return false;
        if (!currentImage_ || files_.empty() || currentIndex_ >= files_.size()) return false;
        const bool currentTargetAlreadyPresented = currentImageMatchesSource_ || currentImage_->progressiveDraft;
        if (!currentTargetAlreadyPresented || result.generation != imageLoad_.CurrentGeneration() ||
            !SamePath(result.path, files_[currentIndex_]) ||
            displayedSourceIdentityPath_.empty() || !SamePath(result.path, displayedSourceIdentityPath_)) {
            return false;
        }
        // Once the current target has any committed frame, later quality
        // replacement uses the single stable-presentation pipeline so view
        // transforms and cooperative GPU slicing stay unified.
        if (result.backgroundUpgrade) return true;
        return currentImage_->displayProxy || currentImage_->progressiveDraft ||
            currentPresentationIsFastFeedback_;
    }

    bool WheelInteractionActive() const noexcept {
        return GetTickCount64() < WheelProtectionDeadline(0u);
    }

    ULONGLONG WheelProtectionDeadline(ULONGLONG wheelDeadlineForResult) const noexcept {
        if (wheelDeadlineForResult) return wheelDeadlineForResult;
        return lastWheelInteractionTime_ != 0u
            ? lastWheelInteractionTime_ + kWheelInteractionLeewayMs : 0u;
    }

    ULONGLONG WheelQualityDeadline(const AsyncLoadResult* result) const {
        if (wheelQualityInteractionRevision_ == 0u ||
            wheelQualityInteractionRevision_ != fullResolutionViewInteractionRevision_ ||
            !result || !result->image ||
            wheelQualityInteractionGeneration_ != result->generation ||
            result->generation != imageLoad_.CurrentGeneration() ||
            qiewer::integration::DecideBrowseRoute(result->path, false).route !=
                qiewer::integration::BrowseRoute::QiewerRaster ||
            !CooperativePresentationContextCurrent() || ocrOverlay_.UsesSplitWorkspace()) return 0u;
        return lastWheelInteractionTime_ + kWheelStableCommitMs;
    }

    bool FullResolutionCommitDirectInteractionActive() const noexcept {
        // Prefetch pause is only background scheduling state, not a view transform.
        // Treating it as presentation activity can strand an already-ready native
        // result behind the separate viewport-settle timer.
        return windowMinimized_ || windowMoveSizeActive_ || liveWindowResizeActive_ ||
            zoomAnimating_ || panning_ || navigationHeldKey_ != 0 ||
            navigationAwaitingNewFrame_ || navigationState_.fast || HasPendingNavigationSteps();
    }

    bool FullResolutionCommitInteractionActive() const noexcept {
        return FullResolutionCommitDirectInteractionActive() || WheelInteractionActive();
    }

    void CancelPendingFullResolutionCommit() {
        if (pendingForeground_.qualityResult) CancelPendingForegroundPresentation();
        KillTimer(hwnd_, kFullResolutionStableCommitTimerId);
        pendingFullResolutionResult_.reset();
        if (pendingRecipePreviewResult_) CompleteOverlayLease(pendingRecipePreviewResult_->lease);
        pendingRecipePreviewResult_.reset();
        stableFullResolutionViewSnapshot_ = {};
        stableFullResolutionCommitDeadline_ = 0u;
    }

    void RestartPendingFullResolutionStableCommit() {
        if (!HasPendingStableFullResolutionCommit()) return;
        stableFullResolutionViewSnapshot_ = CaptureStableFullResolutionViewSnapshot();
        const auto* result = pendingForeground_.qualityResult
            ? pendingForeground_.qualityResult.get() : pendingFullResolutionResult_.get();
        const auto wheelDeadlineForResult = WheelQualityDeadline(result);
        const auto now = GetTickCount64();
        if (!wheelDeadlineForResult && result && IsStageBViewportClarityUpgrade(*result)) {
            stableFullResolutionCommitDeadline_ =
                (FullResolutionCommitInteractionActive() || navigationTapSettlePending_)
                ? now + kFullResolutionStableCommitMs
                : now;
        } else if (wheelDeadlineForResult) {
            stableFullResolutionCommitDeadline_ = wheelDeadlineForResult;
        } else {
            const ULONGLONG stableSince = (lastStableViewInteractionTime_ != 0u &&
                SameStableFullResolutionView(lastStableViewSnapshot_, stableFullResolutionViewSnapshot_))
                ? lastStableViewInteractionTime_ : now;
            stableFullResolutionCommitDeadline_ = stableSince + kFullResolutionStableCommitMs;
        }
        const UINT delay = static_cast<UINT>(stableFullResolutionCommitDeadline_ > now
            ? stableFullResolutionCommitDeadline_ - now : 0u);
        KillTimer(hwnd_, kFullResolutionStableCommitTimerId);
        if (delay == 0u && !FullResolutionCommitInteractionActive() && !navigationTapSettlePending_) {
            TryCommitPendingFullResolutionIfStable();
            return;
        }
        if (SetTimer(hwnd_, kFullResolutionStableCommitTimerId, delay, nullptr) == 0u) {
            fasticc::AppendDiagnosticLog(
                L"UPGRADE", L"unable to arm stable full-resolution commit timer");
        }
    }

    void MarkFullResolutionViewInteraction(bool ordinaryWheelZoom = false) {
        ++fullResolutionViewInteractionRevision_;
        lastStableViewInteractionTime_ = GetTickCount64();
        lastStableViewSnapshot_ = CaptureStableFullResolutionViewSnapshot();
        if (ordinaryWheelZoom) {
            wheelQualityInteractionRevision_ = fullResolutionViewInteractionRevision_;
            wheelQualityInteractionGeneration_ = imageLoad_.CurrentGeneration();
        }
        RestartPendingFullResolutionStableCommit();
    }

    bool CanReuseEmbeddedThumbnailStableView(const AsyncLoadResult& result) const {
        const auto& thumbnail = embeddedThumbnailPresentation_;
        return !result.backgroundUpgrade && result.foregroundPreview &&
            result.image && result.image->displayProxy && !result.image->sourceCmyk &&
            fitMode_ && !FullResolutionCommitInteractionActive() &&
            embeddedThumbnailStableViewSince_ != 0u && thumbnail.painted &&
            thumbnail.presentation == presentationSerial_ &&
            thumbnail.generation == result.generation &&
            thumbnail.contentRevision == result.contentRevision &&
            SameFileIdentity(thumbnail.identity, result.identity) &&
            RasterReadyForViewport(result.image) &&
            SameStableFullResolutionView(embeddedThumbnailStableView_, CaptureStableFullResolutionViewSnapshot());
    }

    void SchedulePendingFullResolutionCommit(std::unique_ptr<AsyncLoadResult> result) {
        if (!result) return;
        if (pendingForeground_.qualityResult) {
            if (IsCurrentPendingForeground() &&
                StablePresentationQuality(*pendingForeground_.qualityResult) > StablePresentationQuality(*result)) return;
            CancelPendingForegroundPresentation();
        }
        if (pendingFullResolutionResult_ && PendingFullResolutionMatchesCurrent()) {
            const auto pendingLane = pendingFullResolutionResult_->backgroundUpgrade
                ? fasticc::ViewerPipelineLane::Upgrade
                : fasticc::ViewerPipelineLane::Foreground;
            const bool pendingAuthoritative =
                (!pendingFullResolutionResult_->backgroundUpgrade ||
                    pendingFullResolutionResult_->upgradeEpoch == imageLoad_.CurrentUpgradeEpoch()) &&
                viewerPipeline_.CanCommit(pendingLane, pendingFullResolutionResult_->ticket);
            if (pendingAuthoritative &&
                StablePresentationQuality(*pendingFullResolutionResult_) >
                    StablePresentationQuality(*result)) {
                // A later bounded foreground proxy must never evict an already-ready
                // native result from the one stable-presentation slot. Keep the
                // sharper result and its existing stable-view deadline.
                return;
            }
        }
        if (pendingRecipePreviewResult_) CompleteOverlayLease(pendingRecipePreviewResult_->lease);
        pendingRecipePreviewResult_.reset();
        const bool stageBClarity = IsStageBViewportClarityUpgrade(*result);
        const bool reuseStableTime = !stageBClarity && CanReuseEmbeddedThumbnailStableView(*result);
        pendingFullResolutionResult_ = std::move(result);
        if (stageBClarity) {
            pendingFullResolutionResult_->earlyFitQuality = true;
        }
        if (stageBClarity && !FullResolutionCommitInteractionActive() && !navigationTapSettlePending_) {
            stableFullResolutionViewSnapshot_ = CaptureStableFullResolutionViewSnapshot();
            stableFullResolutionCommitDeadline_ = GetTickCount64();
            TryCommitPendingFullResolutionIfStable();
        } else if (reuseStableTime) {
            stableFullResolutionViewSnapshot_ = embeddedThumbnailStableView_;
            stableFullResolutionCommitDeadline_ =
                embeddedThumbnailStableViewSince_ + kEmbeddedThumbnailFitStableCommitMs;
            pendingFullResolutionResult_->earlyFitQuality = true;
            fasticc::AppendDiagnosticLogVerbose(L"FIT_STABLE_REUSE",
                L"generation=" + std::to_wstring(pendingFullResolutionResult_->generation) +
                L" elapsedMs=" + std::to_wstring(GetTickCount64() - embeddedThumbnailStableViewSince_));
            TryCommitPendingFullResolutionIfStable();
        } else {
            RestartPendingFullResolutionStableCommit();
        }
    }

    void SchedulePendingRecipePreviewCommit(std::unique_ptr<RecipePreviewAsyncResult> result) {
        if (!result) return;
        if (pendingForeground_.qualityResult) CancelPendingForegroundPresentation();
        pendingFullResolutionResult_.reset();
        if (pendingRecipePreviewResult_) CompleteOverlayLease(pendingRecipePreviewResult_->lease);
        pendingRecipePreviewResult_ = std::move(result);
        RestartPendingFullResolutionStableCommit();
    }

    void TryCommitPendingFullResolutionIfStable() {
        KillTimer(hwnd_, kFullResolutionStableCommitTimerId);
        if (!HasPendingStableFullResolutionCommit()) return;

        const auto pendingLane = pendingFullResolutionResult_ && pendingFullResolutionResult_->backgroundUpgrade
            ? fasticc::ViewerPipelineLane::Upgrade
            : fasticc::ViewerPipelineLane::Foreground;
        const bool ordinaryCurrent = pendingFullResolutionResult_ &&
            PendingFullResolutionMatchesCurrent() &&
            (!pendingFullResolutionResult_->backgroundUpgrade ||
                pendingFullResolutionResult_->upgradeEpoch == imageLoad_.CurrentUpgradeEpoch()) &&
            viewerPipeline_.CanCommit(pendingLane, pendingFullResolutionResult_->ticket);
        const bool recipeCurrent = pendingRecipePreviewResult_ &&
            PendingRecipePreviewMatchesCurrent();
        const bool cooperativeCurrent = pendingForeground_.qualityResult && IsCurrentPendingForeground();
        if (!ordinaryCurrent && !recipeCurrent && !cooperativeCurrent) {
            CancelPendingFullResolutionCommit();
            return;
        }

        const StableFullResolutionViewSnapshot current = CaptureStableFullResolutionViewSnapshot();
        const ULONGLONG now = GetTickCount64();
        const auto wheelDeadlineForResult = WheelQualityDeadline(cooperativeCurrent
            ? pendingForeground_.qualityResult.get() : pendingFullResolutionResult_.get());
        const auto wheelDeadline = WheelProtectionDeadline(wheelDeadlineForResult);
        const bool directInteraction = FullResolutionCommitDirectInteractionActive();
        const bool stageBPending =
            (ordinaryCurrent && IsStageBViewportClarityUpgrade(*pendingFullResolutionResult_)) ||
            (cooperativeCurrent && IsStageBViewportClarityUpgrade(*pendingForeground_.qualityResult));
        if (directInteraction || now < wheelDeadline || navigationTapSettlePending_) {
            // Direct manipulation owns its own completion signal (pan/zoom end,
            // resize exit, restore). Do not poll at 5 Hz while minimized or while
            // a gesture remains active; its completion re-arms the stable timer.
            stableFullResolutionViewSnapshot_ = current;
            if ((directInteraction || navigationTapSettlePending_) && !wheelDeadlineForResult)
                stableFullResolutionCommitDeadline_ = stageBPending ? now : now + kFullResolutionStableCommitMs;
            // Wheel leeway outlives its animation and has no gesture-end event.
            // Keep one bounded wake so an otherwise settled result cannot strand.
            if (now < wheelDeadline) {
                SetTimer(hwnd_, kFullResolutionStableCommitTimerId,
                    static_cast<UINT>(wheelDeadline - now), nullptr);
            }
            return;
        }
        if (stageBPending && !wheelDeadlineForResult) {
            stableFullResolutionViewSnapshot_ = current;
            stableFullResolutionCommitDeadline_ = now;
        } else if (!SameStableFullResolutionView(stableFullResolutionViewSnapshot_, current)) {
            lastStableViewInteractionTime_ = now;
            lastStableViewSnapshot_ = current;
            stableFullResolutionViewSnapshot_ = current;
            stableFullResolutionCommitDeadline_ = wheelDeadlineForResult
                ? wheelDeadlineForResult : now + kFullResolutionStableCommitMs;
        }
        if (now < stableFullResolutionCommitDeadline_) {
            if (SetTimer(hwnd_, kFullResolutionStableCommitTimerId,
                    static_cast<UINT>(stableFullResolutionCommitDeadline_ - now), nullptr) == 0u) {
                fasticc::AppendDiagnosticLog(
                    L"UPGRADE", L"unable to re-arm stable full-resolution commit timer");
            }
            return;
        }

        if (cooperativeCurrent) {
            if (PendingForegroundUploadComplete()) {
                stableFullResolutionViewSnapshot_ = {};
                stableFullResolutionCommitDeadline_ = 0u;
                FinalizeCooperativeForegroundPresentation();
            } else if (wheelDeadlineForResult && pendingForeground_.waitingForStableView) {
                SetTimer(hwnd_, kCooperativePresentationTimerId, 0u, nullptr);
            }
            return;
        }
        if (ordinaryCurrent) {
            std::unique_ptr<AsyncLoadResult> ready = std::move(pendingFullResolutionResult_);
            ready->stableCommitApproved = true;
            HandleAsyncImageReady(ready.release());
            if (!pendingForeground_.qualityResult) {
                stableFullResolutionViewSnapshot_ = {};
                stableFullResolutionCommitDeadline_ = 0u;
            }
            return;
        }
        stableFullResolutionViewSnapshot_ = {};
        stableFullResolutionCommitDeadline_ = 0u;
        std::unique_ptr<RecipePreviewAsyncResult> ready = std::move(pendingRecipePreviewResult_);
        ready->stableCommitApproved = true;
        HandleRecipePreviewReady(ready.release());
    }

    void ResetZoomDetailUpgradeState() {
        zoomDetailUpgradeInFlight_ = false;
        zoomDetailUpgradeGeneration_ = 0u;
        zoomDetailUpgradeRequestedEdge_ = 0u;
        zoomDetailUpgradePath_.clear();
        CancelPendingFullResolutionCommit();
    }

    void RequestZoomDetailForTarget(float targetZoom) {
        if (CurrentHdrBrowse2D()) return;
        if (workspaceMode_ != WorkspaceMode::Normal || pdfRuntime_.DocumentActive() || SequenceActive() ||
            IsCompareVisualMode() || navigationState_.fast || !currentImage_ || !currentImageMatchesSource_ ||
            (!currentImage_->displayProxy && !currentImage_->fromRawPreview) ||
            files_.empty() || currentIndex_ >= files_.size()) return;
        const UINT decodedEdge = std::max(currentImage_->width, currentImage_->height);
        const auto outputDimensions = ResolveDisplayedOutputDimensions();
        const UINT sourceEdge = std::max(outputDimensions.first, outputDimensions.second);
        // Embedded RAW previews store the preview JPEG's own size in
        // sourceWidth/sourceHeight rather than the sensor dimensions, so
        // sourceEdge <= decodedEdge must not block full RAW detail demand.
        const bool rawPreview = currentImage_->fromRawPreview &&
            IsRawExtension(files_[currentIndex_]) &&
            !RawFullDecodeKnownUnavailable(files_[currentIndex_]);
        const bool svgZoomUpgrade = HasExtension(files_[currentIndex_], {L".svg"}) &&
            decodedEdge < fasticc::kSvgHighResMaximumEdge;
        if (decodedEdge == 0u || (!rawPreview && !svgZoomUpgrade && sourceEdge <= decodedEdge)) return;

        // Compute the image edge actually required by the current zoom level so
        // ultra-large images step up proportionally (e.g. 1/8 -> 1/4 -> 1/2 IDCT)
        // and only decode full source pixels when zoom genuinely needs native detail.
        const float effectiveZoom = std::max(0.01f, targetZoom);
        const float neededEdgeF = static_cast<float>(decodedEdge) * effectiveZoom;
        if (neededEdgeF < static_cast<float>(decodedEdge) * 0.82f) return;

        UINT requestedEdge = 0u;
        if (svgZoomUpgrade) {
            if (neededEdgeF <= static_cast<float>(decodedEdge) * 1.02f) return;
            requestedEdge = fasticc::kSvgHighResMaximumEdge;
        } else if (!rawPreview) {
            if (neededEdgeF <= static_cast<float>(decodedEdge) * 1.02f) return;
            if (sourceEdge > 0u && neededEdgeF < static_cast<float>(sourceEdge) * 0.90f) {
                requestedEdge = std::min<UINT>(sourceEdge, static_cast<UINT>(std::ceil(neededEdgeF)));
            }
        }
        if (requestedEdge == 0u && PendingFullResolutionHasNativeDetail()) {
            RestartPendingFullResolutionStableCommit();
            return;
        }
        if (pendingForeground_.active && pendingForeground_.qualityResult && IsCurrentPendingForeground()) {
            const auto& pendingImage = pendingForeground_.qualityResult->image;
            const UINT pendingEdge = pendingImage
                ? std::max(pendingImage->width, pendingImage->height) : 0u;
            const bool pendingCoversTarget = pendingImage &&
                ((!pendingImage->displayProxy && !pendingImage->fromRawPreview) ||
                 (requestedEdge != 0u && pendingEdge >= requestedEdge));
            if (pendingCoversTarget) return;
        }
        if (zoomDetailUpgradeInFlight_ &&
            zoomDetailUpgradeGeneration_ == imageLoad_.CurrentGeneration() &&
            SamePath(zoomDetailUpgradePath_, files_[currentIndex_]) &&
            (zoomDetailUpgradeRequestedEdge_ == 0u ||
             (requestedEdge != 0u && zoomDetailUpgradeRequestedEdge_ >= requestedEdge))) {
            return;
        }
        if (imageLoad_.HasPendingFullUpgrade()) {
            imageLoad_.ClearPendingFullUpgrade();
        }
        if (requestedEdge == 0u && ScheduleCurrentNativeCacheHitIfAvailable()) return;
        // Admission may reject this demand without queueing any work. Only an
        // accepted request owns in-flight state, so the same view can retry.
        if (!QueueFullUpgrade(files_[currentIndex_], imageLoad_.CurrentGeneration(), requestedEdge)) return;
        zoomDetailUpgradeInFlight_ = true;
        zoomDetailUpgradeGeneration_ = imageLoad_.CurrentGeneration();
        zoomDetailUpgradeRequestedEdge_ = requestedEdge;
        zoomDetailUpgradePath_ = files_[currentIndex_];
        fasticc::AppendDiagnosticLogVerbose(
            L"NATIVE_ARM", L"reason=zoom delayMs=0 edge=" + std::to_wstring(requestedEdge) +
            L" path=" + zoomDetailUpgradePath_);
    }

    void CancelPendingFullUpgrade() {
        if (imageLoad_.HasPendingFullUpgrade() || imageLoad_.PendingUpgradeQueueCount() != 0u ||
            imageLoad_.UpgradeInFlightCount() != 0u) {
            fasticc::AppendDiagnosticLogVerbose(
                L"NATIVE_CANCEL", L"reason=superseded path=" + CurrentSourcePath());
        }
        KillTimer(hwnd_, kIdleFullUpgradeTimerId);
        imageLoad_.ClearPendingFullUpgrade();
        ResetZoomDetailUpgradeState();
        // loadGeneration only changes when switching files. Zoom changes happen
        // within one load generation, so they need their own cancellation epoch.
        // Bumping it makes an already-running upgrade cooperatively abort and also
        // makes any result already posted to the UI stale.
        imageLoad_.AdvanceUpgradeEpoch();
        viewerPipeline_.Cancel(fasticc::ViewerPipelineLane::Upgrade);
        imageLoad_.CancelQueuedUpgrade();
        if (imageLoad_.UpgradeWorkerJoinable()) CancelSynchronousIo(imageLoad_.UpgradeWorkerNativeHandle());
        ReleaseSpeculativePrefetchAfterDetailUpgrade(false);
        InterruptRecipePreviewIo();
    }

    void ArmCurrentFullUpgrade(UINT delayMs = 1600u, UINT maximumEdge = 0u,
        bool idleDetailCache = false) {
        if (SequencePlaying() || navigationState_.fast || !currentImage_ || !currentImageMatchesSource_ ||
            (!currentImage_->displayProxy && !currentImage_->fromRawPreview) ||
            files_.empty() || currentIndex_ >= files_.size()) return;
        if (maximumEdge > 0u &&
            std::max(currentImage_->width, currentImage_->height) >= maximumEdge) return;
        const std::wstring path = files_[currentIndex_];
        const uint64_t generation = imageLoad_.CurrentGeneration();
        if (path.empty() || generation == 0u) return;
        if (PendingFullResolutionHasNativeDetail()) {
            RestartPendingFullResolutionStableCommit();
            return;
        }
        fasticc::AppendDiagnosticLogVerbose(
            L"NATIVE_ARM",
            L"reason=" + std::wstring(idleDetailCache ? L"idle" : (delayMs == 0u ? L"detail" : L"settled")) +
            L" delayMs=" + std::to_wstring(delayMs) +
            L" edge=" + std::to_wstring(maximumEdge) + L" path=" + path);
        imageLoad_.SchedulePendingFullUpgrade(
            path, generation, maximumEdge, contentMutationRevision_, idleDetailCache);
        KillTimer(hwnd_, kIdleFullUpgradeTimerId);
        if (delayMs == 0u) {
            // Explicit source-pixel demand (100%/detail) is not browse-idle work.
            DispatchPendingFullUpgrade();
            return;
        }
        if (SetTimer(hwnd_, kIdleFullUpgradeTimerId, std::max<UINT>(250u, delayMs), nullptr) == 0u &&
            !zoomAnimating_) {
            // A failed idle timer must not strand a proxy forever. During zoom,
            // AdvanceSmoothZoom/FinishSmoothZoomImmediately will flush it.
            DispatchPendingFullUpgrade();
        }
    }

    bool QueueFullUpgrade(const std::wstring& path, uint64_t generation, UINT maximumEdge = 0u,
        bool idleDetailCache = false) {
        if (path.empty() || generation == 0u || generation != imageLoad_.CurrentGeneration()) return false;
        DecodeRequest request{generation, path, monitorProfilePath_, maximumEdge, false, false};
        if (maximumEdge != 0u && idleDetailCache && ViewportPrefetchPolicy(path)) {
            const RECT viewport = ImageFitViewportRect();
            request.fitViewportWidth = static_cast<UINT>(std::max<LONG>(1, viewport.right - viewport.left));
            request.fitViewportHeight = static_cast<UINT>(std::max<LONG>(1, viewport.bottom - viewport.top));
        }
        request.idleDetailCache = idleDetailCache;
        request.viewportQualityUpgrade = !idleDetailCache && maximumEdge > 0u;
        request.contentRevision = contentMutationRevision_;
        request.upgradeEpoch = imageLoad_.CurrentUpgradeEpoch();
        fasticc::UiAsyncTicket acceptedTicket;
        // Idle and explicit Native requests decode the same pixels. Preserve the
        // accepted request through worker/UI handoff instead of restarting its
        // source read when a wheel gesture turns idle work into visible demand.
        if (maximumEdge == 0u && imageLoad_.HasReusableUpgrade(request, &acceptedTicket) &&
            viewerPipeline_.CanCommit(fasticc::ViewerPipelineLane::Upgrade, acceptedTicket) &&
            (idleDetailCache || imageLoad_.PromoteUpgradeToInteractive(acceptedTicket))) {
            if (!idleDetailCache) BlockSpeculativePrefetchForDetailUpgrade();
            fasticc::AppendDiagnosticLogVerbose(L"UPGRADE_REUSE",
                L"generation=" + std::to_wstring(generation) +
                L" ticket=" + std::to_wstring(acceptedTicket.generation) +
                L" interactive=" + std::to_wstring(idleDetailCache ? 0 : 1) + L" path=" + path);
            return true;
        }
        if (currentImage_ && SamePath(path, CurrentSourcePath()) &&
            !NativeDecodeAdmissionAvailable(path, currentImage_, maximumEdge)) {
            fasticc::AppendDiagnosticLogVerbose(
                L"UPGRADE_ADMISSION", L"detail decode deferred by peak-memory budget edge=" +
                    std::to_wstring(maximumEdge) + L" path=" + path);
            return false;
        }
        if (!EnsureUpgradeWorkerStarted()) {
            fasticc::AppendDiagnosticLog(L"STARTUP", L"unable to start full-resolution upgrade worker");
            return false;
        }
        // Every dispatched viewport upgrade supersedes the previous one even when
        // both belong to the same image/loadGeneration. This is the missing
        // latest-wins boundary for repeated zoom-out/zoom-in gestures.
        const std::uint64_t upgradeEpoch =
            imageLoad_.AdvanceUpgradeEpoch();
        if (!idleDetailCache) BlockSpeculativePrefetchForDetailUpgrade();
        request.upgradeEpoch = upgradeEpoch;
        request.ticket = viewerPipeline_.Begin(fasticc::ViewerPipelineLane::Upgrade, ToLower(
            std::filesystem::path(path).lexically_normal().wstring()));
        try {
            imageLoad_.QueueLatestUpgrade(std::move(request));
        } catch (...) {
            // Beginning the new ticket already made older work obsolete. A
            // failed queue allocation must leave no accepted-but-unowned demand.
            imageLoad_.CancelQueuedUpgrade();
            viewerPipeline_.Cancel(fasticc::ViewerPipelineLane::Upgrade);
            ReleaseSpeculativePrefetchAfterDetailUpgrade(false);
            fasticc::AppendDiagnosticLog(L"UPGRADE", L"unable to queue full-resolution upgrade");
            return false;
        }
        // Cancel an old synchronous read immediately; cooperative checks cover
        // JPEG scanlines/ICC/orientation and the epoch rejects any late result.
        if (imageLoad_.UpgradeWorkerJoinable()) CancelSynchronousIo(imageLoad_.UpgradeWorkerNativeHandle());
        return true;
    }

    void QueueRecipePreviewUpgrade(
        const std::wstring& path, std::uint64_t loadGeneration, UINT maximumEdge,
        std::shared_ptr<std::atomic<unsigned>> controlledAdmissionChecks = {}) {
        if (path.empty() || loadGeneration == 0u || loadGeneration != imageLoad_.CurrentGeneration() ||
            !editWorkspaceRuntime_.RecipeSourceImage() || editWorkspaceRuntime_.Recipe().Empty()) return;
        if (!ControlledGuiValidationMode()) controlledAdmissionChecks.reset();
        const std::uint64_t generation = AdvanceRecipePreviewGeneration();
        const std::uint64_t recipeRevision = editWorkspaceRuntime_.Recipe().revision;
        const fasticc::EditRecipe recipe = editWorkspaceRuntime_.Recipe();
        const std::wstring profile = monitorProfilePath_;
        const fasticc::OverlayLease lease = BeginOverlayLease(
            fasticc::OverlayLeaseKind::PreviewQuality, generation, L"正在生成高清编辑结果…");
        fasticc::AppendDiagnosticLogVerbose(
            L"NATIVE_ARM",
            L"reason=edit delayMs=0 edge=" + std::to_wstring(maximumEdge) + L" path=" + path);
        ReapRecipePreviewThreads();
        try {
            auto pending = std::make_unique<RecipePreviewAsyncResult>();
            pending->lease = lease;
            editWorkspaceRuntime_.StartRecipePreviewWorker(
                [this, generation, loadGeneration, recipeRevision, recipe, path, profile, maximumEdge,
                 controlledAdmissionChecks, result = std::move(pending)]() mutable {
                    fasticc::PrepareCurrentThreadCrashDiagnostics();
                    fasticc::ScopedTaskPriority priority(fasticc::TaskPriority::Interactive);
                    result->generation = generation;
                    result->loadGeneration = loadGeneration;
                    result->recipeRevision = recipeRevision;
                    result->path = path;
                    const auto cancelled = [this, generation, loadGeneration, controlledAdmissionChecks]() {
                        if (controlledAdmissionChecks) controlledAdmissionChecks->fetch_add(1u, std::memory_order_relaxed);
                        return shuttingDown_.load() || generation != editWorkspaceRuntime_.CurrentRecipePreviewGeneration() ||
                            loadGeneration != imageLoad_.CurrentGeneration();
                    };
                    auto heavyOperationLock = AcquireHeavyOperation(fasticc::HeavyAdmissionLane::RecipePreview, cancelled);
                    if (heavyOperationLock.owns_lock() && !cancelled()) {
                        MarkControlledHeavyBusiness(fasticc::HeavyAdmissionLane::RecipePreview, true);
                        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                        IWICImagingFactory* factory = nullptr;
                        HRESULT hr = CoCreateInstance(
                            CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                            IID_PPV_ARGS(&factory));
                        if (SUCCEEDED(hr) && factory) {
                            std::shared_ptr<DecodedImage> source;
                            hr = DecodePath(factory, path, profile, source, maximumEdge,
                                false, false, cancelled);
                            if (SUCCEEDED(hr) && source && !cancelled()) {
                                std::wstring error;
                                result->image = fasticc::ApplyEditRecipe(
                                    *source, recipe, cancelled, &error,
                                    &restoreExecutionService_);
                                if (!result->image) {
                                    if (!error.empty()) {
                                        fasticc::AppendDiagnosticLog(L"EDIT_UPGRADE", error);
                                    } else {
                                        fasticc::AppendDiagnosticLog(
                                            L"EDIT_UPGRADE", L"ApplyEditRecipe returned no image");
                                    }
                                    if (SUCCEEDED(hr)) hr = E_FAIL;
                                }
                            }
                        }
                        SafeRelease(factory);
                        if (SUCCEEDED(com)) CoUninitialize();
                        result->result = hr;
                    }
                    if (cancelled()) result->result = HRESULT_FROM_WIN32(ERROR_CANCELLED);
                    if (!shuttingDown_.load() && PostMessageW(
                            hwnd_, kMessageRecipePreviewReady, 0,
                            reinterpret_cast<LPARAM>(result.get()))) {
                        result.release();
                    } else if (!shuttingDown_.load()) {
                        SignalUiTerminalMessage(kMessageRecipePreviewReady,
                            static_cast<WPARAM>(result->lease.sequence), 0);
                    }
                });
        } catch (...) {
            AdvanceRecipePreviewGeneration();
            CancelOverlayLeasesOfKindWithRequestId(fasticc::OverlayLeaseKind::PreviewQuality, generation);
        }
    }

    void DispatchPendingFullUpgrade() {
        // Detail decode is background work and may overlap a smooth zoom. Only the
        // D2D replacement upload is deferred until interaction settles, so there is
        // no reason to strand source-resolution IO behind the animation ticker.
        KillTimer(hwnd_, kIdleFullUpgradeTimerId);
        const auto pendingUpgrade = imageLoad_.TakePendingFullUpgrade();
        const std::wstring path = pendingUpgrade.path;
        const uint64_t generation = pendingUpgrade.generation;
        const UINT maximumEdge = pendingUpgrade.maximumEdge;
        if (navigationState_.fast || path.empty() || generation == 0u ||
            generation != imageLoad_.CurrentGeneration() ||
            pendingUpgrade.contentRevision != contentMutationRevision_ || files_.empty() || currentIndex_ >= files_.size() ||
            !SamePath(path, files_[currentIndex_]) || !currentImage_ ||
            (!currentImage_->displayProxy && !currentImage_->fromRawPreview)) return;
        // An ultra-large progressive CMYK JPEG can spend >1 s inside
        // jpeg_start_decompress where cancellation is not observable. Never
        // enter that work from Fit's idle Native cache lane; explicit 100% /
        // zoom detail demand still uses the normal non-idle upgrade path.
        if (pendingUpgrade.idleDetailCache && PathologicalProgressiveCmykJpeg(path)) {
            fasticc::AppendDiagnosticLogVerbose(
                L"JPEG_IDLE_NATIVE_SKIP",
                L"reason=ultralarge-progressive-cmyk path=" + path);
            return;
        }
        fasticc::AppendDiagnosticLog(L"UPGRADE", L"queue full generation=" +
            std::to_wstring(generation) + L" path=" + path);
        if (editWorkspaceRuntime_.RecipeSourceImage() && !editWorkspaceRuntime_.Recipe().Empty()) {
            QueueRecipePreviewUpgrade(path, generation, maximumEdge);
        } else {
            if (pendingUpgrade.idleDetailCache && (!fitMode_ ||
                !RasterReadyForViewport(currentImage_) || !ImmediateRasterNeighboursReady() ||
                !NativeDecodeAdmissionAvailable(path, currentImage_) || imageLoad_.IsForegroundActive())) return;
            // The idle timer is the ordering gate, not a mandate to decode.
            // Reuse an already-resident Native only after that gate has fired;
            // explicit detail requests reach this same check immediately.
            if (ScheduleCurrentNativeCacheHitIfAvailable()) return;
            QueueFullUpgrade(path, generation, maximumEdge, pendingUpgrade.idleDetailCache);
        }
    }

    void HandleRecipePreviewReady(RecipePreviewAsyncResult* rawResult) {
        std::unique_ptr<RecipePreviewAsyncResult> result(rawResult);
        if (!result) return;

        // Every terminal result retires its exact lease, including stale work.
        // Exact sequence matching preserves a newer request of the same kind.
        const bool currentRequest =
            result->generation == editWorkspaceRuntime_.CurrentRecipePreviewGeneration() &&
            result->loadGeneration == imageLoad_.CurrentGeneration() &&
            result->recipeRevision == editWorkspaceRuntime_.Recipe().revision &&
            editWorkspaceRuntime_.RecipeSourceImage() && !editWorkspaceRuntime_.Recipe().Empty() &&
            SamePath(result->path, CurrentSourcePath());
        if (!currentRequest) {
            CompleteOverlayLease(result->lease);
            return;
        }

        if (FAILED(result->result) || !result->image) {
            CompleteOverlayLease(result->lease);
            fasticc::AppendDiagnosticLog(
                L"EDIT_UPGRADE",
                L"high-resolution recipe upgrade failed; keeping previous proxy path=" +
                    result->path + L" hr=" +
                    std::to_wstring(static_cast<unsigned long>(result->result)));
            UpdateToolbarState();
            UpdateTitle();
            InvalidateImageViewport();
            return;
        }
        if (!result->stableCommitApproved) {
            SchedulePendingRecipePreviewCommit(std::move(result));
            return;
        }

        if (result->image->displayPixels.empty()) RefreshDisplayPixels(*result->image);

        // Build the replacement texture before mutating currentImage_/bitmap_. A full
        // recipe replay can legitimately exceed D2D's single-bitmap limit; in that
        // case the bounded edited proxy must remain visible instead of going blank.
        EnsureRenderTarget();
        ID2D1Bitmap* replacementBitmap = nullptr;
        D2dTiledPresentation replacementTiledPresentation;
        const HRESULT bitmapHr = PrepareD2dPresentation(
            result->image, &replacementBitmap, replacementTiledPresentation);
        if (FAILED(bitmapHr) || !replacementBitmap) {
            SafeRelease(replacementBitmap);
            CompleteOverlayLease(result->lease);
            fasticc::AppendDiagnosticLog(
                L"EDIT_UPGRADE",
                L"high-resolution recipe bitmap upload failed; keeping previous proxy path=" +
                    result->path + L" hr=" +
                    std::to_wstring(static_cast<unsigned long>(bitmapHr)));
            UpdateToolbarState();
            UpdateTitle();
            InvalidateImageViewport();
            return;
        }

        const bool replacingProxy = currentImage_ && currentImage_->displayProxy;
        float newActualZoom = actualZoom_;
        float newZoomTarget = zoomTarget_;
        D2D1_POINT_2F newZoomAnchor = zoomAnchorImage_;
        if (replacingProxy && !fitMode_ && currentImage_->width > 0u && result->image->width > 0u) {
            const float resolutionRatio = static_cast<float>(currentImage_->width) /
                static_cast<float>(result->image->width);
            newActualZoom = std::clamp(actualZoom_ * resolutionRatio, 0.01f, 64.0f);
            newZoomTarget = std::clamp(zoomTarget_ * resolutionRatio, 0.01f, 64.0f);
            newZoomAnchor.x /= std::max(0.0001f, resolutionRatio);
            newZoomAnchor.y /= std::max(0.0001f, resolutionRatio);
        }

        currentImage_ = result->image;
        currentImageMatchesSource_ = false;
        actualZoom_ = newActualZoom;
        zoomTarget_ = newZoomTarget;
        zoomAnchorImage_ = newZoomAnchor;
        if (editWorkspaceRuntime_.Session().Active()) {
            dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges();
        }
        CompleteOverlayLease(result->lease);
        ReleaseCurrentImagePresentation();
        bitmap_ = replacementBitmap;
        normalTiledPresentation_ = std::move(replacementTiledPresentation);
        ClampPan();
        UpdateToolbarState();
        UpdateTitle();
        InvalidateImageViewport();
    }

    void StartUpgradeWorker() {
        imageLoad_.PrepareUpgradeWorker();
        imageLoad_.StartUpgradeWorker([this]() {
            fasticc::PrepareCurrentThreadCrashDiagnostics();
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
            const HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            IWICImagingFactory* factory = nullptr;
            CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                IID_PPV_ARGS(&factory));
            bool upgradeAccountingActive = false;
            ULONGLONG upgradeTaskStartedAt = 0u;
            std::uint64_t upgradeTaskGeneration = 0u;
            std::uint64_t upgradeTaskTicket = 0u;
            std::wstring upgradeTaskPath;
            DecodeRequest upgradeTaskRequest;
            const auto finishUpgradeAccounting = [this, &upgradeAccountingActive, &upgradeTaskStartedAt,
                        &upgradeTaskGeneration, &upgradeTaskTicket, &upgradeTaskPath,
                        &upgradeTaskRequest](bool discarded) {
                if (!upgradeAccountingActive) return;
                if (discarded) imageLoad_.RetireUpgradeRequest(upgradeTaskRequest.ticket);
                imageLoad_.MarkUpgradeWorkerFinished(discarded);
                if (fasticc::VerboseDiagnosticsEnabled()) {
                    fasticc::AppendDiagnosticLogVerbose(
                        L"TASK_LIFECYCLE",
                        L"kind=upgrade event=finish discarded=" + std::to_wstring(discarded ? 1 : 0) +
                        L" elapsedMs=" + std::to_wstring(upgradeTaskStartedAt == 0u ? 0u : GetTickCount64() - upgradeTaskStartedAt) +
                        L" generation=" + std::to_wstring(upgradeTaskGeneration) +
                        L" ticket=" + std::to_wstring(upgradeTaskTicket) + L" path=" + upgradeTaskPath);
                }
                upgradeAccountingActive = false;
                upgradeTaskStartedAt = 0u;
                upgradeTaskGeneration = 0u;
                upgradeTaskTicket = 0u;
                upgradeTaskPath.clear();
            };
            try {
                for (;;) {
                    DecodeRequest& request = upgradeTaskRequest;
                    if (!imageLoad_.WaitTakeLatestUpgrade(request)) break;
                    imageLoad_.MarkUpgradeWorkerStarted();
                    upgradeAccountingActive = true;
                    upgradeTaskStartedAt = GetTickCount64();
                    upgradeTaskGeneration = request.generation;
                    upgradeTaskTicket = request.ticket.generation;
                    upgradeTaskPath = request.path;
                    if (fasticc::VerboseDiagnosticsEnabled()) {
                        fasticc::AppendDiagnosticLogVerbose(
                            L"TASK_LIFECYCLE",
                            L"kind=upgrade event=start generation=" + std::to_wstring(request.generation) +
                            L" ticket=" + std::to_wstring(request.ticket.generation) + L" path=" + request.path);
                    }
                    if (request.generation != imageLoad_.CurrentGeneration()) {
                        finishUpgradeAccounting(true);
                        continue;
                    }
                    auto result = std::unique_ptr<AsyncLoadResult>(new (std::nothrow) AsyncLoadResult());
                    if (!result) { finishUpgradeAccounting(true); continue; }
                    result->generation = request.generation;
                    result->contentRevision = request.contentRevision;
                    result->path = request.path;
                    result->ticket = request.ticket;
                    result->backgroundUpgrade = true;
                    result->idleDetailCache = request.idleDetailCache;
                    result->viewportQualityUpgrade = request.viewportQualityUpgrade;
                    result->upgradeEpoch = request.upgradeEpoch;
                    fasticc::AppendDiagnosticLogVerbose(
                        L"NATIVE_BEGIN",
                        L"cacheOnly=" + std::to_wstring(request.idleDetailCache ? 1 : 0) +
                        L" full=" + std::to_wstring(request.maximumEdge == 0u ? 1 : 0) +
                        L" edge=" + std::to_wstring(request.maximumEdge) +
                        L" path=" + request.path);
                    fasticc::ScopedTaskPriority requestPriority(request.idleDetailCache
                        ? fasticc::TaskPriority::Background : fasticc::TaskPriority::Interactive);
                    std::optional<fasticc::ScopedTaskPriority> interactivePriority;
                    const DWORD decodeThreadId = GetCurrentThreadId();
                    const FileIdentityRecord identityBeforeDecode = QueryFileIdentity(
                        request.path, fasticc::FileIdentityQuerySite::DecodeBefore);
                    try {
                        result->result = factory ? DecodePath(factory, request.path,
                            request.monitorProfilePath, result->image, request.maximumEdge, false, false,
                            [this, generation=request.generation, upgradeEpoch=request.upgradeEpoch,
                             ticket=request.ticket, decodeThreadId, &interactivePriority]() {
                                // Cancellation probes can also run on ICC pool
                                // threads. Only the decode owner changes its TLS
                                // task priority for subsequent submitted work.
                                if (GetCurrentThreadId() == decodeThreadId && !interactivePriority &&
                                    imageLoad_.IsUpgradeInteractive(ticket)) {
                                    interactivePriority.emplace(fasticc::TaskPriority::Interactive);
                                }
                                return shuttingDown_.load() || generation != imageLoad_.CurrentGeneration() ||
                                    upgradeEpoch != imageLoad_.CurrentUpgradeEpoch() ||
                                    ticket.cancellation.IsCancelled();
                            }, {}, false, &result->rawPreviewAuthority,
                            request.fitViewportWidth, request.fitViewportHeight) : E_FAIL;
                    } catch (const std::bad_alloc&) {
                        result->result = E_OUTOFMEMORY;
                    } catch (...) {
                        result->result = E_FAIL;
                    }
                    const FileIdentityRecord identityAfterDecode = QueryFileIdentity(
                        request.path, fasticc::FileIdentityQuerySite::DecodeAfter);
                    result->identity = identityAfterDecode.valid ? identityAfterDecode : identityBeforeDecode;
                    if (SUCCEEDED(result->result) && identityBeforeDecode.valid && identityAfterDecode.valid &&
                        !SameFileIdentity(identityBeforeDecode, identityAfterDecode)) {
                        result->image.reset();
                        result->result = HRESULT_FROM_WIN32(ERROR_RETRY);
                    }
                    fasticc::AppendDiagnosticLogVerbose(L"FOREGROUND_DECODE_RESULT",
                        L"generation=" + std::to_wstring(request.generation) +
                        L" ticket=" + std::to_wstring(request.ticket.generation) +
                        L" qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
                        L" hr=" + std::to_wstring(static_cast<long>(result->result)) +
                        L" path=" + request.path);
                    if (request.generation != imageLoad_.CurrentGeneration() ||
                        request.upgradeEpoch != imageLoad_.CurrentUpgradeEpoch()) {
                        finishUpgradeAccounting(true);
                        continue;
                    }
                    DelayControlledSourceCommit();
                    if (!viewerPipeline_.DeliverIfCurrent(fasticc::ViewerPipelineLane::Upgrade, request.ticket, [this, &result]() {
                            return hwnd_ && IsWindow(hwnd_) && PostMessageW(
                                hwnd_, kMessageAsyncImageReady, 0,
                                reinterpret_cast<LPARAM>(result.get()));
                        })) {
                        finishUpgradeAccounting(true);
                        continue;
                    }
                    if (fasticc::VerboseDiagnosticsEnabled()) {
                        fasticc::AppendDiagnosticLogVerbose(
                            L"TASK_LIFECYCLE",
                            L"kind=upgrade event=handoff generation=" + std::to_wstring(request.generation) +
                            L" ticket=" + std::to_wstring(request.ticket.generation) + L" path=" + request.path);
                    }
                    finishUpgradeAccounting(false);
                    result.release();
                }
            } catch (...) {
                finishUpgradeAccounting(true);
                detailUpgradeBlocksPrefetch_.store(false, std::memory_order_release);
                imageCache_.NotifyPrefetchWorkers();
                fasticc::AppendDiagnosticLog(L"UPGRADE", L"full-resolution upgrade worker terminated unexpectedly");
            }
            ClearWorkerColorContextCache();
            SafeRelease(factory);
            if (SUCCEEDED(comHr)) CoUninitialize();
        });
    }

    void RequestUpgradeWorkerStop() {
        viewerPipeline_.Cancel(fasticc::ViewerPipelineLane::Upgrade);
        imageLoad_.RequestUpgradeWorkerStop();
        detailUpgradeBlocksPrefetch_.store(false, std::memory_order_release);
        imageCache_.NotifyPrefetchWorkers();
        if (imageLoad_.UpgradeWorkerJoinable()) CancelSynchronousIo(imageLoad_.UpgradeWorkerNativeHandle());
    }

    void StopUpgradeWorker() {
        RequestUpgradeWorkerStop();
        if (imageLoad_.UpgradeWorkerJoinable()) {
            imageLoad_.JoinUpgradeWorker();
        }
    }

    void StartLoadWorkers() {
        // One RAW lane + one raster lane own normal foreground decoding. Held-key
        // thumbnail feedback uses a separate single sampled worker, so this queue
        // remains latest-only without starving visible navigation feedback.
        constexpr size_t workerCount = 2;
        imageLoad_.PrepareForegroundWorkers(workerCount);
        for (size_t workerIndex = 0; workerIndex < workerCount; ++workerIndex) {
            if (imageLoad_.ForegroundWorkerJoinable(workerIndex)) continue;
            imageLoad_.StartForegroundWorker(workerIndex, [this, workerIndex]() {
                fasticc::PrepareCurrentThreadCrashDiagnostics();
                // Shared-pool kernels spawned by current-image decode outrank speculative
                // prefetch, while the Win32 thread itself remains at a conservative priority.
                fasticc::ScopedTaskPriority taskPriority(fasticc::TaskPriority::Interactive);
                // One RAW lane and one raster lane keep foreground decode pressure
                // bounded; sustained held-key feedback is isolated from this worker.
                const bool rawWorker = workerIndex == 0;
                // Foreground decode must stay responsive without outranking the
                // UI thread. Two ABOVE_NORMAL JPEG workers could make the whole
                // desktop feel frozen during large-image bursts.
                SetThreadPriority(
                    GetCurrentThread(),
                    rawWorker ? THREAD_PRIORITY_BELOW_NORMAL : THREAD_PRIORITY_NORMAL);
                const HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                IWICImagingFactory* factory = nullptr;
                CoCreateInstance(
                    CLSID_WICImagingFactory,
                    nullptr,
                    CLSCTX_INPROC_SERVER,
                    IID_PPV_ARGS(&factory));

                std::uint64_t activeRequestGeneration = 0u;
                std::uint64_t activeRequestTicketGeneration = 0u;
                bool foregroundAccountingActive = false;
                ULONGLONG foregroundTaskStartedAt = 0u;
                std::uint64_t foregroundTaskGeneration = 0u;
                std::uint64_t foregroundTaskTicket = 0u;
                std::wstring foregroundTaskPath;
                const auto finishForegroundAccounting = [this, &foregroundAccountingActive, &foregroundTaskStartedAt,
                        &foregroundTaskGeneration, &foregroundTaskTicket, &foregroundTaskPath](bool discarded) {
                    if (!foregroundAccountingActive) return;
                    imageLoad_.MarkForegroundWorkerFinished(discarded);
                    if (fasticc::VerboseDiagnosticsEnabled()) {
                        fasticc::AppendDiagnosticLogVerbose(
                            L"TASK_LIFECYCLE",
                            L"kind=foreground event=finish discarded=" + std::to_wstring(discarded ? 1 : 0) +
                            L" elapsedMs=" + std::to_wstring(foregroundTaskStartedAt == 0u ? 0u : GetTickCount64() - foregroundTaskStartedAt) +
                            L" generation=" + std::to_wstring(foregroundTaskGeneration) +
                            L" ticket=" + std::to_wstring(foregroundTaskTicket) + L" path=" + foregroundTaskPath);
                    }
                    foregroundAccountingActive = false;
                    foregroundTaskStartedAt = 0u;
                    foregroundTaskGeneration = 0u;
                    foregroundTaskTicket = 0u;
                    foregroundTaskPath.clear();
                };
                try {
                    for (;;) {
                    DecodeRequest request;
                    if (!imageLoad_.WaitTakeForeground(request, [&](const DecodeRequest& item) {
                            return IsRawExtension(item.path) == rawWorker;
                        })) break;

                    imageLoad_.MarkForegroundWorkerStarted();
                    foregroundAccountingActive = true;
                    foregroundTaskStartedAt = GetTickCount64();
                    foregroundTaskGeneration = request.generation;
                    foregroundTaskTicket = request.ticket.generation;
                    foregroundTaskPath = request.path;
                    const std::int64_t diagFgStartQpc = BrowseDiagEnabled() ? fasticc::QueryPerformanceTicks() : 0;
                    if (BrowseDiagEnabled()) {
                        SetDiagDecodeRoute(L"");
                        fasticc::AppendDiagnosticLog(L"NAV_DIAG",
                            L"event=fg_worker_start qpc=" + std::to_wstring(diagFgStartQpc) +
                            L" worker=" + std::to_wstring(workerIndex) +
                            L" gen=" + std::to_wstring(request.generation) +
                            L" ticket=" + std::to_wstring(request.ticket.generation) +
                            L" edge=" + std::to_wstring(request.maximumEdge) +
                            L" fgPreview=" + std::to_wstring(request.foregroundPreview ? 1 : 0) +
                            L" fastPreview=" + std::to_wstring(request.fastBrowsePreview ? 1 : 0) +
                            L" path=" + request.path);
                    }
                    if (fasticc::VerboseDiagnosticsEnabled()) {
                        fasticc::AppendDiagnosticLogVerbose(
                            L"TASK_LIFECYCLE",
                            L"kind=foreground event=start generation=" + std::to_wstring(request.generation) +
                            L" ticket=" + std::to_wstring(request.ticket.generation) + L" path=" + request.path);
                    }
                    activeRequestGeneration = request.generation;
                    activeRequestTicketGeneration = request.ticket.generation;
                    // A fast navigation action may supersede queued work before this
                    // worker starts. Skip it without touching the decoder.
                    if (request.ticket.cancellation.IsCancelled() ||
                        request.generation != imageLoad_.CurrentGeneration()) {
                        activeRequestGeneration = 0u;
                        activeRequestTicketGeneration = 0u;
                        finishForegroundAccounting(true);
                        continue;
                    }

                    auto result = std::unique_ptr<AsyncLoadResult>(
                        new (std::nothrow) AsyncLoadResult());
                    if (!result) {
                        if (!request.ticket.cancellation.IsCancelled() &&
                            request.generation == imageLoad_.CurrentGeneration()) {
                            SignalUiTerminalMessage(
                                kMessageAsyncLoadTerminal,
                                static_cast<WPARAM>(request.generation),
                                static_cast<LPARAM>(request.ticket.generation));
                        }
                        activeRequestGeneration = 0u;
                        activeRequestTicketGeneration = 0u;
                        finishForegroundAccounting(true);
                        continue;
                    }
                    result->generation = request.generation;
                    result->contentRevision = request.contentRevision;
                    result->path = request.path;
                    result->ticket = request.ticket;
                    result->foregroundPreview = request.foregroundPreview;
                    result->fastBrowsePreview = request.fastBrowsePreview;
                    const FileIdentityRecord identityBeforeDecode = QueryFileIdentity(
                        request.path, fasticc::FileIdentityQuerySite::DecodeBefore);
                    try {
                        if (factory) {
                            const auto cancelled = [this, ticket = request.ticket, generation = request.generation]() {
                                return ticket.cancellation.IsCancelled() ||
                                    shuttingDown_.load() || generation != imageLoad_.CurrentGeneration();
                            };
                            if (request.fastBrowsePreview && !IsRawExtension(request.path)) {
                                // Foreground fallback stays clean. Explorer cache pixels are
                                // thumbnail-wall assets and may contain provider padding/badges;
                                // never promote them onto the main canvas.
                                result->result = DecodeEmbeddedThumbnailForFastBrowse(
                                    factory, request.path, request.maximumEdge, result->image, cancelled);
                                if (FAILED(result->result) || !result->image) {
                                    result->image.reset();
                                    result->result = DecodePath(
                                        factory, request.path, request.monitorProfilePath, result->image,
                                        request.maximumEdge, request.sequenceProxy, false, cancelled, {},
                                        request.foregroundPreview, &result->rawPreviewAuthority,
                                        request.fitViewportWidth, request.fitViewportHeight);
                                } else if (!result->image->srgbPixels.empty()) {
                                    const HRESULT profileHr = ConvertSrgbPixelsForMonitor(
                                        factory, result->image->width, result->image->height,
                                        result->image->srgbPixels, request.monitorProfilePath,
                                        result->image->displayPixels, cancelled);
                                    if (FAILED(profileHr) || result->image->displayPixels.empty()) {
                                        result->image->displayPixels = result->image->srgbPixels;
                                    }
                                }
                            } else {
                                const auto onDraft = (request.foregroundPreview && !rawWorker)
                                    ? std::function<void(std::shared_ptr<DecodedImage>)>([this, &request](std::shared_ptr<DecodedImage> draftImage) {
                                        if (!draftImage || request.ticket.cancellation.IsCancelled() ||
                                            request.generation != imageLoad_.CurrentGeneration()) return;
                                        auto draftResult = std::unique_ptr<AsyncLoadResult>(new (std::nothrow) AsyncLoadResult());
                                        if (!draftResult) return;
                                        draftResult->generation = request.generation;
                                        draftResult->contentRevision = request.contentRevision;
                                        draftResult->path = request.path;
                                        draftResult->ticket = request.ticket;
                                        draftResult->foregroundPreview = request.foregroundPreview;
                                        draftResult->progressiveDraft = true;
                                        draftResult->result = S_OK;
                                        draftResult->image = std::move(draftImage);
                                        viewerPipeline_.DeliverIfCurrent(fasticc::ViewerPipelineLane::Foreground, request.ticket, [this, &draftResult]() {
                                            const bool failPostForTest = ControlledGuiValidationMode() &&
                                                GetEnvironmentVariableW(L"QIEWER_TEST_FAIL_DRAFT_POST", nullptr, 0u) != 0u;
                                            if (failPostForTest) {
                                                fasticc::AppendDiagnosticLog(L"PROGRESSIVE", L"controlled draft post failure");
                                            }
                                            return progressiveDraftMailbox_.Publish(std::move(draftResult), [this, failPostForTest](std::uintptr_t id) {
                                                return !failPostForTest && hwnd_ && IsWindow(hwnd_) && PostMessageW(
                                                    hwnd_, kMessageProgressiveDraftReady, 0,
                                                    static_cast<LPARAM>(id));
                                            });
                                        });
                                    })
                                    : std::function<void(std::shared_ptr<DecodedImage>)>();
                                std::function<bool()> canSkipProgressiveDraft;
                                if (onDraft && identityBeforeDecode.valid && !request.sequenceProxy &&
                                    fasticc::IsJpegFamilyExtension(request.path)) {
                                    canSkipProgressiveDraft = [this, &request, &identityBeforeDecode]() {
                                        std::lock_guard<std::mutex> lock(embeddedThumbnailPresentationMutex_);
                                        const auto& thumbnail = embeddedThumbnailPresentation_;
                                        return thumbnail.painted && thumbnail.generation == request.generation &&
                                            imageLoad_.IsCurrentGeneration(request.generation) &&
                                            thumbnail.contentRevision == request.contentRevision &&
                                            SameFileIdentity(thumbnail.identity, identityBeforeDecode);
                                    };
                                }
                                result->result = DecodePath(
                                    factory, request.path, request.monitorProfilePath, result->image,
                                    request.maximumEdge, request.sequenceProxy, false, cancelled, onDraft,
                                    request.foregroundPreview, &result->rawPreviewAuthority,
                                    request.fitViewportWidth, request.fitViewportHeight, false,
                                    canSkipProgressiveDraft);
                            }
                        } else {
                            result->result = E_FAIL;
                        }
                    } catch (const std::bad_alloc&) {
                        result->result = E_OUTOFMEMORY;
                    } catch (...) {
                        result->result = E_FAIL;
                    }
                    const FileIdentityRecord identityAfterDecode = QueryFileIdentity(
                        request.path, fasticc::FileIdentityQuerySite::DecodeAfter);
                    result->identity = identityAfterDecode.valid ? identityAfterDecode : identityBeforeDecode;
                    if (SUCCEEDED(result->result) && identityBeforeDecode.valid && identityAfterDecode.valid &&
                        !SameFileIdentity(identityBeforeDecode, identityAfterDecode)) {
                        result->image.reset();
                        result->result = HRESULT_FROM_WIN32(ERROR_RETRY);
                    }
                    if (SUCCEEDED(result->result) && result->image && request.foregroundPreview) {
                        result->integrityWarning = DetectDecodedContainerIntegrityWarning(request.path);
                    }
                    if (result->image && request.foregroundPreview) {
                        const UINT sourceWidth = result->image->sourceWidth == 0u
                            ? result->image->width : result->image->sourceWidth;
                        const UINT sourceHeight = result->image->sourceHeight == 0u
                            ? result->image->height : result->image->sourceHeight;
                        result->image->displayProxy = result->image->displayProxy ||
                            result->image->fromRawPreview || sourceWidth > result->image->width ||
                            sourceHeight > result->image->height;
                    }
                    if (BrowseDiagEnabled()) {
                        const std::int64_t diagFgEndQpc = fasticc::QueryPerformanceTicks();
                        fasticc::AppendDiagnosticLog(L"NAV_DIAG",
                            L"event=fg_worker_end qpc=" + std::to_wstring(diagFgEndQpc) +
                            L" startQpc=" + std::to_wstring(diagFgStartQpc) +
                            L" worker=" + std::to_wstring(workerIndex) +
                            L" gen=" + std::to_wstring(request.generation) +
                            L" ticket=" + std::to_wstring(request.ticket.generation) +
                            L" hr=" + std::to_wstring(static_cast<long>(result->result)) +
                            L" w=" + std::to_wstring(result->image ? result->image->width : 0u) +
                            L" h=" + std::to_wstring(result->image ? result->image->height : 0u) +
                            L" srcW=" + std::to_wstring(result->image ? result->image->sourceWidth : 0u) +
                            L" srcH=" + std::to_wstring(result->image ? result->image->sourceHeight : 0u) +
                            L" proxy=" + std::to_wstring(result->image && result->image->displayProxy ? 1 : 0) +
                            L" rawPrev=" + std::to_wstring(result->image && result->image->fromRawPreview ? 1 : 0) +
                            L" psdPrev=" + std::to_wstring(result->image && result->image->fromPsdPreview ? 1 : 0) +
                            L" route=" + (gDiagLastDecodeRoute.empty() ? std::wstring(L"unknown") : gDiagLastDecodeRoute) +
                            L" path=" + request.path);
                    }

                    const bool stopping = imageLoad_.ForegroundWorkersStopping();
                    if (stopping) {
                        activeRequestGeneration = 0u;
                        activeRequestTicketGeneration = 0u;
                        finishForegroundAccounting(true);
                        continue;
                    }
                    DelayControlledSourceCommit();
                    const bool handedOff = viewerPipeline_.DeliverIfCurrent(fasticc::ViewerPipelineLane::Foreground,
                        request.ticket,
                        [this, &result]() {
                            return hwnd_ && IsWindow(hwnd_) && PostMessageW(
                                hwnd_, kMessageAsyncImageReady, 0,
                                reinterpret_cast<LPARAM>(result.get()));
                        });
                    if (!handedOff) {
                        if (!request.ticket.cancellation.IsCancelled() &&
                            request.generation == imageLoad_.CurrentGeneration() &&
                            viewerPipeline_.CanCommit(fasticc::ViewerPipelineLane::Foreground, request.ticket)) {
                            SignalUiTerminalMessage(
                                kMessageAsyncLoadTerminal,
                                static_cast<WPARAM>(request.generation),
                                static_cast<LPARAM>(request.ticket.generation));
                        }
                        activeRequestGeneration = 0u;
                        activeRequestTicketGeneration = 0u;
                        finishForegroundAccounting(true);
                        continue;
                    }
                    if (fasticc::VerboseDiagnosticsEnabled()) {
                        fasticc::AppendDiagnosticLogVerbose(
                            L"TASK_LIFECYCLE",
                            L"kind=foreground event=handoff generation=" + std::to_wstring(request.generation) +
                            L" ticket=" + std::to_wstring(request.ticket.generation) + L" path=" + request.path);
                    }
                    finishForegroundAccounting(false);
                    result.release();
                    activeRequestGeneration = 0u;
                    activeRequestTicketGeneration = 0u;
                    }
                } catch (...) {
                    finishForegroundAccounting(true);
                    if (activeRequestGeneration != 0u && activeRequestTicketGeneration != 0u &&
                        activeRequestGeneration == imageLoad_.CurrentGeneration()) {
                        SignalUiTerminalMessage(
                            kMessageAsyncLoadTerminal,
                            static_cast<WPARAM>(activeRequestGeneration),
                            static_cast<LPARAM>(activeRequestTicketGeneration));
                    }
                    fasticc::AppendDiagnosticLog(
                        rawWorker ? L"LOAD_RAW" : L"LOAD_RASTER",
                        L"foreground load worker terminated by unexpected exception index=" +
                        std::to_wstring(workerIndex));
                    // Keep unexpected worker failure isolated. Do not clear the
                    // global foreground flag here: another lane may own the current
                    // generation. Normal per-request failures are posted to the UI.
                    imageCache_.NotifyPrefetchWorkers();
                }

                ClearWorkerColorContextCache();
                SafeRelease(factory);
                if (SUCCEEDED(comHr)) {
                    CoUninitialize();
                }
            });
        }
    }

    void RequestLoadWorkersStop() {
        viewerPipeline_.Cancel(fasticc::ViewerPipelineLane::Foreground);
        imageLoad_.RequestForegroundWorkersStop();
        for (std::size_t workerIndex = 0; workerIndex < imageLoad_.ForegroundWorkerCount(); ++workerIndex) {
            if (imageLoad_.ForegroundWorkerJoinable(workerIndex))
                CancelSynchronousIo(imageLoad_.ForegroundWorkerNativeHandle(workerIndex));
        }
    }

    void StopLoadWorkers() {
        RequestLoadWorkersStop();
        imageLoad_.JoinForegroundWorkers();
    }

    void StartPrefetchWorker() {
        // Keep normal folder browsing conservative: worker 1 is the only general
        // raster lane. Extra raster lanes wake only for sequence proxies or an
        // explicitly foreground thumbnail wall such as an empty compare pane.
        const size_t workerCount = 1u + fasticc::runtime::kSequenceRasterPrefetchWorkerCount;
        imageCache_.PreparePrefetchWorkers(workerCount);
        auto& workers = imageCache_.PrefetchWorkerThreads();
        for (size_t workerIndex = 0; workerIndex < workerCount; ++workerIndex) {
            if (workers[workerIndex].joinable()) continue;
            workers[workerIndex] = std::thread([this, workerIndex]() {
                fasticc::PrepareCurrentThreadCrashDiagnostics();
                // Nested resize/color-conversion work inherits background priority
                // in the shared process pool instead of competing with foreground decode.
                fasticc::ScopedTaskPriority taskPriority(fasticc::TaskPriority::Background);
                const bool rawWorker = workerIndex == 0u;
                const bool burstOnlyRasterWorker = workerIndex >= 2u;
                const bool extraSettledRasterWorker = workerIndex == 2u;
                // RAW uses Windows background mode. Raster prefetch stays below
                // normal so a large camera folder cannot starve current-image work.
                const bool backgroundMode = rawWorker &&
                    SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN) != FALSE;
                if (rawWorker && !backgroundMode) {
                    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
                } else if (!rawWorker) {
                    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
                }
                const HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                IWICImagingFactory* factory = nullptr;
                CoCreateInstance(
                    CLSID_WICImagingFactory,
                    nullptr,
                    CLSCTX_INPROC_SERVER,
                    IID_PPV_ARGS(&factory));

                std::wstring activePrefetchPath;
                LogicalPathKey activePrefetchKey;
                uint64_t activePrefetchEpoch = 0u;
                bool activePrefetchThumbnail = false;
                try {
                    for (;;) {
                        PrefetchRequest request;
                        const bool visibleThumbnailBypassWorker = workerIndex == 2u;
                        bool diagSawFgBlock = false;
                        const bool gotRequest = imageCache_.WaitTakePrefetch(
                            request,
                            [this, visibleThumbnailBypassWorker](const PrefetchRequest& item) {
                                // Exactly one dedicated worker may continue serving
                                // current visible F/Compare thumbnail cells while a
                                // foreground image or its detail upgrade is busy.
                                if (visibleThumbnailBypassWorker && item.parallelThumbnail) return false;
                                return detailUpgradeBlocksPrefetch_.load(std::memory_order_acquire) ||
                                    imageLoad_.IsForegroundActive();
                            },
                            [this, rawWorker, burstOnlyRasterWorker, extraSettledRasterWorker, visibleThumbnailBypassWorker](const PrefetchRequest& item) {
                                if (visibleThumbnailBypassWorker && item.parallelThumbnail) return true;
                                // A RAW target backed by an indexed sibling JPEG
                                // is raster work. Keep the RAW worker free for
                                // embedded/LibRaw paths and let the raster lane
                                // reuse/decode the JPEG exactly once.
                                const bool itemRaw = IsRawExtension(item.path) &&
                                    item.viewportSourcePath.empty();
                                if (rawWorker) return itemRaw;
                                if (!burstOnlyRasterWorker) return !itemRaw;
                                if (item.sequenceProxy || item.parallelThumbnail) return true;
                                if (!extraSettledRasterWorker || itemRaw || item.heavyRaster) return false;
                                return extraRasterPrefetchAllowed_.load(std::memory_order_acquire) &&
                                    !imageLoad_.IsForegroundActive() &&
                                    !imageCache_.IsViewportPrefetchPaused() &&
                                    cacheItemLimit_.load(std::memory_order_relaxed) >= 32u &&
                                    std::thread::hardware_concurrency() >= 4u;
                            },
                            BrowseDiagEnabled() ? &diagSawFgBlock : nullptr);
                        if (!gotRequest) break;
                        const std::int64_t diagTakeQpc = BrowseDiagEnabled() ? fasticc::QueryPerformanceTicks() : 0;

                        std::wstring profile;
                        std::shared_ptr<DecodedImage> thumbnailSource;
                        const bool thumbnailRequest =
                            request.maximumEdge == kThumbnailPreviewEdge && !request.sequenceProxy;
                        const bool viewportRequest = !thumbnailRequest && !request.sequenceProxy &&
                            request.fitViewportWidth != 0u && request.fitViewportHeight != 0u;
                        if (BrowseDiagEnabled() && !thumbnailRequest && !request.sequenceProxy) {
                            fasticc::AppendDiagnosticLog(L"NAV_DIAG",
                                L"event=pf_take qpc=" + std::to_wstring(diagTakeQpc) +
                                L" queuedQpc=" + std::to_wstring(request.diagQueuedQpc) +
                                L" worker=" + std::to_wstring(workerIndex) +
                                L" epoch=" + std::to_wstring(request.epoch) +
                                L" sawFgBlock=" + std::to_wstring(diagSawFgBlock ? 1 : 0) +
                                L" firstFrame=" + std::to_wstring(request.firstFrameRequest ? 1 : 0) +
                                L" vpReq=" + std::to_wstring(viewportRequest ? 1 : 0) +
                                L" edge=" + std::to_wstring(request.maximumEdge) +
                                L" path=" + request.path);
                        }
                        const FileIdentityRecord expectedIdentity = QueryFileIdentity(
                            request.path, fasticc::FileIdentityQuerySite::DecodeBefore);
                        std::shared_ptr<DecodedImage> cachedRequest = viewportRequest
                            ? GetCachedViewportImage(
                                request.path, expectedIdentity,
                                request.fitViewportWidth, request.fitViewportHeight)
                            : imageCache_.LookupCpuImage(request.key, expectedIdentity).image;
                        if (viewportRequest && !cachedRequest) {
                            cachedRequest = GetCachedAnimationBrowseImage(request.path, expectedIdentity,
                                request.fitViewportWidth, request.fitViewportHeight);
                        }
                        if (request.firstFrameRequest && !cachedRequest) {
                            const auto proxy = imageCache_.LookupInteractiveDisplayProxy(request.key, expectedIdentity);
                            if (proxy.image && proxy.image->firstFrameOnly && !proxy.image->progressiveDraft &&
                                !proxy.image->sequenceProxy && !proxy.image->editPreview) cachedRequest = proxy.image;
                        }
                        bool cacheSatisfiesRequest = false;
                        cacheSatisfiesRequest = SnapshotThumbnailPrefetchContext(
                            LogicalCacheKey(request.path), expectedIdentity, profile);
                        if (thumbnailRequest) {
                            if (!cacheSatisfiesRequest && cachedRequest) thumbnailSource = cachedRequest;
                        } else {
                            cacheSatisfiesRequest = cachedRequest != nullptr;
                            if (cacheSatisfiesRequest && request.sequenceProxy && cachedRequest) {
                                // A resident low sequence proxy remains a
                                // playable fallback, but cannot suppress a
                                // queued higher-edge decode. Full/native small
                                // frames are terminal through the same policy.
                                cacheSatisfiesRequest = fasticc::RasterQualitySatisfies(
                                    *cachedRequest, request.maximumEdge);
                            } else if (cacheSatisfiesRequest && !viewportRequest) {
                                cacheSatisfiesRequest = PrefetchRasterCoverageSatisfies(
                                    *cachedRequest, request.maximumEdge);
                            }
                        }
                        if (request.epoch != imageCache_.CurrentPrefetchEpoch()) {
                            if (BrowseDiagEnabled() && !thumbnailRequest && !request.sequenceProxy) {
                                fasticc::AppendDiagnosticLog(L"NAV_DIAG",
                                    L"event=pf_skip qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
                                    L" worker=" + std::to_wstring(workerIndex) +
                                    L" epoch=" + std::to_wstring(request.epoch) +
                                    L" reason=epoch_stale path=" + request.path);
                            }
                            continue;
                        }
                        if (cacheSatisfiesRequest) {
                            if (BrowseDiagEnabled() && !thumbnailRequest && !request.sequenceProxy) {
                                fasticc::AppendDiagnosticLog(L"NAV_DIAG",
                                    L"event=pf_skip qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
                                    L" worker=" + std::to_wstring(workerIndex) +
                                    L" epoch=" + std::to_wstring(request.epoch) +
                                    L" reason=cache_satisfied path=" + request.path);
                            }
                            if (viewportRequest) {
                                fasticc::AppendDiagnosticLogVerbose(
                                    L"VIEWPORT_CACHE", L"hit=1 path=" + request.path);
                            }
                            continue;
                        }
                        // Capture allocating bookkeeping before acquiring the
                        // in-flight slot. Once acquired, retirement identity is
                        // already available even if later work throws.
                        activePrefetchPath = request.path;
                        activePrefetchKey = request.key;
                        const bool rawViewportRequest = viewportRequest && IsRawExtension(request.path);
                        if (!imageCache_.TryBeginPrefetch(
                                request, rawViewportRequest ? &expectedIdentity : nullptr)) {
                            if (BrowseDiagEnabled() && !thumbnailRequest && !request.sequenceProxy) {
                                fasticc::AppendDiagnosticLog(L"NAV_DIAG",
                                    L"event=pf_skip qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
                                    L" worker=" + std::to_wstring(workerIndex) +
                                    L" epoch=" + std::to_wstring(request.epoch) +
                                    L" reason=try_begin_rejected path=" + request.path);
                            }
                            activePrefetchPath.clear();
                            activePrefetchKey = {};
                            continue;
                        }
                        activePrefetchEpoch = request.epoch;
                        activePrefetchThumbnail = thumbnailRequest;
                        if (viewportRequest) {
                            fasticc::AppendDiagnosticLogVerbose(
                                L"VIEWPORT_CACHE", L"hit=0 path=" + request.path);
                            fasticc::AppendDiagnosticLogVerbose(
                                L"VIEWPORT_PREPARE",
                                L"event=begin edge=" + std::to_wstring(request.maximumEdge) +
                                L" viewport=" + std::to_wstring(request.fitViewportWidth) + L"x" +
                                std::to_wstring(request.fitViewportHeight) + L" path=" + request.path);
                        }
                        // Visible thumbnail walls are perceptible work, but remain below
                        // the Interactive current-image/Compare lanes. Ordinary adjacent
                        // prefetch stays Background. WaitTakePrefetch also keeps either
                        // class from starting while a foreground load is active.
                        fasticc::ScopedTaskPriority requestPriority(
                            request.parallelThumbnail ? fasticc::TaskPriority::Normal
                                                      : fasticc::TaskPriority::Background);
                        std::shared_ptr<DecodedImage> image;
                        bool decoded = false;
                        bool explorerCachePixels = false;
                        fasticc::RawPreviewAuthority prefetchRawAuthority = fasticc::RawPreviewAuthority::Unknown;
                        const auto cancelled = [this, ticket = request.ticket, epoch = request.epoch,
                                                key = request.key, pathRev = request.pathInvalidationRevision,
                                                vpKey = request.viewportSourceKey,
                                                vpRev = request.viewportSourcePathInvalidationRevision]() {
                            return ticket.cancellation.IsCancelled() ||
                                shuttingDown_.load() ||
                                epoch != imageCache_.CurrentPrefetchEpoch() ||
                                !imageCache_.IsPrefetchPathCurrent(key, pathRev, vpKey, vpRev);
                        };
                        const std::int64_t diagDecodeStartQpc = BrowseDiagEnabled() ? fasticc::QueryPerformanceTicks() : 0;
                        if (BrowseDiagEnabled()) SetDiagDecodeRoute(L"");
                        try {
                            if (!factory) {
                                decoded = false;
                            } else if (thumbnailRequest && thumbnailSource) {
                                image = fasticc::BuildPreviewProxy(
                                    *thumbnailSource, kThumbnailPreviewEdge, cancelled, false);
                                if (image) {
                                    const HRESULT profileHr = ConvertSrgbPixelsForMonitor(
                                        factory, image->width, image->height, image->srgbPixels,
                                        profile, image->displayPixels, cancelled);
                                    if (FAILED(profileHr)) image->displayPixels = image->srgbPixels;
                                }
                                decoded = image != nullptr;
                            } else if (thumbnailRequest && CanReuseExplorerThumbnailCachePixels(request.path)) {
                                // Explorer may already have rendered this directory. Reuse only
                                // an existing cache entry; WTS_INCACHEONLY is forbidden from
                                // starting a second Shell extraction on a cache miss.
                                decoded = SUCCEEDED(DecodeExplorerCachedThumbnail(
                                    factory, request.path, profile, image,
                                    kThumbnailPreviewEdge, cancelled)) && image;
                                explorerCachePixels = decoded;
                                if (!decoded && !cancelled()) {
                                    image.reset();
                                    decoded = SUCCEEDED(DecodePath(
                                        factory, request.path, profile, image, request.maximumEdge,
                                        request.sequenceProxy, true, cancelled, {}, false, &prefetchRawAuthority,
                                        request.fitViewportWidth, request.fitViewportHeight)) && image;
                                }
                            } else if (!request.viewportSourcePath.empty()) {
                                // The request remains owned by the RAW logical
                                // target. The sibling JPEG is only a physical
                                // ViewportReady source and is never promoted to
                                // RAW Native/Full authority.
                                const FileIdentityRecord sourceIdentityBefore = QueryFileIdentity(
                                    request.viewportSourcePath,
                                    fasticc::FileIdentityQuerySite::DecodeBefore);
                                if (sourceIdentityBefore.valid) {
                                    const auto sourceCached = imageCache_.LookupInteractiveDisplayProxy(
                                        request.viewportSourceKey, sourceIdentityBefore);
                                    if (sourceCached.image &&
                                        fasticc::RasterViewportReady(
                                            sourceCached.image->width, sourceCached.image->height,
                                            sourceCached.image->sourceWidth,
                                            sourceCached.image->sourceHeight,
                                            request.fitViewportWidth, request.fitViewportHeight)) {
                                        image = sourceCached.image;
                                        decoded = true;
                                        fasticc::AppendDiagnosticLogVerbose(
                                            L"PROXY_SOURCE",
                                            L"source=sibling_jpeg cache=1 raw=" + request.path +
                                            L" sourcePath=" + request.viewportSourcePath);
                                    }
                                }
                                if (!decoded && !cancelled()) {
                                    image.reset();
                                    decoded = SUCCEEDED(DecodePath(
                                        factory, request.viewportSourcePath, profile, image,
                                        request.maximumEdge, false, true, cancelled, {}, false, nullptr,
                                        request.fitViewportWidth, request.fitViewportHeight)) && image;
                                    if (decoded && image) {
                                        const UINT sourceWidth =
                                            image->sourceWidth == 0u ? image->width : image->sourceWidth;
                                        const UINT sourceHeight =
                                            image->sourceHeight == 0u ? image->height : image->sourceHeight;
                                        image->displayProxy = image->displayProxy ||
                                            sourceWidth > image->width || sourceHeight > image->height;
                                        if (image->displayProxy) {
                                            image->maximumDecodedEdge =
                                                std::max(image->width, image->height);
                                            const FileIdentityRecord sourceIdentityAfter = QueryFileIdentity(
                                                request.viewportSourcePath,
                                                fasticc::FileIdentityQuerySite::DecodeAfter);
                                            if (sourceIdentityBefore.valid && sourceIdentityAfter.valid &&
                                                SameFileIdentity(sourceIdentityBefore, sourceIdentityAfter)) {
                                                const LogicalPathKey sourceKey =
                                                    sourceIdentityAfter.logicalPathKey.empty()
                                                    ? request.viewportSourceKey
                                                    : sourceIdentityAfter.logicalPathKey;
                                                const bool stored = imageCache_.StoreCpuImageIfPrefetchCurrent(
                                                    sourceKey, image, sourceIdentityAfter, request.epoch, false,
                                                    fasticc::RawPreviewAuthority::Unknown,
                                                    request.viewportSourcePathInvalidationRevision);
                                                if (!stored) {
                                                    decoded = false;
                                                    image.reset();
                                                }
                                                fasticc::AppendDiagnosticLogVerbose(
                                                    L"PROXY_SOURCE",
                                                    L"source=sibling_jpeg cache=0 raw=" + request.path +
                                                    L" sourcePath=" + request.viewportSourcePath);
                                            } else {
                                                decoded = false;
                                                image.reset();
                                            }
                                        } else {
                                            // Do not alias a Native JPG payload as
                                            // RAW Native. Small/full JPEGs fall
                                            // back to the RAW preview contract.
                                            decoded = false;
                                            image.reset();
                                        }
                                    }
                                }
                                if (!decoded && !cancelled()) {
                                    image.reset();
                                    decoded = SUCCEEDED(DecodePath(
                                        factory, request.path, profile, image, request.maximumEdge,
                                        request.sequenceProxy, true, cancelled, {}, false,
                                        &prefetchRawAuthority,
                                        request.fitViewportWidth, request.fitViewportHeight)) && image;
                                }
                            } else {
                                decoded = SUCCEEDED(DecodePath(
                                    factory, request.path, profile, image, request.maximumEdge,
                                    request.sequenceProxy, true, cancelled, {}, false, &prefetchRawAuthority,
                                    request.fitViewportWidth, request.fitViewportHeight, request.firstFrameRequest)) && image;
                            }
                        } catch (...) {
                            decoded = false;
                        }
                        const std::int64_t diagDecodeEndQpc = BrowseDiagEnabled() ? fasticc::QueryPerformanceTicks() : 0;
                        if (BrowseDiagEnabled() && !thumbnailRequest && !request.sequenceProxy) {
                            fasticc::AppendDiagnosticLog(L"NAV_DIAG",
                                L"event=pf_decode qpc=" + std::to_wstring(diagDecodeEndQpc) +
                                L" startQpc=" + std::to_wstring(diagDecodeStartQpc) +
                                L" worker=" + std::to_wstring(workerIndex) +
                                L" epoch=" + std::to_wstring(request.epoch) +
                                L" decoded=" + std::to_wstring(decoded ? 1 : 0) +
                                L" cancelled=" + std::to_wstring(cancelled() ? 1 : 0) +
                                L" w=" + std::to_wstring(image ? image->width : 0u) +
                                L" h=" + std::to_wstring(image ? image->height : 0u) +
                                L" srcW=" + std::to_wstring(image ? image->sourceWidth : 0u) +
                                L" srcH=" + std::to_wstring(image ? image->sourceHeight : 0u) +
                                L" proxy=" + std::to_wstring(image && image->displayProxy ? 1 : 0) +
                                L" firstFrame=" + std::to_wstring(image && image->firstFrameOnly ? 1 : 0) +
                                L" rawPrev=" + std::to_wstring(image && image->fromRawPreview ? 1 : 0) +
                                L" psdPrev=" + std::to_wstring(image && image->fromPsdPreview ? 1 : 0) +
                                L" route=" + (gDiagLastDecodeRoute.empty() ? std::wstring(L"unknown") : gDiagLastDecodeRoute) +
                                L" path=" + request.path);
                        }
                        if (decoded && image && !request.sequenceProxy && !thumbnailRequest &&
                            request.maximumEdge > 0u) {
                            const UINT sourceWidth = image->sourceWidth == 0u ? image->width : image->sourceWidth;
                            const UINT sourceHeight = image->sourceHeight == 0u ? image->height : image->sourceHeight;
                            image->displayProxy = image->displayProxy ||
                                image->fromRawPreview ||
                                (image->animationSource && !image->IsAnimated()) ||
                                sourceWidth > image->width || sourceHeight > image->height;
                        }
                        if (decoded && request.sequenceProxy && !image->displayPixels.empty()) {
                            // Playback only needs the monitor-ready copy. Keeping the
                            // duplicate sRGB buffer would halve the useful buffer depth.
                            image->srgbPixels.clear();
                            image->srgbPixels.shrink_to_fit();
                        }

                        const FileIdentityRecord decodedIdentity = QueryFileIdentity(
                            request.path, fasticc::FileIdentityQuerySite::DecodeAfter);
                        const std::wstring currentProfile = ThumbnailMonitorProfileSnapshot();
                        const bool requestEpochCurrent = !imageCache_.IsPrefetchStopping() &&
                            request.epoch == imageCache_.CurrentPrefetchEpoch() &&
                            imageCache_.IsPrefetchPathCurrent(
                                request.key, request.pathInvalidationRevision,
                                request.viewportSourceKey,
                                request.viewportSourcePathInvalidationRevision) &&
                            viewerPipeline_.CanCommit(fasticc::ViewerPipelineLane::Prefetch, request.ticket) &&
                            profile == currentProfile;
                        const bool identityChanged = expectedIdentity.valid && decodedIdentity.valid &&
                            !SameFileIdentity(expectedIdentity, decodedIdentity);
                        const bool identityCurrent = decodedIdentity.valid && !identityChanged;
                        const bool identityUnavailable = !decodedIdentity.valid;
                        const bool requestCurrent = requestEpochCurrent && identityCurrent;
                        const bool retiredRequest = !requestEpochCurrent || cancelled() || identityChanged;
                        if (retiredRequest) {
                            prefetchRetiredCount_.fetch_add(1u, std::memory_order_relaxed);
                            if (thumbnailRequest) {
                                thumbnailRetiredCount_.fetch_add(1u, std::memory_order_relaxed);
                            }
                        }
                        bool reportFailure = false;
                        bool reportReady = false;
                        if (requestEpochCurrent && !cancelled() && !identityChanged &&
                            (!decoded || identityUnavailable)) {
                            // Runtime owns retry timing, terminal failure state and
                            // sequence failure accounting. A missing path is kept as
                            // a separate epoch-scoped thumbnail state so the browser
                            // can distinguish it from an unreadable existing file.
                            const bool missingThumbnailSource = thumbnailRequest &&
                                IsMissingThumbnailSourcePath(request.path);
                            reportFailure = imageCache_.RecordPrefetchFailure(
                                request.key, request.epoch, request.sequenceProxy,
                                thumbnailRequest, GetTickCount64(), missingThumbnailSource);
                        } else if (requestCurrent && decoded) {
                            if (thumbnailRequest) {
                                const auto key = decodedIdentity.logicalPathKey.empty()
                                    ? LogicalCacheKey(request.path) : decodedIdentity.logicalPathKey;
                                const bool alreadyBadged = explorerCachePixels &&
                                    ExplorerCachedThumbnailMayAlreadyContainBadge(request.path);
                                reportReady = StoreThumbnailImageIfCurrent(key, ThumbnailImageCacheEntry{
                                    std::move(image), decodedIdentity, 0u, alreadyBadged,
                                    explorerCachePixels ? ThumbnailPixelProvenance::ExplorerCache
                                                        : ThumbnailPixelProvenance::QiewerClean},
                                    request.epoch, request.ticket, profile,
                                    request.pathInvalidationRevision);
                            } else {
                                // A speculative decode must not become the logical
                                // current cache path merely because it finished first.
                                if (ControlledGuiValidationMode() &&
                                    controlledPrefetchAliasPause_.load(std::memory_order_acquire)) {
                                    controlledPrefetchAliasPaused_.store(true, std::memory_order_release);
                                    const ULONGLONG deadline = GetTickCount64() + 10000u;
                                    while (controlledPrefetchAliasPause_.load(std::memory_order_acquire) &&
                                        !shuttingDown_.load() && GetTickCount64() < deadline) Sleep(5u);
                                    controlledPrefetchAliasPaused_.store(false, std::memory_order_release);
                                }
                                const bool stored = imageCache_.StoreCpuImageIfPrefetchCurrent(
                                    decodedIdentity.logicalPathKey, image, decodedIdentity, request.epoch,
                                    false, prefetchRawAuthority,
                                    request.pathInvalidationRevision,
                                    request.viewportSourceKey,
                                    request.viewportSourcePathInvalidationRevision);
                                if (!stored) prefetchRetiredCount_.fetch_add(1u, std::memory_order_relaxed);
                                reportReady = stored;
                                if (stored && decodedIdentity.valid && !decodedIdentity.logicalPathKey.empty()) {
                                    fasticc::FolderFileFingerprint fingerprint;
                                    fingerprint.path = request.path;
                                    fingerprint.logicalPathKey = decodedIdentity.logicalPathKey;
                                    fingerprint.identity = decodedIdentity;
                                    fingerprint.fileSize = decodedIdentity.fileSize;
                                    fingerprint.modified = (static_cast<std::uint64_t>(decodedIdentity.lastWrite.dwHighDateTime) << 32u) | decodedIdentity.lastWrite.dwLowDateTime;
                                    folderBrowse_.UpsertFolderFingerprint(decodedIdentity.logicalPathKey, std::move(fingerprint));
                                }
                                bool rawPreviewReusable = true;
                                if (stored && rawViewportRequest && image->fromRawPreview) {
                                    rawPreviewReusable = fasticc::CanReuseRawPreview(
                                        prefetchRawAuthority, decodedIdentity, decodedIdentity,
                                        RequiredRawPreviewEdge(*image), image.get());
                                    if (!rawPreviewReusable || !RasterReadyForViewport(
                                            image, request.fitViewportWidth, request.fitViewportHeight)) {
                                        imageCache_.RecordRawViewportSaturation(
                                            decodedIdentity.logicalPathKey, decodedIdentity,
                                            request.epoch, request.maximumEdge, request.viewportSourceKey);
                                        fasticc::AppendDiagnosticLogVerbose(
                                            L"RAW_VIEWPORT_SATURATED",
                                            L"edge=" + std::to_wstring(request.maximumEdge) +
                                            L" delivered=" + std::to_wstring(std::max(image->width, image->height)) +
                                            L" reusable=" + std::to_wstring(rawPreviewReusable ? 1 : 0) +
                                            L" path=" + request.path);
                                    }
                                }
                                if (stored) TrimCacheLocked();
                                if (stored && image && !request.sequenceProxy && !image->IsAnimated()) {
                                    const std::uint32_t sourceWidth =
                                        image->sourceWidth != 0u ? image->sourceWidth : image->width;
                                    const std::uint32_t sourceHeight =
                                        image->sourceHeight != 0u ? image->sourceHeight : image->height;
                                    const bool largeRaster =
                                        (std::max)(sourceWidth, sourceHeight) >= 3840u;
                                    const bool ordinaryRaster = OrdinaryRasterViewportPolicy(request.path);
                                    const bool viewportPrepared =
                                        rawPreviewReusable && !image->firstFrameOnly &&
                                        RasterReadyForViewport(image, request.fitViewportWidth, request.fitViewportHeight);
                                    const std::uint64_t readyTick = GetTickCount64();
                                    const std::uint64_t queuedElapsed =
                                        request.queuedTick != 0u && readyTick >= request.queuedTick
                                        ? readyTick - request.queuedTick : 0u;
                                    if (request.queuedTick != 0u && largeRaster && ordinaryRaster && viewportPrepared) {
                                        fasticc::PerformanceMetrics::Global().RecordMilliseconds(
                                            fasticc::PerformanceStage::LargeRasterViewportReady,
                                            static_cast<double>(queuedElapsed));
                                    }
                                    if (viewportPrepared) {
                                        fasticc::AppendDiagnosticLogVerbose(
                                            L"VIEWPORT_PREFETCH_READY",
                                            L"elapsedMs=" + std::to_wstring(queuedElapsed) +
                                            L" width=" + std::to_wstring(image->width) +
                                            L" height=" + std::to_wstring(image->height) +
                                            L" path=" + request.path);
                                    }
                                    fasticc::AppendDiagnosticLogVerbose(L"NEIGHBOUR_READY",
                                        L"width=" + std::to_wstring(image->width) + L" height=" +
                                        std::to_wstring(image->height) +
                                        L" srgbBytes=" + std::to_wstring(image->srgbPixels.size()) +
                                        L" displayBytes=" + std::to_wstring(image->displayPixels.size()) +
                                        L" path=" + request.path);
                                    // Keep per-image ViewportReady diagnostics lightweight. A full
                                    // percentile summary copies/sorts every metrics stage and must
                                    // never contend with UI-path CacheQuery recording.
                                }
                            }
                        }

                        if (reportReady) imageCache_.RecordPrefetchSuccess(request.key, request.sequenceProxy);
                        if (BrowseDiagEnabled() && !thumbnailRequest && !request.sequenceProxy) {
                            const wchar_t* diagStatus = reportReady ? L"ready" :
                                (reportFailure ? L"failed" : (retiredRequest ? L"retired" : L"discarded"));
                            fasticc::AppendDiagnosticLog(L"NAV_DIAG",
                                L"event=pf_finish qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
                                L" worker=" + std::to_wstring(workerIndex) +
                                L" epoch=" + std::to_wstring(request.epoch) +
                                L" status=" + std::wstring(diagStatus) +
                                L" epochCur=" + std::to_wstring(requestEpochCurrent ? 1 : 0) +
                                L" idCur=" + std::to_wstring(identityCurrent ? 1 : 0) +
                                L" vpReady=" + std::to_wstring(RasterReadyForViewport(image, request.fitViewportWidth, request.fitViewportHeight) ? 1 : 0) +
                                L" path=" + request.path);
                        }

                        if (viewportRequest) {
                            const wchar_t* status = reportReady ? L"ready" :
                                (reportFailure ? L"failed" : (retiredRequest ? L"retired" : L"discarded"));
                            fasticc::AppendDiagnosticLogVerbose(
                                L"VIEWPORT_PREPARE",
                                L"event=end status=" + std::wstring(status) +
                                L" viewportReady=" + std::to_wstring(
                                    RasterReadyForViewport(image, request.fitViewportWidth,
                                        request.fitViewportHeight) ? 1 : 0) +
                                L" animationComplete=" + std::to_wstring(image && image->IsAnimated() ? 1 : 0) +
                                L" size=" + std::to_wstring(image ? image->width : 0u) + L"x" +
                                std::to_wstring(image ? image->height : 0u) +
                                L" path=" + request.path);
                            if (decoded && image && IsRawExtension(request.path) && image->fromRawPreview) {
                                fasticc::AppendDiagnosticLogVerbose(
                                    L"PROXY_SOURCE",
                                    L"source=raw_preview authority=" +
                                    std::wstring(fasticc::RawPreviewAuthorityName(prefetchRawAuthority)) +
                                    L" path=" + request.path);
                            }
                        }

                        // Ownership includes final cache admission. Releasing
                        // it earlier lets the handoff observer start duplicate
                        // foreground work before useful pixels are available.
                        imageCache_.CompletePrefetchInFlight(request.key, request.epoch);
                        activePrefetchPath.clear();
                        activePrefetchEpoch = 0u;
                        activePrefetchThumbnail = false;
                        if (reportReady) {
                            if (imageCache_.TryMarkPrefetchNotificationPending(false)) {
                                if (!viewerPipeline_.DeliverIfCurrent(
                                        fasticc::ViewerPipelineLane::Prefetch, request.ticket, [this]() {
                                            return hwnd_ && IsWindow(hwnd_) &&
                                                PostMessageW(hwnd_, kMessagePrefetchReady, 0, 0);
                                        })) {
                                    imageCache_.ClearPrefetchNotificationPending(false);
                                    if (!SignalUiTerminalMessage(kMessagePrefetchReady, 0, 0)) {
                                        imageCache_.MarkPrefetchUiServiceRetryNeeded();
                                    }
                                }
                            }
                        } else if (reportFailure) {
                            if (imageCache_.TryMarkPrefetchNotificationPending(true)) {
                                if (!viewerPipeline_.DeliverIfCurrent(
                                        fasticc::ViewerPipelineLane::Prefetch, request.ticket, [this]() {
                                            return hwnd_ && IsWindow(hwnd_) &&
                                                PostMessageW(hwnd_, kMessagePrefetchFailed, 0, 0);
                                        })) {
                                    imageCache_.ClearPrefetchNotificationPending(true);
                                    if (!SignalUiTerminalMessage(kMessagePrefetchFailed, 0, 0)) {
                                        imageCache_.MarkPrefetchUiServiceRetryNeeded();
                                    }
                                }
                            }
                        }
                    }
                } catch (...) {
                    fasticc::AppendDiagnosticLog(
                        rawWorker ? L"PREFETCH_RAW" : L"PREFETCH_RASTER",
                        L"prefetch worker terminated by unexpected exception index=" +
                        std::to_wstring(workerIndex) + L" path=" + activePrefetchPath);
                    // Prefetch is optional. Never let a cache allocation failure
                    // terminate the process; the foreground loader remains usable.
                    bool notifyFailure = false;
                    if (!activePrefetchPath.empty()) {
                        imageCache_.CompletePrefetchInFlight(activePrefetchKey, activePrefetchEpoch);
                        if (!imageCache_.IsPrefetchStopping() &&
                            activePrefetchEpoch == imageCache_.CurrentPrefetchEpoch()) {
                            // Preserve the legacy unexpected-exception behavior:
                            // sequence terminal accounting happened only on the
                            // normal failure path, not in this outer catch.
                            notifyFailure = imageCache_.RecordPrefetchFailure(
                                activePrefetchKey, activePrefetchEpoch, false,
                                activePrefetchThumbnail, GetTickCount64());
                        }
                    }
                    activePrefetchPath.clear();
                    activePrefetchEpoch = 0u;
                    activePrefetchThumbnail = false;
                    if (notifyFailure && imageCache_.TryMarkPrefetchNotificationPending(true)) {
                        if (!hwnd_ || !IsWindow(hwnd_) ||
                            !PostMessageW(hwnd_, kMessagePrefetchFailed, 0, 0)) {
                            imageCache_.ClearPrefetchNotificationPending(true);
                            if (!SignalUiTerminalMessage(kMessagePrefetchFailed, 0, 0)) {
                                imageCache_.MarkPrefetchUiServiceRetryNeeded();
                            }
                        }
                    }
                }

                ClearWorkerColorContextCache();
                SafeRelease(factory);
                if (SUCCEEDED(comHr)) {
                    CoUninitialize();
                }
                if (backgroundMode) {
                    SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_END);
                }
            });
        }
    }

    void RequestPrefetchWorkersStop() {
        viewerPipeline_.Cancel(fasticc::ViewerPipelineLane::Prefetch);
        imageCache_.RequestPrefetchWorkersStop();
        CancelPrefetchSynchronousIo();
    }

    void StopPrefetchWorker() {
        RequestPrefetchWorkersStop();
        for (std::thread& worker : imageCache_.PrefetchWorkerThreads()) {
            if (worker.joinable()) {
                worker.join();
            }
        }
        imageCache_.PrefetchWorkerThreads().clear();
        imageCache_.ResetPrefetchAfterStop();
    }

    static size_t DecodedImageByteSize(const std::shared_ptr<DecodedImage>& image) {
        if (!image) return 0;
        size_t total = image->srgbPixels.size() + image->displayPixels.size();
        for (const auto& frame : image->animationSrgbFrames) total += frame.size();
        for (const auto& frame : image->animationDisplayFrames) total += frame.size();
        total += image->animationDelaysMs.size() * sizeof(UINT);
        return total;
    }

    std::shared_ptr<DecodedImage> GetCachedViewportImage(
        const std::wstring& path,
        const FileIdentityRecord& currentIdentity,
        UINT viewportWidth,
        UINT viewportHeight,
        FileIdentityRecord* identityOut = nullptr) {
        fasticc::ScopedPerformanceStage timing(fasticc::PerformanceStage::CacheQuery);
        if (!currentIdentity.valid || viewportWidth == 0u || viewportHeight == 0u) {
            if (identityOut) *identityOut = {};
            return nullptr;
        }

        const LogicalPathKey cacheKey = LogicalCacheKey(path);
        const fasticc::CpuProxyLookupResult proxy =
            imageCache_.LookupInteractiveDisplayProxy(cacheKey, currentIdentity);
        if (proxy.image && proxy.identity.valid &&
            SameFileIdentity(currentIdentity, proxy.identity) &&
            RasterReadyForViewport(proxy.image, viewportWidth, viewportHeight)) {
            if (IsRawExtension(path) && proxy.image->fromRawPreview) {
                if (!imageCache_.CanReuseRawPreview(
                        cacheKey, proxy.identity, RequiredRawPreviewEdge(*proxy.image))) {
                    if (identityOut) *identityOut = {};
                    return nullptr;
                }
            }
            if (identityOut) *identityOut = proxy.identity;
            return proxy.image;
        }

        // A small source whose native pixels already fit the requested viewport
        // is itself the cheapest ViewportReady representation. Oversized
        // Native/detail payloads are deliberately rejected here so they cannot
        // suppress a bounded neighbour decode or enter speculative GPU warming.
        const fasticc::CpuNativeLookupResult native =
            imageCache_.LookupNativeCpuImage(cacheKey, currentIdentity);
        if (native.image && native.identity.valid &&
            SameFileIdentity(currentIdentity, native.identity) &&
            RasterReadyForViewport(native.image, viewportWidth, viewportHeight)) {
            const UINT sourceWidth =
                native.image->sourceWidth ? native.image->sourceWidth : native.image->width;
            const UINT sourceHeight =
                native.image->sourceHeight ? native.image->sourceHeight : native.image->height;
            const UINT viewportDecodeEdge = static_cast<UINT>(
                std::ceil(static_cast<double>(std::max(viewportWidth, viewportHeight)) * 1.25));
            if ((sourceWidth <= viewportWidth && sourceHeight <= viewportHeight) ||
                (OrdinaryRasterViewportPolicy(path) &&
                 std::max(sourceWidth, sourceHeight) <= viewportDecodeEdge)) {
                if (identityOut) *identityOut = native.identity;
                return native.image;
            }
        }

        if (identityOut) *identityOut = {};
        return nullptr;
    }

    std::shared_ptr<DecodedImage> GetCachedViewportImage(
        const std::wstring& path,
        FileIdentityRecord* identityOut = nullptr) {
        const FileIdentityRecord currentIdentity = CachedFolderIdentity(path);
        const RECT viewport = ImageFitViewportRect();
        const UINT viewportWidth =
            static_cast<UINT>(std::max<LONG>(1, viewport.right - viewport.left));
        const UINT viewportHeight =
            static_cast<UINT>(std::max<LONG>(1, viewport.bottom - viewport.top));
        return GetCachedViewportImage(
            path, currentIdentity, viewportWidth, viewportHeight, identityOut);
    }

    std::shared_ptr<DecodedImage> GetCachedRawFirstFrame(
        const std::wstring& path,
        FileIdentityRecord* identityOut = nullptr) {
        if (!IsRawExtension(path)) {
            if (identityOut) *identityOut = {};
            return nullptr;
        }
        const FileIdentityRecord currentIdentity = CachedFolderIdentity(path);
        if (!currentIdentity.valid) {
            if (identityOut) *identityOut = {};
            return nullptr;
        }
        const LogicalPathKey cacheKey = LogicalCacheKey(path);
        const fasticc::CpuProxyLookupResult proxy =
            imageCache_.LookupInteractiveDisplayProxy(cacheKey, currentIdentity);
        if (!proxy.image || !proxy.identity.valid ||
            !SameFileIdentity(currentIdentity, proxy.identity) ||
            !proxy.image->fromRawPreview ||
            !imageCache_.CanReuseRawPreview(
                cacheKey, proxy.identity, RequiredRawPreviewEdge(*proxy.image))) {
            if (identityOut) *identityOut = {};
            return nullptr;
        }
        if (identityOut) *identityOut = proxy.identity;
        return proxy.image;
    }

    std::shared_ptr<DecodedImage> GetCachedRasterFirstFrame(
        const std::wstring& path, FileIdentityRecord* identityOut = nullptr) {
        if (identityOut) *identityOut = {};
        const FileIdentityRecord identity = CachedFolderIdentity(path);
        if (!identity.valid) return nullptr;
        const auto proxy = imageCache_.LookupInteractiveDisplayProxy(LogicalCacheKey(path), identity);
        if (!proxy.image || !proxy.image->firstFrameOnly || !proxy.image->displayProxy ||
            proxy.image->progressiveDraft || proxy.image->editPreview || proxy.image->sequenceProxy ||
            !proxy.identity.valid || !SameFileIdentity(identity, proxy.identity)) return nullptr;
        if (identityOut) *identityOut = proxy.identity;
        return proxy.image;
    }

    std::shared_ptr<DecodedImage> GetCachedImage(
        const std::wstring& path,
        bool allowSequenceProxy = true,
        FileIdentityRecord* identityOut = nullptr) {
        fasticc::ScopedPerformanceStage timing(fasticc::PerformanceStage::CacheQuery);
        const FileIdentityRecord currentIdentity = CachedFolderIdentity(path);
        // Cache lookup is a UI-path optimization. If the directory snapshot does
        // not yet know this file, skip the cache rather than synchronously
        // querying the filesystem on the message thread. The normal load worker
        // will validate identity around decode and repopulate the snapshot.
        if (!currentIdentity.valid) {
            if (identityOut) *identityOut = {};
            return nullptr;
        }
        if (identityOut) *identityOut = currentIdentity;
        const LogicalPathKey cacheKey = LogicalCacheKey(path);
        if (const auto animation = GetCachedAnimationBrowseImage(path)) return animation;
        if ((navigationState_.fast && allowSequenceProxy) || OrdinaryRasterViewportPolicy(path)) {
            const fasticc::CpuProxyLookupResult proxy =
                imageCache_.LookupInteractiveDisplayProxy(cacheKey, currentIdentity);
            if (proxy.image && proxy.identity.valid && SameFileIdentity(currentIdentity, proxy.identity) &&
                (!OrdinaryRasterViewportPolicy(path) || RasterReadyForViewport(proxy.image))) {
                return proxy.image;
            }
        }
        const fasticc::CpuCacheLookupResult lookup =
            imageCache_.LookupCpuImage(cacheKey, currentIdentity, allowSequenceProxy);
        if (IsPsdExtension(path)) {
            fasticc::AppendDiagnosticLogVerbose(
                lookup.image ? L"PSD_CACHE_HIT" : (lookup.staleIdentity ? L"PSD_CACHE_EVICT" : L"PSD_CACHE_MISS"),
                L"reason=" + std::wstring(lookup.staleIdentity ? L"identity" :
                    (lookup.image ? L"reusable" : L"absent")) + L" path=" + path);
        }
        if (lookup.image && lookup.image->displayProxy && OrdinaryRasterViewportPolicy(path) &&
            !RasterReadyForViewport(lookup.image)) {
            fasticc::AppendDiagnosticLogVerbose(L"QUALITY_INSUFFICIENT", L"path=" + path);
            return nullptr;
        }
        return lookup.image;
    }

    FileIdentityRecord StoreCachedImage(
        const std::wstring& path, const std::shared_ptr<DecodedImage>& image,
        const FileIdentityRecord* knownIdentity = nullptr,
        fasticc::RawPreviewAuthority rawAuthority = fasticc::RawPreviewAuthority::Unknown) {
        if (!image) return {};
        // StoreCpuImage advances the logical cache target before a large image
        // has finished its cooperative GPU upload.  Keep the complete bitmap
        // that is still on screen independently protected until that upload
        // commits and ReleaseCurrentImagePresentation clears the protection.
        if (bitmap_ && !displayedSourceIdentityPath_.empty() &&
            !SamePath(path, displayedSourceIdentityPath_)) {
            imageCache_.SetActivePresentationPath(LogicalCacheKey(displayedSourceIdentityPath_));
        }
        // Foreground/prefetch workers validate file identity around decode. Use
        // that worker-owned result so the UI/cache commit path never blocks on
        // a second filesystem stat. Explicit edit commits without a worker identity
        // still validate here because correctness at the write boundary wins.
        const FileIdentityRecord identity = knownIdentity && knownIdentity->valid
            ? *knownIdentity : QueryFileIdentity(path);
        const FileIdentityRecord oldIdentity = imageCache_.CachedIdentitySnapshot(LogicalCacheKey(path));
        if (oldIdentity.valid && identity.valid && !SameFileIdentity(oldIdentity, identity)) {
            RemoveGpuFrameCacheEntry(path);
        }
        if (identity.valid && !identity.logicalPathKey.empty()) {
            fasticc::FolderFileFingerprint fingerprint;
            fingerprint.path = path;
            fingerprint.logicalPathKey = identity.logicalPathKey;
            fingerprint.identity = identity;
            fingerprint.fileSize = identity.fileSize;
            fingerprint.modified = (static_cast<std::uint64_t>(identity.lastWrite.dwHighDateTime) << 32u) |
                identity.lastWrite.dwLowDateTime;
            folderBrowse_.UpsertFolderFingerprint(identity.logicalPathKey, std::move(fingerprint));
        }
        imageCache_.StoreCpuImage(LogicalCacheKey(path), image, identity, true, rawAuthority);
        TrimCacheLocked();
        return identity;
    }

    void TrimCacheLocked() {
        std::vector<std::wstring> diagEvicted;
        const fasticc::TrimOutcome outcome = imageCache_.TrimCpuCache(
            cacheItemLimit_.load(), MaximumCpuCacheBytes(),
            fasticc::TrimPressureMode::Soft,
            BrowseDiagEnabled() ? &diagEvicted : nullptr);
        if (BrowseDiagEnabled() && !diagEvicted.empty()) {
            std::wstring joined;
            for (const auto& item : diagEvicted) {
                if (!joined.empty()) joined += L"|";
                joined += item;
            }
            fasticc::AppendDiagnosticLog(L"NAV_DIAG",
                L"event=cache_evict qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
                L" kind=cpu budget=" + std::to_wstring(MaximumCpuCacheBytes()) +
                L" itemLimit=" + std::to_wstring(cacheItemLimit_.load()) +
                L" beforeBytes=" + std::to_wstring(outcome.beforeBytes) +
                L" afterBytes=" + std::to_wstring(outcome.afterBytes) +
                L" count=" + std::to_wstring(diagEvicted.size()) +
                L" evicted=" + joined);
        }
        if (outcome.OverLimit() && fasticc::VerboseDiagnosticsEnabled()) {
            fasticc::AppendDiagnosticLogVerbose(
                L"RESOURCE_BUDGET",
                L"owner=viewer.cpu-image-cache before=" + std::to_wstring(outcome.beforeBytes) +
                L" after=" + std::to_wstring(outcome.afterBytes) +
                L" stillOverBytes=" + std::to_wstring(outcome.stillOverBytes));
        }
    }

    fasticc::UiAsyncTicket EnsurePrefetchTicket(std::uint64_t epoch) {
        const std::wstring identity =
            L"prefetch:" + std::to_wstring(epoch) + L":" + ToLower(monitorProfilePath_);
        return imageCache_.EnsurePrefetchBatchTicket(
            identity, [this](std::wstring ticketIdentity) {
                return viewerPipeline_.Begin(
                    fasticc::ViewerPipelineLane::Prefetch, std::move(ticketIdentity));
            });
    }

    void EnqueuePrefetchCandidates(
        const std::vector<std::wstring>& candidates,
        bool replacePending,
        UINT maximumEdge = 0,
        bool sequenceProxy = false,
        bool parallelThumbnail = false,
        const std::vector<std::wstring>& firstFramePaths = {},
        bool allowFitAfterFirstFrame = true) {
        if (controlledStage3CapturePrefetch_ && ControlledGuiValidationMode()) {
            controlledStage3PrefetchPaths_ = candidates;
            return;
        }
        if (candidates.empty()) return;
        std::vector<std::wstring> rasterCandidates;
        rasterCandidates.reserve(candidates.size());
        const bool thumbnailRequest = maximumEdge == kThumbnailPreviewEdge && !sequenceProxy;
        for (const auto& candidate : candidates) {
            const auto route = qiewer::integration::DecideBrowseRoute(candidate, false).route;
            if (route == qiewer::integration::BrowseRoute::QiewerRaster ||
                (thumbnailRequest && ShouldUsePreviewCoreThumbnailFallback(candidate, maximumEdge)) ||
                (thumbnailRequest && route == qiewer::integration::BrowseRoute::ModelPlaceholder) ||
                (thumbnailRequest && fasticc::IsPdfDocumentPath(candidate))) {
                rasterCandidates.push_back(candidate);
            }
        }
        if (rasterCandidates.empty() || !EnsurePrefetchWorkersStarted()) return;
        if (!thumbnailRequest && (files_.empty() || currentIndex_ >= files_.size())) return;

        const uint64_t epoch = imageCache_.CurrentPrefetchEpoch();
        const fasticc::UiAsyncTicket batchTicket = EnsurePrefetchTicket(epoch);
        if (!files_.empty() && currentIndex_ < files_.size()) {
            imageCache_.SetCurrentCachePath(LogicalCacheKey(files_[currentIndex_]));
        }
        if (replacePending) imageCache_.ClearQueuedPrefetch();
        const size_t maximumPendingPrefetch = thumbnailRequest ? 512u : 96u;
        const std::uint64_t nowTick = GetTickCount64();
        const RECT fitViewport = ImageFitViewportRect();
        const std::uint32_t fitViewportWidth = static_cast<std::uint32_t>(
            std::max<LONG>(1, fitViewport.right - fitViewport.left));
        const std::uint32_t fitViewportHeight = static_cast<std::uint32_t>(
            std::max<LONG>(1, fitViewport.bottom - fitViewport.top));

        for (auto iterator = rasterCandidates.rbegin(); iterator != rasterCandidates.rend(); ++iterator) {
            const std::wstring& candidate = *iterator;
            const bool viewportRequest =
                !thumbnailRequest && !sequenceProxy && ViewportPrefetchPolicy(candidate);
            const UINT requestedEdge = viewportRequest
                ? ForegroundPreviewEdgeForPath(candidate) : maximumEdge;
            const bool firstFrameCapableRoute = viewportRequest &&
                std::any_of(firstFramePaths.begin(), firstFramePaths.end(),
                    [&](const std::wstring& path) { return SamePath(path, candidate); }) &&
                HasExtension(candidate, {L".webp", L".tif", L".tiff"});
            bool firstFrameRequest = false;
            bool cachedSatisfies = false;
            const bool rawViewportRequest = viewportRequest && IsRawExtension(candidate);
            const auto candidateIdentity = CachedFolderIdentity(candidate);
            const auto companion = rawViewportRequest ? RawViewportJpegCompanionPath(candidate) : std::wstring{};
            const auto companionKey = companion.empty() ? LogicalPathKey{} : LogicalCacheKey(companion);
            if (thumbnailRequest) {
                cachedSatisfies =
                    LookupThumbnailImage(LogicalCacheKey(candidate), CachedFolderIdentity(candidate)).image != nullptr;
            } else if (viewportRequest) {
                // ViewportReady has one authority. An oversized Native payload
                // must not suppress the bounded neighbour decode merely because
                // it can technically cover the viewport at full resolution.
                cachedSatisfies = GetCachedViewportImage(candidate) != nullptr ||
                    GetCachedAnimationBrowseImage(candidate) != nullptr;
                if (!cachedSatisfies && rawViewportRequest && imageCache_.RawViewportSaturated(
                        LogicalCacheKey(candidate), candidateIdentity, epoch, requestedEdge, companionKey)) {
                    fasticc::AppendDiagnosticLogVerbose(L"RAW_VIEWPORT_SATURATED",
                        L"event=skip-repeat edge=" + std::to_wstring(requestedEdge) +
                        L" path=" + candidate);
                    continue;
                }
                if (firstFrameCapableRoute && !cachedSatisfies) {
                    const bool hasFirstFrame = GetCachedRasterFirstFrame(candidate) != nullptr;
                    firstFrameRequest = !hasFirstFrame;
                    if (hasFirstFrame && !allowFitAfterFirstFrame) cachedSatisfies = true;
                }
            } else {
                const auto cached = imageCache_.LookupCpuImage(
                    LogicalCacheKey(candidate), CachedFolderIdentity(candidate)).image;
                cachedSatisfies = cached && (sequenceProxy ||
                    (!cached->sequenceProxy && PrefetchRasterCoverageSatisfies(*cached, requestedEdge)));
            }
            PrefetchRequest request{
                    candidate,
                    requestedEdge,
                    sequenceProxy,
                    epoch,
                    parallelThumbnail,
                    batchTicket, LogicalCacheKey(candidate)};
            if (viewportRequest) {
                request.firstFrameRequest = firstFrameRequest;
                request.fitViewportWidth = fitViewportWidth;
                request.fitViewportHeight = fitViewportHeight;
                request.heavyRaster = IsPsdExtension(candidate) || IsAiExtension(candidate) ||
                    HasExtension(candidate, {L".tif", L".tiff"}) ||
                    (candidateIdentity.valid && candidateIdentity.fileSize >= 16ull * 1024ull * 1024ull);
                request.viewportSourcePath = companion;
                if (!request.viewportSourcePath.empty()) {
                    request.viewportSourceKey = companionKey;
                    fasticc::AppendDiagnosticLogVerbose(
                        L"VIEWPORT_PROXY_PLAN",
                        L"source=sibling_jpeg raw=" + candidate +
                        L" sourcePath=" + request.viewportSourcePath);
                }
            }
            if (viewportRequest && cachedSatisfies) {
                fasticc::AppendDiagnosticLogVerbose(
                    L"VIEWPORT_CACHE", L"hit=1 stage=schedule path=" + candidate);
            }
            std::wstring diagQueueOutcome;
            if (BrowseDiagEnabled() && viewportRequest) {
                request.diagQueuedQpc = fasticc::QueryPerformanceTicks();
            }
            const bool queued = imageCache_.QueuePrefetchCandidate(
                std::move(request),
                cachedSatisfies,
                nowTick,
                maximumPendingPrefetch, false, rawViewportRequest ? &candidateIdentity : nullptr,
                (BrowseDiagEnabled() && viewportRequest) ? &diagQueueOutcome : nullptr);
            if (BrowseDiagEnabled() && viewportRequest) {
                fasticc::AppendDiagnosticLog(L"NAV_DIAG",
                    L"event=pf_enqueue qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
                    L" epoch=" + std::to_wstring(epoch) +
                    L" queued=" + std::to_wstring(queued ? 1 : 0) +
                    L" edge=" + std::to_wstring(requestedEdge) +
                    L" firstFrame=" + std::to_wstring(firstFrameRequest ? 1 : 0) +
                    L" cached=" + std::to_wstring(cachedSatisfies ? 1 : 0) +
                    L" outcome=" + (diagQueueOutcome.empty() ? std::wstring(L"none") : diagQueueOutcome) +
                    L" path=" + candidate);
            }
            if (queued && viewportRequest) {
                fasticc::AppendDiagnosticLogVerbose(
                    L"VIEWPORT_PREFETCH_QUEUED",
                    L"edge=" + std::to_wstring(requestedEdge) + L" path=" + candidate);
            }
        }
    }

    void UpdateExtraRasterPrefetchAllowance(bool settled) noexcept {
        const bool allowed = settled && !SequenceActive() &&
            !navigationState_.fast && navigationHeldKey_ == 0 &&
            workspaceMode_ == WorkspaceMode::Normal;
        if (extraRasterPrefetchAllowed_.exchange(allowed, std::memory_order_acq_rel) != allowed &&
            allowed) {
            imageCache_.NotifyPrefetchWorkers();
        }
    }

    void QueueProactiveFolderPrefetch() {
        if (imageCache_.IsViewportPrefetchPaused() || CurrentFileUsesStandaloneViewer()) return;
        if (IsSequenceWorkspace() && sequenceSession_.Frames().size() > 1) {
            QueueSequencePrefetch(sequenceSession_.Cursor());
            return;
        }
        if (files_.empty() || currentIndex_ >= files_.size()) return;

        const int direction = navigationState_.lastDirection < 0 ? -1 : 1;
        MEMORYSTATUSEX memory{};
        memory.dwLength = sizeof(memory);
        const bool controlledMemorySnapshot = ControlledGuiValidationMode() &&
            controlledTotalPhysBytes_ != 0u && controlledAvailablePhysBytes_ != 0u;
        if (controlledMemorySnapshot) {
            memory.ullTotalPhys = controlledTotalPhysBytes_;
            memory.ullAvailPhys = controlledAvailablePhysBytes_;
        } else {
            GlobalMemoryStatusEx(&memory);
        }
        const ULONGLONG prefetchNow = GetTickCount64();
        const bool navigationQuiet = !navigationState_.fast && navigationHeldKey_ == 0;
        const ULONGLONG quietElapsed =
            navigationState_.lastTickMs != 0u && prefetchNow >= navigationState_.lastTickMs
            ? prefetchNow - navigationState_.lastTickMs
            : kBrowseExpandedPrefetchSettleMs;
        const bool settled =
            navigationQuiet && quietElapsed >= kBrowseExpandedPrefetchSettleMs;
        UpdateExtraRasterPrefetchAllowance(settled);
        if (navigationQuiet && !settled) {
            const UINT remaining = static_cast<UINT>(
                std::max<ULONGLONG>(1u, kBrowseExpandedPrefetchSettleMs - quietElapsed));
            KillTimer(hwnd_, kBrowseExpandedPrefetchTimerId);
            browseExpandedPrefetchDeferredByForeground_ = false;
            SetTimer(hwnd_, kBrowseExpandedPrefetchTimerId, remaining, nullptr);
        } else if (settled) {
            KillTimer(hwnd_, kBrowseExpandedPrefetchTimerId);
            browseExpandedPrefetchDeferredByForeground_ = false;
        }
        const auto horizon = fasticc::CalculateHardwareAdaptivePrefetchHorizon(
            memory.ullTotalPhys, memory.ullAvailPhys, settled);
        // One authority for both phases: the first ~180 ms after a discrete
        // navigation remains 1/1, as does a held-key burst. Only a quiet target
        // expands into the hardware-adaptive asymmetric working set.
        // Do not let fresh navigation enqueue N+2/N+3 speculative work.
        const std::vector<int> offsets =
            fasticc::BuildSettledWorkingSetOffsets(direction, horizon.ahead, horizon.behind);
        std::vector<std::wstring> candidates;
        std::vector<std::pair<int, std::wstring>> offsetCandidates;
        candidates.reserve(offsets.size());
        offsetCandidates.reserve(offsets.size());
        const size_t rawAheadLimit = rawPrefetchAhead_.load();
        size_t rawExtendedUsed = 0u;
        for (const int offset : offsets) {
            const auto resolved = ResolveDirectionalImageCandidatePath(offset);
            if (!resolved) continue;
            const std::wstring& candidate = *resolved;
            if (BrowseContentKindForPath(candidate) != BrowseContentKind::Image2D) continue;
            // Rapid speculative PSD/PSB work must not enter the generic DecodePath
            // prefetch lane. Current-target feedback is cache/embedded-only and the
            // settled foreground target retains the established quality path.
            if (navigationState_.fast && IsPsdExtension(candidate)) continue;
            if (LargePsdSpeculativeWork(candidate)) continue;
            if (IsRawExtension(candidate)) {
                if (settled && std::abs(offset) > 2 &&
                    rawExtendedUsed++ >= rawAheadLimit) {
                    // RAW shares the same mandatory N±1/N±2 ViewportReady hot
                    // ring as JPEG/PNG. In particular, held-key/rapid 1/1 keeps
                    // both directions eligible so an immediate reversal does
                    // not manufacture a RAW-only miss. Throttling applies only
                    // to deeper settled speculation outside the hot ring.
                    continue;
                }
            }
            if (std::none_of(candidates.begin(), candidates.end(),
                    [&](const std::wstring& existing) { return SamePath(existing, candidate); })) {
                candidates.push_back(candidate);
                offsetCandidates.emplace_back(offset, candidate);
            }
        }
        if (!settled) {
            // Held-key navigation owns a strict latest 1/1 speculative window.
            // Retire only queued ViewportReady work that has not started yet;
            // an exact in-flight target remains eligible for the existing handoff
            // path and is never restarted from byte zero by this pruning step.
            const std::size_t pruned = imageCache_.PruneQueuedViewportPrefetch(
                imageCache_.CurrentPrefetchEpoch(), LogicalCacheKeys(candidates));
            if (pruned != 0u) {
                fasticc::AppendDiagnosticLogVerbose(
                    L"PREFETCH_PRUNE",
                    L"phase=rapid removed=" + std::to_wstring(pruned) +
                    L" keep=" + std::to_wstring(candidates.size()) +
                    L" direction=" + std::to_wstring(direction));
            }
        }

        std::vector<std::wstring> neighbourPaths;
        std::vector<std::wstring> additionalProtectedPaths;
        neighbourPaths.reserve(4u);
        additionalProtectedPaths.reserve(candidates.size());
        for (const auto& [offset, candidate] : offsetCandidates) {
            if (std::abs(offset) <= 2) neighbourPaths.push_back(candidate);
            else additionalProtectedPaths.push_back(candidate);
        }
        imageCache_.SetPrefetchProtection(
            LogicalCacheKey(files_[currentIndex_]),
            LogicalCacheKeys(neighbourPaths), LogicalCacheKeys(additionalProtectedPaths));
        if (BrowseDiagEnabled()) {
            std::wstring candNames;
            for (const auto& c : candidates) {
                if (!candNames.empty()) candNames += L"|";
                candNames += std::filesystem::path(c).filename().wstring();
            }
            fasticc::AppendDiagnosticLog(L"NAV_DIAG",
                L"event=pf_plan qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
                L" serial=" + std::to_wstring(navigationActiveSerial_) +
                L" gen=" + std::to_wstring(imageLoad_.CurrentGeneration()) +
                L" epoch=" + std::to_wstring(imageCache_.CurrentPrefetchEpoch()) +
                L" settled=" + std::to_wstring(settled ? 1 : 0) +
                L" quietMs=" + std::to_wstring(quietElapsed) +
                L" ahead=" + std::to_wstring(horizon.ahead) +
                L" behind=" + std::to_wstring(horizon.behind) +
                L" fast=" + std::to_wstring(navigationState_.fast ? 1 : 0) +
                L" heldKey=" + std::to_wstring(navigationHeldKey_) +
                L" count=" + std::to_wstring(candidates.size()) +
                L" candidates=" + (candNames.empty() ? L"none" : candNames));
        }
        fasticc::AppendDiagnosticLogVerbose(
            L"PREFETCH_WINDOW",
            L"settled=" + std::to_wstring(settled) +
            L" ahead=" + std::to_wstring(horizon.ahead) +
            L" behind=" + std::to_wstring(horizon.behind) +
            L" count=" + std::to_wstring(candidates.size()));
        // DeferredPreview2D is intentionally excluded from the generic raster
        // prefetch workers. Warm only the nearest HDR/EXR/PIC neighbour through
        // AdvancedPreviewHost itself so foreground and speculative decode share
        // one latest-wins worker, one retained cache, and one identity contract.
        if (!navigationState_.fast && navigationHeldKey_ == 0 &&
            !imageLoad_.IsForegroundActive() && !advancedPreviewBrowsePending_) {
            const auto staged = std::find_if(
                candidates.begin(), candidates.end(),
                [&](const std::wstring& candidate) {
                    return !SamePath(candidate, CurrentSourcePath()) &&
                        HasExtension(candidate, {L".hdr", L".pic", L".exr"}) &&
                        qiewer::integration::DecideBrowseRoute(candidate, false).route ==
                            qiewer::integration::BrowseRoute::DeferredPreview2D;
                });
            if (staged != candidates.end()) {
                const RECT browseViewport = ImageCanvasRect();
                const std::uint32_t browseViewportWidth = static_cast<std::uint32_t>(
                    std::max<LONG>(1, browseViewport.right - browseViewport.left));
                const std::uint32_t browseViewportHeight = static_cast<std::uint32_t>(
                    std::max<LONG>(1, browseViewport.bottom - browseViewport.top));
                advancedPreviewHost_.RequestBrowse2DStage(
                    *staged, imageLoad_.CurrentGeneration(),
                    CachedFolderIdentity(*staged),
                    browseViewportWidth, browseViewportHeight);
            }
        }

        // Folder browsing raster prefetch is always viewport-bounded; edge=0 is
        // reserved for the isolated detail/full upgrade lane only.
        EnqueuePrefetchCandidates(candidates, false, ForegroundPreviewEdge(), false,
            false, neighbourPaths, settled);
    }

    void QueueAdjacentPrefetch() {
        QueueProactiveFolderPrefetch();
    }

    void InitializeResourceBudgetOwners() {
        if (resourceBudgetOwnersInitialized_) return;
        resourceBudgetOwnersInitialized_ = true;
        // Admission and reclaim must use the same effective CPU share.  The
        // value is refreshed again on every observation because
        // MaximumCacheBytes() follows available physical memory.
        imageCache_.SetCpuAdmissionBytes(MaximumCpuCacheBytes());

        if (gpuResourceBudgetOwner_ == 0u) {
            gpuResourceBudgetOwner_ = resourceBudgetCoordinator_.RegisterOwner({
                "viewer.gpu-frame-cache",
                MaximumGpuCacheBytes(),
                [this]() { return imageCache_.GpuCacheBytesSnapshot(); },
                [this](const fasticc::ResourcePressure&) {
                    if (!shuttingDown_.load(std::memory_order_acquire)) {
                        TrimGpuFrameCache();
                    }
                }});
        }

        if (cpuResourceBudgetOwner_ == 0u) {
            cpuResourceBudgetOwner_ = resourceBudgetCoordinator_.RegisterOwner({
                "viewer.cpu-image-cache",
                MaximumCpuCacheBytes(),
                [this]() { return imageCache_.CpuCacheBytesSnapshot(); },
                [this](const fasticc::ResourcePressure& pressure) {
                    if (!shuttingDown_.load(std::memory_order_acquire)) {
                        // The coordinator invokes this callback for an owner
                        // already over its soft quota.  A pressure whose
                        // overage itself exceeds that quota is treated as
                        // severe pressure; it authorizes reclaiming
                        // non-current prefetch neighbours while the runtime
                        // still enforces current/active floors and tier order.
                        const bool severePressure = pressure.softQuotaBytes != 0u &&
                            pressure.overageBytes > pressure.softQuotaBytes;
                        const auto pressureMode = severePressure
                            ? fasticc::TrimPressureMode::Hard
                            : fasticc::TrimPressureMode::Soft;
                        const fasticc::TrimOutcome outcome = imageCache_.TrimCpuCache(
                            cacheItemLimit_.load(std::memory_order_relaxed),
                            pressure.softQuotaBytes != 0u ? pressure.softQuotaBytes : MaximumCpuCacheBytes(),
                            pressureMode);
                        if (outcome.OverLimit() && fasticc::VerboseDiagnosticsEnabled()) {
                            fasticc::AppendDiagnosticLogVerbose(
                                L"RESOURCE_BUDGET",
                                L"owner=viewer.cpu-image-cache pressure-reclaim before=" +
                                std::to_wstring(outcome.beforeBytes) + L" after=" +
                                std::to_wstring(outcome.afterBytes) + L" stillOverBytes=" +
                                std::to_wstring(outcome.stillOverBytes) + L" mode=" +
                                std::wstring(severePressure ? L"hard" : L"soft"));
                        }
                    }
                }});
        }

        if (thumbnailResourceBudgetOwner_ == 0u) {
            const std::size_t totalBudget = MaximumCacheBytes();
            const std::size_t thumbnailByteLimit = std::clamp<std::size_t>(
                totalBudget / 12u, 8u * 1024u * 1024u, 80u * 1024u * 1024u);
            thumbnailResourceBudgetOwner_ = resourceBudgetCoordinator_.RegisterOwner({
                "viewer.thumbnail-cache",
                thumbnailByteLimit,
                [this]() { return ThumbnailCacheBytesSnapshot(); },
                [this](const fasticc::ResourcePressure&) {
                    if (!shuttingDown_.load(std::memory_order_acquire)) {
                        if (hwnd_ && IsWindow(hwnd_)) {
                            PostMessageW(hwnd_, kMessageThumbnailReclaimIntent, 0, 0);
                        }
                    }
                }});
        }

        if (pdfResourceBudgetOwner_ == 0u) {
            const std::size_t pdfCacheBudget = PdfCacheSoftQuotaBytes();
            pdfRuntime_.SetCacheByteBudget(pdfCacheBudget);
            pdfResourceBudgetOwner_ = resourceBudgetCoordinator_.RegisterOwner({
                "viewer.pdf-cache",
                pdfCacheBudget,
                [this]() { return pdfRuntime_.TotalCachedBytes(); },
                [this](const fasticc::ResourcePressure& pressure) {
                    if (!shuttingDown_.load(std::memory_order_acquire)) {
                        if (pressure.softQuotaBytes != 0u) {
                            pdfRuntime_.SetCacheByteBudget(pressure.softQuotaBytes);
                        } else {
                            pdfRuntime_.MaintainCache();
                        }
                    }
                }});
        }

        if (compareResourceBudgetOwner_ == 0u) {
            const std::size_t compareBudget = std::max<std::size_t>(
                96u * 1024u * 1024u, MaximumCacheBytes() * 34u / 100u);
            compareResourceBudgetOwner_ = resourceBudgetCoordinator_.RegisterOwner({
                "viewer.compare-cache",
                compareBudget,
                [this]() {
                    return compareSession_.SessionCacheBytes(
                        [this](const DecodedImage* payload) {
                            return imageCache_.OwnsCpuPayload(payload);
                        });
                },
                [this](const fasticc::ResourcePressure&) {
                    if (!shuttingDown_.load(std::memory_order_acquire)) {
                        TrimCompareSessionCache();
                    }
                }});
        }

        if (advancedPreview2dResourceBudgetOwner_ == 0u) {
            const std::size_t retained2dBudget = AdvancedPreviewRetained2DSoftQuotaBytes();
            advancedPreviewHost_.SetMaxRetained2DCpuBytes(retained2dBudget);
            advancedPreview2dResourceBudgetOwner_ = resourceBudgetCoordinator_.RegisterOwner({
                "advanced-preview.retained-2d",
                retained2dBudget,
                [this]() { return advancedPreviewHost_.Retained2DCpuBytes(); },
                [this](const fasticc::ResourcePressure& pressure) {
                    if (!shuttingDown_.load(std::memory_order_acquire)) {
                        advancedPreviewHost_.SetMaxRetained2DCpuBytes(
                            pressure.softQuotaBytes != 0u ? pressure.softQuotaBytes : 32u * 1024u * 1024u);
                    }
                }});
        }
    }

    void UpdateResourceBudgetQuotas() {
        // Recompute the dynamic memory-derived policy before publishing owner
        // quotas or admitting another non-current Native payload.
        imageCache_.SetCpuAdmissionBytes(MaximumCpuCacheBytes());
        {
            MEMORYSTATUSEX memory{};
            memory.dwLength = sizeof(memory);
            const bool controlledMemorySnapshot = ControlledGuiValidationMode() &&
                controlledTotalPhysBytes_ != 0u && controlledAvailablePhysBytes_ != 0u;
            if (controlledMemorySnapshot) {
                memory.ullTotalPhys = controlledTotalPhysBytes_;
            } else {
                GlobalMemoryStatusEx(&memory);
            }
            if (memory.ullTotalPhys != 0u && !SequenceActive() && !IsSequenceWorkspace()) {
                cacheItemLimit_.store(fasticc::CalculateAdaptiveCacheItemLimit(memory.ullTotalPhys));
            }
        }
        if (gpuResourceBudgetOwner_ != 0u) {
            resourceBudgetCoordinator_.UpdateSoftQuota(gpuResourceBudgetOwner_, MaximumGpuCacheBytes());
        }
        if (cpuResourceBudgetOwner_ != 0u) {
            resourceBudgetCoordinator_.UpdateSoftQuota(cpuResourceBudgetOwner_, MaximumCpuCacheBytes());
        }
        if (thumbnailResourceBudgetOwner_ != 0u) {
            const std::size_t totalBudget = MaximumCacheBytes();
            const std::size_t thumbnailByteLimit = std::clamp<std::size_t>(
                totalBudget / 12u, 8u * 1024u * 1024u, 80u * 1024u * 1024u);
            resourceBudgetCoordinator_.UpdateSoftQuota(thumbnailResourceBudgetOwner_, thumbnailByteLimit);
        }
        if (pdfResourceBudgetOwner_ != 0u) {
            const std::size_t pdfCacheBudget = PdfCacheSoftQuotaBytes();
            pdfRuntime_.SetCacheByteBudget(pdfCacheBudget);
            resourceBudgetCoordinator_.UpdateSoftQuota(pdfResourceBudgetOwner_, pdfCacheBudget);
        }
        if (compareResourceBudgetOwner_ != 0u) {
            const std::size_t compareBudget = std::max<std::size_t>(
                96u * 1024u * 1024u, MaximumCacheBytes() * 34u / 100u);
            resourceBudgetCoordinator_.UpdateSoftQuota(compareResourceBudgetOwner_, compareBudget);
        }
        if (advancedPreview2dResourceBudgetOwner_ != 0u) {
            const std::size_t retained2dBudget = AdvancedPreviewRetained2DSoftQuotaBytes();
            advancedPreviewHost_.SetMaxRetained2DCpuBytes(retained2dBudget);
            resourceBudgetCoordinator_.UpdateSoftQuota(
                advancedPreview2dResourceBudgetOwner_,
                retained2dBudget);
        }
    }

    void ShutdownResourceBudgetOwners() {
        if (!resourceBudgetOwnersInitialized_) return;
        resourceBudgetOwnersInitialized_ = false;
        if (advancedPreview2dResourceBudgetOwner_ != 0u) {
            resourceBudgetCoordinator_.UnregisterOwner(advancedPreview2dResourceBudgetOwner_);
            advancedPreview2dResourceBudgetOwner_ = 0u;
        }
        if (compareResourceBudgetOwner_ != 0u) {
            resourceBudgetCoordinator_.UnregisterOwner(compareResourceBudgetOwner_);
            compareResourceBudgetOwner_ = 0u;
        }
        if (pdfResourceBudgetOwner_ != 0u) {
            resourceBudgetCoordinator_.UnregisterOwner(pdfResourceBudgetOwner_);
            pdfResourceBudgetOwner_ = 0u;
        }
        if (thumbnailResourceBudgetOwner_ != 0u) {
            resourceBudgetCoordinator_.UnregisterOwner(thumbnailResourceBudgetOwner_);
            thumbnailResourceBudgetOwner_ = 0u;
        }
        if (cpuResourceBudgetOwner_ != 0u) {
            resourceBudgetCoordinator_.UnregisterOwner(cpuResourceBudgetOwner_);
            cpuResourceBudgetOwner_ = 0u;
        }
        if (gpuResourceBudgetOwner_ != 0u) {
            resourceBudgetCoordinator_.UnregisterOwner(gpuResourceBudgetOwner_);
            gpuResourceBudgetOwner_ = 0u;
        }
    }
