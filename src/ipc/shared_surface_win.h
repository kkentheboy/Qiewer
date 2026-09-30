#pragma once

#include "process_contract.h"

#ifdef _WIN32

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <d3d11_1.h>
#include <dxgi1_2.h>

#include <cstdint>
#include <utility>

namespace fasticc::ipc {

class UniqueWinHandle final {
public:
    UniqueWinHandle() noexcept = default;
    explicit UniqueWinHandle(HANDLE handle) noexcept : handle_(handle) {}
    ~UniqueWinHandle() { Reset(); }

    UniqueWinHandle(const UniqueWinHandle&) = delete;
    UniqueWinHandle& operator=(const UniqueWinHandle&) = delete;

    UniqueWinHandle(UniqueWinHandle&& other) noexcept : handle_(other.Release()) {}
    UniqueWinHandle& operator=(UniqueWinHandle&& other) noexcept {
        if (this != &other) {
            Reset(other.Release());
        }
        return *this;
    }

    HANDLE Get() const noexcept { return handle_; }
    explicit operator bool() const noexcept { return handle_ != nullptr && handle_ != INVALID_HANDLE_VALUE; }

    HANDLE Release() noexcept {
        HANDLE value = handle_;
        handle_ = nullptr;
        return value;
    }

    void Reset(HANDLE replacement = nullptr) noexcept {
        if (handle_ != nullptr && handle_ != INVALID_HANDLE_VALUE) {
            CloseHandle(handle_);
        }
        handle_ = replacement;
    }

private:
    HANDLE handle_ = nullptr;
};

class CpuSharedSurface final {
public:
    CpuSharedSurface() noexcept = default;
    ~CpuSharedSurface() { Reset(); }

    CpuSharedSurface(const CpuSharedSurface&) = delete;
    CpuSharedSurface& operator=(const CpuSharedSurface&) = delete;

    CpuSharedSurface(CpuSharedSurface&& other) noexcept {
        MoveFrom(std::move(other));
    }
    CpuSharedSurface& operator=(CpuSharedSurface&& other) noexcept {
        if (this != &other) {
            Reset();
            MoveFrom(std::move(other));
        }
        return *this;
    }

    static CpuSharedSurface Create(std::uint64_t byteSize, bool inheritable) noexcept {
        CpuSharedSurface surface;
        if (byteSize == 0u || byteSize > static_cast<std::uint64_t>(SIZE_MAX)) {
            return surface;
        }

        SECURITY_ATTRIBUTES security{};
        security.nLength = sizeof(security);
        security.bInheritHandle = inheritable ? TRUE : FALSE;

        const DWORD high = static_cast<DWORD>(byteSize >> 32u);
        const DWORD low = static_cast<DWORD>(byteSize & 0xffffffffu);
        HANDLE mapping = CreateFileMappingW(
            INVALID_HANDLE_VALUE,
            inheritable ? &security : nullptr,
            PAGE_READWRITE,
            high,
            low,
            nullptr);
        if (mapping == nullptr) {
            return surface;
        }

        void* data = MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0u, 0u, static_cast<SIZE_T>(byteSize));
        if (data == nullptr) {
            CloseHandle(mapping);
            return surface;
        }

        surface.mapping_.Reset(mapping);
        surface.data_ = data;
        surface.byteSize_ = byteSize;
        return surface;
    }

    static CpuSharedSurface OpenInherited(HANDLE mapping, std::uint64_t byteSize) noexcept {
        CpuSharedSurface surface;
        if (mapping == nullptr || mapping == INVALID_HANDLE_VALUE ||
            byteSize == 0u || byteSize > static_cast<std::uint64_t>(SIZE_MAX)) {
            return surface;
        }
        void* data = MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0u, 0u, static_cast<SIZE_T>(byteSize));
        if (data == nullptr) {
            return surface;
        }
        surface.mapping_.Reset(mapping);
        surface.data_ = data;
        surface.byteSize_ = byteSize;
        return surface;
    }

    bool IsValid() const noexcept { return static_cast<bool>(mapping_) && data_ != nullptr && byteSize_ != 0u; }
    HANDLE MappingHandle() const noexcept { return mapping_.Get(); }
    void* Data() noexcept { return data_; }
    const void* Data() const noexcept { return data_; }
    std::uint64_t ByteSize() const noexcept { return byteSize_; }

    SurfaceDescriptor Descriptor(
        std::uint32_t width,
        std::uint32_t height,
        std::uint32_t rowStrideBytes,
        WirePixelFormat pixelFormat) const noexcept {
        SurfaceDescriptor descriptor{};
        descriptor.width = width;
        descriptor.height = height;
        descriptor.rowStrideBytes = rowStrideBytes;
        descriptor.byteSize = byteSize_;
        descriptor.pixelFormat = pixelFormat;
        descriptor.transport = SurfaceTransport::CpuSharedMemory;
        descriptor.handleType = HandleType::Win32FileMapping;
        return descriptor;
    }

    ResourceLease Lease(ResourceId resourceId, LeaseId leaseId) const noexcept {
        ResourceLease lease{};
        lease.resourceId = resourceId;
        lease.leaseId = leaseId;
        lease.byteSize = byteSize_;
        lease.handleValue = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(mapping_.Get()));
        lease.handleType = HandleType::Win32FileMapping;
        return lease;
    }

    void Reset() noexcept {
        if (data_ != nullptr) {
            UnmapViewOfFile(data_);
            data_ = nullptr;
        }
        mapping_.Reset();
        byteSize_ = 0u;
    }

