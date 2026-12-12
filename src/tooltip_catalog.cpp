#include "tooltip_catalog.h"
#include "operation_gate.h"

namespace fasticc {

const wchar_t* TooltipText(TooltipId id) noexcept {
    switch (id) {
        case TooltipId::QuickCompression:
            return L"不改变构图和尺寸，一键合理减小文件体积。";
        case TooltipId::Invert:
            return L"反转所有颜色；连续再次反相可恢复此前状态。";
        case TooltipId::Chroma:
            return L"按颜色选择透明区域，可使用全图同色或相连区域取样。";
        case TooltipId::Compare:
            return L"以当前图片进入统一对比；所有分栏都可替换图片，也可自动接入其他普通 Qiewer 窗口并同步缩放、平移。";
        case TooltipId::AutoOptimize:
            return L"打开图片编辑器，调整曝光、颜色、裁切和批注；不会直接修改原图。";
        case TooltipId::SettingsJpegQuality:
            return L"只影响普通 JPEG 保存，不影响快速压缩和转换与导出。";
        case TooltipId::SettingsOverwriteOriginal:
            return L"开启后，可覆盖的图片保存时直接覆盖原文件，不再出现“保存为副本 / 覆盖 / 取消”提醒；覆盖始终保持原图格式与色彩空间，RAW、PSD/PSB 等仍不会直接覆盖。";
        case TooltipId::SettingsSaveOpaqueAsJpeg:
            return L"默认开启：保存副本时，不透明（无 Alpha 透明通道）的静态图片默认保存为 JPG，带透明像素的图片自动保存为 PNG；关闭后优先保留原图格式。直接覆盖原图时始终按原图格式与色彩空间执行。";
        case TooltipId::SettingsEditDefaultSaveFormat:
            return L"指定编辑模式保存副本时的默认格式；选择“自动”时跟随“无透明信息时默认保存为 JPG”与原图透明/格式规则。保存副本弹窗中也可随时更改。";
        case TooltipId::SettingsAutoSave:
            return L"切换图片时自动保存尚未保存的编辑。";
        case TooltipId::SettingsRecycleAfterConvert:
            if (!OperationGate::NativeRecycleAvailable()) {
                return OperationGate::NativeRecycleUnavailableReason();
            }
            return L"仅当保存流程明确要求替换源文件且必须转换格式时，验证新文件成功后才把原文件移入回收站；“保存为副本”不会删除原文件。";
        case TooltipId::SettingsPreferRaster:
            return L"RAW 与同名 JPEG/PNG 同时存在时，优先浏览成片文件。";
        case TooltipId::SettingsAssociations:
            return L"只控制 Windows“打开方式”中的 Qiewer 关联，不影响右键“编辑”使用的 Adobe 程序。";
        case TooltipId::SettingsPsdAssociation:
            return L"默认不关联，避免改变 PSD/PSB 原有的 Photoshop 工作流。";
        case TooltipId::SettingsAiAssociation:
            return L"默认不关联，避免改变 AI 原有的 Illustrator 工作流。";
        case TooltipId::SettingsClearCache:
            return L"只删除 Qiewer 的预览/浏览缓存，不删除原始图片和设置。";
        case TooltipId::SettingsDetectEditors:
            return L"自动查找常见 Photoshop、Lightroom Classic 和 Illustrator 安装位置，不会扫描整个磁盘。";
        case TooltipId::SequenceFps:
            return L"只改变播放速度，不修改图片文件。";
        case TooltipId::SequenceFrame:
            return L"输入帧号并确认可直接跳转。";
        default:
            return L"";
    }
}

} // namespace fasticc
