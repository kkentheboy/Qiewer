#pragma once

#include <algorithm>
#include <cmath>

#include <qiewer_preview/preview_asset.h>
#include <qiewer_preview/pbr/pbr_preview_state.h>
#include <array>
#include <d3d11.h>
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <dxgi1_6.h>
#include <mutex>
#include <wrl/client.h>
#include <vector>

namespace qiewer::preview {

inline constexpr float kFlatCanvasGray = 0.84f;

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
    struct PreparedShadingGeometry {
        Microsoft::WRL::ComPtr<ID3D11Buffer> vb;
        Microsoft::WRL::ComPtr<ID3D11Buffer> ib;
        Microsoft::WRL::ComPtr<ID3D11Buffer> wireEdgeIb;
        uint32_t wireEdgeIndexCount = 0u;
        Microsoft::WRL::ComPtr<ID3D11Buffer> wireVertexIb;
        uint32_t wireVertexIndexCount = 0u;
        bool empty() const { return !vb || !ib; }
    };
    struct PreparedModel {
        Microsoft::WRL::ComPtr<ID3D11Buffer> vb;
        Microsoft::WRL::ComPtr<ID3D11Buffer> ib;
        Microsoft::WRL::ComPtr<ID3D11Buffer> wireEdgeIb;
        uint32_t wireEdgeIndexCount = 0u;
        Microsoft::WRL::ComPtr<ID3D11Buffer> wireVertexIb;
        uint32_t wireVertexIndexCount = 0u;
        std::vector<SubmeshData> submeshes;
        std::vector<PreparedMaterial> materials;
        DirectX::XMFLOAT3 boundsMin{}, boundsMax{};
        bool materialPreview = false;
        bool hasOriginalMaterial = false;
        bool hasOriginalTexture = false;
        ModelFaceCounts sourceFaces{};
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

    struct FlatImagePresentation {
        PreparedImage image;
        float zoom = 1.0f;
        float panX = 0.0f;
        float panY = 0.0f;
        RECT presentationRect{};
    };

    FlatImagePresentation CaptureFlatImage() const;
    void RestoreFlatImage(FlatImagePresentation&& presentation);

    bool Initialize(NativeSurfaceHandle hostSurface, std::wstring& error);
    // Isolated Model3D worker backend: no HWND or presentation authority. The
    // worker owns this device/swap chain only as an offscreen render target and
    // exports pixels exclusively through the existing DXGI shared-handle lease.
    bool InitializeOffscreen(unsigned width, unsigned height, std::wstring& error);
    void Resize(unsigned width, unsigned height);

    // Device-only preparation. ID3D11Device is free-threaded; these methods do
    // not touch the immediate context and are intended for Qiewer's worker thread.
    bool PrepareModel(const ModelData& model, PreparedModel& out, std::wstring& error) const;
    bool PrepareShadingGeometry(const ModelShadingGeometry& geometry,
                                PreparedShadingGeometry& out,
                                std::wstring& error) const;
    bool PrepareHdr(const HdrImageData& image, bool buildMips, PreparedImage& out, std::wstring& error) const;
    bool PrepareLdrImage(const TextureImagePtr& image, PreparedImage& out, std::wstring& error) const;

