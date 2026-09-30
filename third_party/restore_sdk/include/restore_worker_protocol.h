#ifndef RESTORE_WORKER_PROTOCOL_H
#define RESTORE_WORKER_PROTOCOL_H

#include <stdint.h>

#define RESTORE_WORKER_PROTOCOL_VERSION 1u
#define RESTORE_WORKER_MAPPING_NAME_CAPACITY 128u

typedef int32_t RestoreWorkerOperation;
enum {
    RESTORE_WORKER_PROCESS = 1,
    RESTORE_WORKER_TRIM_CACHES = 2,
    RESTORE_WORKER_SHUTDOWN = 3
};

typedef struct RestoreWorkerRequest {
    uint32_t struct_size;
    uint32_t protocol_version;
    RestoreWorkerOperation operation;
    int32_t pixel_format;
    uint32_t width;
    uint32_t height;
    uint64_t input_stride_bytes;
    uint64_t output_stride_bytes;
    uint64_t input_offset;
    uint64_t output_offset;
    uint64_t jpeg_app_offset;
    uint64_t jpeg_app_size;
    uint64_t mapping_size;
    char mapping_name_utf8[RESTORE_WORKER_MAPPING_NAME_CAPACITY];
} RestoreWorkerRequest;

typedef struct RestoreWorkerResponse {
    uint32_t struct_size;
    uint32_t protocol_version;
    int32_t status;
    uint32_t reserved0;
    double total_ms;
    char mode[128];
    char repair_route[32];
    char error_message[256];
} RestoreWorkerResponse;

#endif /* RESTORE_WORKER_PROTOCOL_H */
