/*
 * Copyright 2026 The Jidō Renga Authors
 * SPDX-License-Identifier: MIT
 */

#include "crocus_haiku_winsys.h"

#include "dev/intel_device_info.h"
#include "drm-uapi/i915_drm.h"

#include <common/intel_valleyview/RenderProtocol.h>

#include <OS.h>

#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <string.h>
#include <unistd.h>

using namespace valleyview;

static uint32_t
requested_queue_mode()
{
   const char *value = getenv("VALLEYVIEW_GPU_MODE");
   if (value != NULL && strcmp(value, "queued") == 0)
      return kRenderQueueModeAsynchronous;
   if (value != NULL && strcmp(value, "persistent") == 0)
      return kRenderQueueModeFailureOnlyReset;
   if (value != NULL && strcmp(value, "direct") == 0)
      return kRenderQueueModeDirectPresent;
   return kRenderQueueModeSafe;
}

static bool
queued_rendering_requested()
{
   return requested_queue_mode() != kRenderQueueModeSafe;
}

extern "C" bool
crocus_haiku_debug_enabled(void)
{
   static const bool enabled = [] {
      const char *value = getenv("VALLEYVIEW_GPU_DEBUG");
      return value != NULL && value[0] != '\0' && strcmp(value, "0") != 0;
   }();
   return enabled;
}

static bool
read_render_info(int fd, RenderDeviceInfo *info)
{
   memset(info, 0, sizeof(*info));
   if (ioctl(fd, kGetRenderDeviceInfo, info, sizeof(*info)) != B_OK)
      return false;
   return IsValidRenderAbiHeader(info->header, sizeof(*info))
      && info->vendorId == kIntelVendorId
      && info->deviceId == kWinkyDeviceId;
}

extern "C" bool
crocus_haiku_get_device_info(int fd, struct intel_device_info *devinfo)
{
   RenderDeviceInfo info;
   return read_render_info(fd, &info)
      && intel_get_device_info_from_pci_id(info.deviceId, devinfo);
}

extern "C" uint64_t
crocus_haiku_client_memory_limit(int fd)
{
   RenderDeviceInfo info;
   return read_render_info(fd, &info) && info.maxClientBytes != 0
      ? info.maxClientBytes : 64ull * 1024 * 1024;
}

static bool
prove_rcs(int fd)
{
   RenderDeviceInfo info;
   if (!read_render_info(fd, &info))
      return false;
   if ((info.provenEngines & kRenderEngineRcs) != 0)
      return true;

   RcsDiagnostic diagnostic = {};
   diagnostic.header = MakeRenderAbiHeader(sizeof(diagnostic));
   diagnostic.command = kRcsDiagnosticArm;
   return ioctl(fd, kRunRcsDiagnostic, &diagnostic, sizeof(diagnostic)) == B_OK
      && diagnostic.status == B_OK;
}

static bool
bootstrap_submission(int fd, uint32_t context)
{
   RenderDeviceInfo info;
   if (!read_render_info(fd, &info))
      return false;
   if ((info.capabilities & kRenderCapabilityRcsSubmission) != 0)
      return true;

   RenderBufferCreate buffer = {};
   buffer.header = MakeRenderAbiHeader(sizeof(buffer));
   buffer.requestedSize = kPageSize;
   buffer.flags = kRenderBufferCpuCached;
   if (ioctl(fd, kRenderCreateBuffer, &buffer, sizeof(buffer)) != B_OK)
      return false;

   bool success = false;
   RenderBufferMap mapping = {};
   mapping.header = MakeRenderAbiHeader(sizeof(mapping));
   mapping.handle = buffer.handle;
   if (ioctl(fd, kRenderMapBuffer, &mapping, sizeof(mapping)) == B_OK
      && mapping.address != 0) {
      uint32_t *commands = reinterpret_cast<uint32_t*>(
         static_cast<uintptr_t>(mapping.address));
      commands[0] = kMiBatchBufferEnd;
      __sync_synchronize();

      RenderSubmit submit = {};
      submit.header = MakeRenderAbiHeader(sizeof(submit));
      submit.contextHandle = context;
      submit.batchHandle = buffer.handle;
      submit.batchLength = sizeof(uint32_t);
      submit.objectCount = 1;
      submit.objectHandles[0] = buffer.handle;
      success = ioctl(fd, kRenderSubmit, &submit, sizeof(submit)) == B_OK
         && submit.status == B_OK;
   }

   RenderBufferClose close = {};
   close.header = MakeRenderAbiHeader(sizeof(close));
   close.handle = buffer.handle;
   if (ioctl(fd, kRenderCloseBuffer, &close, sizeof(close)) != B_OK)
      success = false;

   return success && read_render_info(fd, &info) && IsRenderReady(info);
}