    // PR12 shared-frame boundary. The worker renders on its own device/swapchain
    // and publishes only a keyed DXGI texture handle. The host imports that
    // texture into its existing renderer; no pixel buffer crosses ordinary IPC.
    bool PrepareSharedFrame(
        HANDLE sharedHandle,
        unsigned expectedWidth,
        unsigned expectedHeight,
        PreparedImage& out,
        Microsoft::WRL::ComPtr<IDXGIKeyedMutex>& keyedMutex,
        std::wstring& error) const {
        out = {};
        keyedMutex.Reset();
        if (!device_ || sharedHandle == nullptr || sharedHandle == INVALID_HANDLE_VALUE ||
            expectedWidth == 0u || expectedHeight == 0u) {
            error = L"PreviewCore: invalid shared-frame input.";
            return false;
        }
        Microsoft::WRL::ComPtr<ID3D11Device1> device1;
        if (FAILED(device_.As(&device1)) || !device1) {
            error = L"PreviewCore: ID3D11Device1 is unavailable for shared-frame import.";
            return false;
        }
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        if (FAILED(device1->OpenSharedResource1(sharedHandle, IID_PPV_ARGS(&texture))) || !texture) {
            error = L"PreviewCore: failed to open worker shared frame.";
            return false;
        }
        D3D11_TEXTURE2D_DESC desc{};
        texture->GetDesc(&desc);
        if (desc.Width != expectedWidth || desc.Height != expectedHeight ||
            desc.Format != DXGI_FORMAT_R8G8B8A8_TYPELESS || desc.SampleDesc.Count != 1u) {
            error = L"PreviewCore: worker shared-frame descriptor mismatch.";
            return false;
        }
        if (FAILED(texture.As(&keyedMutex)) || !keyedMutex) {
            error = L"PreviewCore: worker shared frame has no keyed mutex.";
            return false;
        }
        D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
        srvDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        srvDesc.Texture2D.MipLevels = 1u;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
        if (FAILED(device_->CreateShaderResourceView(texture.Get(), &srvDesc, &srv)) || !srv) {
            error = L"PreviewCore: failed to create worker shared-frame view.";
            keyedMutex.Reset();
            return false;
        }
        out.texture = std::move(texture);
        out.srv = std::move(srv);
        out.width = static_cast<int>(expectedWidth);
        out.height = static_cast<int>(expectedHeight);
        out.equirectangular = false;
        out.suggestedEquirectangular = false;
        out.hdrImage = false;
        return true;
    }

    bool CreateSharedOutput(
        Microsoft::WRL::ComPtr<ID3D11Texture2D>& texture,
        Microsoft::WRL::ComPtr<IDXGIKeyedMutex>& keyedMutex,
        HANDLE& sharedHandle,
        std::wstring& error) const {
        texture.Reset();
        keyedMutex.Reset();
        sharedHandle = nullptr;
        if (!device_ || !swap_) {
            error = L"PreviewCore: renderer is not initialized for shared output.";
            return false;
        }
        Microsoft::WRL::ComPtr<ID3D11Texture2D> backBuffer;
        if (FAILED(swap_->GetBuffer(0u, IID_PPV_ARGS(&backBuffer))) || !backBuffer) {
            error = L"PreviewCore: failed to access render backbuffer.";
            return false;
        }
        D3D11_TEXTURE2D_DESC desc{};
        backBuffer->GetDesc(&desc);
        desc.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS;
        desc.MipLevels = 1u;
        desc.ArraySize = 1u;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        desc.CPUAccessFlags = 0u;
        desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
        if (FAILED(device_->CreateTexture2D(&desc, nullptr, &texture)) || !texture) {
            error = L"PreviewCore: failed to create worker shared output.";
            return false;
        }
        if (FAILED(texture.As(&keyedMutex)) || !keyedMutex) {
            error = L"PreviewCore: failed to acquire worker keyed mutex.";
            texture.Reset();
            return false;
        }
        Microsoft::WRL::ComPtr<IDXGIResource1> resource;
        if (FAILED(texture.As(&resource)) || !resource ||
            FAILED(resource->CreateSharedHandle(
                nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr, &sharedHandle)) ||
            sharedHandle == nullptr || sharedHandle == INVALID_HANDLE_VALUE) {
            error = L"PreviewCore: failed to create worker NT shared handle.";
            texture.Reset();
            keyedMutex.Reset();
            sharedHandle = nullptr;
            return false;
        }
        return true;
    }

