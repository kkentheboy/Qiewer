#pragma once

#include "../settings.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace fasticc {

inline constexpr std::uint32_t kCurrentOnboardingWelcomeVersion = 1u;
inline constexpr std::array<UINT, 7> kOnboardingSlideResourceIds = {301u, 302u, 303u, 304u, 305u, 306u, 307u};

// 15 independent bits (Bit 0..4 = Layer 2A special files, Bit 5..14 = Layer 2B workspace/toolbar tours).
// Bit 15+ remain reserved for future opt-in tips.
enum class OnboardingTipBit : std::uint8_t {
    PsdFile = 0,
    AiFile = 1,
    CmykImage = 2,
    PdfDocument = 3,
    Model3D = 4,
    CompareMode = 5,
    SelectionBasket = 6,
    QuickCompress = 7,
    QuickCrop = 8,
    QuickResize = 9,
    SplitMode = 10,
    CollageMode = 11,
    BatchConvert = 12,
    NormalToolbar = 13,
    EditWorkspace = 14,
};

enum class OnboardingTarget : std::uint8_t {
    None = 0,
    ToolbarPanel,
    FormatBadge,
    SelectionBasketArea,
    EditorInspector,
    NormalSequence,
    NormalAdvancedPreview,
    ToolbarThumbnailList,
    NormalOperations,
    NormalEdit,
    CompareSingleFlip,
    CompareLayoutGroup,
    CompareSync,
    CompareFollow,
    CompareCandidateStrip,
    EditorAutoOptimize,
    EditorColor,
    EditorMask,
    EditorAnnotation,
    EditorCropTab,
    EditorCropOrResizeTab,
    EditorCropOrExpandTab,
    EditorExpandMarginsOrApply,
    SplitDirectionGroup,
    SplitRedetect,
    SplitConfirm,
    CollageLayoutGroup,
    CollageVariant,
    CollageStyleGroup,
    PdfSpread,
    PdfSearch,
    PdfOcr,
    PdfExport,
    CompressionSave,
};

struct OnboardingTipStep {
    OnboardingTarget target = OnboardingTarget::None;
    std::wstring title;
    std::wstring description;
};

constexpr std::uint32_t OnboardingTipMask(OnboardingTipBit bit) noexcept {
    return std::uint32_t{1u} << static_cast<std::uint8_t>(bit);
}

inline bool IsOnboardingTipRead(const AppSettings& settings, OnboardingTipBit bit) noexcept {
    return (settings.onboardingModeTipsMask & OnboardingTipMask(bit)) != 0u;
}

struct OnboardingSlideSpec {
    UINT resourceId = 0u;
    const wchar_t* navTitle = L"";
    const wchar_t* heading = L"";
    const wchar_t* description = L"";
};

inline constexpr std::array<OnboardingSlideSpec, 7> kOnboardingWelcomeSlides = {{
    {
        kOnboardingSlideResourceIds[0],
        L"右键手势",
        L"手势功能",
        L"按住右键：上划暂存图片，右划进入对比选片，画圈可识字或打码。",
    },
    {
        kOnboardingSlideResourceIds[1],
        L"多图对比",
        L"选片神器",
        L"拖图片到画面边缘即可分屏对比，最多同时 4 张，挑出最好的一张。",
    },
    {
        kOnboardingSlideResourceIds[2],
        L"PSD / AI 快编",
        L"快捷编辑导出元素",
        L"不用装 PS / AI，也能秒开改文字、导出图片素材。",
    },
    {
        kOnboardingSlideResourceIds[3],
        L"CMYK 色彩",
        L"CMYK / RGB 色彩互转",
        L"原生支持 CMYK 不偏色，点右下角标签即可一键互转 RGB / CMYK，方便印刷。",
    },
    {
        kOnboardingSlideResourceIds[4],
        L"拼图/切图与轻修",
        L"拼图、切图与轻修",
        L"多图智能拼合、智能切图，也支持快速调色、改尺寸和裁剪。",
    },
    {
        kOnboardingSlideResourceIds[5],
        L"压缩与转格式",
        L"压缩与批量转格式",
        L"支持快速压缩与批量转格式，灵活控制尺寸和体积。",
    },
    {
        kOnboardingSlideResourceIds[6],
        L"多格式支持",
        L"全格式直接看",
        L"直接打开 PDF、3D 模型、GIF 动图、单反 RAW 等多种格式。",
    },
}};