extern "C" uint32_t
crocus_haiku_create_context(int fd)
{
   if (!prove_rcs(fd))
      return 0;

   RenderContextCreate context = {};
   context.header = MakeRenderAbiHeader(sizeof(context));
   if (ioctl(fd, kRenderCreateContext, &context, sizeof(context)) != B_OK
      || context.status != B_OK || context.handle == 0)
      return 0;
   if (bootstrap_submission(fd, context.handle)) {
      if (queued_rendering_requested()) {
         RenderDeviceInfo info;
         if (!read_render_info(fd, &info)) {
            RenderContextDestroy destroy = {};
            destroy.header = MakeRenderAbiHeader(sizeof(destroy));
            destroy.handle = context.handle;
            ioctl(fd, kRenderDestroyContext, &destroy, sizeof(destroy));
            return 0;
         }
         RenderQueueConfigure configure = {};
         configure.header = MakeRenderAbiHeader(sizeof(configure));
         configure.mode = requested_queue_mode();
         if (configure.mode == kRenderQueueModeDirectPresent
             && (info.capabilities
                 & kRenderCapabilityDirectGpuPresent) == 0) {
            configure.mode = kRenderQueueModeAsynchronous;
         }
         const char *fault = getenv("VALLEYVIEW_GPU_FAULT");
         if (fault != NULL && strcmp(fault, "next") == 0)
            configure.flags = kRenderQueueFailNextSubmission;
         if (ioctl(fd, kRenderQueueConfigure, &configure,
                   sizeof(configure)) != B_OK || configure.status != B_OK) {
            RenderContextDestroy destroy = {};
            destroy.header = MakeRenderAbiHeader(sizeof(destroy));
            destroy.handle = context.handle;
            ioctl(fd, kRenderDestroyContext, &destroy, sizeof(destroy));
            return 0;
         }
      }
      return context.handle;
   }

   RenderContextDestroy destroy = {};
   destroy.header = MakeRenderAbiHeader(sizeof(destroy));
   destroy.handle = context.handle;
   ioctl(fd, kRenderDestroyContext, &destroy, sizeof(destroy));
   return 0;
}

extern "C" void
crocus_haiku_destroy_context(int fd, uint32_t context)
{
   if (context == 0)
      return;
   RenderContextDestroy destroy = {};
   destroy.header = MakeRenderAbiHeader(sizeof(destroy));
   destroy.handle = context;
   ioctl(fd, kRenderDestroyContext, &destroy, sizeof(destroy));
}

extern "C" bool
crocus_haiku_create_bo(int fd, uint64_t size, uint32_t *handle,
                       uint64_t *actual_size, uint32_t *gpu_address)
{
   if (!handle || !actual_size || !gpu_address)
      return false;
   RenderBufferCreate buffer = {};
   buffer.header = MakeRenderAbiHeader(sizeof(buffer));
   buffer.requestedSize = size;
   buffer.flags = kRenderBufferCpuCached;
   if (ioctl(fd, kRenderCreateBuffer, &buffer, sizeof(buffer)) != B_OK
      || buffer.renderAddress == 0 || buffer.renderAddress > UINT32_MAX)
      return false;
   *handle = buffer.handle;
   *actual_size = buffer.size;
   *gpu_address = static_cast<uint32_t>(buffer.renderAddress);
   return true;
}

extern "C" void *
crocus_haiku_map_bo(int fd, uint32_t handle, uint64_t *size)
{
   RenderBufferMap mapping = {};
   mapping.header = MakeRenderAbiHeader(sizeof(mapping));
   mapping.handle = handle;
   if (ioctl(fd, kRenderMapBuffer, &mapping, sizeof(mapping)) != B_OK
      || mapping.address == 0)
      return NULL;
   if (size)
      *size = mapping.size;
   return reinterpret_cast<void*>(static_cast<uintptr_t>(mapping.address));
}

extern "C" bool
crocus_haiku_close_bo(int fd, uint32_t handle)
{
   RenderBufferClose close = {};
   close.header = MakeRenderAbiHeader(sizeof(close));
   close.handle = handle;
   return ioctl(fd, kRenderCloseBuffer, &close, sizeof(close)) == B_OK;
}