    bool PublishSharedOutput(
        ID3D11Texture2D* texture,
        IDXGIKeyedMutex* keyedMutex,
        std::wstring& error) const {
        if (!ctx_ || !swap_ || !texture || !keyedMutex) {
            error = L"PreviewCore: shared output is not ready.";
            return false;
        }
        const HRESULT acquired = keyedMutex->AcquireSync(0u, 5000u);
        if (acquired != S_OK) {
            error = L"PreviewCore: timed out acquiring worker shared output.";
            return false;
        }
        Microsoft::WRL::ComPtr<ID3D11Texture2D> backBuffer;
        const HRESULT backResult = swap_->GetBuffer(0u, IID_PPV_ARGS(&backBuffer));
        if (FAILED(backResult) || !backBuffer) {
            keyedMutex->ReleaseSync(0u);
            error = L"PreviewCore: failed to access rendered worker frame.";
            return false;
        }
        D3D11_TEXTURE2D_DESC src{};
        D3D11_TEXTURE2D_DESC dst{};
        backBuffer->GetDesc(&src);
        texture->GetDesc(&dst);
        if (src.Width != dst.Width || src.Height != dst.Height ||
            src.Format != DXGI_FORMAT_R8G8B8A8_UNORM || dst.Format != DXGI_FORMAT_R8G8B8A8_TYPELESS) {
            keyedMutex->ReleaseSync(0u);
            error = L"PreviewCore: worker output dimensions changed unexpectedly.";
            return false;
        }
        ctx_->CopyResource(texture, backBuffer.Get());
        ctx_->Flush();
        if (FAILED(keyedMutex->ReleaseSync(1u))) {
            error = L"PreviewCore: failed to publish worker shared output.";
            return false;
        }
        return true;
    }

    // UI-thread commit/presentation.
    void CommitModel(PreparedModel&& model);
    void CommitModelPreservingViewAndEnvironment(PreparedModel&& model);
    // Updates only the PBR texture SRVs on the currently committed model, leaving
    // geometry buffers, camera, material preset, and shading mode untouched.
    // Intended for progressive texture upgrades (e.g. 2K first frame -> 4K refined).
    bool UpdateCommittedModelTextures(const std::vector<MaterialData>& materials);
    bool EnsureFullPipeline(std::wstring& error) const;
    void CommitShadingGeometry(PreparedShadingGeometry&& geometry,
                               ModelShadingMode mode,
                               std::uint16_t angleDeg) noexcept;
    bool RestoreOriginalShadingGeometry() noexcept;
    void CommitImage(PreparedImage&& image);
    void CommitEnvironment(PreparedImage&& image);
    void ApplyPbrPreviewState(const pbr::PreviewState& state) noexcept;
    const pbr::PreviewState& PbrPreviewState() const noexcept { return pbrPreviewState_; }
    bool SetGeometry(const ModelData& geometry, std::wstring& error);

    void ClearEnvironment();
    void ClearContent();
    void RetireGpuPipeline() noexcept;
    void Render();
    void Render(bool present);
    void PresentExternalFrame() { if (swap_) swap_->Present(0u, 0u); }
    ModelFaceCounts SourceModelFaces() const noexcept { return sourceModelFaces_; }
    static constexpr float kDefaultModelFocalLengthMm = 28.9705627f;
    static float AdjustedModelFocalLength(float focalLengthMm, float wheelDelta) noexcept {
        return std::clamp(focalLengthMm * std::pow(1.12f, wheelDelta / 120.0f), 12.0f, 68.0f);
    }

    void ResetView();
    void FitModel();
    void Orbit(float dx, float dy);
    void Roll(float dx);
    void ResetRoll() noexcept;
    void OrbitLight(float dx, float dy);
    void Pan(float dx, float dy);
    void Zoom(float wheelDelta);
    void AdjustFocalLength(float wheelDelta);
    void FitImage2D();
    void SetImageActualSize();
    bool ToggleImageFitAndActual(int x, int y);
    bool Image2DAtFit() const noexcept;
    bool Image2DBounds(RECT& bounds) const noexcept;
    bool SetImage2DPresentationRect(const RECT& rect) noexcept;
    void SetHdr360(bool enabled);
    void ToggleHdr360();
    bool FocusAtScreen(int x, int y);