private:
    void MoveFrom(CpuSharedSurface&& other) noexcept {
        mapping_ = std::move(other.mapping_);
        data_ = other.data_;
        byteSize_ = other.byteSize_;
        other.data_ = nullptr;
        other.byteSize_ = 0u;
    }

    UniqueWinHandle mapping_{};
    void* data_ = nullptr;
    std::uint64_t byteSize_ = 0u;
};

namespace detail {

template <typename T>
void SafeRelease(T*& value) noexcept {
    if (value != nullptr) {
        value->Release();
        value = nullptr;
    }
}

using D3D11CreateDeviceProc = HRESULT(WINAPI*)(
    IDXGIAdapter*,
    D3D_DRIVER_TYPE,
    HMODULE,
    UINT,
    const D3D_FEATURE_LEVEL*,
    UINT,
    UINT,
    ID3D11Device**,
    D3D_FEATURE_LEVEL*,
    ID3D11DeviceContext**);

inline HRESULT CreateProofDevice(D3D11CreateDeviceProc createDevice, ID3D11Device** device) noexcept {
    if (device == nullptr) {
        return E_POINTER;
    }
    *device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    D3D_FEATURE_LEVEL featureLevel{};
    HRESULT hr = createDevice(
        nullptr,
        D3D_DRIVER_TYPE_HARDWARE,
        nullptr,
        0u,
        nullptr,
        0u,
        D3D11_SDK_VERSION,
        device,
        &featureLevel,
        &context);
    SafeRelease(context);
    if (FAILED(hr)) {
        hr = createDevice(
            nullptr,
            D3D_DRIVER_TYPE_WARP,
            nullptr,
            0u,
            nullptr,
            0u,
            D3D11_SDK_VERSION,
            device,
            &featureLevel,
            &context);
        SafeRelease(context);
    }
    return hr;
}

}  // namespace detail

// PR11 proof only: verifies that the platform can create an NT shared DXGI texture and
// open it from a second D3D11 device. It does not own presentation or 3D business state.
inline bool RunDxgiSharedNtHandleProof() noexcept {
    HMODULE module = LoadLibraryW(L"d3d11.dll");
    if (module == nullptr) {
        return false;
    }
    const auto createDevice = reinterpret_cast<detail::D3D11CreateDeviceProc>(
        GetProcAddress(module, "D3D11CreateDevice"));
    if (createDevice == nullptr) {
        FreeLibrary(module);
        return false;
    }

    ID3D11Device* producer = nullptr;
    ID3D11Device* consumer = nullptr;
    ID3D11Texture2D* texture = nullptr;
    IDXGIResource1* resource = nullptr;
    ID3D11Device1* consumer1 = nullptr;
    ID3D11Texture2D* openedTexture = nullptr;
    HANDLE sharedHandle = nullptr;

    bool ok = SUCCEEDED(detail::CreateProofDevice(createDevice, &producer)) &&
              SUCCEEDED(detail::CreateProofDevice(createDevice, &consumer));
    if (ok) {
        D3D11_TEXTURE2D_DESC description{};
        description.Width = 64u;
        description.Height = 64u;
        description.MipLevels = 1u;
        description.ArraySize = 1u;
        description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        description.SampleDesc.Count = 1u;
        description.Usage = D3D11_USAGE_DEFAULT;
        description.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        description.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
        ok = SUCCEEDED(producer->CreateTexture2D(&description, nullptr, &texture));
    }
    if (ok) {
        ok = SUCCEEDED(texture->QueryInterface(__uuidof(IDXGIResource1), reinterpret_cast<void**>(&resource)));
    }
    if (ok) {
        ok = SUCCEEDED(resource->CreateSharedHandle(
            nullptr,
            DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
            nullptr,
            &sharedHandle));
    }
    if (ok) {
        ok = SUCCEEDED(consumer->QueryInterface(__uuidof(ID3D11Device1), reinterpret_cast<void**>(&consumer1)));
    }
    if (ok) {
        ok = SUCCEEDED(consumer1->OpenSharedResource1(
            sharedHandle,
            __uuidof(ID3D11Texture2D),
            reinterpret_cast<void**>(&openedTexture)));
    }

    detail::SafeRelease(openedTexture);
    detail::SafeRelease(consumer1);
    if (sharedHandle != nullptr && sharedHandle != INVALID_HANDLE_VALUE) {
        CloseHandle(sharedHandle);
    }
    detail::SafeRelease(resource);
    detail::SafeRelease(texture);
    detail::SafeRelease(consumer);
    detail::SafeRelease(producer);
    FreeLibrary(module);
    return ok;
}

}  // namespace fasticc::ipc

#endif  // _WIN32