extern "C" bool
crocus_haiku_submit(int fd, uint32_t context, uint32_t batch_handle,
                    const void *batch_data, uint32_t batch_length,
                    const uint32_t *handles, const uint64_t *object_flags,
                    uint32_t handle_count, uint64_t *fence)
{
   if (!batch_data || !handles || !object_flags || !fence || handle_count == 0
      || handle_count > kRenderSubmitMaxObjects)
      return false;
   *fence = kInvalidRenderFence;
   if (queued_rendering_requested()) {
      RenderQueueSubmit queued = {};
      queued.header = MakeRenderAbiHeader(sizeof(queued));
      queued.contextHandle = context;
      queued.batchHandle = batch_handle;
      queued.batchLength = batch_length;
      queued.objectCount = handle_count;
      for (uint32_t i = 0; i < handle_count; i++) {
        queued.objects[i].handle = handles[i];
        queued.objects[i].access = kRenderObjectRead;
        if (handles[i] == batch_handle)
           queued.objects[i].access |= kRenderObjectExecute;
        else if (object_flags[i] & EXEC_OBJECT_WRITE)
           queued.objects[i].access |= kRenderObjectWrite;
      }
      const status_t ioctl_status
        = ioctl(fd, kRenderQueueSubmit, &queued, sizeof(queued));
      const bool success = ioctl_status == B_OK && queued.status == B_OK
        && queued.fence != kInvalidRenderFence;
      if (success)
        *fence = queued.fence;
      if (crocus_haiku_debug_enabled()) {
        fprintf(stderr, "crocus_queue_submit fence=%" B_PRIu64
                " ioctl=%" B_PRId32 " status=%" B_PRId32
                " commands=%" B_PRIu32 " primitives=%" B_PRIu32 "\n",
                queued.fence, ioctl_status, queued.status,
                queued.parsedCommandCount, queued.primitiveCount);
      }
      return success;
   }

   RenderSubmit submit = {};
   submit.header = MakeRenderAbiHeader(sizeof(submit));
   submit.contextHandle = context;
   submit.batchHandle = batch_handle;
   submit.batchLength = batch_length;
   submit.objectCount = handle_count;
   memcpy(submit.objectHandles, handles, handle_count * sizeof(uint32_t));
   const status_t ioctl_status
      = ioctl(fd, kRenderSubmit, &submit, sizeof(submit));
   const bool success = ioctl_status == B_OK && submit.status == B_OK;
   static uint32_t logged_submissions;
   static char logged_stall_case[64];
   const char *case_name = getenv("VALLEYVIEW_GPU_CASE");
   if (case_name == NULL || case_name[0] == '\0')
      case_name = "unspecified";
   if (crocus_haiku_debug_enabled() && logged_submissions < 256) {
      fprintf(stderr, "crocus_submit case=%s sequence=%" B_PRIu32
              " ioctl=%" B_PRId32 " status=%" B_PRId32
              " stage=%" B_PRIu32 " batch=%" B_PRIu32
              " objects=%" B_PRIu32 " commands=%" B_PRIu32
              " primitives=%" B_PRIu32 " pipe_controls=%" B_PRIu32
              " reason=%" B_PRIu32 " offset=%" B_PRIu32
              " dword=%#08" B_PRIx32 " elapsed_us=%" B_PRIu64 "\n",
              case_name, submit.sequence, ioctl_status, submit.status,
              static_cast<uint32_t>(submit.stage), batch_length, handle_count,
              submit.parsedCommandCount, submit.primitiveCount,
              submit.pipeControlCount, submit.parserReason,
              submit.parserFailingOffset, submit.parserFailingDword,
              submit.elapsedUs);
      logged_submissions++;
   }
   if (crocus_haiku_debug_enabled() && !success
       && strcmp(logged_stall_case, case_name) != 0) {
      fprintf(stderr, "crocus_submit_cleanup case=%s sequence=%" B_PRIu32
              " flags=%#08" B_PRIx32
              " cleanup=%" B_PRId32 "/%" B_PRId32 "/%" B_PRId32
              "/%" B_PRId32 "/%" B_PRId32 "/%" B_PRId32
              " active=%#08" B_PRIx32 "/%#08" B_PRIx32
              "/%#08" B_PRIx32 "/%#08" B_PRIx32
              " after=%#08" B_PRIx32 "/%#08" B_PRIx32
              "/%#08" B_PRIx32 "/%#08" B_PRIx32 "\n",
              case_name, submit.sequence, submit.diagnosticFlags,
              submit.resetStatus, submit.ringRestoreStatus,
              submit.cacheRestoreStatus, submit.ppgttControlRestoreStatus,
              submit.forcewakeReleaseStatus, submit.wakeRestoreStatus,
              submit.active.head, submit.active.tail, submit.active.ccid,
              submit.active.contextControl, submit.after.head,
              submit.after.tail, submit.after.ccid,
              submit.after.contextControl);
      fprintf(stderr, "crocus_submit_stall case=%s sequence=%" B_PRIu32
              " head=%#08" B_PRIx32 " tail=%#08" B_PRIx32
              " acthd=%#08" B_PRIx32 " ipehr=%#08" B_PRIx32
              " ipeir=%#08" B_PRIx32 " instdone=%#08" B_PRIx32
              " bbaddr=%#08" B_PRIx32 " bbstate=%#08" B_PRIx32
              " fault=%#08" B_PRIx32 "\n",
              case_name, submit.sequence, submit.fault.head, submit.fault.tail,
              submit.fault.acthd, submit.fault.ipehr, submit.fault.ipeir,
              submit.fault.instdone, submit.fault.bbaddr,
              submit.fault.bbstate, submit.fault.faultRegister);
      const uint32_t shadow_address = submit.workspaceOffset
         + kRcsSubmitBatchPage * kPageSize;
      const uint32_t acthd = submit.fault.acthd & ~3u;
      if (acthd >= shadow_address
          && acthd - shadow_address < batch_length) {
         const uint32_t active_index = (acthd - shadow_address) / sizeof(uint32_t);
         const uint32_t first = active_index > 4 ? active_index - 4 : 0;
         const uint32_t available
            = batch_length / sizeof(uint32_t) - first;
         const uint32_t count = available < 12 ? available : 12;
         const uint32_t *words = static_cast<const uint32_t *>(batch_data);
         fprintf(stderr, "crocus_submit_batch case=%s offset=%#" B_PRIx32
                 " active=%" B_PRIu32 " words=",
                 case_name, first * static_cast<uint32_t>(sizeof(uint32_t)),
                 active_index - first);
         for (uint32_t i = 0; i < count; i++)
            fprintf(stderr, "%s%08" B_PRIx32, i == 0 ? "" : "/", words[first + i]);
         fprintf(stderr, "\n");
      }
      snprintf(logged_stall_case, sizeof(logged_stall_case), "%s", case_name);
   }
   return success;
}

