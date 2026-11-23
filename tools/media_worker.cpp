#include <Windows.h>
#include <objbase.h>
#include <wincodec.h>

#include "file_identity.h"
#include "ipc/media_worker_protocol.h"
#include "ipc/overlapped_pipe_win.h"
#include "ipc/shared_surface_win.h"
#include "png_lossless_reencode.h"
#include "raw_worker.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <new>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace fasticc;
using namespace fasticc::ipc;
using namespace fasticc::ipc::mediaworker;
using MessageType = fasticc::ipc::mediaworker::MessageType;

constexpr DWORD kMediaWorkerIdleTimeoutMs = 45000u;
constexpr DWORD kMediaWorkerIoTimeoutMs = 30000u;

bool ReadExact(
    HANDLE pipe,
    void* data,
    DWORD bytes,
    DWORD timeoutMs = kMediaWorkerIoTimeoutMs,
    pipe::IoStatus* outStatus = nullptr) noexcept {
    const auto status = pipe::ReadExactOverlapped(pipe, data, bytes, timeoutMs);
    if (outStatus) *outStatus = status;
    return status == pipe::IoStatus::Ok;
}

bool WriteExact(
    HANDLE pipe,
    const void* data,
    DWORD bytes,
    DWORD timeoutMs = kMediaWorkerIoTimeoutMs) noexcept {
    return pipe::WriteExactOverlapped(pipe, data, bytes, timeoutMs) == pipe::IoStatus::Ok;
}

PngIdentityPayload ToWireIdentity(const FileIdentityRecord& id) noexcept {
    PngIdentityPayload wire{};
    if (!id.valid || !id.hasStableFileId || id.fileIndex == 0u) return wire;
    wire.fileSize = id.fileSize;
    wire.fileIndex = id.fileIndex;
    wire.changeTime = id.changeTime;
    wire.volumeSerialNumber = id.volumeSerialNumber;
    wire.lastWriteLow = id.lastWrite.dwLowDateTime;
    wire.lastWriteHigh = id.lastWrite.dwHighDateTime;
    wire.flags = kPngIdentityValid | kPngIdentityStableFileId;
    if (id.hasChangeTime) wire.flags |= kPngIdentityHasChangeTime;
    return wire;
}

class MediaWorkerServer final {
public:
    MediaWorkerServer(UniqueWinHandle pipe, IWICImagingFactory* wicFactory) noexcept
        : pipe_(std::move(pipe)), wicFactory_(wicFactory) {}

    int Run() {
        for (;;) {
            MessageHeader header{};
            pipe::IoStatus readStatus = pipe::IoStatus::Error;
            if (!ReadExact(pipe_.Get(), &header, sizeof(header), kMediaWorkerIdleTimeoutMs, &readStatus)) {
                return 0;
            }
            if (mediaworker::ValidateHeader(header) != ErrorCode::None) {
                SendError(header, Status::InvalidMessage, E_INVALIDARG, L"Media worker: malformed protocol header.");
                return 10;
            }
            const MessageType type = MediaType(header);
            if (type == MessageType::Shutdown) {
                return header.payloadSize == 0u ? 0 : 11;
            }
            if (type == MessageType::ReleaseResource) {
                if (!HandleReleaseResource(header)) return 12;
                continue;
            }
            if (type == MessageType::DecodeRawPreview ||
                type == MessageType::DecodeRawFull ||
                type == MessageType::DecodeRawColorDraft ||
                type == MessageType::ReadRawMetadata) {
                if (!HandleRawRequest(header, type)) return 20;
                continue;
            }
            if (type == MessageType::ReencodePng) {
                if (!HandlePngReencode(header)) return 21;
                continue;
            }
            SendError(header, Status::InvalidMessage, E_INVALIDARG, L"Media worker: unsupported request.");
            return 24;
        }
    }

private:
    bool DiscardExact(std::uint32_t bytes) noexcept {
        std::array<std::byte, 4096u> scratch{};
        while (bytes != 0u) {
            const DWORD chunk = (std::min<DWORD>)(bytes, static_cast<DWORD>(scratch.size()));
            if (!ReadExact(pipe_.Get(), scratch.data(), chunk)) return false;
            bytes -= chunk;
        }
        return true;
    }

    bool HandleReleaseResource(const MessageHeader& header) {
        if (header.payloadSize != sizeof(ResourceReleasePayload)) {
            return DiscardExact(header.payloadSize) &&
                SendError(header, Status::InvalidPayload, E_INVALIDARG, L"Media worker: invalid release payload.");
        }
        ResourceReleasePayload payload{};
        if (!ReadExact(pipe_.Get(), &payload, sizeof(payload))) return false;
        if (activeSurface_.IsValid() &&
            activeLease_.resourceId == payload.resourceId &&
            activeLease_.leaseId == payload.leaseId) {
            activeSurface_.Reset();
            activeLease_ = {};
            HeapCompact(GetProcessHeap(), 0);
        }
        return true;
    }

