/*
 * Copyright 2026 The Jidō Renga Authors
 * SPDX-License-Identifier: MIT
 */
#ifndef CROCUS_HAIKU_WINSYS_H
#define CROCUS_HAIKU_WINSYS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct intel_device_info;

bool crocus_haiku_get_device_info(int fd, struct intel_device_info *devinfo);
uint64_t crocus_haiku_client_memory_limit(int fd);
uint32_t crocus_haiku_create_context(int fd);
void crocus_haiku_destroy_context(int fd, uint32_t context);
bool crocus_haiku_create_bo(int fd, uint64_t size, uint32_t *handle,
                           uint64_t *actual_size, uint32_t *gpu_address);
void *crocus_haiku_map_bo(int fd, uint32_t handle, uint64_t *size);
bool crocus_haiku_close_bo(int fd, uint32_t handle);
bool crocus_haiku_submit(int fd, uint32_t context, uint32_t batch_handle,
                         const void *batch_data, uint32_t batch_length,
                         const uint32_t *handles, const uint64_t *object_flags,
                         uint32_t handle_count, uint64_t *fence);
int crocus_haiku_wait_fence(int fd, uint64_t fence, int64_t timeout_ns);
void crocus_haiku_drain_queue(int fd);
bool crocus_haiku_wait_latest(int fd);
void crocus_haiku_dump_queue_info(int fd);
bool crocus_haiku_debug_enabled(void);
uint64_t crocus_haiku_timestamp(void);

#ifdef __cplusplus
}
#endif

#endif