extern "C" int
crocus_haiku_wait_fence(int fd, uint64_t fence, int64_t timeout_ns)
{
   if (fence == kInvalidRenderFence)
      return 1;
   RenderQueueWait wait = {};
   wait.header = MakeRenderAbiHeader(sizeof(wait));
   wait.fence = fence;
   wait.timeoutUs = timeout_ns < 0 ? -1 : timeout_ns / 1000;
   status_t ioctl_status;
   do {
      ioctl_status = ioctl(fd, kRenderQueueWait, &wait, sizeof(wait));
   } while (ioctl_status == B_INTERRUPTED);
   const bool success = ioctl_status == B_OK
      && wait.result == kRenderFenceComplete && wait.status == B_OK;
   if (crocus_haiku_debug_enabled() && (success || timeout_ns != 0)) {
      fprintf(stderr, "crocus_queue_wait fence=%" B_PRIu64
              " retired=%" B_PRIu64 " ioctl=%" B_PRId32
              " status=%" B_PRId32 " result=%" B_PRIu32 "\n",
              fence, wait.retiredFence, ioctl_status, wait.status,
              static_cast<uint32_t>(wait.result));
   }
   if (success)
      return 1;
   if (ioctl_status == B_WOULD_BLOCK || ioctl_status == B_TIMED_OUT)
      return 0;
   return -1;
}

extern "C" void
crocus_haiku_drain_queue(int fd)
{
   if (!queued_rendering_requested())
      return;
   RenderQueueInfo info = {};
   info.header = MakeRenderAbiHeader(sizeof(info));
   if (ioctl(fd, kRenderQueueGetInfo, &info, sizeof(info)) != B_OK
       || info.nextFence <= 1)
      return;

   RenderQueueWait wait = {};
   wait.header = MakeRenderAbiHeader(sizeof(wait));
   wait.fence = info.nextFence - 1;
   wait.timeoutUs = -1;
   ioctl(fd, kRenderQueueWait, &wait, sizeof(wait));
}

extern "C" bool
crocus_haiku_wait_latest(int fd)
{
   if (!queued_rendering_requested())
      return true;
   RenderQueueInfo info = {};
   info.header = MakeRenderAbiHeader(sizeof(info));
   if (ioctl(fd, kRenderQueueGetInfo, &info, sizeof(info)) != B_OK)
      return false;
   return info.nextFence <= 1
      || crocus_haiku_wait_fence(fd, info.nextFence - 1, -1) == 1;
}

