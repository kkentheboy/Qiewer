#include "../preview/src/preview_shader_sources.h"

#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cstring>
#include <fstream>
#include <iostream>

namespace {
using namespace qiewer::preview::shader_source;
using Microsoft::WRL::ComPtr;
struct ShaderSpec {
    const char* name;
    const char* source;
    const char* entry;
    const char* target;
};
const ShaderSpec shaders[] = {
    {"model_vs", kModelShader, "VSMain", "vs_5_0"},
    {"model_ps", kModelShader, "PSMain", "ps_5_0"},
    {"wire_ps", kWireLineShader, "PSMain", "ps_5_0"},
    {"wire_dot_vs", kWireDotShader, "VSMain", "vs_5_0"},
    {"wire_dot_gs", kWireDotShader, "GSMain", "gs_5_0"},
    {"wire_dot_ps", kWireDotShader, "PSMain", "ps_5_0"},
    {"image_vs", kImageShader, "VSMain", "vs_5_0"},
    {"image_ps", kImageShader, "PSMain", "ps_5_0"},
    {"shadow_vs", kShadowShader, "VSMain", "vs_5_0"},
    {"post_ps", kPostShader, "PSMain", "ps_5_0"},
    {"depth_ps", kDepthResolveShader, "PSMain", "ps_5_0"},
    {"ibl_irradiance_ps", kIblShader, "IrradiancePS", "ps_5_0"},
    {"ibl_prefilter_ps", kIblShader, "PrefilterPS", "ps_5_0"},
    {"ibl_brdf_ps", kIblShader, "BrdfPS", "ps_5_0"},
};
} // namespace

int main() {
    std::ofstream out("preview_shader_bytecode.tmp", std::ios::binary | std::ios::trunc);
    if (!out) return 1;
    out << "#pragma once\n\nnamespace qiewer::preview::shader_bytecode {\n";
    UINT flags = D3DCOMPILE_ENABLE_STRICTNESS;
#ifdef _DEBUG
    flags |= D3DCOMPILE_DEBUG;
#endif
    for (const auto& shader : shaders) {
        ComPtr<ID3DBlob> bytecode, errors;
        const HRESULT hr = D3DCompile(shader.source, std::strlen(shader.source),
            nullptr, nullptr, nullptr, shader.entry, shader.target, flags, 0,
            &bytecode, &errors);
        if (FAILED(hr) || !bytecode) {
            std::cerr << "Failed to compile " << shader.name << '\n';
            if (errors) std::cerr.write(static_cast<const char*>(errors->GetBufferPointer()),
                static_cast<std::streamsize>(errors->GetBufferSize()));
            return 2;
        }
        const auto* bytes = static_cast<const unsigned char*>(bytecode->GetBufferPointer());
        out << "inline constexpr unsigned char " << shader.name << "[] = {\n";
        for (size_t i = 0; i < bytecode->GetBufferSize(); ++i) {
            if (i % 16 == 0) out << "    ";
            out << static_cast<unsigned int>(bytes[i]) << ',';
            if (i % 16 == 15) out << '\n';
        }
        out << "\n};\n";
    }
    out << "} // namespace qiewer::preview::shader_bytecode\n";
    out.close();
    return out ? 0 : 3;
}