inline const std::array<OnboardingSlideSpec, 7>& BuildOnboardingWelcomeSlides() noexcept {
    return kOnboardingWelcomeSlides;
}

struct OnboardingTipContent {
    OnboardingTipBit bit = OnboardingTipBit::PsdFile;
    std::wstring title;
    std::vector<std::wstring> bullets;
    std::vector<OnboardingTipStep> steps;
    std::wstring footerHint;
};

inline std::wstring OnboardingKeyLabel(const AppSettings& settings, ShortcutAction action,
    ShortcutContext context = ShortcutContext::Normal) {
    for (const auto& definition : kShortcutDefinitions) {
        if (definition.action != action) continue;
        const auto binding = settings.*definition.member;
        if (IsShortcutBindingValid(binding) &&
            ResolveConfiguredShortcut(settings, binding, context) == action) {
            return FormatShortcutBinding(binding);
        }
        // A cleared setting can still have a fixed runtime fallback. Verify that
        // the default key is actually free in this context before displaying it.
        static const AppSettings defaults{};
        const auto defaultBinding = defaults.*definition.member;
        if (!IsShortcutBindingValid(defaultBinding) ||
            ResolveConfiguredShortcut(settings, defaultBinding, context) != ShortcutAction::None ||
            FixedShortcutFallback(defaultBinding, context) != action) return {};
        for (const auto& other : kShortcutDefinitions) {
            if ((other.scopeMask & ShortcutContextScopeMask(context)) != 0u &&
                settings.*other.member == defaultBinding) return {};
        }
        return FormatShortcutBinding(defaultBinding);
    }
    return {};
}

inline std::wstring OnboardingKeyInstruction(const std::wstring& key, const wchar_t* instruction,
    bool hold = false) {
    if (key.empty()) return std::wstring(instruction) + L"（快捷键未绑定）";
    return std::wstring(hold ? L"按住 " : L"按 ") + key + L" " + instruction;
}

inline std::wstring OnboardingKeySuffix(const std::wstring& key, bool hold = false) {
    if (key.empty()) return L"（快捷键未绑定）";
    return std::wstring(hold ? L"（按住 " : L"（按 ") + key + L"）";
}

inline std::wstring OnboardingKeyLine(const std::wstring& key, const wchar_t* action) {
    if (key.empty()) return std::wstring(action) + L"（快捷键未绑定）";
    return key + L"：" + action;
}