extern "C" void
crocus_haiku_dump_queue_info(int fd)
{
   if (!queued_rendering_requested() || !crocus_haiku_debug_enabled())
      return;
   RenderQueueInfo info = {};
   info.header = MakeRenderAbiHeader(sizeof(info));
   const status_t ioctl_status
      = ioctl(fd, kRenderQueueGetInfo, &info, sizeof(info));
   fprintf(stderr, "crocus_queue_info ioctl=%" B_PRId32
           " status=%" B_PRId32 " mode=%" B_PRIu32
           " queued=%" B_PRIu32 " completions=%" B_PRIu32
           " high_water=%" B_PRIu32 " submitted=%" B_PRIu64
           " completed=%" B_PRIu64 " failed=%" B_PRIu64
           " cancelled=%" B_PRIu64 " no_reset=%" B_PRIu64
           " direct=%" B_PRIu64 "/%" B_PRIu64 "/%" B_PRIu64
           "/%" B_PRIu64
           " persistent=%" B_PRIu64 "/%" B_PRIu64 "/%" B_PRIu64
           "/%" B_PRIu64 "/%" B_PRIu64 "/%" B_PRIu64
           " ggtt=%" B_PRIu64 "/%" B_PRIu64 "/%" B_PRIu64
           "/%" B_PRIu64
           " physical=%" B_PRIu64 "/%" B_PRIu64 "/%" B_PRIu64
           "/%" B_PRIu64
           " queue_us=%" B_PRIu64
           "/%" B_PRIu64 " execution_us=%" B_PRIu64 "/%" B_PRIu64 "\n",
           ioctl_status, info.status, info.mode, info.queuedJobs,
           info.completionCount, info.queueHighWater, info.submittedJobs,
           info.completedJobs, info.failedJobs, info.cancelledJobs,
           info.noResetJobs, info.directPresents,
           info.directPresentFailures, info.directPresentsQueued,
           info.directPresentsDropped,
           info.persistentClaims, info.persistentContextSwitches,
           info.persistentContextReuses, info.persistentReleases,
           info.persistentFaultResets, info.persistentRestoreFailures,
           info.ggttBinds, info.ggttEvictions, info.ggttResidentBytes,
           info.ggttResidentMaxBytes,
           info.physicalEvictions, info.physicalReloads,
           info.physicalResidentBytes, info.physicalResidentMaxBytes,
           info.totalQueueLatencyUs, info.maxQueueLatencyUs,
           info.totalExecutionUs, info.maxExecutionUs);

   for (;;) {
      RenderQueueCompletion completion = {};
      completion.header = MakeRenderAbiHeader(sizeof(completion));
      const status_t dequeue_status
         = ioctl(fd, kRenderQueueDequeue, &completion, sizeof(completion));
      if (dequeue_status != B_OK)
         break;
      fprintf(stderr, "crocus_queue_completion fence=%" B_PRIu64
             " result=%" B_PRIu32 " status=%" B_PRId32
             " stage=%" B_PRIu32 " flags=%#08" B_PRIx32
             " diagnostics=%#08" B_PRIx32
             " retained=%#08" B_PRIx32
             " persistent=%" B_PRIu32 "/%" B_PRId32
             " commands=%" B_PRIu32 " primitives=%" B_PRIu32
             " cleanup=%" B_PRId32 "/%" B_PRId32 "/%" B_PRId32
             "/%" B_PRId32 "/%" B_PRId32 "/%" B_PRId32 "\n",
             completion.fence, static_cast<uint32_t>(completion.result),
             completion.status, static_cast<uint32_t>(completion.stage),
             completion.flags, completion.diagnosticFlags,
             completion.persistentRetainedFlags,
             static_cast<uint32_t>(completion.persistentStage),
             completion.persistentStatus,
             completion.parsedCommandCount,
             completion.primitiveCount, completion.resetStatus,
             completion.ringRestoreStatus, completion.cacheRestoreStatus,
             completion.ppgttControlRestoreStatus,
             completion.forcewakeReleaseStatus,
             completion.wakeRestoreStatus);
   }
   if (crocus_haiku_debug_enabled()
       && (info.failedJobs != 0 || info.directPresentFailures != 0
           || info.persistentRestoreFailures != 0)) {
      _exit(1);
   }
}

extern "C" uint64_t
crocus_haiku_timestamp(void)
{
   return static_cast<uint64_t>(system_time()) * 1000;
}
