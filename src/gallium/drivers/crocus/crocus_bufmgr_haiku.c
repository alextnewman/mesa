/*
 * Copyright 2026 The Jidō Renga Authors
 * SPDX-License-Identifier: MIT
 */

#include "crocus_bufmgr.h"
#include "crocus_haiku_winsys.h"

#include "common/intel_clflush.h"
#include "drm-uapi/i915_drm.h"
#include "util/u_math.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct crocus_bufmgr {
   int fd;
   uint32_t refcount;
   uint32_t context;
};

static struct crocus_bo *
alloc_bo(struct crocus_bufmgr *bufmgr, const char *name, uint64_t size)
{
   struct crocus_bo *bo = calloc(1, sizeof(*bo));
   uint64_t actual_size;
   uint32_t gpu_address;
   if (!bo || !crocus_haiku_create_bo(bufmgr->fd, size, &bo->gem_handle,
                                      &actual_size, &gpu_address)) {
      free(bo);
      return NULL;
   }

   bo->size = actual_size;
   bo->bufmgr = bufmgr;
   bo->gtt_offset = gpu_address;
   bo->index = -1;
   bo->idle = true;
   bo->refcount = 1;
   bo->name = name;
   bo->tiling_mode = I915_TILING_NONE;
   bo->swizzle_mode = I915_BIT_6_SWIZZLE_NONE;
   bo->cache_coherent = true;
   list_inithead(&bo->head);
   list_inithead(&bo->exports);
   return bo;
}

struct crocus_bo *
crocus_bo_alloc(struct crocus_bufmgr *bufmgr, const char *name, uint64_t size)
{
   return alloc_bo(bufmgr, name, size);
}

struct crocus_bo *
crocus_bo_alloc_tiled(struct crocus_bufmgr *bufmgr, const char *name,
                      uint64_t size, uint32_t alignment, uint32_t tiling_mode,
                      uint32_t pitch, unsigned flags)
{
   (void)alignment;
   (void)flags;
   if (tiling_mode != I915_TILING_NONE && tiling_mode != I915_TILING_Y)
      return NULL;
   struct crocus_bo *bo = alloc_bo(bufmgr, name, size);
   if (bo) {
      bo->tiling_mode = tiling_mode;
      bo->stride = pitch;
   }
   return bo;
}

struct crocus_bo *
crocus_bo_create_userptr(struct crocus_bufmgr *bufmgr, const char *name,
                         void *ptr, size_t size)
{
   (void)bufmgr;
   (void)name;
   (void)ptr;
   (void)size;
   return NULL;
}

void
__crocus_bo_unreference(struct crocus_bo *bo)
{
   if (!bo)
      return;
   crocus_haiku_close_bo(bo->bufmgr->fd, bo->gem_handle);
   free(bo);
}

void *
crocus_bo_map(struct pipe_debug_callback *dbg, struct crocus_bo *bo,
              unsigned flags)
{
   (void)dbg;
   if (bo->haiku_fence != 0) {
      int wait = crocus_haiku_wait_fence(bo->bufmgr->fd, bo->haiku_fence, -1);
      if (wait <= 0) {
         if (wait < 0) {
            bo->haiku_fence = 0;
            bo->haiku_failed = true;
            bo->idle = true;
         }
         return NULL;
      }
      bo->haiku_fence = 0;
      bo->idle = true;
   }
   if (bo->haiku_failed)
      return NULL;
   if (!bo->map_cpu) {
      uint64_t size;
      bo->map_cpu = crocus_haiku_map_bo(bo->bufmgr->fd, bo->gem_handle,
                                        &size);
      if (!bo->map_cpu || size < bo->size)
         return NULL;
   }
   if (flags & MAP_READ)
      intel_invalidate_range(bo->map_cpu, bo->size);
   return bo->map_cpu;
}

void
crocus_bo_wait_rendering(struct crocus_bo *bo)
{
   if (!bo || bo->haiku_fence == 0)
      return;
   int wait = crocus_haiku_wait_fence(bo->bufmgr->fd, bo->haiku_fence, -1);
   if (wait != 0) {
      bo->haiku_fence = 0;
      bo->idle = true;
      bo->haiku_failed = wait < 0;
   }
}

void
crocus_bufmgr_unref(struct crocus_bufmgr *bufmgr)
{
   if (!bufmgr || --bufmgr->refcount != 0)
      return;
   crocus_haiku_drain_queue(bufmgr->fd);
   crocus_haiku_dump_queue_info(bufmgr->fd);
   crocus_haiku_destroy_context(bufmgr->fd, bufmgr->context);
   close(bufmgr->fd);
   free(bufmgr);
}

int
crocus_bo_get_tiling(struct crocus_bo *bo, uint32_t *tiling_mode,
                     uint32_t *swizzle_mode)
{
   if (tiling_mode)
      *tiling_mode = bo->tiling_mode;
   if (swizzle_mode)
      *swizzle_mode = bo->swizzle_mode;
   return 0;
}