inline OnboardingTipContent BuildOnboardingTipContent(
    OnboardingTipBit bit, const AppSettings& settings) {
    const auto helpKey = OnboardingKeyLabel(settings, ShortcutAction::ModeHelp);
    const auto diffKey = OnboardingKeyLabel(settings, ShortcutAction::DifferencePreview,
        bit == OnboardingTipBit::QuickCompress ? ShortcutContext::Edit : ShortcutContext::Compare);
    const auto pdfSearchKey = OnboardingKeyLabel(settings, ShortcutAction::PdfSearch, ShortcutContext::Pdf);
    const auto thumbKey = OnboardingKeyLabel(settings, ShortcutAction::ToggleThumbnailBrowser);
    const auto resizeKey = OnboardingKeyLabel(settings, ShortcutAction::QuickResize);
    const auto cropKey = OnboardingKeyLabel(settings, ShortcutAction::QuickCrop);
    const auto samplerKey = OnboardingKeyLabel(settings, ShortcutAction::ColorSampler);
    const auto rotLeftKey = OnboardingKeyLabel(settings, ShortcutAction::RotateLeft);
    const auto rotRightKey = OnboardingKeyLabel(settings, ShortcutAction::RotateRight);
    const auto detailsKey = OnboardingKeyLabel(settings, ShortcutAction::ToggleFileDetails);

    OnboardingTipContent content{};
    content.bit = bit;
    content.footerHint = helpKey.empty() ? L"查看完整帮助（快捷键未绑定）" :
        L"随时按 " + helpKey + L" 查看完整帮助";

    switch (bit) {
    case OnboardingTipBit::PsdFile:
        content.title = L"PSD 快编";
        content.bullets = {
            L"点工具栏「编辑」或右键，直接改文字和图层",
            L"支持导出 Excel 批量修改文字",
        };
        break;
    case OnboardingTipBit::AiFile:
        content.title = L"AI 元素快编";
        content.bullets = {
            L"点工具栏「编辑」拆解元素，可隐藏或透明导出",
            L"需要深度修改时，可直接发送元素到 PS",
        };
        break;
    case OnboardingTipBit::CmykImage:
        content.title = L"CMYK 色彩";
        content.bullets = {
            L"点右下角「CMYK / RGB」标签可一键互转",
        };
        break;
    case OnboardingTipBit::PdfDocument:
        content.title = L"PDF 技巧";
        content.bullets = {
            OnboardingKeyInstruction(pdfSearchKey, L"搜索文档文字") + L"，工具栏支持导出图片",
            L"扫描件或图片内容也支持文字识别",
        };
        content.steps = {
            {
                OnboardingTarget::PdfSpread,
                L"单页 / 双页跨页",
                L"阅读画册、排版稿时点击「双页」即可摊开对比左右版面。",
            },
            {
                OnboardingTarget::PdfSearch,
                L"全文搜索文字",
                (pdfSearchKey.empty() ? std::wstring(L"点击「搜索」") :
                    L"点击「搜索」或按 " + pdfSearchKey) + L" 在整份文档内快速定位关键词。",
            },
            {
                OnboardingTarget::PdfOcr,
                L"图片文字识别（OCR）",
                L"遇到选不了字的扫描件，点「OCR」就能把图里的字提取出来复制。",
            },
            {
                OnboardingTarget::PdfExport,
                L"导出页面为图片",
                L"点击「导出」可将当前页或勾选的多页批量导出为 PNG / JPG 图片。",
            },
        };
        break;
    case OnboardingTipBit::Model3D:
        content.title = L"3D 浏览";
        content.bullets = {
            L"左键旋转，中键平移，Ctrl + 滚轮调焦，0 复位",
            L"Ctrl + 1~7 快速切换灰模 / 金属等材质",
        };
        break;
    case OnboardingTipBit::CompareMode:
        content.title = L"对比技巧";
        content.bullets = {
            L"对比临时栏（最右按钮）：拖小图可互换位置，\n或拖到画面/边缘替换与扩分屏",
            L"左侧切换单图叠看 / 2~4 分栏；\n「同步」缩放拖动，「跟随」切换原图组",
            OnboardingKeyInstruction(thumbKey, L"看所有小图") + L"；" +
                OnboardingKeyInstruction(diffKey, L"看画面差异", true),
        };
        content.steps = {
            {
                OnboardingTarget::CompareSingleFlip,
                L"单图叠看",
                L"只显示 1 张图，在当前对比图片间原位快速切换并锁定缩放位置，最适合找细微差别。",
            },
            {
                OnboardingTarget::CompareLayoutGroup,
                L"切换分栏布局（最多 2×2）",
                L"支持左右、上下、三图和 2×2 四图同时对比；拖入更多图片或从所有小图双击加图即可自动扩分屏。",
            },
            {
                OnboardingTarget::CompareSync,
                L"同步缩放与拖动",
                L"点亮「同步」后，放大或拖动任意一栏，其余分栏会保持完全一致的倍率与位置。",
            },
            {
                OnboardingTarget::CompareFollow,
                L"跟随切换原图组",
                L"点亮「跟随」后，切换原图会让其他版本窗格自动跟随到对应的图片组。",
            },
            {
                OnboardingTarget::ToolbarThumbnailList,
                L"查看所有小图",
                (thumbKey.empty() ? std::wstring(L"点这里") : L"点这里或按 " + thumbKey) +
                    L" 打开文件夹小图列表，双击就能往空栏加图或替换对比图。",
            },
            {
                OnboardingTarget::CompareCandidateStrip,
                L"对比临时区（可展开）",
                L"点此展开对比临时区（超过 4 张自动展开）；展开后可拖缩略图互换分栏，或拖到边缘扩成 3 图 / 2×2。",
            },
            {
                OnboardingTarget::None,
                L"差异热力图" + OnboardingKeySuffix(diffKey, true),
                diffKey.empty() ? std::wstring(L"在设置中绑定「差异热力图」快捷键后，按住可高亮两图差异。") :
                    L"在画面任意位置按住 " + diffKey + L" 键，即时高亮两图间的像素差异，松开恢复原图。",
            },
        };
        break;
    case OnboardingTipBit::SelectionBasket:
        content.title = L"选片篮";
        content.bullets = {
            L"临时选片区最多存 12 张，清空不删原图",
            L"右侧可直接批量导出或拼合为拼图",
        };
        break;
    case OnboardingTipBit::QuickCompress:
        content.title = L"快速压缩";
        content.bullets = {
            OnboardingKeyInstruction(diffKey, L"看画质差异，确认没糊再保存", true),
        };
        break;
    case OnboardingTipBit::QuickCrop:
        content.title = L"裁剪技巧";
        content.bullets = {
            L"框外 Ctrl + 滚轮切换常用比例",
            L"拖四角外侧旋转，按住 Shift 吸附 15°",
        };
        break;
    case OnboardingTipBit::QuickResize:
        content.title = L"改尺寸";
        content.bullets = {
            L"改变宽高框内数值（或左右拖动）即可实时预览",
        };
        break;
    case OnboardingTipBit::SplitMode:
        content.title = L"切图技巧";
        content.bullets = {
            L"单击加线、拖动微调、右键删线",
        };
        content.steps = {
            {
                OnboardingTarget::SplitDirectionGroup,
                L"选择切图方向",
                L"在「长图 / 宽图 / 网格」间切换，系统会自动寻找空白与边缘生成切线。",
            },
            {
                OnboardingTarget::None,
                L"手动加线 / 调线 / 删线",
                L"在画布内单击空白处加切线，按住切线拖动微调位置，右键切线即可删除。",
            },
            {
                OnboardingTarget::SplitRedetect,
                L"一键重新检测",
                L"改乱后点击「重检」重新生成智能切线，也可用左侧「撤销」回退上一步。",
            },
            {
                OnboardingTarget::SplitConfirm,
                L"批量导出切片",
                L"确认虚线位置无误后点「导出」一次性保存全部切片。",
            },
        };
        break;
    case OnboardingTipBit::CollageMode:
        content.title = L"拼图技巧";
        content.bullets = {
            L"拖入多张图片拼成一张，也可 Ctrl+V 直接贴图",
            L"试试「智能」拼图，拖动换位、拖切线调比例",
        };
        content.steps = {
            {
                OnboardingTarget::CollageLayoutGroup,
                L"智能拼图 / 宫格 / 长图",
                L"「智能」会自动匹配每张图的横竖比例进行排版，尽量避免画面被裁切。",
            },
            {
                OnboardingTarget::CollageVariant,
                L"换一种排版方案",
                L"点击「换排版」快速切换另一组智能比例组合。",
            },
            {
                OnboardingTarget::None,
                L"拖动换位 & 拖线调比例",
                L"把图片拖到另一格可互换位置；按住两图之间的分割线拖动可实时调整占格比例。",
            },
            {
                OnboardingTarget::CollageStyleGroup,
                L"调整间距与背景并导出",
                L"用「间距 / 背景」调整留白和底色，最后点右侧「导出」保存成图。",
            },
        };
        break;
    case OnboardingTipBit::BatchConvert:
        content.title = L"转换与导出";
        content.bullets = {
            L"拖入多张图片批量转格式，可限制长边或体积上限",
            L"支持指定输出目录，也可输出到原图文件夹",
        };
        break;
    case OnboardingTipBit::NormalToolbar:
        content.title = L"单图工具栏";
        content.steps = {
            {
                OnboardingTarget::NormalSequence,
                L"序列帧模式",
                L"自动检测并连续播放同文件夹里的序列编号图片或动图（适合动画帧、连拍预览）。",
            },
            {
                OnboardingTarget::NormalAdvancedPreview,
                L"3D / 360 / PBR 预览",
                L"打开 3D 模型、360° 全景或 PBR 贴图时，点击此按钮切换高级预览（Ctrl+1~7 切材质）。",
            },
            {
                OnboardingTarget::ToolbarThumbnailList,
                L"所有小图" + OnboardingKeySuffix(thumbKey),
                L"把整个文件夹铺成小图一起看，方便找图和多选对比、拼图、转格式。",
            },
            {
                OnboardingTarget::NormalOperations,
                L"「工具」菜单",
                L"集中了 Qiewer 核心工具：对比模式、智能切图、智能拼图、转换与导出、选片篮等。",
            },
            {
                OnboardingTarget::NormalEdit,
                L"「编辑」工作区",
                L"进入自动优化、颜色调整、裁剪/变换/扩展画布、抠像、批注打码；PSD / AI 文件直接快编图层。",
            },
            {
                OnboardingTarget::None,
                L"右键快捷手势",
                L"在画面上按住右键：上划加选片篮、右划进对比、画圈识字（OCR）或快速打码。",
            },
            {
                OnboardingTarget::None,
                L"实用快捷键",
                OnboardingKeyLine(resizeKey, L"改图片大小") + L"\n" +
                    OnboardingKeyLine(cropKey, L"裁剪图片") + L"\n" +
                    OnboardingKeyLine(samplerKey, L"吸取画面颜色") + L"\n" +
                    OnboardingKeyLine(rotLeftKey, L"向左旋转 90°") + L"\n" +
                    OnboardingKeyLine(rotRightKey, L"向右旋转 90°") + L"\n" +
                    OnboardingKeyLine(detailsKey, L"查看图片信息") + L"\n" +
                    OnboardingKeyLine(thumbKey, L"查看所有小图"),
            },
        };
        break;
    case OnboardingTipBit::EditWorkspace:
        content.title = L"编辑工作区";
        content.steps = {
            {
                OnboardingTarget::EditorAutoOptimize,
                L"自动优化",
                L"一键自动把太暗或发灰的照片调好看，懒得手调时直接点它。",
            },
            {
                OnboardingTarget::EditorColor,
                L"颜色调整",
                L"手动调亮度、对比度、冷暖色和鲜艳度，改动会实时显示在画面上。",
            },
            {
                OnboardingTarget::EditorCropTab,
                L"裁剪",
                L"局部裁切与翻转；框外 Ctrl + 滚轮切常用比例，拖四角外侧旋转（按 Shift 吸附 15°）。",
            },
            {
                OnboardingTarget::EditorCropOrResizeTab,
                L"变换（改尺寸）",
                L"按 A4（300 DPI）、1080P、4K 等预设改尺寸，拖动「宽 / 高」标签实时微调。",
            },
            {
                OnboardingTarget::EditorExpandMarginsOrApply,
                L"扩展画布",
                L"不裁原图向四周扩边距：分别调上 / 下 / 左 / 右或总尺寸（双击归零），选透明 / 白色 / 自定义填充色后点「确认」。",
            },
            {
                OnboardingTarget::EditorMask,
                L"抠像",
                L"智能去背景或换纯色底，支持全局与局部选区加减微调，导出透明 PNG。",
            },
            {
                OnboardingTarget::EditorAnnotation,
                L"批注打码",
                L"框选 / 画笔打码、文字与箭头标注，保护隐私或做反馈说明。",
            },
        };
        break;
    }
    return content;
}

}  // namespace fasticc
