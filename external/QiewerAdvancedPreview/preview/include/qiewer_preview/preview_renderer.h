#pragma once

#include <qiewer_preview/preview_asset.h>
#include <qiewer_preview/pbr/pbr_preview_state.h>
#include <array>
#include <d3d11.h>
#include <wrl/client.h>
#include <vector>

namespace qiewer::preview {

// D3D11 renderer bound to a host-owned native surface (HWND on Windows).
// PreviewCore never creates/destroys the surface, never runs a message loop,
// and never navigates files. This makes the renderer safe to host from Qiewer.
class D3D11PreviewRenderer {
public:
    struct PreparedMaterial {
        MaterialData data;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> baseColor;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> normal;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> roughness;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> metallic;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> ao;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> height;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> opacity;
    };
    struct PreparedModel {
        Microsoft::WRL::ComPtr<ID3D11Buffer> vb;
        Microsoft::WRL::ComPtr<ID3D11Buffer> ib;
        std::vector<SubmeshData> submeshes;
        std::vector<PreparedMaterial> materials;
        DirectX::XMFLOAT3 boundsMin{}, boundsMax{};
        bool materialPreview = false;
        bool empty() const { return !vb || !ib; }
    };
    struct PreparedImage {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
        int width = 0, height = 0;
        bool equirectangular = false;
        bool suggestedEquirectangular = false;
        bool hdrImage = true;
        bool empty() const { return !srv; }
    };

    bool Initialize(NativeSurfaceHandle hostSurface, std::wstring& error);
    void Resize(unsigned width, unsigned height);

    // Device-only preparation. ID3D11Device is free-threaded; these methods do
    // not touch the immediate context and are intended for Qiewer's worker thread.
    bool PrepareModel(const ModelData& model, PreparedModel& out, std::wstring& error) const;
    bool PrepareHdr(const HdrImageData& image, bool buildMips, PreparedImage& out, std::wstring& error) const;
    bool PrepareLdrImage(const TextureImagePtr& image, PreparedImage& out, std::wstring& error) const;

    // UI-thread commit/presentation.
    void CommitModel(PreparedModel&& model);
    void CommitModelPreservingViewAndEnvironment(PreparedModel&& model);
    void CommitImage(PreparedImage&& image);
    void CommitEnvironment(PreparedImage&& image);
    void ApplyPbrPreviewState(const pbr::PreviewState& state) noexcept;
    const pbr::PreviewState& PbrPreviewState() const noexcept { return pbrPreviewState_; }
    bool SetGeometry(const ModelData& geometry, std::wstring& error);

    void ClearEnvironment();
    void ClearContent();
    void Render();

    void ResetView();
    void FitModel();
    void Orbit(float dx, float dy);
    void OrbitLight(float dx, float dy);
    void Pan(float dx, float dy);
    void Zoom(float wheelDelta);
    void FitImage2D();
    void SetImageActualSize();
    bool ToggleImageFitAndActual(int x, int y);
    bool Image2DAtFit() const noexcept;
    void SetHdr360(bool enabled);
    void ToggleHdr360();
    bool FocusAtScreen(int x, int y);

    void SetWireframe(bool enabled) noexcept { wireframe_ = enabled; }
    bool Wireframe() const noexcept { return wireframe_; }
    void SetEnvironmentEnabled(bool enabled) noexcept { environmentEnabled_ = enabled; }
    bool EnvironmentEnabled() const noexcept { return environmentEnabled_; }

    bool IsModel() const noexcept { return mode_ == Mode::Model; }
    bool IsImage() const noexcept { return mode_ == Mode::Image; }
    bool Hdr360() const noexcept { return image360_; }
    bool HasEnvironment() const noexcept { return envSRV_ != nullptr; }
    bool HdrImage() const noexcept { return imageHdr_; }
    bool Can360() const noexcept { return mode_ == Mode::Image && imageHdr_ && imageSuggested360_; }

private:
    enum class Mode { Empty, Model, Image };

    bool CreateDevice(void* hwnd, std::wstring& error);
    bool CreateShaders(std::wstring& error);
    bool CreateTargets(unsigned width, unsigned height);
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> CreateLdrTexture(const TextureImagePtr& image, bool srgb) const;
    bool CreateHdrTexture(const HdrImageData& image, bool buildMips,
                          Microsoft::WRL::ComPtr<ID3D11Texture2D>& tex,
                          Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& srv,
                          std::wstring& error) const;
    bool CreateGeometryBuffers(const ModelData& m,
                               Microsoft::WRL::ComPtr<ID3D11Buffer>& vb,
                               Microsoft::WRL::ComPtr<ID3D11Buffer>& ib,
                               std::wstring& error) const;
    ID3D11SamplerState* MaterialSampler(const TextureSamplingData& s) const;
    void ComputeCamera(DirectX::XMMATRIX& view, DirectX::XMMATRIX& proj, DirectX::XMVECTOR& eye) const;
    void RenderEnvironmentBackground(const DirectX::XMMATRIX& view);
    void RenderNeutralBackground();
    void RenderPbrBackground();
    void ReleaseModelContent();
    void ReleaseImageContent();
    float ImageActualZoom() const noexcept;
    void ClampImagePan() noexcept;

    void* hostSurface_ = nullptr;
    unsigned width_ = 1, height_ = 1;
    Mode mode_ = Mode::Empty;

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> ctx_;
    Microsoft::WRL::ComPtr<IDXGISwapChain> swap_;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> rtv_;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilView> dsv_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> depth_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> pickDepth_;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> raster_;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> rasterCull_;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> wireRaster_;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> wireRasterCull_;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> depthWriteState_;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> depthReadState_;
    Microsoft::WRL::ComPtr<ID3D11BlendState> alphaBlendState_;
    std::array<Microsoft::WRL::ComPtr<ID3D11SamplerState>, 18> materialSamplers_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> environmentSampler_;

    Microsoft::WRL::ComPtr<ID3D11VertexShader> modelVS_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> modelPS_;
    Microsoft::WRL::ComPtr<ID3D11InputLayout> modelLayout_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> modelCB_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> vb_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> ib_;
    std::vector<SubmeshData> submeshes_;
    std::vector<PreparedMaterial> materials_;
    DirectX::XMFLOAT3 boundsMin_{}, boundsMax_{};

    Microsoft::WRL::ComPtr<ID3D11VertexShader> imageVS_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> imagePS_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> imageCB_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> imageTexture_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> imageSRV_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> envTexture_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> envSRV_;
    int imageWidth_ = 0, imageHeight_ = 0;
    int envWidth_ = 0, envHeight_ = 0;
    bool image360_ = false;
    bool imageSuggested360_ = false;
    bool imageHdr_ = true;

    float yaw_ = 0.65f;
    float pitch_ = 0.35f;
    float distance_ = 3.0f;
    DirectX::XMFLOAT3 target_{0,0,0};
    float modelRadius_ = 1.0f;
    float lightYaw_ = -2.1815f;
    float lightPitch_ = -1.0228175f;

    float imageYaw_ = 0.0f;
    float imagePitch_ = 0.0f;
    float imageFov_ = 90.0f;
    float imageZoom_ = 1.0f;
    float imagePanX_ = 0.0f;
    float imagePanY_ = 0.0f;
    bool wireframe_ = false;
    bool environmentEnabled_ = true;
    bool materialPreview_ = false;
    pbr::PreviewState pbrPreviewState_ = pbr::DefaultPreviewState();
};

} // namespace qiewer::preview