    void SetWireframe(bool enabled) noexcept { wireframe_ = enabled; }
    bool Wireframe() const noexcept { return wireframe_; }
    void SetXRay(bool enabled) noexcept { xray_ = enabled; }
    bool XRay() const noexcept { return xray_; }
    ModelShadingMode ShadingMode() const noexcept { return modelShadingMode_; }
    std::uint16_t ShadingAngleDeg() const noexcept { return modelShadingAngleDeg_; }
    void SetEnvironmentEnabled(bool enabled) noexcept { environmentEnabled_ = enabled; }
    bool EnvironmentEnabled() const noexcept { return environmentEnabled_; }
    bool SetModelMaterialPreview(ModelMaterialPreset preset) noexcept;
    ModelMaterialPreset ModelMaterialPreview() const noexcept { return modelMaterialPreset_; }
    bool HasOriginalModelMaterial() const noexcept { return hasOriginalModelMaterial_; }
    bool HasOriginalModelTexture() const noexcept { return hasOriginalModelTexture_; }

    bool IsModel() const noexcept { return mode_ == Mode::Model; }
    bool IsImage() const noexcept { return mode_ == Mode::Image; }
    bool Hdr360() const noexcept { return image360_; }
    bool HasEnvironment() const noexcept { return envSRV_ != nullptr; }
    bool HdrImage() const noexcept { return imageHdr_; }
    bool Can360() const noexcept { return mode_ == Mode::Image && imageHdr_ && imageSuggested360_; }

private:
    enum class Mode { Empty, Model, Image };

    bool InitializeBlitOnly(std::wstring& error);
    bool CreateDevice(void* hwnd, std::wstring& error);
    bool InitializeCommonStates(bool isWarp, std::wstring& error);
    bool ConfigureOutputColorSpace(bool advancedColorRequested);
    bool CreateShaders(std::wstring& error);
    bool CreateTargets(unsigned width, unsigned height);
    bool BakeBrdfLut(std::wstring& error);
    void BakeEnvironmentIbl();
    void RenderShadowPass(const DirectX::XMFLOAT4& lightDir, DirectX::XMMATRIX& outLightViewProj);
    void RenderPostProcess();
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> CreateLdrTexture(const TextureImagePtr& image, bool srgb) const;
    bool CreateHdrTexture(const HdrImageData& image, bool buildMips,
                          Microsoft::WRL::ComPtr<ID3D11Texture2D>& tex,
                          Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& srv,
                          std::wstring& error) const;
    bool CreateGeometryBuffers(const ModelData& m,
                               Microsoft::WRL::ComPtr<ID3D11Buffer>& vb,
                               Microsoft::WRL::ComPtr<ID3D11Buffer>& ib,
                               std::wstring& error) const;
    bool CreateImmutableMeshBuffers(const std::vector<Vertex>& vertices,
                                    const std::vector<uint32_t>& indices,
                                    const std::vector<uint32_t>* wireEdges,
                                    Microsoft::WRL::ComPtr<ID3D11Buffer>& vb,
                                    Microsoft::WRL::ComPtr<ID3D11Buffer>& ib,
                                    Microsoft::WRL::ComPtr<ID3D11Buffer>& wireEdgeIb,
                                    uint32_t& wireEdgeIndexCount,
                                    Microsoft::WRL::ComPtr<ID3D11Buffer>& wireVertexIb,
                                    uint32_t& wireVertexIndexCount,
                                    std::wstring& error) const;
    ID3D11SamplerState* MaterialSampler(const TextureSamplingData& s) const;
    float ModelVerticalFov() const noexcept;
    void ComputeCamera(DirectX::XMMATRIX& view, DirectX::XMMATRIX& proj, DirectX::XMVECTOR& eye) const;
    void RenderEnvironmentBackground();
    void RenderNeutralBackground();
    void RenderPbrBackground();
    void UnbindModelInputAssembler() noexcept;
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
    DXGI_FORMAT swapFormat_ = DXGI_FORMAT_R8G8B8A8_UNORM;
    bool advancedColorOutput_ = false;
    bool isWarp_ = false;
    mutable std::mutex fullPipelineMutex_;
    mutable bool fullPipelineReady_ = false;
    mutable bool fullPipelineFailed_ = false;
    mutable std::wstring fullPipelineError_;
    mutable bool displayOnlyTargets_ = false;
    UINT msaaSamples_ = 1u;
    UINT shadowMapSize_ = 2048u;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> rtv_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> hdrColor_;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> hdrColorRtv_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> hdrColorSrv_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> hdrResolved_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> hdrResolvedSrv_;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilView> dsv_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> depth_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> depthSrv_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> depthResolveTex_;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> depthResolveRtv_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> depthResolveSrv_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> pickDepth_;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> raster_;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> rasterCull_;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> wireRaster_;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> wireRasterCull_;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> wireSolidRaster_;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> wireSolidRasterCull_;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> shadowRaster_;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> depthWriteState_;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> depthReadState_;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> depthReadLeState_;
    Microsoft::WRL::ComPtr<ID3D11BlendState> alphaBlendState_;
    std::array<Microsoft::WRL::ComPtr<ID3D11SamplerState>, 18> materialSamplers_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> environmentSampler_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> linearClampSampler_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> iblSampler_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> shadowSampler_;