    bool HandleRawRequest(const MessageHeader& header, MessageType type) {
        if (header.payloadSize < sizeof(RawPathRequestPayload)) {
            return DiscardExact(header.payloadSize) &&
                SendError(header, Status::InvalidPayload, E_INVALIDARG, L"Media worker: truncated RAW request.");
        }
        RawPathRequestPayload req{};
        if (!ReadExact(pipe_.Get(), &req, sizeof(req))) return false;
        if (ValidatePathChars(sizeof(RawPathRequestPayload), req.pathChars, header.payloadSize) != ErrorCode::None) {
            const std::uint32_t rem = header.payloadSize - static_cast<std::uint32_t>(sizeof(req));
            return DiscardExact(rem) &&
                SendError(header, Status::InvalidPayload, E_INVALIDARG, L"Media worker: invalid RAW path payload.");
        }
        std::wstring sourcePath(req.pathChars, L'\0');
        if (!ReadExact(pipe_.Get(), sourcePath.data(), req.pathChars * static_cast<DWORD>(sizeof(wchar_t)))) {
            return false;
        }

        // Release any previous held surface before allocating the next response.
        activeSurface_.Reset();
        activeLease_ = {};

        std::vector<BYTE> outputBytes;
        RawWorkerPreviewSource previewSource = RawWorkerPreviewSource::Unknown;
        UINT containerOrientation = 0u;
        RawWorkerFailureKind failureKind = RawWorkerFailureKind::None;
        HRESULT hr = E_FAIL;

        try {
            if (type == MessageType::DecodeRawPreview) {
                hr = raw_worker_ops::DecodeRawPreviewInMemory(
                    sourcePath, req.allowShellFallback != 0u, req.requestedEdge,
                    outputBytes, previewSource, containerOrientation, failureKind);
            } else if (type == MessageType::DecodeRawFull) {
                hr = raw_worker_ops::DecodeRawFullInMemory(
                    sourcePath, false, outputBytes, previewSource, failureKind);
            } else if (type == MessageType::DecodeRawColorDraft) {
                hr = raw_worker_ops::DecodeRawFullInMemory(
                    sourcePath, true, outputBytes, previewSource, failureKind);
            } else if (type == MessageType::ReadRawMetadata) {
                if (raw_worker_ops::ReadRawShootingMetadataInMemory(sourcePath, outputBytes) &&
                    !outputBytes.empty()) {
                    hr = S_OK;
                } else {
                    hr = E_FAIL;
                    failureKind = RawWorkerFailureKind::OutputFailure;
                }
            }
        } catch (const std::bad_alloc&) {
            outputBytes.clear();
            hr = E_OUTOFMEMORY;
            failureKind = RawWorkerFailureKind::OutputFailure;
        } catch (...) {
            outputBytes.clear();
            hr = E_FAIL;
            failureKind = RawWorkerFailureKind::ProcessFailure;
        }

        if (FAILED(hr) || outputBytes.empty()) {
            outputBytes.clear();
            HeapCompact(GetProcessHeap(), 0);
            return SendError(header, Status::DecodeFailed, hr, L"Media worker: RAW decode failed.");
        }
        if (outputBytes.size() > kMaxRawPayloadBytes) {
            outputBytes.clear();
            HeapCompact(GetProcessHeap(), 0);
            return SendError(header, Status::DecodeFailed, E_OUTOFMEMORY, L"Media worker: RAW payload exceeds cap.");
        }

        CpuSharedSurface surface = CpuSharedSurface::Create(outputBytes.size(), false);
        if (!surface.IsValid()) {
            outputBytes.clear();
            HeapCompact(GetProcessHeap(), 0);
            return SendError(header, Status::SharedSurfaceFailed, E_OUTOFMEMORY, L"Media worker: shared surface allocation failed.");
        }
        std::memcpy(surface.Data(), outputBytes.data(), outputBytes.size());
        const std::uint32_t byteSize = static_cast<std::uint32_t>(outputBytes.size());
        std::vector<BYTE>().swap(outputBytes);

        ++resourceId_;
        if (resourceId_ == 0u) ++resourceId_;
        ++leaseId_;
        if (leaseId_ == 0u) ++leaseId_;
        activeSurface_ = std::move(surface);
        activeLease_ = activeSurface_.Lease(resourceId_, leaseId_);

        RawDataReadyPayload ready{};
        ready.lease = activeLease_;
        ready.hresult = static_cast<std::int32_t>(hr);
        ready.byteSize = byteSize;
        ready.previewSource = static_cast<std::uint32_t>(previewSource);
        ready.containerOrientation = static_cast<std::uint32_t>(containerOrientation);
        ready.failureKind = static_cast<std::uint32_t>(failureKind);

        MessageHeader reply{};
        reply.version = kMediaProtocolVersion;
        reply.type = WireType(MessageType::RawDataReady);
        reply.payloadSize = sizeof(ready);
        reply.requestId = header.requestId;
        reply.generation = header.generation;
        reply.resourceId = activeLease_.resourceId;
        return WriteExact(pipe_.Get(), &reply, sizeof(reply)) &&
               WriteExact(pipe_.Get(), &ready, sizeof(ready));
    }

