#pragma once

#include <cstdint>

namespace fasticc {

// 键盘处理路由目标 Owner
enum class KeyRouteOwner : unsigned char {
    Ignore,                // 忽略（转租中/IME合成中/被模态阻断）
    TextEntry,             // 子文本编辑框拥有
    ContextPopup,          // 上下文菜单/弹窗
    OcrBoxSelection,       // 正在进行 OCR 框选临时动作
    ColorSampler,          // 取色器模态交互
    OcrWorkspace,          // OCR 分屏工作区（非 PDF 文档 owner）
    Pdf,                   // PDF 文档工作区
    AdvancedPreview3D,     // 3D 模型浏览（独立文档语义）
    AdvancedPreview2D,     // 2D 高级预览（HDR/EXR/TGA/DDS等）
    AiElementOrPsdQuick,   // AI/PSD 快捷编辑
    EditWorkspace,         // 非破坏性编辑工作区（EditSession）
    ThumbnailBrowser,      // 缩略图浏览器模式
    SplitMode,             // 分割模式
    CollageMode,           // 拼合图片模式
    RedactMode,            // 涂抹模式
    CropMode,              // 裁剪模式
    ChromaMode,            // 绿幕抠图模式
    SequenceMode,          // 动图序列模式
    CompareMode,           // 对比工作区
    CompressionCompareMode, // 压缩对比工作区
    NormalMode,            // 普通单图浏览工作区
};

// 键盘输入环境只读快照
struct KeyRouteContext {
    // 全局保护
    bool compareTransferLeaseActive = false;
    bool isTextEntryFocused = false;
    bool editImeComposing = false;
    bool isThumbnailSearchEditFocused = false;
    bool isPdfTextEntryFocused = false;
    bool contextPopupVisible = false;

    // 临时动作（优先级最高）
    bool ocrBoxSelectionActive = false;
    bool colorSamplerActive = false;
    bool ocrSplitWorkspaceActive = false;

    // 活跃的主要模式
    bool pdfActive = false;
    bool advanced3DActive = false;
    bool advanced2DActive = false;
    bool aiElementOrPsdQuickActive = false;
    bool editWorkspaceActive = false;
    bool thumbnailBrowserVisible = false;
    bool splitActive = false;
    bool collageActive = false;
    bool redactActive = false;
    bool cropActive = false;
    bool chromaActive = false;
    bool sequenceActive = false;
    bool compareActive = false;
    bool compressionCompareActive = false;
    bool normalActive = true;
};

// 解析普通按键的责任归属
KeyRouteOwner ResolveKeyRoute(const KeyRouteContext& ctx, unsigned int key, bool controlDown) noexcept;

// E2: Esc 上下文按键策略
enum class EscapeActionTarget : unsigned char {
    None,                  // 忽略
    ImeCancel,             // 输入法消费
    ContextPopup,          // 关闭右键弹窗
    ModeGuidancePopup,     // 关闭模式帮助浮层
    OcrBoxSelection,       // 取消 OCR 框选
    ThumbnailSearch,       // 取消缩略图搜索 / 清除 query / 关闭面板
    TextEntryBlur,          // 普通文本框 Esc 仅退焦点，不退出底层模式
    ColorSampler,          // 退出取色器
    OcrWorkspace,          // 退出 OCR 分屏工作区
    PdfPageScrub,          // 取消 PDF 横向滚动条拖动
    PdfPageSelection,      // 取消 PDF 选页
    PdfSearch,             // 关闭 PDF 搜索
    PdfWorkspace,          // PDF 工作区消费 Esc，但无需其它动作
    RightGesture,          // 取消当前右键手势
    AdvancedPreviewExit,   // 退出实时高级预览
    AdvancedBrowse2D,      // 被动 2D 高级预览消费 Esc
    QuickEditWorkspace,    // 退出 AI/PSD 快捷编辑
    EditCropSelection,     // 取消编辑裁剪当前拖动或选框（保留裁剪工具）
    EditQuickCrop,         // 取消编辑器一次性裁剪
    EditTool,              // 退出当前编辑工具
    EditWorkspace,         // 退出编辑工作区
    SplitMode,             // 取消分割模式
    CollageMode,           // 取消拼合图片模式
    RedactMode,            // 取消涂抹模式
    CropMode,              // 取消裁剪模式
    ChromaPendingAction,   // 取消当前抠图预览
    ChromaMode,            // 退出抠图模式
    CompressionBusy,       // 取消正在执行的压缩并反馈
    CompressionMode,       // 退出压缩对比
    SequenceMode,          // 退出序列预览
    CompareMode,           // 退出对比工作区
    NormalOverscroll,      // 重置越界拖动
    Fullscreen,            // 退出全屏
};

struct EscapeContext {
    bool compareTransferLeaseActive = false;
    bool isTextEntryFocused = false;
    bool editImeComposing = false;
    bool isThumbnailSearchEditFocused = false;
    bool isPdfTextEntryFocused = false;
    bool contextPopupVisible = false;
    bool modeGuidancePopupVisible = false;
    bool rightGestureActive = false;

