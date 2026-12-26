#pragma once

#include <dwrite.h>
#include <cstdint>
#include <string>
#include <vector>

namespace textraster {

struct Request {
    std::wstring text;
    std::wstring family_name;
    float font_size = 12.0f;
    float tracking = 0.0f; // Photoshop units: 1/1000 em
    float horizontal_scale = 1.0f;
    float vertical_scale = 1.0f;
    // Optional full 2x2 affine matrix (Direct2D row-vector convention, matching
    // Photoshop TySh xx/xy/yx/yy). When true, overrides horizontal/vertical_scale.
    bool use_affine_matrix = false;
    float m11 = 1.0f;
    float m12 = 0.0f;
    float m21 = 0.0f;
    float m22 = 1.0f;
    DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL;
    DWRITE_FONT_STYLE style = DWRITE_FONT_STYLE_NORMAL;
    DWRITE_FONT_STRETCH stretch = DWRITE_FONT_STRETCH_NORMAL;
    bool faux_bold = false;
    bool faux_italic = false;
    bool underline = false;
    bool strikethrough = false;

    bool word_wrap = false;
    float layout_width = 60000.0f;   // before horizontal_scale
    float layout_height = 60000.0f;  // before vertical_scale
    DWRITE_TEXT_ALIGNMENT alignment = DWRITE_TEXT_ALIGNMENT_LEADING;
    bool use_custom_line_spacing = false;
    float line_spacing = 0.0f;       // before vertical_scale
};

struct Result {
    int local_crop_left = 0;
    int local_crop_top = 0;
    int local_crop_right = 0;
    int local_crop_bottom = 0;
    int local_ink_left = 0;
    int local_ink_top = 0;
    int local_ink_right = 0;
    int local_ink_bottom = 0;
    uint32_t line_count = 1;
    std::vector<uint8_t> alpha;
};

Result Rasterize(const Request& request);

} // namespace textraster
