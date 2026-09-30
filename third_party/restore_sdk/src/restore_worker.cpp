#include "restore_sdk.h"
#include "restore_worker_protocol.h"

#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <limits>
#include <string>

namespace fs = std::filesystem;

namespace {

std::wstring utf8ToWide(const char* text) {
    if (!text || !*text) return {};
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, out.data(), n) <= 0) return {};
    if (!out.empty()) out.pop_back();
    return out;
}

std::string widePathUtf8(const fs::path& path) {
    return path.u8string();
}

void copyText(char* dst, std::size_t cap, const char* src) {
    if (!dst || cap == 0) return;
    const std::size_t n = src ? std::min(cap - 1, std::strlen(src)) : 0;
    if (n) std::memcpy(dst, src, n);
    dst[n] = '\0';
}

void copyText(char* dst, std::size_t cap, const std::string& src) {
    copyText(dst, cap, src.c_str());
}

RestoreWorkerResponse makeResponse(RestoreStatus status, const char* error = nullptr) {
    RestoreWorkerResponse out{};
    out.struct_size = sizeof(out);
    out.protocol_version = RESTORE_WORKER_PROTOCOL_VERSION;
    out.status = status;
    copyText(out.error_message, sizeof(out.error_message), error);
    return out;
}

bool readExact(HANDLE pipe, void* data, DWORD bytes) {
    auto* p = static_cast<std::uint8_t*>(data);
    DWORD done = 0;
    while (done < bytes) {
        DWORD got = 0;
        if (!ReadFile(pipe, p + done, bytes - done, &got, nullptr) || got == 0) return false;
        done += got;
    }
    return true;
}

bool writeExact(HANDLE pipe, const void* data, DWORD bytes) {
    const auto* p = static_cast<const std::uint8_t*>(data);
    DWORD done = 0;
    while (done < bytes) {
        DWORD wrote = 0;
        if (!WriteFile(pipe, p + done, bytes - done, &wrote, nullptr) || wrote == 0) return false;
        done += wrote;
    }
    return true;
}

std::size_t bytesPerPixel(RestorePixelFormat format) {
    switch (format) {
        case RESTORE_PIXEL_FORMAT_BGR8:
        case RESTORE_PIXEL_FORMAT_RGB8: return 3u;
        case RESTORE_PIXEL_FORMAT_BGRA8:
        case RESTORE_PIXEL_FORMAT_RGBA8: return 4u;
        default: return 0u;
    }
}

bool checkedRegion(std::uint64_t offset, std::uint64_t bytes, std::uint64_t mapping_size) {
    return offset <= mapping_size && bytes <= mapping_size - offset;
}

bool imageSpan(std::uint32_t width,
               std::uint32_t height,
               std::uint64_t stride,
               std::size_t bpp,
               std::uint64_t& span) {
    if (width == 0 || height == 0 || bpp == 0) return false;
    if (width > std::numeric_limits<std::uint64_t>::max() / bpp) return false;
    const std::uint64_t row = static_cast<std::uint64_t>(width) * bpp;
    if (stride < row) return false;
    if (height == 1) { span = row; return true; }
    const std::uint64_t rows_before_last = static_cast<std::uint64_t>(height - 1);
    if (stride != 0 && rows_before_last > (std::numeric_limits<std::uint64_t>::max() - row) / stride) return false;
    span = rows_before_last * stride + row;
    return true;
}

