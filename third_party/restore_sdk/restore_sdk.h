#ifndef RESTORE_SDK_H
#define RESTORE_SDK_H

#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32) && defined(RESTORE_SDK_SHARED)
#  if defined(RESTORE_SDK_IMPLEMENTATION)
#    define RESTORE_SDK_API __declspec(dllexport)
#  else
#    define RESTORE_SDK_API __declspec(dllimport)
#  endif
#else
#  define RESTORE_SDK_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define RESTORE_SDK_ABI_MAJOR 1u
#define RESTORE_SDK_ABI_MINOR 1u
#define RESTORE_SDK_STRUCT_VERSION_1 1u

typedef struct RestoreContext RestoreContext;
typedef int32_t RestoreStatus;
enum {
    RESTORE_STATUS_OK = 0,
    RESTORE_STATUS_INVALID_ARGUMENT = 1,
    RESTORE_STATUS_UNSUPPORTED_ABI = 2,
    RESTORE_STATUS_UNSUPPORTED_FORMAT = 3,
    RESTORE_STATUS_BACKEND_ERROR = 4,
    RESTORE_STATUS_PROCESSING_ERROR = 5,
    RESTORE_STATUS_BUSY = 6,
    RESTORE_STATUS_INTERNAL_ERROR = 7,
    RESTORE_STATUS_CANCELLED = 8
};

typedef int32_t RestoreBackend;
enum {
    RESTORE_BACKEND_AUTO = 0,
    RESTORE_BACKEND_CPU = 1,
    RESTORE_BACKEND_GPU_OPENCL = 2
};

typedef int32_t RestorePixelFormat;
enum {
    RESTORE_PIXEL_FORMAT_BGR8 = 1,
    RESTORE_PIXEL_FORMAT_RGB8 = 2,
    RESTORE_PIXEL_FORMAT_BGRA8 = 3,
    RESTORE_PIXEL_FORMAT_RGBA8 = 4
};

typedef uint32_t RestoreResultFlags;
enum {
    RESTORE_RESULT_OPENCL_USED = 1u << 0,
    RESTORE_RESULT_EXACT_SKIN_ACTIVE = 1u << 1,
    RESTORE_RESULT_SKIN_ACTIVE = 1u << 2,
    RESTORE_RESULT_SCENE_ACTIVE = 1u << 3,
    RESTORE_RESULT_WORKLOAD_SCHEDULER_APPLIED = 1u << 4
};

typedef void (*RestoreStageCallback)(void* user, const char* stage_utf8);

typedef struct RestoreContextConfig {
    uint32_t struct_size;
    uint32_t struct_version;
    RestoreBackend backend;
    uint32_t flags;
    const char* cascade_root_utf8;
    RestoreStageCallback stage_callback;
    void* stage_user;
    const uint8_t* face_cascade_xml;
    size_t face_cascade_xml_size;
    const uint8_t* eye_cascade_xml;
    size_t eye_cascade_xml_size;
} RestoreContextConfig;

typedef struct RestoreImageView {
    uint32_t struct_size;
    uint32_t struct_version;
    const uint8_t* data;
    size_t stride_bytes;
    uint32_t width;
    uint32_t height;
    RestorePixelFormat format;
    uint32_t reserved0;
    uint64_t reserved[2];
} RestoreImageView;

typedef struct RestoreMutableImageView {
    uint32_t struct_size;
    uint32_t struct_version;
    uint8_t* data;
    size_t stride_bytes;
    uint32_t width;
    uint32_t height;
    RestorePixelFormat format;
    uint32_t reserved0;
    uint64_t reserved[2];
} RestoreMutableImageView;

typedef struct RestoreProcessRequest {
    uint32_t struct_size;
    uint32_t struct_version;
    RestoreImageView input;
    RestoreMutableImageView output;
    const uint8_t* jpeg_app_segments;
    size_t jpeg_app_segments_size;
    uint64_t reserved[4];
} RestoreProcessRequest;

typedef struct RestoreContextCreateResult {
    uint32_t struct_size;
    uint32_t struct_version;
    RestoreStatus status;
    uint32_t reserved0;
    char backend_used[32];
    char device_name[160];
    char error_message[256];
} RestoreContextCreateResult;

typedef struct RestoreProcessResult {
    uint32_t struct_size;
    uint32_t struct_version;
    RestoreStatus status;
    RestoreResultFlags flags;
    double total_ms;
    char mode[128];
    char repair_route[32];
    char backend_used[32];
    char device_name[160];
    char error_message[256];
} RestoreProcessResult;

RESTORE_SDK_API uint32_t restore_sdk_abi_major(void);
RESTORE_SDK_API uint32_t restore_sdk_abi_minor(void);
RESTORE_SDK_API void restore_context_config_init(RestoreContextConfig* config);
RESTORE_SDK_API void restore_image_view_init(RestoreImageView* view);
RESTORE_SDK_API void restore_mutable_image_view_init(RestoreMutableImageView* view);
RESTORE_SDK_API void restore_process_request_init(RestoreProcessRequest* request);
RESTORE_SDK_API void restore_context_create_result_init(RestoreContextCreateResult* result);
RESTORE_SDK_API void restore_process_result_init(RestoreProcessResult* result);
RESTORE_SDK_API RestoreStatus restore_context_create(const RestoreContextConfig* config,
                                                     RestoreContextCreateResult* result,
                                                     RestoreContext** out_context);
RESTORE_SDK_API void restore_context_destroy(RestoreContext* context);
RESTORE_SDK_API RestoreStatus restore_context_process(RestoreContext* context,
                                                      const RestoreProcessRequest* request,
                                                      RestoreProcessResult* result);
RESTORE_SDK_API RestoreStatus restore_context_cancel(RestoreContext* context);
RESTORE_SDK_API RestoreStatus restore_context_set_memory_budget(RestoreContext* context,
                                                                uint64_t retained_cache_budget_bytes);
RESTORE_SDK_API RestoreStatus restore_context_trim_caches(RestoreContext* context);

#ifdef __cplusplus
}
#endif
#endif