    bool HandlePngReencode(const MessageHeader& header) {
        if (header.payloadSize < sizeof(PngReencodeRequestPayload)) {
            return DiscardExact(header.payloadSize) &&
                SendError(header, Status::InvalidPayload, E_INVALIDARG, L"Media worker: truncated PNG request.");
        }
        PngReencodeRequestPayload req{};
        if (!ReadExact(pipe_.Get(), &req, sizeof(req))) return false;
        if (ValidateTwoPathChars(
                sizeof(PngReencodeRequestPayload), req.sourceChars, req.outputChars, header.payloadSize) !=
            ErrorCode::None) {
            const std::uint32_t rem = header.payloadSize - static_cast<std::uint32_t>(sizeof(req));
            return DiscardExact(rem) &&
                SendError(header, Status::InvalidPayload, E_INVALIDARG, L"Media worker: invalid PNG path payload.");
        }
        std::wstring sourcePath(req.sourceChars, L'\0');
        std::wstring outputPath(req.outputChars, L'\0');
        if (!ReadExact(pipe_.Get(), sourcePath.data(), req.sourceChars * static_cast<DWORD>(sizeof(wchar_t))) ||
            !ReadExact(pipe_.Get(), outputPath.data(), req.outputChars * static_cast<DWORD>(sizeof(wchar_t)))) {
            return false;
        }

        if (!wicFactory_) {
            return SendError(header, Status::InternalError, E_NOINTERFACE, L"Media worker: WIC imaging factory unavailable.");
        }

        FileIdentityRecord outputIdentity{};
        HRESULT hr = E_FAIL;
        try {
            hr = ReencodePngNativeLossless(sourcePath, outputPath, wicFactory_, {}, &outputIdentity);
        } catch (const std::bad_alloc&) {
            hr = E_OUTOFMEMORY;
        } catch (...) {
            hr = E_FAIL;
        }

        PngReencodeReadyPayload ready{};
        ready.hresult = static_cast<std::int32_t>(hr);
        if (SUCCEEDED(hr)) {
            ready.outputIdentity = ToWireIdentity(outputIdentity);
        }

        MessageHeader reply{};
        reply.version = kMediaProtocolVersion;
        reply.type = WireType(MessageType::PngReencodeReady);
        reply.payloadSize = sizeof(ready);
        reply.requestId = header.requestId;
        reply.generation = header.generation;
        HeapCompact(GetProcessHeap(), 0);
        return WriteExact(pipe_.Get(), &reply, sizeof(reply)) &&
               WriteExact(pipe_.Get(), &ready, sizeof(ready));
    }

    bool SendError(
        const MessageHeader& request,
        Status status,
        HRESULT detailHr,
        const std::wstring& rawMessage) {
        const std::wstring message = rawMessage.substr(0u, kMaxErrorChars);
        ResultPayload payload{};
        payload.status = status;
        payload.detailHr = static_cast<std::int32_t>(detailHr);
        payload.messageChars = static_cast<std::uint32_t>(message.size());
        const std::uint32_t messageBytes = payload.messageChars * static_cast<std::uint32_t>(sizeof(wchar_t));
        MessageHeader reply{};
        reply.version = kMediaProtocolVersion;
        reply.type = WireType(MessageType::Error);
        reply.payloadSize = sizeof(payload) + messageBytes;
        reply.requestId = request.requestId;
        reply.generation = request.generation;
        if (!WriteExact(pipe_.Get(), &reply, sizeof(reply)) ||
            !WriteExact(pipe_.Get(), &payload, sizeof(payload))) {
            return false;
        }
        return messageBytes == 0u || WriteExact(pipe_.Get(), message.data(), messageBytes);
    }

    UniqueWinHandle pipe_{};
    IWICImagingFactory* wicFactory_ = nullptr;
    CpuSharedSurface activeSurface_{};
    ResourceLease activeLease_{};
    ResourceId resourceId_ = 0u;
    LeaseId leaseId_ = 0u;
};

}  // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc < 4 || argc > 5 || !argv[1] || !argv[2] || !argv[3] ||
        std::wcscmp(argv[1], L"--qiewer-media-worker") != 0 ||
        std::wcscmp(argv[2], L"--pipe") != 0 || !*argv[3]) {
        return 2;
    }
    UniqueWinHandle pipe;
    if (!fasticc::ipc::pipe::ConnectClientPipe(argv[3], pipe, 5000u)) {
        return 3;
    }
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IWICImagingFactory* factory = nullptr;
    if (SUCCEEDED(com) || com == RPC_E_CHANGED_MODE) {
        (void)CoCreateInstance(
            CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
    }
    MediaWorkerServer server(std::move(pipe), factory);
    const int result = server.Run();
    if (factory) factory->Release();
    if (SUCCEEDED(com)) CoUninitialize();
    return result;
}
