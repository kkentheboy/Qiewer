#include "tooltip_catalog.h"

namespace fasticc {

const wchar_t* TooltipText(TooltipId id) noexcept {
    switch (id) {
        case TooltipId::QuickCompression:
            return L"不改变构图和尺寸，一键合理减小文件体积。";
        case TooltipId::CustomCompression:
            return L"按尺寸上限、比例和体积上限输出；不会自动放大原图，严格体积要求可能降低画质。";
        case TooltipId::Invert:
            return L"反转所有颜色；连续再次反相可恢复此前状态。";
        case TooltipId::Chroma:
            return L"按颜色选择透明区域，可使用整图或区域取样。";
        case TooltipId::Compare:
            return L"以当前图片进入统一对比；所有分栏都可替换图片，也可自动接入其他普通 Qiewer 窗口并同步缩放、平移。";
        case TooltipId::AutoOptimize:
            return L"自动调整白平衡、明暗与对比度。";
        case TooltipId::OptimizeMaster:
            return L"控制全部自动优化结果与原图的混合强度。";
        case TooltipId::OptimizeLuminance:
            return L"控制亮度、层次和对比关系的优化强度。";
        case TooltipId::OptimizeColor:
            return L"控制白平衡和颜色校正强度。";
        case TooltipId::CustomUnitPixels:
            return L"填写的是最大像素尺寸；原图更小时保持原有像素，不会自动放大。";
        case TooltipId::CustomUnitCentimeters:
            return L"表示印刷尺寸和比例；Qiewer 根据原图自动决定合理像素，不会强制按 300 PPI 放大。";
        case TooltipId::CustomMaximumSize:
            return L"最终文件不能超过该值。要求过小时会降低颜色、编码质量或分辨率，并可能严重损害画质。";
        case TooltipId::CustomNext:
            return L"填写尺寸时，下一步按宽高比例建立最大可用裁切区域；只填写体积上限时直接使用完整原图。";
        case TooltipId::SettingsJpegQuality:
            return L"只影响普通 JPEG 保存，不影响快速压缩和自定义压缩。";
        case TooltipId::SettingsOverwriteOriginal:
            return L"开启后，可覆盖的图片保存时直接覆盖原文件，不再出现“保存为副本 / 覆盖 / 取消”提醒；RAW、PSD/PSB 等仍不会直接覆盖。";
        case TooltipId::SettingsAutoSave:
            return L"切换图片时自动保存尚未保存的编辑。";
        case TooltipId::SettingsRecycleAfterConvert:
            return L"仅当保存流程明确要求替换源文件且必须转换格式时，验证新文件成功后才把原文件移入回收站；“保存为副本”不会删除原文件。";
        case TooltipId::SettingsRotateAutoSave:
            return L"每次旋转后立即写入文件；关闭时旋转保持为未保存编辑。";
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