    bool ocrBoxSelectionActive = false;
    bool colorSamplerActive = false;

    bool pdfActive = false;
    bool pdfPageScrubActive = false;
    bool pdfSearchPanelActive = false;
    bool pdfPageSelectionActive = false;
    bool ocrSplitWorkspaceActive = false;

    bool advancedPreviewActive = false;
    bool advancedBrowse2DActive = false;

    bool aiElementOrPsdQuickActive = false;
    bool editWorkspaceActive = false;
    bool editHasActiveTool = false;
    bool editQuickCropActive = false;
    bool editCropHasPendingSelection = false;

    bool thumbnailBrowserVisible = false;

    bool splitActive = false;
    bool collageActive = false;
    bool redactActive = false;
    bool cropActive = false;
    bool chromaActive = false;
    bool chromaHasPendingAction = false;

    bool compressionBusy = false;
    bool compressionCompareActive = false;
    bool sequenceActive = false;
    bool compareActive = false;

    bool overscrollActive = false;
    bool fullscreen = false;
};

EscapeActionTarget ResolveEscapeAction(const EscapeContext& ctx) noexcept;

// E2: Enter 上下文按键策略
enum class EnterActionTarget : unsigned char {
    None,
    TextEntry,             // 文本编辑框确认
    ThumbnailBrowserOpen,  // 缩略图网格回车打开当前选中/焦点项
    PdfDocumentOpen,       // 普通模式下选中 PDF 文件回车进入 PDF
    EditCropConfirm,       // 编辑工作区中确认裁剪
    SplitConfirm,          // 分割模式确认导出
    CollageConfirm,        // 拼合模式确认导出
    RedactConfirm,         // 涂抹确认
    CropConfirm,           // 普通裁剪确认
    ChromaPendingConfirm,  // 应用当前抠图预览
    ChromaFinish,          // 完成抠图会话
};

struct EnterContext {
    bool compareTransferLeaseActive = false;
    bool isTextEntryFocused = false;
    bool editImeComposing = false;

    bool editWorkspaceActive = false;
    bool editCropActiveWithSelection = false;

    bool splitActive = false;
    bool collageActive = false;
    bool redactActive = false;
    bool cropActiveWithSelection = false;
    bool chromaActive = false;
    bool chromaHasPendingAction = false;

    bool thumbnailBrowserActive = false;
    bool thumbnailPopupExpanded = false;

    bool normalActive = false;
    bool normalCurrentIsPdf = false;
};

EnterActionTarget ResolveEnterAction(const EnterContext& ctx) noexcept;

// E2: Delete 上下文按键策略
enum class DeleteActionTarget : unsigned char {
    None,
    SplitBoundary, // 删除当前悬停或选中的分割切线
    CollageSelection,      // 移除拼合模式中选中的图片
    ThumbnailSelection,    // 删除缩略图选中的文件
    NormalCurrentFile,     // 删除当前浏览的文件
};

struct DeleteContext {
    bool compareTransferLeaseActive = false;
    bool isTextEntryFocused = false;

    bool splitActive = false;
    bool splitHasBoundaryTarget = false;
    bool collageActive = false;
    bool collageHasSelection = false;
    bool thumbnailBrowserVisible = false;
    bool thumbnailHasSelection = false;

    bool normalActive = false;
    bool normalHasValidSource = false;
    bool normalCanDelete = false;

    // 明确阻断删除的模式：
    bool isCompareVisual = false;
    bool isChroma = false;
    bool sequenceActive = false;
    bool editActive = false;
    bool pdfActive = false;
    bool advancedActive = false;
};

// E3: Pointer Interaction Owner
enum class PointerInteractionOwner : unsigned char {
    None,
    OcrBox,
    PdfSelection,
    PdfPageScrub,
    ThumbnailMarquee,
    TemporaryGroupLeft,
    TemporaryGroupRight,
    AdvancedPreviewOrbit,
    AdvancedPreviewLight,
    AdvancedPreviewPan,
    CompareCurtain,
    OcrSplitDivider,
    EditorAnnotationMove,
    EditorHistoryDivider,
    RedactGesture,
    RedactRightLoop,
    ComparePan,
    SequenceScrub,
    CropDrag,
    SplitDrag,
    CollageDrag,
    ViewportPan,
    BrowseSideButton,
    ThumbnailScrollbar,
    CompareCandidateStrip,
};

constexpr bool IsPointerInteractionActive(PointerInteractionOwner owner) noexcept {
    return owner != PointerInteractionOwner::None;
}

const char* PointerInteractionOwnerName(PointerInteractionOwner owner) noexcept;

DeleteActionTarget ResolveDeleteTarget(const DeleteContext& ctx) noexcept;

}  // namespace fasticc