int
crocus_bo_flink(struct crocus_bo *bo, uint32_t *name)
{
   (void)bo;
   (void)name;
   errno = ENOTSUP;
   return -1;
}

int
crocus_bo_busy(struct crocus_bo *bo)
{
   if (!bo || bo->haiku_fence == 0)
      return 0;
   int wait = crocus_haiku_wait_fence(bo->bufmgr->fd, bo->haiku_fence, 0);
   if (wait != 0) {
      bo->haiku_fence = 0;
      bo->idle = true;
      bo->haiku_failed = wait < 0;
      return 0;
   }
   return 1;
}

int
crocus_bo_madvise(struct crocus_bo *bo, int madv)
{
   (void)bo;
   (void)madv;
   return 1;
}

struct crocus_bufmgr *
crocus_bufmgr_get_for_fd(struct intel_device_info *devinfo, int fd,
                         bool bo_reuse)
{
   (void)devinfo;
   (void)bo_reuse;
   struct crocus_bufmgr *bufmgr = calloc(1, sizeof(*bufmgr));
   if (!bufmgr)
      return NULL;
   bufmgr->fd = dup(fd);
   bufmgr->refcount = 1;
   if (bufmgr->fd < 0) {
      free(bufmgr);
      return NULL;
   }
   bufmgr->context = crocus_haiku_create_context(bufmgr->fd);
   if (!bufmgr->context) {
      close(bufmgr->fd);
      free(bufmgr);
      return NULL;
   }
   return bufmgr;
}

int
crocus_bufmgr_get_fd(struct crocus_bufmgr *bufmgr)
{
   return bufmgr->fd;
}

struct crocus_bo *
crocus_bo_gem_create_from_name(struct crocus_bufmgr *bufmgr,
                               const char *name, unsigned handle)
{
   (void)bufmgr;
   (void)name;
   (void)handle;
   return NULL;
}

int
crocus_bo_wait(struct crocus_bo *bo, int64_t timeout_ns)
{
   if (!bo || bo->haiku_fence == 0)
      return bo && bo->haiku_failed ? -EIO : 0;
   int wait = crocus_haiku_wait_fence(bo->bufmgr->fd, bo->haiku_fence,
                                      timeout_ns);
   if (wait == 0)
      return -ETIME;
   bo->haiku_fence = 0;
   bo->idle = true;
   bo->haiku_failed = wait < 0;
   return wait < 0 ? -EIO : 0;
}

uint32_t
crocus_create_hw_context(struct crocus_bufmgr *bufmgr)
{
   return bufmgr->context;
}

uint32_t
crocus_clone_hw_context(struct crocus_bufmgr *bufmgr, uint32_t ctx_id)
{
   (void)bufmgr;
   (void)ctx_id;
   return 0;
}

int
crocus_hw_context_set_priority(struct crocus_bufmgr *bufmgr,
                               uint32_t ctx_id, int priority)
{
   (void)bufmgr;
   (void)ctx_id;
   (void)priority;
   return 0;
}

void
crocus_destroy_hw_context(struct crocus_bufmgr *bufmgr, uint32_t ctx_id)
{
   (void)bufmgr;
   (void)ctx_id;
}

int
crocus_bo_export_dmabuf(struct crocus_bo *bo, int *prime_fd)
{
   (void)bo;
   (void)prime_fd;
   errno = ENOTSUP;
   return -1;
}

struct crocus_bo *
crocus_bo_import_dmabuf(struct crocus_bufmgr *bufmgr, int prime_fd,
                        uint64_t modifier)
{
   (void)bufmgr;
   (void)prime_fd;
   (void)modifier;
   return NULL;
}

struct crocus_bo *
crocus_bo_import_dmabuf_no_mods(struct crocus_bufmgr *bufmgr, int prime_fd)
{
   return crocus_bo_import_dmabuf(bufmgr, prime_fd, 0);
}

int
crocus_bo_export_gem_handle_for_device(struct crocus_bo *bo, int drm_fd,
                                       uint32_t *out_handle)
{
   (void)bo;
   (void)drm_fd;
   (void)out_handle;
   errno = ENOTSUP;
   return -1;
}

uint32_t
crocus_bo_export_gem_handle(struct crocus_bo *bo)
{
   (void)bo;
   return 0;
}

int
crocus_reg_read(struct crocus_bufmgr *bufmgr, uint32_t offset, uint64_t *out)
{
   (void)bufmgr;
   (void)offset;
   if (!out)
      return -1;
   *out = crocus_haiku_timestamp();
   return 0;
}

int
drm_ioctl(int fd, unsigned long request, void *arg)
{
   (void)fd;
   (void)request;
   (void)arg;
   errno = ENOTSUP;
   return -1;
}