RestoreBackend parseBackend(const std::wstring& value, bool& ok) {
    ok = true;
    if (value == L"auto") return RESTORE_BACKEND_AUTO;
    if (value == L"cpu") return RESTORE_BACKEND_CPU;
    if (value == L"gpu" || value == L"opencl") return RESTORE_BACKEND_GPU_OPENCL;
    ok = false;
    return RESTORE_BACKEND_AUTO;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    std::wstring pipe_name;
    RestoreBackend backend = RESTORE_BACKEND_AUTO;
    fs::path cascade_root = fs::absolute(fs::path(argv[0])).parent_path() / L"haarcascades";

    for (int i = 1; i < argc; ++i) {
        const std::wstring key = argv[i];
        if (key == L"--pipe" && i + 1 < argc) pipe_name = argv[++i];
        else if (key == L"--backend" && i + 1 < argc) {
            bool ok = false;
            backend = parseBackend(argv[++i], ok);
            if (!ok) { std::wcerr << L"Unknown backend\n"; return 2; }
        } else if (key == L"--cascade-root" && i + 1 < argc) {
            cascade_root = fs::path(argv[++i]);
        } else {
            std::wcerr << L"Usage: RestoreCppWorker --pipe <name> [--backend auto|cpu|gpu] [--cascade-root <dir>]\n";
            return 2;
        }
    }
    if (pipe_name.empty()) {
        std::wcerr << L"--pipe is required\n";
        return 2;
    }
    if (pipe_name.rfind(L"\\\\.\\pipe\\", 0) != 0) pipe_name = L"\\\\.\\pipe\\" + pipe_name;

    RestoreContextConfig config;
    restore_context_config_init(&config);
    config.backend = backend;
    const std::string cascade_utf8 = widePathUtf8(cascade_root);
    config.cascade_root_utf8 = cascade_utf8.c_str();
    RestoreContextCreateResult create_result;
    restore_context_create_result_init(&create_result);
    RestoreContext* context = nullptr;
    if (restore_context_create(&config, &create_result, &context) != RESTORE_STATUS_OK || !context) {
        std::cerr << "Restore worker context creation failed: " << create_result.error_message << '\n';
        return 3;
    }

    HANDLE pipe = CreateNamedPipeW(pipe_name.c_str(),
                                   PIPE_ACCESS_DUPLEX,
                                   PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT,
                                   1,
                                   sizeof(RestoreWorkerResponse),
                                   sizeof(RestoreWorkerRequest),
                                   0,
                                   nullptr);
    if (pipe == INVALID_HANDLE_VALUE) {
        restore_context_destroy(context);
        std::cerr << "CreateNamedPipeW failed: " << GetLastError() << '\n';
        return 4;
    }

    const BOOL connected = ConnectNamedPipe(pipe, nullptr) ? TRUE : (GetLastError() == ERROR_PIPE_CONNECTED);
    if (!connected) {
        CloseHandle(pipe);
        restore_context_destroy(context);
        return 5;
    }

    bool running = true;
    while (running) {
        RestoreWorkerRequest req{};
        if (!readExact(pipe, &req, sizeof(req))) break;
        RestoreWorkerResponse response = makeResponse(RESTORE_STATUS_OK);
        if (req.struct_size != sizeof(req) || req.protocol_version != RESTORE_WORKER_PROTOCOL_VERSION) {
            response = makeResponse(RESTORE_STATUS_UNSUPPORTED_ABI, "unsupported worker protocol request");
        } else if (req.operation == RESTORE_WORKER_SHUTDOWN) {
            running = false;
        } else if (req.operation == RESTORE_WORKER_TRIM_CACHES) {
            response.status = restore_context_trim_caches(context);
            if (response.status != RESTORE_STATUS_OK) copyText(response.error_message, sizeof(response.error_message), "cache trim failed");
        } else if (req.operation != RESTORE_WORKER_PROCESS) {
            response = makeResponse(RESTORE_STATUS_INVALID_ARGUMENT, "unknown worker operation");
        } else {
            const std::size_t bpp = bytesPerPixel(req.pixel_format);
            std::uint64_t input_span = 0, output_span = 0;
            const bool valid_geometry = imageSpan(req.width, req.height, req.input_stride_bytes, bpp, input_span) &&
                                        imageSpan(req.width, req.height, req.output_stride_bytes, bpp, output_span);
            const bool valid_regions = valid_geometry &&
                                       checkedRegion(req.input_offset, input_span, req.mapping_size) &&
                                       checkedRegion(req.output_offset, output_span, req.mapping_size) &&
                                       checkedRegion(req.jpeg_app_offset, req.jpeg_app_size, req.mapping_size);
            if (!valid_regions || req.mapping_name_utf8[0] == '\0') {
                response = makeResponse(RESTORE_STATUS_INVALID_ARGUMENT, "invalid shared-memory layout");
            } else {
                const std::wstring mapping_name = utf8ToWide(req.mapping_name_utf8);
                HANDLE mapping = mapping_name.empty() ? nullptr : OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, mapping_name.c_str());
                if (!mapping) {
                    response = makeResponse(RESTORE_STATUS_PROCESSING_ERROR, "failed to open shared-memory mapping");
                } else {
                    void* base = MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, static_cast<SIZE_T>(req.mapping_size));
                    if (!base) {
                        response = makeResponse(RESTORE_STATUS_PROCESSING_ERROR, "failed to map shared-memory view");
                    } else {
                        auto* bytes = static_cast<std::uint8_t*>(base);
                        RestoreProcessRequest process;
                        restore_process_request_init(&process);
                        process.input.data = bytes + req.input_offset;
                        process.input.stride_bytes = static_cast<std::size_t>(req.input_stride_bytes);
                        process.input.width = req.width;
                        process.input.height = req.height;
                        process.input.format = req.pixel_format;
                        process.output.data = bytes + req.output_offset;
                        process.output.stride_bytes = static_cast<std::size_t>(req.output_stride_bytes);
                        process.output.width = req.width;
                        process.output.height = req.height;
                        process.output.format = req.pixel_format;
                        if (req.jpeg_app_size) {
                            process.jpeg_app_segments = bytes + req.jpeg_app_offset;
                            process.jpeg_app_segments_size = static_cast<std::size_t>(req.jpeg_app_size);
                        }
                        RestoreProcessResult result;
                        restore_process_result_init(&result);
                        response.status = restore_context_process(context, &process, &result);
                        response.total_ms = result.total_ms;
                        copyText(response.mode, sizeof(response.mode), result.mode);
                        copyText(response.repair_route, sizeof(response.repair_route), result.repair_route);
                        copyText(response.error_message, sizeof(response.error_message), result.error_message);
                        UnmapViewOfFile(base);
                    }
                    CloseHandle(mapping);
                }
            }
        }
        if (!writeExact(pipe, &response, sizeof(response))) break;
    }

    FlushFileBuffers(pipe);
    DisconnectNamedPipe(pipe);
    CloseHandle(pipe);
    restore_context_destroy(context);
    return 0;
}