    Microsoft::WRL::ComPtr<ID3D11VertexShader> modelVS_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> modelPS_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> wireLinePS_;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> wireDotVS_;
    Microsoft::WRL::ComPtr<ID3D11GeometryShader> wireDotGS_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> wireDotPS_;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> shadowVS_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> postPS_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> depthResolvePS_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> iblIrradiancePS_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> iblPrefilterPS_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> iblBrdfPS_;
    Microsoft::WRL::ComPtr<ID3D11InputLayout> modelLayout_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> modelCB_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> wireDotCB_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> shadowCB_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> postCB_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> iblCB_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> brdfLutTex_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> brdfLutSrv_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> irradianceTex_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> irradianceSrv_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> prefilterTex_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> prefilterSrv_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> shadowMap_;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilView> shadowDsv_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> shadowSrv_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> vb_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> ib_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> wireEdgeIb_;
    uint32_t wireEdgeIndexCount_ = 0u;
    Microsoft::WRL::ComPtr<ID3D11Buffer> wireVertexIb_;
    uint32_t wireVertexIndexCount_ = 0u;
    Microsoft::WRL::ComPtr<ID3D11Buffer> originalVb_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> originalIb_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> originalWireEdgeIb_;
    uint32_t originalWireEdgeIndexCount_ = 0u;
    Microsoft::WRL::ComPtr<ID3D11Buffer> originalWireVertexIb_;
    uint32_t originalWireVertexIndexCount_ = 0u;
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

    float yaw_ = 0.0f;
    float pitch_ = 0.0f;
    float roll_ = 0.0f;
    static constexpr float kModelSensorHeightMm = 24.0f;
    float modelFocalLengthMm_ = kDefaultModelFocalLengthMm;
    float distance_ = 3.0f;
    DirectX::XMFLOAT3 target_{0,0,0};
    float modelRadius_ = 1.0f;
    float lightYaw_ = -2.1815f;
    float lightPitch_ = -1.0228175f;

    float imageYaw_ = 0.0f;
    float imagePitch_ = 0.0f;
    float imageRoll_ = 0.0f;
    float imageFov_ = 90.0f;
    float imageZoom_ = 1.0f;
    float imagePanX_ = 0.0f;
    RECT image2DPresentationRect_{};
    float imagePanY_ = 0.0f;
    bool wireframe_ = false;
    bool xray_ = false;
    ModelShadingMode modelShadingMode_ = ModelShadingMode::Original;
    std::uint16_t modelShadingAngleDeg_ = kDefaultModelShadingAngleDeg;
    ModelFaceCounts sourceModelFaces_{};
    bool environmentEnabled_ = true;
    bool materialPreview_ = false;
    ModelMaterialPreset modelMaterialPreset_ = ModelMaterialPreset::Gray;
    ModelMaterialPreset preferredModelMaterialPreset_ = ModelMaterialPreset::Gray;
    bool modelMaterialPresetCustomized_ = false;
    bool hasOriginalModelMaterial_ = false;
    bool hasOriginalModelTexture_ = false;
    pbr::PreviewState pbrPreviewState_ = pbr::DefaultPreviewState();
};

} // namespace qiewer::preview
