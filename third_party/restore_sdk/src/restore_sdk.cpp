#include "restore_sdk.h"

#include "restore_pipeline.h"

#include <opencv2/core.hpp>
#include <opencv2/core/ocl.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <stdexcept>
#include <string>

struct RestoreContext {
    restore::ProductionSettings settings;
    std::string backend_used;
    std::string device_name;
    RestoreStageCallback stage_callback = nullptr;
    void* stage_user = nullptr;
    std::atomic<bool> cancel_requested{false};
    uint64_t retained_cache_budget_bytes = 0;
    std::filesystem::path temporary_resource_root;
    std::mutex process_mutex;
};

namespace {

constexpr std::size_t kDefaultRetainedCacheBudget = std::size_t(256) * 1024u * 1024u;
constexpr const char* kCancelledSentinel = "__restore_sdk_cancelled__";
constexpr const char* kFaceCascadeName = "haarcascade_frontalface_alt2.xml";
constexpr const char* kEyeCascadeName = "haarcascade_eye.xml";
std::atomic<uint64_t> g_resource_sequence{0};

restore::Backend toBackend(RestoreBackend backend, bool& ok) {
    ok = true;
    switch (backend) {
        case RESTORE_BACKEND_AUTO: return restore::Backend::Auto;
        case RESTORE_BACKEND_CPU: return restore::Backend::CPU;
        case RESTORE_BACKEND_GPU_OPENCL: return restore::Backend::GPUOpenCL;
        default: ok = false; return restore::Backend::Auto;
    }
}

std::size_t bytesPerPixel(RestorePixelFormat format) {
    switch (format) {
        case RESTORE_PIXEL_FORMAT_BGR8:
        case RESTORE_PIXEL_FORMAT_RGB8:
            return 3u;
        case RESTORE_PIXEL_FORMAT_BGRA8:
        case RESTORE_PIXEL_FORMAT_RGBA8:
            return 4u;
        default:
            return 0u;
    }
}

bool applyBackendCacheBudget(uint64_t requested_bytes) noexcept {
    try {
        if (!cv::ocl::useOpenCL()) return true;
        cv::MatAllocator* allocator = cv::ocl::getOpenCLAllocator();
        if (!allocator) return true;
        cv::BufferPoolController* pool = allocator->getBufferPoolController();
        if (!pool) return true;
        const uint64_t selected = requested_bytes == 0
            ? static_cast<uint64_t>(kDefaultRetainedCacheBudget)
            : requested_bytes;
        const uint64_t max_size_t = static_cast<uint64_t>(std::numeric_limits<std::size_t>::max());
        pool->setMaxReservedSize(static_cast<std::size_t>(std::min(selected, max_size_t)));
        return true;
    } catch (...) {
        return false;
    }
}

void copyText(char* dst, std::size_t capacity, const std::string& text) {
    if (!dst || capacity == 0) return;
    const std::size_t n = std::min(capacity - 1, text.size());
    if (n != 0) std::memcpy(dst, text.data(), n);
    dst[n] = '\0';
}

void copyText(char* dst, std::size_t capacity, const char* text) {
    copyText(dst, capacity, text ? std::string(text) : std::string());
}

template <typename T>
bool validV1Input(const T* value) {
    return value && value->struct_version == RESTORE_SDK_STRUCT_VERSION_1 && value->struct_size >= sizeof(T);
}

template <typename T>
void publishResult(T* target, const T& value) {
    if (!target || target->struct_size < sizeof(uint32_t) * 2u) return;
    const std::size_t capacity = target->struct_size;
    std::memcpy(target, &value, std::min(capacity, sizeof(T)));
}

RestoreContextCreateResult makeCreateResult(RestoreStatus status,
                                             const std::string& backend,
                                             const std::string& device,
                                             const std::string& error) {
    RestoreContextCreateResult out{};
    out.struct_size = sizeof(out);
    out.struct_version = RESTORE_SDK_STRUCT_VERSION_1;
    out.status = status;
    copyText(out.backend_used, sizeof(out.backend_used), backend);
    copyText(out.device_name, sizeof(out.device_name), device);
    copyText(out.error_message, sizeof(out.error_message), error);
    return out;
}

RestoreProcessResult makeProcessResult(RestoreStatus status,
                                       const restore::ProcessStats* stats,
                                       const restore::ProductionDiagnostics* diagnostics,
                                       const std::string& error) {
    RestoreProcessResult out{};
    out.struct_size = sizeof(out);
    out.struct_version = RESTORE_SDK_STRUCT_VERSION_1;
    out.status = status;
    if (stats) {
        out.total_ms = stats->total_ms;
        if (stats->opencl_used) out.flags |= RESTORE_RESULT_OPENCL_USED;
        if (stats->exact_skin_active) out.flags |= RESTORE_RESULT_EXACT_SKIN_ACTIVE;
        if (stats->skin_active) out.flags |= RESTORE_RESULT_SKIN_ACTIVE;
        if (stats->scene_mode != "none") out.flags |= RESTORE_RESULT_SCENE_ACTIVE;
        if (stats->workload_scheduler_applied) out.flags |= RESTORE_RESULT_WORKLOAD_SCHEDULER_APPLIED;
        copyText(out.mode, sizeof(out.mode), stats->mode);
        copyText(out.backend_used, sizeof(out.backend_used), stats->backend_used);
        copyText(out.device_name, sizeof(out.device_name), stats->device_name);
    }
    if (diagnostics) copyText(out.repair_route, sizeof(out.repair_route), diagnostics->repair_control.route);
    copyText(out.error_message, sizeof(out.error_message), error);
    return out;
}

void cleanupTemporaryResources(RestoreContext& context) noexcept {
    if (context.temporary_resource_root.empty()) return;
    std::error_code ec;
    std::filesystem::remove_all(context.temporary_resource_root, ec);
    context.temporary_resource_root.clear();
}

bool writeResourceFile(const std::filesystem::path& path, const uint8_t* data, std::size_t size) {
    if (!data || size == 0) return false;
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
    return static_cast<bool>(out);
}

RestoreStatus configureCascadeResources(const RestoreContextConfig& config,
                                        RestoreContext& context,
                                        std::string& error) {
    const bool has_path = config.cascade_root_utf8 && config.cascade_root_utf8[0] != '\0';
    const bool face_declared = config.face_cascade_xml != nullptr || config.face_cascade_xml_size != 0;
    const bool eye_declared = config.eye_cascade_xml != nullptr || config.eye_cascade_xml_size != 0;
    if (has_path && (face_declared || eye_declared)) {
        error = "provide either cascade_root_utf8 or embedded cascade XML blobs, not both";
        return RESTORE_STATUS_INVALID_ARGUMENT;
    }
    if (face_declared != eye_declared) {
        error = "both face and eye cascade resources are required";
        return RESTORE_STATUS_INVALID_ARGUMENT;
    }
    if (!has_path && !face_declared) {
        error = "Skin resources are required: provide cascade_root_utf8 or both cascade XML blobs";
        return RESTORE_STATUS_INVALID_ARGUMENT;
    }

    if (has_path) {
        const std::filesystem::path root = std::filesystem::u8path(config.cascade_root_utf8);
        std::error_code ec;
        const bool face_ok = std::filesystem::is_regular_file(root / kFaceCascadeName, ec) && !ec;
        ec.clear();
        const bool eye_ok = std::filesystem::is_regular_file(root / kEyeCascadeName, ec) && !ec;
        if (!face_ok || !eye_ok) {
            error = "cascade_root_utf8 does not contain both required Haar cascade XML files";
            return RESTORE_STATUS_INVALID_ARGUMENT;
        }
        context.settings.cascade_root = root;
        return RESTORE_STATUS_OK;
    }

    if (!config.face_cascade_xml || config.face_cascade_xml_size == 0 ||
        !config.eye_cascade_xml || config.eye_cascade_xml_size == 0) {
        error = "embedded cascade resource pointer/size pair is incomplete";
        return RESTORE_STATUS_INVALID_ARGUMENT;
    }

    try {
        std::error_code ec;
        const auto base = std::filesystem::temp_directory_path() / "RestoreCpp" / "sdk_resources";
        std::filesystem::create_directories(base, ec);
        if (ec) {
            error = "failed to create Restore SDK temporary resource directory: " + ec.message();
            return RESTORE_STATUS_INTERNAL_ERROR;
        }
        const auto tick = static_cast<unsigned long long>(
            std::chrono::steady_clock::now().time_since_epoch().count());
        const auto seq = static_cast<unsigned long long>(g_resource_sequence.fetch_add(1, std::memory_order_relaxed));
        const auto root = base / ("ctx_" + std::to_string(tick) + "_" + std::to_string(seq));
        std::filesystem::create_directory(root, ec);
        if (ec) {
            error = "failed to create Restore SDK private resource directory: " + ec.message();
            return RESTORE_STATUS_INTERNAL_ERROR;
        }
        context.temporary_resource_root = root;
        if (!writeResourceFile(root / kFaceCascadeName, config.face_cascade_xml, config.face_cascade_xml_size) ||
            !writeResourceFile(root / kEyeCascadeName, config.eye_cascade_xml, config.eye_cascade_xml_size)) {
            cleanupTemporaryResources(context);
            error = "failed to materialize embedded Haar cascade resources";
            return RESTORE_STATUS_INTERNAL_ERROR;
        }
        context.settings.cascade_root = root;
        return RESTORE_STATUS_OK;
    } catch (const std::exception& e) {
        cleanupTemporaryResources(context);
        error = e.what();
        return RESTORE_STATUS_INTERNAL_ERROR;
    }
}

RestoreStatus validateImageRequest(const RestoreProcessRequest* request, std::string& error) {
    if (!validV1Input(request) || !validV1Input(&request->input) || !validV1Input(&request->output)) {
        error = "unsupported or incomplete ABI v1 process request";
        return RESTORE_STATUS_UNSUPPORTED_ABI;
    }
    const std::size_t bpp = bytesPerPixel(request->input.format);
    if (bpp == 0u || bytesPerPixel(request->output.format) == 0u) {
        error = "unsupported pixel format";
        return RESTORE_STATUS_UNSUPPORTED_FORMAT;
    }
    if (request->input.format != request->output.format) {
        error = "ABI v1 requires matching input and output pixel formats";
        return RESTORE_STATUS_UNSUPPORTED_FORMAT;
    }
    if (!request->input.data || !request->output.data || request->input.width == 0 || request->input.height == 0) {
        error = "input/output buffers and non-zero dimensions are required";
        return RESTORE_STATUS_INVALID_ARGUMENT;
    }
    if (request->input.width != request->output.width || request->input.height != request->output.height) {
        error = "output dimensions must equal input dimensions";
        return RESTORE_STATUS_INVALID_ARGUMENT;
    }
    if (request->input.width > static_cast<uint32_t>(std::numeric_limits<int>::max()) ||
        request->input.height > static_cast<uint32_t>(std::numeric_limits<int>::max())) {
        error = "image dimensions exceed the native engine limit";
        return RESTORE_STATUS_INVALID_ARGUMENT;
    }
    if (request->input.width > std::numeric_limits<std::size_t>::max() / bpp) {
        error = "image row byte count overflow";
        return RESTORE_STATUS_INVALID_ARGUMENT;
    }
    const std::size_t row_bytes = static_cast<std::size_t>(request->input.width) * bpp;
    if (request->input.stride_bytes < row_bytes || request->output.stride_bytes < row_bytes) {
        error = "row stride is smaller than the declared pixel row width";
        return RESTORE_STATUS_INVALID_ARGUMENT;
    }
    if (request->jpeg_app_segments_size != 0 && request->jpeg_app_segments == nullptr) {
        error = "jpeg_app_segments_size is non-zero but pointer is null";
        return RESTORE_STATUS_INVALID_ARGUMENT;
    }
    return RESTORE_STATUS_OK;
}

cv::Mat makeBgrInput(const RestoreProcessRequest& request) {
    const int width = static_cast<int>(request.input.width);
    const int height = static_cast<int>(request.input.height);
    if (request.input.format == RESTORE_PIXEL_FORMAT_BGR8) {
        return cv::Mat(height, width, CV_8UC3,
                       const_cast<uint8_t*>(request.input.data), request.input.stride_bytes);
    }

    cv::Mat bgr(height, width, CV_8UC3);
    for (int y = 0; y < height; ++y) {
        const uint8_t* src = request.input.data + static_cast<std::size_t>(y) * request.input.stride_bytes;
        cv::Vec3b* dst = bgr.ptr<cv::Vec3b>(y);
        for (int x = 0; x < width; ++x) {
            if (request.input.format == RESTORE_PIXEL_FORMAT_RGB8) {
                const uint8_t* p = src + static_cast<std::size_t>(x) * 3u;
                dst[x] = cv::Vec3b(p[2], p[1], p[0]);
            } else if (request.input.format == RESTORE_PIXEL_FORMAT_BGRA8) {
                const uint8_t* p = src + static_cast<std::size_t>(x) * 4u;
                dst[x] = cv::Vec3b(p[0], p[1], p[2]);
            } else {
                const uint8_t* p = src + static_cast<std::size_t>(x) * 4u;
                dst[x] = cv::Vec3b(p[2], p[1], p[0]);
            }
        }
    }
    return bgr;
}

void writeSdkOutput(const RestoreProcessRequest& request, const cv::Mat& bgr) {
    const int width = bgr.cols;
    const int height = bgr.rows;
    const RestorePixelFormat format = request.input.format;
    const std::size_t bpp = bytesPerPixel(format);
    const std::size_t row_bytes = static_cast<std::size_t>(width) * bpp;

    if (format == RESTORE_PIXEL_FORMAT_BGR8) {
        for (int y = 0; y < height; ++y) {
            std::memcpy(request.output.data + static_cast<std::size_t>(y) * request.output.stride_bytes,
                        bgr.ptr<uint8_t>(y), row_bytes);
        }
        return;
    }

    for (int y = 0; y < height; ++y) {
        const cv::Vec3b* src_bgr = bgr.ptr<cv::Vec3b>(y);
        const uint8_t* src_original = request.input.data + static_cast<std::size_t>(y) * request.input.stride_bytes;
        uint8_t* dst = request.output.data + static_cast<std::size_t>(y) * request.output.stride_bytes;
        for (int x = 0; x < width; ++x) {
            const cv::Vec3b pixel = src_bgr[x];
            if (format == RESTORE_PIXEL_FORMAT_RGB8) {
                uint8_t* p = dst + static_cast<std::size_t>(x) * 3u;
                p[0] = pixel[2]; p[1] = pixel[1]; p[2] = pixel[0];
            } else if (format == RESTORE_PIXEL_FORMAT_BGRA8) {
                const uint8_t alpha = src_original[static_cast<std::size_t>(x) * 4u + 3u];
                uint8_t* p = dst + static_cast<std::size_t>(x) * 4u;
                p[0] = pixel[0]; p[1] = pixel[1]; p[2] = pixel[2]; p[3] = alpha;
            } else {
                const uint8_t alpha = src_original[static_cast<std::size_t>(x) * 4u + 3u];
                uint8_t* p = dst + static_cast<std::size_t>(x) * 4u;
                p[0] = pixel[2]; p[1] = pixel[1]; p[2] = pixel[0]; p[3] = alpha;
            }
        }
    }
}

} // namespace

