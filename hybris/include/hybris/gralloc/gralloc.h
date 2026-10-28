/*
 * Copyright (c) 2018-2022 Jolla Ltd.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 */

#ifndef hybris_gralloc_header_include_guard__
#define hybris_gralloc_header_include_guard__

#ifdef __cplusplus
extern "C" {
#endif

#include <android-config.h>

#include <cutils/native_handle.h>
#include <system/window.h>

void hybris_gralloc_deinitialize(void);
void hybris_gralloc_initialize(int framebuffer);
void hybris_gralloc_deinitialize(void);
int hybris_gralloc_release(buffer_handle_t handle, int was_allocated);
int hybris_gralloc_import_buffer(buffer_handle_t raw_handle, buffer_handle_t* out_handle);
int hybris_gralloc_retain(buffer_handle_t handle);
int hybris_gralloc_allocate(int width, int height, int format, int usage, buffer_handle_t *handle, uint32_t *stride);
int hybris_gralloc_lock(buffer_handle_t handle, int usage, int l, int t, int w, int h, void **vaddr);
int hybris_gralloc_unlock(buffer_handle_t handle);
int hybris_gralloc_fbdev_format(void);
int hybris_gralloc_fbdev_framebuffer_count(void);
int hybris_gralloc_fbdev_setSwapInterval(int interval);
int hybris_gralloc_fbdev_post(buffer_handle_t handle);
int hybris_gralloc_fbdev_width(void);
int hybris_gralloc_fbdev_height(void);

/*
 * dma-buf -> vendor native handle helper.
 *
 * Some vendor EGLs (notably the Qualcomm Adreno one on Android 10/11) only
 * accept buffers through EGL_ANDROID_image_native_buffer, which requires an
 * ANativeWindowBuffer whose buffer_handle_t is a *vendor* private handle, not
 * a bare dma-buf fd.  The private handle layout is vendor/version specific;
 * the functions below learn it at runtime by allocating a tiny probe buffer
 * with the vendor gralloc (hybris_gralloc_allocate()) and reading the result,
 * instead of hardcoding a layout in the consumer (wlroots, ...).
 *
 * They do not need or perform a gralloc import: the fabricated handle is meant
 * to be handed to eglCreateImageKHR(EGL_NATIVE_BUFFER_ANDROID) together with a
 * matching ANativeWindowBuffer.  See hybris_gralloc_create_dmabuf_handle().
 *
 * All functions return 0 (or a buffer_handle_t) on success and a negative
 * errno on failure; callers must fall back to a CPU path on failure.
 */

struct hybris_gralloc_dmabuf_layout {
    /* Calibrated from a probe allocation made with the vendor gralloc. */
    int num_fds;
    int num_ints;
    int magic;
    int magic_index;
    int flags_index;
    int width_index;              /* aligned width in pixels (= stride) */
    int height_index;             /* aligned height in pixels */
    int unaligned_width_index;    /* requested width */
    int unaligned_height_index;   /* requested height */
    int format_index;
    int buffer_type_index;
    int layer_count_index;
    int id_index;                 /* low 32 bits of a 64 bit value */
    int usage_index;              /* low 32 bits of a 64 bit value */
    int size_index;
    int offset_index;
    int offset_metadata_index;
    int base_index;               /* low 32 bits of a 64 bit value */
    int base_metadata_index;      /* low 32 bits of a 64 bit value */
    int gpuaddr_index;            /* low 32 bits of a 64 bit value */
    int reserved_size_index;      /* -1 when the gralloc build has no tail int */
    /* Probe used for the calibration (diagnostics). */
    uint32_t probe_format;
    uint32_t probe_usage;
    int probe_width;
    int probe_height;
    uint32_t probe_stride;
    int probe_flags;
};

/* Run (or return the cached result of) the self-calibration probe.
 * Returns 0 and fills *layout on success, -ENOSYS when the vendor gralloc (or
 * its libui/libhardware backend) is not usable, -ENOTSUP when the handle
 * layout could not be recognised, another negative errno on allocation
 * failure. */
int hybris_gralloc_query_dmabuf_layout(struct hybris_gralloc_dmabuf_layout *layout);

/* Create a fabricated vendor private handle around a dma-buf fd.
 *
 * @fd             dma-buf fd of the (linear, single plane) buffer.  It is
 *                 duplicated, the caller keeps ownership of its fd.
 * @metadata_fd    optional real gralloc metadata dma-buf (the 2nd fd of a
 *                 QCOM private_handle_t).  Pass -1 to have the buffer fd
 *                 duplicated into the metadata slot, which is enough for
 *                 vendor EGL import but *not* for hybris_gralloc_import_buffer
 *                 / gralloc mapper import (those need a real metadata fd).
 * @width/@height  buffer dimensions in pixels (raw, not aligned).
 * @stride_bytes   row stride in bytes (must be a multiple of the format's
 *                 bytes per pixel).
 * @hal_format     HAL_PIXEL_FORMAT_* as used by the vendor gralloc.
 * @usage          gralloc usage flags (GRALLOC_USAGE_*).  The matching vendor
 *                 "flags" field is learned from a per-usage probe allocation,
 *                 so callers must pass the same usage they would allocate with.
 * @out_handle     receives the new handle; free it with
 *                 hybris_gralloc_destroy_dmabuf_handle().
 *
 * Only 16/24/32-bit RGB(A) single-plane formats with offset 0 are supported by
 * this entry point; use _ex() for a non-zero buffer offset.
 */
int hybris_gralloc_create_dmabuf_handle(int fd, int metadata_fd,
    uint32_t width, uint32_t height, uint32_t stride_bytes,
    uint32_t hal_format, uint32_t usage, buffer_handle_t *out_handle);

/* Same as hybris_gralloc_create_dmabuf_handle() but records @offset as the
 * offset of the image inside the dma-buf (private_handle_t offset field). */
int hybris_gralloc_create_dmabuf_handle_ex(int fd, int metadata_fd,
    uint32_t width, uint32_t height, uint32_t stride_bytes,
    uint32_t hal_format, uint32_t usage, uint32_t offset,
    buffer_handle_t *out_handle);

/* Close the duplicated fds and free a handle returned by
 * hybris_gralloc_create_dmabuf_handle[_ex]().  Do not call this on handles
 * returned by the vendor gralloc/mapper. */
void hybris_gralloc_destroy_dmabuf_handle(buffer_handle_t handle);

#ifdef __cplusplus
};
#endif

#endif