extern "C" {

uint32_t restore_sdk_abi_major(void) { return RESTORE_SDK_ABI_MAJOR; }
uint32_t restore_sdk_abi_minor(void) { return RESTORE_SDK_ABI_MINOR; }

void restore_context_config_init(RestoreContextConfig* config) {
    if (!config) return;
    std::memset(config, 0, sizeof(*config));
    config->struct_size = sizeof(*config);
    config->struct_version = RESTORE_SDK_STRUCT_VERSION_1;
    config->backend = RESTORE_BACKEND_AUTO;
}

void restore_image_view_init(RestoreImageView* view) {
    if (!view) return;
    std::memset(view, 0, sizeof(*view));
    view->struct_size = sizeof(*view);
    view->struct_version = RESTORE_SDK_STRUCT_VERSION_1;
    view->format = RESTORE_PIXEL_FORMAT_BGR8;
}

void restore_mutable_image_view_init(RestoreMutableImageView* view) {
    if (!view) return;
    std::memset(view, 0, sizeof(*view));
    view->struct_size = sizeof(*view);
    view->struct_version = RESTORE_SDK_STRUCT_VERSION_1;
    view->format = RESTORE_PIXEL_FORMAT_BGR8;
}

void restore_process_request_init(RestoreProcessRequest* request) {
    if (!request) return;
    std::memset(request, 0, sizeof(*request));
    request->struct_size = sizeof(*request);
    request->struct_version = RESTORE_SDK_STRUCT_VERSION_1;
    restore_image_view_init(&request->input);
    restore_mutable_image_view_init(&request->output);
}

void restore_context_create_result_init(RestoreContextCreateResult* result) {
    if (!result) return;
    std::memset(result, 0, sizeof(*result));
    result->struct_size = sizeof(*result);
    result->struct_version = RESTORE_SDK_STRUCT_VERSION_1;
}

void restore_process_result_init(RestoreProcessResult* result) {
    if (!result) return;
    std::memset(result, 0, sizeof(*result));
    result->struct_size = sizeof(*result);
    result->struct_version = RESTORE_SDK_STRUCT_VERSION_1;
}

RestoreStatus restore_context_create(const RestoreContextConfig* config,
                                     RestoreContextCreateResult* result,
                                     RestoreContext** out_context) {
    if (!out_context) {
        publishResult(result, makeCreateResult(RESTORE_STATUS_INVALID_ARGUMENT, {}, {}, "out_context is null"));
        return RESTORE_STATUS_INVALID_ARGUMENT;
    }
    *out_context = nullptr;
    if (!validV1Input(config)) {
        publishResult(result, makeCreateResult(RESTORE_STATUS_UNSUPPORTED_ABI, {}, {}, "unsupported or incomplete ABI v1 context config"));
        return RESTORE_STATUS_UNSUPPORTED_ABI;
    }
    bool backend_ok = false;
    const restore::Backend backend = toBackend(config->backend, backend_ok);
    if (!backend_ok) {
        publishResult(result, makeCreateResult(RESTORE_STATUS_INVALID_ARGUMENT, {}, {}, "unknown backend value"));
        return RESTORE_STATUS_INVALID_ARGUMENT;
    }

    try {
        std::unique_ptr<RestoreContext> context(new RestoreContext());
        context->settings.backend = backend;
        std::string error;
        const RestoreStatus resource_status = configureCascadeResources(*config, *context, error);
        if (resource_status != RESTORE_STATUS_OK) {
            publishResult(result, makeCreateResult(resource_status, {}, {}, error));
            return resource_status;
        }
        context->stage_callback = config->stage_callback;
        context->stage_user = config->stage_user;

        if (!restore::configureBackend(backend, context->backend_used, context->device_name, error)) {
            publishResult(result, makeCreateResult(RESTORE_STATUS_BACKEND_ERROR, context->backend_used, context->device_name, error));
            cleanupTemporaryResources(*context);
            return RESTORE_STATUS_BACKEND_ERROR;
        }
        *out_context = context.release();
        publishResult(result, makeCreateResult(RESTORE_STATUS_OK, (*out_context)->backend_used, (*out_context)->device_name, {}));
        return RESTORE_STATUS_OK;
    } catch (const std::exception& e) {
        publishResult(result, makeCreateResult(RESTORE_STATUS_INTERNAL_ERROR, {}, {}, e.what()));
        return RESTORE_STATUS_INTERNAL_ERROR;
    } catch (...) {
        publishResult(result, makeCreateResult(RESTORE_STATUS_INTERNAL_ERROR, {}, {}, "unknown context creation failure"));
        return RESTORE_STATUS_INTERNAL_ERROR;
    }
}

void restore_context_destroy(RestoreContext* context) {
    if (!context) return;
    context->cancel_requested.store(true, std::memory_order_release);
    std::unique_lock<std::mutex> lock(context->process_mutex);
    restore::releaseBackendCaches();
    cleanupTemporaryResources(*context);
    lock.unlock();
    delete context;
}

RestoreStatus restore_context_process(RestoreContext* context,
                                      const RestoreProcessRequest* request,
                                      RestoreProcessResult* result) {
    if (!context) {
        publishResult(result, makeProcessResult(RESTORE_STATUS_INVALID_ARGUMENT, nullptr, nullptr, "context is null"));
        return RESTORE_STATUS_INVALID_ARGUMENT;
    }
    std::string validation_error;
    const RestoreStatus validation = validateImageRequest(request, validation_error);
    if (validation != RESTORE_STATUS_OK) {
        publishResult(result, makeProcessResult(validation, nullptr, nullptr, validation_error));
        return validation;
    }

    std::unique_lock<std::mutex> lock(context->process_mutex, std::try_to_lock);
    if (!lock.owns_lock()) {
        publishResult(result, makeProcessResult(RESTORE_STATUS_BUSY, nullptr, nullptr, "context already has an in-flight image"));
        return RESTORE_STATUS_BUSY;
    }
    context->cancel_requested.store(false, std::memory_order_release);

    try {
        cv::Mat input = makeBgrInput(*request);

        restore::SourceMetadata metadata;
        metadata.original_depth = 8;
        metadata.channels = 3;
        metadata.orientation = 1;
        if (request->jpeg_app_segments_size != 0) {
            metadata.jpeg_app_segments.assign(request->jpeg_app_segments,
                                              request->jpeg_app_segments + request->jpeg_app_segments_size);
        }

        restore::ProductionSettings settings = context->settings;
        RestoreStageCallback callback = context->stage_callback;
        void* callback_user = context->stage_user;
        settings.stage_callback = [context, callback, callback_user](const char* stage) {
            if (context->cancel_requested.load(std::memory_order_acquire)) {
                throw std::runtime_error(kCancelledSentinel);
            }
            if (callback) {
                try {
                    callback(callback_user, stage ? stage : "");
                } catch (...) {
                    // Public progress callbacks are observational and must never alter image math.
                }
            }
            if (context->cancel_requested.load(std::memory_order_acquire)) {
                throw std::runtime_error(kCancelledSentinel);
            }
        };

        restore::ProcessStats stats;
        stats.backend_used = context->backend_used;
        stats.device_name = context->device_name;
        restore::ProductionDiagnostics diagnostics;
        std::string error;
        cv::Mat output = restore::processProductionImage(input, metadata, settings, stats, diagnostics, error);
        (void)applyBackendCacheBudget(context->retained_cache_budget_bytes);

        if (output.empty()) {
            if (context->cancel_requested.exchange(false, std::memory_order_acq_rel) || error == kCancelledSentinel) {
                publishResult(result, makeProcessResult(RESTORE_STATUS_CANCELLED, &stats, &diagnostics, "cancelled"));
                return RESTORE_STATUS_CANCELLED;
            }
            publishResult(result, makeProcessResult(RESTORE_STATUS_PROCESSING_ERROR, &stats, &diagnostics, error));
            return RESTORE_STATUS_PROCESSING_ERROR;
        }
        if (output.type() != CV_8UC3 || output.cols != input.cols || output.rows != input.rows) {
            context->cancel_requested.store(false, std::memory_order_release);
            publishResult(result, makeProcessResult(RESTORE_STATUS_INTERNAL_ERROR, &stats, &diagnostics,
                                                    "native engine returned an unexpected output layout"));
            return RESTORE_STATUS_INTERNAL_ERROR;
        }

        // Cancellation remains atomic until the final commit. A cancelled call never exposes a
        // partially committed output image as success.
        if (context->cancel_requested.exchange(false, std::memory_order_acq_rel)) {
            publishResult(result, makeProcessResult(RESTORE_STATUS_CANCELLED, &stats, &diagnostics, "cancelled"));
            return RESTORE_STATUS_CANCELLED;
        }
        writeSdkOutput(*request, output);
        publishResult(result, makeProcessResult(RESTORE_STATUS_OK, &stats, &diagnostics, {}));
        return RESTORE_STATUS_OK;
    } catch (const cv::Exception& e) {
        const bool cancelled = context->cancel_requested.exchange(false, std::memory_order_acq_rel);
        (void)applyBackendCacheBudget(context->retained_cache_budget_bytes);
        if (cancelled) {
            publishResult(result, makeProcessResult(RESTORE_STATUS_CANCELLED, nullptr, nullptr, "cancelled"));
            return RESTORE_STATUS_CANCELLED;
        }
        publishResult(result, makeProcessResult(RESTORE_STATUS_PROCESSING_ERROR, nullptr, nullptr, e.what()));
        return RESTORE_STATUS_PROCESSING_ERROR;
    } catch (const std::exception& e) {
        const bool cancelled = context->cancel_requested.exchange(false, std::memory_order_acq_rel);
        (void)applyBackendCacheBudget(context->retained_cache_budget_bytes);
        if (cancelled || std::string(e.what()) == kCancelledSentinel) {
            publishResult(result, makeProcessResult(RESTORE_STATUS_CANCELLED, nullptr, nullptr, "cancelled"));
            return RESTORE_STATUS_CANCELLED;
        }
        publishResult(result, makeProcessResult(RESTORE_STATUS_INTERNAL_ERROR, nullptr, nullptr, e.what()));
        return RESTORE_STATUS_INTERNAL_ERROR;
    } catch (...) {
        const bool cancelled = context->cancel_requested.exchange(false, std::memory_order_acq_rel);
        (void)applyBackendCacheBudget(context->retained_cache_budget_bytes);
        if (cancelled) {
            publishResult(result, makeProcessResult(RESTORE_STATUS_CANCELLED, nullptr, nullptr, "cancelled"));
            return RESTORE_STATUS_CANCELLED;
        }
        publishResult(result, makeProcessResult(RESTORE_STATUS_INTERNAL_ERROR, nullptr, nullptr, "unknown processing failure"));
        return RESTORE_STATUS_INTERNAL_ERROR;
    }
}

RestoreStatus restore_context_cancel(RestoreContext* context) {
    if (!context) return RESTORE_STATUS_INVALID_ARGUMENT;
    context->cancel_requested.store(true, std::memory_order_release);
    return RESTORE_STATUS_OK;
}

RestoreStatus restore_context_set_memory_budget(RestoreContext* context,
                                                uint64_t retained_cache_budget_bytes) {
    if (!context) return RESTORE_STATUS_INVALID_ARGUMENT;
    std::unique_lock<std::mutex> lock(context->process_mutex, std::try_to_lock);
    if (!lock.owns_lock()) return RESTORE_STATUS_BUSY;
    context->retained_cache_budget_bytes = retained_cache_budget_bytes;
    return applyBackendCacheBudget(retained_cache_budget_bytes)
        ? RESTORE_STATUS_OK
        : RESTORE_STATUS_INTERNAL_ERROR;
}

RestoreStatus restore_context_trim_caches(RestoreContext* context) {
    if (!context) return RESTORE_STATUS_INVALID_ARGUMENT;
    std::unique_lock<std::mutex> lock(context->process_mutex, std::try_to_lock);
    if (!lock.owns_lock()) return RESTORE_STATUS_BUSY;
    restore::releaseBackendCaches();
    return RESTORE_STATUS_OK;
}

} // extern "C"
