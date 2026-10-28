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

#ifndef ANDROID_BUILD
#include <android-config.h>
#endif
#include <stdlib.h>

#include <hardware/hardware.h>

#include <hardware/gralloc.h>
#if HAS_GRALLOC1_HEADER
#include <hybris/grallocusage/GrallocUsageConversion.h>
#include <hardware/gralloc1.h>
#endif
#include <hardware/fb.h>

#ifdef ANDROID_BUILD
#include "hybris-gralloc.h"
#else
#include <hybris/gralloc/gralloc.h>
#include <hybris/ui/ui.h>
#include <hybris/common/binding.h>
#endif

#include <errno.h>
#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>
#include <assert.h>

#include <dlfcn.h>
#include <pthread.h>
#include <string.h>
#include <fcntl.h>
#include <stdint.h>
#include "logging.h"

static int version = -1;
static hw_module_t *gralloc_hardware_module = NULL;

static framebuffer_device_t *framebuffer_device = NULL;
static gralloc_module_t *gralloc0_module;
static alloc_device_t *gralloc0_alloc;

#if HAS_GRALLOC1_HEADER
static gralloc1_device_t *gralloc1_device = NULL;
static int gralloc1_release_implies_delete = 0;
static GRALLOC1_PFN_CREATE_DESCRIPTOR gralloc1_create_descriptor = NULL;
static GRALLOC1_PFN_DESTROY_DESCRIPTOR gralloc1_destroy_descriptor = NULL;
static GRALLOC1_PFN_SET_CONSUMER_USAGE gralloc1_set_consumer_usage = NULL;
static GRALLOC1_PFN_SET_DIMENSIONS gralloc1_set_dimensions = NULL;
static GRALLOC1_PFN_SET_FORMAT gralloc1_set_format = NULL;
static GRALLOC1_PFN_SET_PRODUCER_USAGE gralloc1_set_producer_usage = NULL;
static GRALLOC1_PFN_GET_BACKING_STORE gralloc1_get_backing_store = NULL;
static GRALLOC1_PFN_GET_CONSUMER_USAGE gralloc1_get_consumer_usage = NULL;
static GRALLOC1_PFN_GET_DIMENSIONS gralloc1_get_dimensions = NULL;
static GRALLOC1_PFN_GET_FORMAT gralloc1_get_format = NULL;
static GRALLOC1_PFN_GET_PRODUCER_USAGE gralloc1_get_producer_usage = NULL;
static GRALLOC1_PFN_GET_STRIDE gralloc1_get_stride = NULL;
static GRALLOC1_PFN_ALLOCATE gralloc1_allocate = NULL;
static GRALLOC1_PFN_RETAIN gralloc1_retain = NULL;
static GRALLOC1_PFN_RELEASE gralloc1_release = NULL;
static GRALLOC1_PFN_GET_NUM_FLEX_PLANES gralloc1_get_num_flex_planes = NULL;
static GRALLOC1_PFN_LOCK gralloc1_lock = NULL;
static GRALLOC1_PFN_LOCK_FLEX gralloc1_lock_flex = NULL;
static GRALLOC1_PFN_UNLOCK gralloc1_unlock = NULL;
#ifdef GRALLOC1_PFN_SET_LAYER_COUNT
static GRALLOC1_PFN_SET_LAYER_COUNT gralloc1_set_layer_count = NULL;
static GRALLOC1_PFN_GET_LAYER_COUNT gralloc1_get_layer_count = NULL;
#endif

static void gralloc1_init(void);
#endif

// simple macros to make sure the code is only compiled if we actually have the
// header to be able to compile it.
// we could also use Gralloc1On0Adapter, but that would mean we need to import
// headers and cpp files from android 8, which may not compile against older
// android trees.
#if HAS_GRALLOC1_HEADER
#define GRALLOC0(code) (version == 0) { code }
#define GRALLOC1(code) (version == 1) { code }
#else
#define GRALLOC0(code) (version == 0) { code }
#define GRALLOC1(code) (0) {}
#endif

#if ANDROID_VERSION_MAJOR>=10
#define GRALLOC_COMPAT(code) (version == -1) \
    { hybris_gralloc_initialize(0); } \
    if (version == 2) { code }
#else
#define GRALLOC_COMPAT(code) (version == -1) \
    { hybris_gralloc_initialize(0); } \
    if (0) {}
#endif

#define NO_GRALLOC { fprintf(stderr, "%s:%d: called gralloc method without gralloc loaded\n", __func__, __LINE__); assert(NULL); }

void hybris_gralloc_deinitialize(void);

void hybris_gralloc_initialize(int framebuffer)
{
    if (version == -1) {
#if ANDROID_VERSION_MAJOR>=10
        hybris_ui_initialize();
        if (hybris_ui_check_for_symbol("graphic_buffer_allocator_allocate")) {
            version = 2;
        } else
#endif
        if (hw_get_module(GRALLOC_HARDWARE_MODULE_ID, (const struct hw_module_t **)&gralloc_hardware_module) == 0) {
#if HAS_GRALLOC1_HEADER
            uint8_t majorVersion = (gralloc_hardware_module->module_api_version >> 8) & 0xFF;
            if ((majorVersion == 1) && (gralloc1_open(gralloc_hardware_module, &gralloc1_device) == 0) && (gralloc1_device != NULL)) {
                // success
                gralloc1_init();
                version = 1;
                atexit(hybris_gralloc_deinitialize);
            } else
#endif
            if (framebuffer) {
                if (framebuffer_open(gralloc_hardware_module, &framebuffer_device) == 0) {
                    if ((gralloc_open(gralloc_hardware_module, &gralloc0_alloc) == 0) && gralloc0_alloc != NULL) {
                        // success
                        gralloc0_module = (struct gralloc_module_t*)gralloc_hardware_module;
                        version = 0;
                        atexit(hybris_gralloc_deinitialize);
                    } else {
                        fprintf(stderr, "failed to open the gralloc 0 module (framebuffer was requested therefore defaulted to version 0)\n");
                        assert(NULL);
                    }
                } else {
                    fprintf(stderr, "failed to open the framebuffer module\n");
                    assert(NULL);
                }
            } else
            if ((gralloc_open(gralloc_hardware_module, &gralloc0_alloc) == 0) && gralloc0_alloc != NULL) {
                // success
                gralloc0_module = (struct gralloc_module_t*)gralloc_hardware_module;
                version = 0;
                atexit(hybris_gralloc_deinitialize);
            } else {
                // fail
                framebuffer_device = NULL;
#if HAS_GRALLOC1_HEADER
                gralloc1_device = NULL;
#endif
                version = -2;
                fprintf(stderr, "failed to open gralloc module with both version 0 and 1 methods\n");
                hybris_gralloc_deinitialize();
                assert(NULL);
            }
        } else {
            fprintf(stderr, "failed to find/load gralloc module\n");
            assert(NULL);
        }
    } else {
        TRACE("hybris gralloc module has been already initialized\n");
    }
}

void hybris_gralloc_deinitialize(void)
{
    if (framebuffer_device) framebuffer_close(framebuffer_device);
    framebuffer_device = NULL;

    if (gralloc0_alloc) gralloc_close(gralloc0_alloc);
    gralloc0_alloc = NULL;

#if HAS_GRALLOC1_HEADER
    if (gralloc1_device) gralloc1_close(gralloc1_device);
    gralloc1_device = NULL;
#endif

#ifdef ANDROID_BUILD
    if (gralloc_hardware_module) dlclose(gralloc_hardware_module->dso);
#else
    if (gralloc_hardware_module) android_dlclose(gralloc_hardware_module->dso);
#endif
    gralloc_hardware_module = NULL;
}

#if HAS_GRALLOC1_HEADER
static void gralloc1_init(void)
{
    uint32_t count = 0;
    gralloc1_device->getCapabilities(gralloc1_device, &count, NULL);

    if (count >= 1) {
        int32_t i;
        int32_t *gralloc1_capabilities = (int32_t*)malloc(sizeof(int32_t) * count);

        gralloc1_device->getCapabilities(gralloc1_device, &count, gralloc1_capabilities);

        // currently the only one that affects us/interests us is release imply delete.
        for (i = 0; i < count; i++) {
#if ANDROID_VERSION_MAJOR >= 8
            if (gralloc1_capabilities[i] == GRALLOC1_CAPABILITY_RELEASE_IMPLY_DELETE) {
                gralloc1_release_implies_delete = 1;
            }
#endif
        }

        free(gralloc1_capabilities);
    }

    gralloc1_create_descriptor = (GRALLOC1_PFN_CREATE_DESCRIPTOR)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_CREATE_DESCRIPTOR);
    gralloc1_destroy_descriptor = (GRALLOC1_PFN_DESTROY_DESCRIPTOR)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_DESTROY_DESCRIPTOR);
    gralloc1_set_consumer_usage = (GRALLOC1_PFN_SET_CONSUMER_USAGE)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_SET_CONSUMER_USAGE);
    gralloc1_set_dimensions = (GRALLOC1_PFN_SET_DIMENSIONS)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_SET_DIMENSIONS);
    gralloc1_set_format = (GRALLOC1_PFN_SET_FORMAT)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_SET_FORMAT);
    gralloc1_set_producer_usage = (GRALLOC1_PFN_SET_PRODUCER_USAGE)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_SET_PRODUCER_USAGE);
    gralloc1_get_backing_store = (GRALLOC1_PFN_GET_BACKING_STORE)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_GET_BACKING_STORE);
    gralloc1_get_consumer_usage = (GRALLOC1_PFN_GET_CONSUMER_USAGE)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_GET_CONSUMER_USAGE);
    gralloc1_get_dimensions = (GRALLOC1_PFN_GET_DIMENSIONS)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_GET_DIMENSIONS);
    gralloc1_get_format = (GRALLOC1_PFN_GET_FORMAT)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_GET_FORMAT);
    gralloc1_get_producer_usage = (GRALLOC1_PFN_GET_PRODUCER_USAGE)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_GET_PRODUCER_USAGE);
    gralloc1_get_stride = (GRALLOC1_PFN_GET_STRIDE)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_GET_STRIDE);
    gralloc1_allocate = (GRALLOC1_PFN_ALLOCATE)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_ALLOCATE);
    gralloc1_retain = (GRALLOC1_PFN_RETAIN)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_RETAIN);
    gralloc1_release = (GRALLOC1_PFN_RELEASE)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_RELEASE);
    gralloc1_get_num_flex_planes = (GRALLOC1_PFN_GET_NUM_FLEX_PLANES)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_GET_NUM_FLEX_PLANES);
    gralloc1_lock = (GRALLOC1_PFN_LOCK)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_LOCK);
    gralloc1_lock_flex = (GRALLOC1_PFN_LOCK_FLEX)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_LOCK_FLEX);
    gralloc1_unlock = (GRALLOC1_PFN_UNLOCK)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_UNLOCK);
#ifdef GRALLOC1_PFN_SET_LAYER_COUNT
    gralloc1_set_layer_count = (GRALLOC1_PFN_SET_LAYER_COUNT)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_SET_LAYER_COUNT);
    gralloc1_get_layer_count = (GRALLOC1_PFN_GET_LAYER_COUNT)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_GET_LAYER_COUNT);
#endif
}
#endif

int hybris_gralloc_release(buffer_handle_t handle, int was_allocated)
{
    int ret = -ENOSYS;

    if GRALLOC_COMPAT(
        if (was_allocated) {
            ret = graphic_buffer_allocator_free(handle);
        } else {
            ret = graphic_buffer_mapper_free_buffer(handle);
        }
    ) else if GRALLOC1(
        ret = gralloc1_release(gralloc1_device, handle);

        // this needs to happen if the last reference is gone, this function is
        // only called in such cases.
        if (!gralloc1_release_implies_delete) {
            native_handle_close((native_handle_t*)handle);
            native_handle_delete((native_handle_t*)handle);
        }
    ) else if GRALLOC0(
        if (was_allocated) {
            ret = gralloc0_alloc->free(gralloc0_alloc, handle);
        } else {
            ret = gralloc0_module->unregisterBuffer(gralloc0_module, handle);

            // this needs to happen if the last reference is gone, this function is
            // only called in such cases.
            native_handle_close((native_handle_t*)handle);
            native_handle_delete((native_handle_t*)handle);
        }
    ) else NO_GRALLOC

    return ret;
}

int hybris_gralloc_import_buffer(buffer_handle_t raw_handle, buffer_handle_t* out_handle)
{
    int ret = -ENOSYS;

    if GRALLOC_COMPAT(
        ret = graphic_buffer_mapper_import_buffer_no_size(raw_handle, out_handle);
    ) else {
        // clone input buffer first when using gralloc 1 or 0
        // to keep same ownership semantics with HIDL HAL
        buffer_handle_t handle = NULL;
        handle = native_handle_clone((native_handle_t*)raw_handle);
        if (!handle)
            return -ENOSYS;

        ret = hybris_gralloc_retain(handle);
        *out_handle = handle;
    }

    return ret;
}

int hybris_gralloc_retain(buffer_handle_t handle)
{
    int ret = -ENOSYS;

    if GRALLOC1(
        ret = gralloc1_retain(gralloc1_device, handle);
    ) else if GRALLOC0(
        ret = gralloc0_module->registerBuffer(gralloc0_module, handle);
    ) else NO_GRALLOC

    return ret;
}

int hybris_gralloc_allocate(int width, int height, int format, int usage, buffer_handle_t *handle_ptr, uint32_t *stride_ptr)
{
    int ret = -ENOSYS;

    if GRALLOC_COMPAT(
        ret = graphic_buffer_allocator_allocate(width, height, format, 1 /*layerCount*/, usage,
                                                handle_ptr, stride_ptr, 0 /*graphicBufferId*/, "hybris-gralloc");
    ) else if GRALLOC1(
        gralloc1_buffer_descriptor_t desc;
        uint64_t producer_usage;
        uint64_t consumer_usage;

        android_convertGralloc0To1Usage(usage, &producer_usage, &consumer_usage);

        // create temporary description (descriptor) of buffer to allocate
        ret = gralloc1_create_descriptor(gralloc1_device, &desc);
        ret |= gralloc1_set_dimensions(gralloc1_device, desc, width, height);
        ret |= gralloc1_set_consumer_usage(gralloc1_device, desc, consumer_usage);
        ret |= gralloc1_set_producer_usage(gralloc1_device, desc, producer_usage);
        ret |= gralloc1_set_format(gralloc1_device, desc, format);

        // actual allocation
        ret |= gralloc1_allocate(gralloc1_device, 1, &desc, handle_ptr);

        // get stride and release temporary descriptor
        ret |= gralloc1_get_stride(gralloc1_device, *handle_ptr, stride_ptr);
        ret |= gralloc1_destroy_descriptor(gralloc1_device, desc);
    ) else if GRALLOC0(
        ret = gralloc0_alloc->alloc(gralloc0_alloc,
                                    width, height, format, usage,
                                    handle_ptr, (int*)stride_ptr);
    ) else NO_GRALLOC

    return ret;
}

int hybris_gralloc_lock(buffer_handle_t handle, int usage, int l, int t, int w, int h, void **vaddr)
{
    int ret = -ENOSYS;

    if GRALLOC_COMPAT(
        ARect bounds;
        int32_t outBytesPerPixel;
        int32_t outBytesPerStride;

        bounds.left = l;
        bounds.top = t;
        bounds.right = l + w;
        bounds.bottom = t + h;

        ret = graphic_buffer_mapper_lock(handle, usage, &bounds,
                                         vaddr, &outBytesPerPixel, &outBytesPerStride);
    ) else if GRALLOC1(
        uint64_t producer_usage;
        uint64_t consumer_usage;
        gralloc1_rect_t access_region;

        access_region.left = l;
        access_region.top = t;
        access_region.width = w;
        access_region.height = h;

        android_convertGralloc0To1Usage(usage, &producer_usage, &consumer_usage);

        ret = gralloc1_lock(gralloc1_device, handle, producer_usage, consumer_usage, &access_region, vaddr, -1);
    ) else if GRALLOC0(
        ret = gralloc0_module->lock(gralloc0_module, handle, usage, l, t, w, h, vaddr);
    ) else NO_GRALLOC

    return ret;
}

int hybris_gralloc_unlock(buffer_handle_t handle)
{
    int ret = -ENOSYS;

    if GRALLOC_COMPAT(
        ret = graphic_buffer_mapper_unlock(handle);
    ) else if GRALLOC1(
        int releaseFence = 0;
        ret = gralloc1_unlock(gralloc1_device, handle, &releaseFence);
        close(releaseFence);
    ) else if GRALLOC0(
        ret = gralloc0_module->unlock(gralloc0_module, handle);
    ) else NO_GRALLOC

    return ret;
}

// Legacy fbdev methods. these are not available in gralloc1 thus use old API.
int hybris_gralloc_fbdev_format(void)
{
    assert(framebuffer_device);
    return framebuffer_device->format;
}

int hybris_gralloc_fbdev_framebuffer_count(void)
{
    assert(framebuffer_device);
    return framebuffer_device->numFramebuffers;
}

int hybris_gralloc_fbdev_setSwapInterval(int interval)
{
    assert(framebuffer_device);
    return framebuffer_device->setSwapInterval(framebuffer_device, interval);
}

int hybris_gralloc_fbdev_post(buffer_handle_t handle)
{
    assert(framebuffer_device);
    return framebuffer_device->post(framebuffer_device, handle);
}

int hybris_gralloc_fbdev_width(void)
{
    assert(framebuffer_device);
    return framebuffer_device->width;
}

int hybris_gralloc_fbdev_height(void)
{
    assert(framebuffer_device);
    return framebuffer_device->height;
}

/* ======================================================================
 * dma-buf -> vendor private handle helper, with runtime layout calibration
 *
 * The vendor gralloc private handle layout is not part of any stable ABI:
 * the Qualcomm family alone uses 1 or 2 fds and 22, 23 or 24 ints depending
 * on the gralloc revision, and the field offsets can shift.  Instead of
 * hardcoding a layout in the consumer (wlroots, ...), this helper allocates
 * a few tiny probe buffers through the *vendor* allocator, reads the
 * resulting handles and learns:
 *
 *   - numFds / numInts / magic
 *   - the index of every field we have to fill in
 *
 * The result is cached for the lifetime of the process.  If the vendor
 * gralloc is not usable, every entry point fails with -ENOSYS/-ENOTSUP so
 * the caller can fall back to a CPU path.
 * ====================================================================== */

#define HYBRIS_DMABUF_PROBE_FORMAT HAL_PIXEL_FORMAT_RGBA_8888
#define HYBRIS_DMABUF_PROBE_USAGE \
    (GRALLOC_USAGE_HW_TEXTURE | GRALLOC_USAGE_HW_COMPOSER)

struct hybris_dmabuf_probe {
    buffer_handle_t handle;
    uint32_t stride;      /* in pixels, as returned by the vendor allocator */
    int *ints;            /* alias into handle->data, valid while handle is */
    int num_fds;
    int num_ints;
    uint32_t width;
    uint32_t height;
    uint32_t format;
    uint32_t usage;
};

struct hybris_dmabuf_match {
    const struct hybris_dmabuf_probe *probe;
    int value;
};

struct hybris_dmabuf_flags_entry {
    uint32_t usage;
    uint32_t format;
    int flags;
};

#define HYBRIS_DMABUF_FLAGS_CACHE_SIZE 4

static pthread_mutex_t hybris_dmabuf_mutex = PTHREAD_MUTEX_INITIALIZER;
static struct hybris_gralloc_dmabuf_layout hybris_dmabuf_layout;
static int hybris_dmabuf_layout_state; /* 0 = untried, 1 = valid, < 0 = errno */
static int hybris_dmabuf_gralloc_state = -1; /* -1 = untried, 0 = no, 1 = yes */
static struct hybris_dmabuf_flags_entry
    hybris_dmabuf_flags_cache[HYBRIS_DMABUF_FLAGS_CACHE_SIZE];
static unsigned hybris_dmabuf_flags_cache_count;
static unsigned hybris_dmabuf_flags_cache_next;
static int hybris_dmabuf_next_id = 0x4000;

static uint32_t hybris_dmabuf_bytes_per_pixel(uint32_t hal_format)
{
    switch (hal_format) {
    case HAL_PIXEL_FORMAT_RGBA_8888:
    case HAL_PIXEL_FORMAT_RGBX_8888:
    case HAL_PIXEL_FORMAT_BGRA_8888:
        return 4;
#ifdef HAL_PIXEL_FORMAT_BGRX_8888
    case HAL_PIXEL_FORMAT_BGRX_8888:
        return 4;
#endif
#ifdef HAL_PIXEL_FORMAT_RGBA_F16
    case HAL_PIXEL_FORMAT_RGBA_F16:
        return 8;
#endif
    case HAL_PIXEL_FORMAT_RGB_565:
        return 2;
#ifdef HAL_PIXEL_FORMAT_RGB_888
    case HAL_PIXEL_FORMAT_RGB_888:
        return 3;
#endif
    default:
        return 0;
    }
}

/* Called with hybris_dmabuf_mutex held (or before any thread can race). */
static int hybris_dmabuf_ensure_gralloc(void)
{
    if (hybris_dmabuf_gralloc_state == 1)
        return 0;
    if (hybris_dmabuf_gralloc_state == 0)
        return -ENOSYS;

    hybris_dmabuf_gralloc_state = 0;
#if ANDROID_VERSION_MAJOR >= 10 && !defined(ANDROID_BUILD)
    hybris_ui_initialize();
    if (hybris_ui_check_for_symbol("graphic_buffer_allocator_allocate"))
        hybris_dmabuf_gralloc_state = 1;
#endif
#if !defined(ANDROID_BUILD)
    if (hybris_dmabuf_gralloc_state == 0) {
        const struct hw_module_t *module = NULL;
        if (hw_get_module(GRALLOC_HARDWARE_MODULE_ID, &module) == 0 &&
                module != NULL)
            hybris_dmabuf_gralloc_state = 1;
    }
#else
    hybris_dmabuf_gralloc_state = 1;
#endif
    if (hybris_dmabuf_gralloc_state == 0) {
        fprintf(stderr, "hybris-gralloc: no usable gralloc module, "
                "dma-buf handle helper disabled\n");
        return -ENOSYS;
    }

    /* All of hybris_gralloc_*() assume the module is initialized. */
    hybris_gralloc_initialize(0);
    return 0;
}

static int hybris_dmabuf_probe_alloc(struct hybris_dmabuf_probe *probe,
        uint32_t width, uint32_t height, uint32_t format, uint32_t usage)
{
    int ret;

    memset(probe, 0, sizeof(*probe));
    ret = hybris_gralloc_allocate((int)width, (int)height, (int)format,
            (int)usage, &probe->handle, &probe->stride);
    if (ret != 0 || probe->handle == NULL) {
        if (ret == 0)
            ret = -EIO;
        TRACE("hybris-gralloc: probe allocation %ux%u fmt=%u usage=0x%x "
                "failed: %d", width, height, format, usage, ret);
        probe->handle = NULL;
        return ret;
    }
    probe->num_fds = probe->handle->numFds;
    probe->num_ints = probe->handle->numInts;
    probe->ints = (int *)(probe->handle->data + probe->num_fds);
    probe->width = width;
    probe->height = height;
    probe->format = format;
    probe->usage = usage;
    return 0;
}

static void hybris_dmabuf_probe_release(struct hybris_dmabuf_probe *probe)
{
    if (probe->handle != NULL) {
        /* The handle came from the allocator, so tell it so.  On the HIDL
         * (version == 2) path this ends up in GraphicBufferAllocator::free(). */
        hybris_gralloc_release(probe->handle, 1);
        probe->handle = NULL;
    }
}

/* Return the index whose int is @value in every non-NULL probe, -1 when not
 * found and -2 when several indices match (ambiguous). */
static int hybris_dmabuf_find(const struct hybris_dmabuf_match *matches,
        int count, int num_ints, int exclude)
{
    int i, j, found = -1;

    for (i = 0; i < num_ints; i++) {
        int ok = 1;

        if (i == exclude)
            continue;
        for (j = 0; j < count; j++) {
            if (matches[j].probe == NULL)
                continue;
            if (matches[j].probe->ints[i] != matches[j].value) {
                ok = 0;
                break;
            }
        }
        if (!ok)
            continue;
        if (found >= 0)
            return -2;
        found = i;
    }
    return found;
}

/* The "aligned width" field holds the stride in pixels.  Look for it in the
 * probe with the smallest stride and one with a larger stride; the probe
 * allocated with a width that is not stride-aligned (100x40) disambiguates it
 * from the "unaligned width" field. */
static int hybris_dmabuf_find_width(const struct hybris_dmabuf_probe *a,
        const struct hybris_dmabuf_probe *b,
        const struct hybris_dmabuf_probe *c)
{
    struct hybris_dmabuf_match matches[3];
    int count = 0;
    int idx;

    matches[count].probe = a;
    matches[count].value = (int)a->stride;
    count++;
    if (c != NULL && c->stride != a->stride) {
        matches[count].probe = c;
        matches[count].value = (int)c->stride;
        count++;
    }
    if (b != NULL && b->stride != a->stride &&
            (c == NULL || b->stride != c->stride)) {
        matches[count].probe = b;
        matches[count].value = (int)b->stride;
        count++;
    }

    if (count < 2) {
        /* Not enough probes to tell aligned width from unaligned width;
         * fall back to the canonical QCOM position if it looks sane. */
        if (a->num_ints > 2 && a->ints[2] == (int)a->stride)
            return 2;
        return -1;
    }

    idx = hybris_dmabuf_find(matches, count, a->num_ints, -1);
    if (idx < 0 && a->num_ints > 2 && a->ints[2] == (int)a->stride)
        idx = 2;
    return idx;
}

static int hybris_dmabuf_detect_layout(const struct hybris_dmabuf_probe *a,
        const struct hybris_dmabuf_probe *f,
        const struct hybris_dmabuf_probe *b,
        const struct hybris_dmabuf_probe *c,
        const struct hybris_dmabuf_probe *d,
        const struct hybris_dmabuf_probe *e,
        struct hybris_gralloc_dmabuf_layout *layout)
{
    struct hybris_dmabuf_match matches[4];
    int num_ints = a->num_ints;
    int width_idx, height_idx, uwidth_idx, uheight_idx;
    int format_idx = -1, layer_idx = -1, usage_idx = -1;
    int flags_idx = -1, size_idx, id_idx, magic_idx = -1;
    int i, count;

    if (a->num_fds < 1 || num_ints < 6)
        return -ENOTSUP;

    /* --- magic ------------------------------------------------------- */
    if (a->ints[0] != 0) {
        magic_idx = 0;
    } else {
        for (i = 0; i < num_ints; i++) {
            if (a->ints[i] != 0) {
                magic_idx = i;
                break;
            }
        }
    }
    if (magic_idx < 0)
        return -ENOTSUP;

    /* --- geometry ---------------------------------------------------- */
    width_idx = hybris_dmabuf_find_width(a, b, c);
    if (width_idx < 0) {
        fprintf(stderr, "hybris-gralloc: could not locate the private handle "
                "width/stride field\n");
        return -ENOTSUP;
    }

    count = 0;
    matches[count].probe = a;
    matches[count].value = (int)a->width;
    count++;
    if (b != NULL) {
        matches[count].probe = b;
        matches[count].value = (int)b->width;
        count++;
    }
    if (c != NULL) {
        matches[count].probe = c;
        matches[count].value = (int)c->width;
        count++;
    }
    uwidth_idx = hybris_dmabuf_find(matches, count, num_ints, width_idx);
    if (uwidth_idx < 0)
        uwidth_idx = width_idx + 2;

    count = 0;
    matches[count].probe = a;
    matches[count].value = (int)a->height;
    count++;
    if (b != NULL) {
        matches[count].probe = b;
        matches[count].value = (int)b->height;
        count++;
    }
    if (c != NULL) {
        matches[count].probe = c;
        matches[count].value = (int)c->height;
        count++;
    }
    uheight_idx = hybris_dmabuf_find(matches, count, num_ints, -1);
    if (uheight_idx < 0)
        uheight_idx = width_idx + 3;

    /* The aligned height is not derivable from the requested height in a
     * portable way; the QCOM family keeps it right after the aligned width. */
    height_idx = width_idx + 1;

    /* --- format ------------------------------------------------------ */
    if (d != NULL) {
        count = 0;
        matches[count].probe = a;
        matches[count].value = (int)a->format;
        count++;
        matches[count].probe = d;
        matches[count].value = (int)d->format;
        count++;
        if (b != NULL) {
            matches[count].probe = b;
            matches[count].value = (int)b->format;
            count++;
        }
        format_idx = hybris_dmabuf_find(matches, count, num_ints, -1);
    }
    if (format_idx < 0)
        format_idx = width_idx + 4;

    /* --- layer count (1 on the probe) -------------------------------- */
    count = 0;
    matches[count].probe = a;
    matches[count].value = 1;
    count++;
    if (b != NULL) {
        matches[count].probe = b;
        matches[count].value = 1;
        count++;
    }
    if (c != NULL) {
        matches[count].probe = c;
        matches[count].value = 1;
        count++;
    }
    if (d != NULL) {
        matches[count].probe = d;
        matches[count].value = 1;
        count++;
    }
    layer_idx = hybris_dmabuf_find(matches, count, num_ints, format_idx);
    if (layer_idx < 0)
        layer_idx = width_idx + 6;

    /* --- usage (64 bit: low word + zero high word) ------------------- */
    count = 0;
    matches[count].probe = a;
    matches[count].value = (int)a->usage;
    count++;
    if (e != NULL) {
        matches[count].probe = e;
        matches[count].value = (int)e->usage;
        count++;
    }
    if (b != NULL) {
        matches[count].probe = b;
        matches[count].value = (int)b->usage;
        count++;
    }
    usage_idx = hybris_dmabuf_find(matches, count, num_ints, -1);
    if (usage_idx >= 0 && usage_idx + 1 < num_ints &&
            a->ints[usage_idx + 1] != 0) /* usage is 64 bit, high word 0 */
        usage_idx = -1;
    if (usage_idx < 0)
        usage_idx = width_idx + 9;

    /* --- flags: same allocation parameters, different usage ---------- */
    if (e != NULL) {
        for (i = 0; i < num_ints; i++) {
            if (i == width_idx || i == height_idx || i == uwidth_idx ||
                    i == uheight_idx || i == format_idx || i == layer_idx ||
                    i == usage_idx)
                continue;
            if (a->ints[i] == e->ints[i])
                continue;
            if (f != NULL && a->ints[i] != f->ints[i])
                continue;
            flags_idx = i;
            break;
        }
    }
    if (flags_idx < 0)
        flags_idx = width_idx - 1;

    /* --- 64 bit id: consecutive allocations are ++next_id ------------ */
    id_idx = -1;
    if (f != NULL) {
        int canonical = width_idx + 7;

        if (canonical + 1 < num_ints &&
                f->ints[canonical] == a->ints[canonical] + 1 &&
                f->ints[canonical + 1] == a->ints[canonical + 1]) {
            id_idx = canonical;
        } else {
            for (i = 0; i + 1 < num_ints; i++) {
                if (i == width_idx || i == height_idx || i == uwidth_idx ||
                        i == uheight_idx || i == format_idx ||
                        i == layer_idx || i == usage_idx || i == flags_idx)
                    continue;
                if (f->ints[i] == a->ints[i] + 1 &&
                        f->ints[i + 1] == a->ints[i + 1]) {
                    id_idx = i;
                    break;
                }
            }
        }
    }
    if (id_idx < 0)
        id_idx = width_idx + 7;

    /* --- fields that are always zero for a fresh allocation ---------- */
    size_idx = width_idx + 11;

    /* --- range checks ------------------------------------------------ */
#define HYBRIS_DMABUF_CHECK_IDX(idx) \
    do { \
        if ((idx) < 0 || (idx) >= num_ints) { \
            fprintf(stderr, "hybris-gralloc: calibrated private handle " \
                    "layout does not fit in %d ints (" #idx "=%d)\n", \
                    num_ints, (int)(idx)); \
            return -ENOTSUP; \
        } \
    } while (0)

    HYBRIS_DMABUF_CHECK_IDX(magic_idx);
    HYBRIS_DMABUF_CHECK_IDX(width_idx);
    HYBRIS_DMABUF_CHECK_IDX(height_idx);
    HYBRIS_DMABUF_CHECK_IDX(uwidth_idx);
    HYBRIS_DMABUF_CHECK_IDX(uheight_idx);
    HYBRIS_DMABUF_CHECK_IDX(format_idx);
    HYBRIS_DMABUF_CHECK_IDX(layer_idx);
    HYBRIS_DMABUF_CHECK_IDX(usage_idx);
    HYBRIS_DMABUF_CHECK_IDX(usage_idx + 1);
    HYBRIS_DMABUF_CHECK_IDX(id_idx);
    HYBRIS_DMABUF_CHECK_IDX(id_idx + 1);
    HYBRIS_DMABUF_CHECK_IDX(size_idx);
    HYBRIS_DMABUF_CHECK_IDX(size_idx + 1);
    HYBRIS_DMABUF_CHECK_IDX(size_idx + 2);
    HYBRIS_DMABUF_CHECK_IDX(size_idx + 3);
    HYBRIS_DMABUF_CHECK_IDX(size_idx + 4);
    HYBRIS_DMABUF_CHECK_IDX(size_idx + 6);
    HYBRIS_DMABUF_CHECK_IDX(size_idx + 8);
#undef HYBRIS_DMABUF_CHECK_IDX

    /* --- verification: refuse to hand out a handle if the learned
     *     indices do not reproduce the probe values -------------------- */
    if (a->ints[width_idx] != (int)a->stride ||
            (b != NULL && b->ints[width_idx] != (int)b->stride) ||
            (c != NULL && c->ints[width_idx] != (int)c->stride)) {
        fprintf(stderr, "hybris-gralloc: width/stride field verification "
                "failed (index %d)\n", width_idx);
        return -ENOTSUP;
    }
    if (a->ints[format_idx] != (int)a->format ||
            (d != NULL && d->ints[format_idx] != (int)d->format)) {
        fprintf(stderr, "hybris-gralloc: format field verification failed "
                "(index %d)\n", format_idx);
        return -ENOTSUP;
    }
    if (a->ints[usage_idx] != (int)a->usage ||
            (e != NULL && e->ints[usage_idx] != (int)e->usage)) {
        fprintf(stderr, "hybris-gralloc: usage field verification failed "
                "(index %d)\n", usage_idx);
        return -ENOTSUP;
    }
    if (a->ints[height_idx] < (int)a->height ||
            (b != NULL && b->ints[height_idx] < (int)b->height)) {
        fprintf(stderr, "hybris-gralloc: height field verification failed "
                "(index %d)\n", height_idx);
        return -ENOTSUP;
    }
    if (uheight_idx >= num_ints || a->ints[uheight_idx] != (int)a->height) {
        fprintf(stderr, "hybris-gralloc: unaligned height verification "
                "failed (index %d)\n", uheight_idx);
        return -ENOTSUP;
    }

    memset(layout, 0, sizeof(*layout));
    layout->num_fds = a->num_fds;
    layout->num_ints = num_ints;
    layout->magic = a->ints[magic_idx];
    layout->magic_index = magic_idx;
    layout->flags_index = flags_idx;
    layout->width_index = width_idx;
    layout->height_index = height_idx;
    layout->unaligned_width_index = uwidth_idx;
    layout->unaligned_height_index = uheight_idx;
    layout->format_index = format_idx;
    layout->buffer_type_index = width_idx + 5;
    layout->layer_count_index = layer_idx;
    layout->id_index = id_idx;
    layout->usage_index = usage_idx;
    layout->size_index = size_idx;
    layout->offset_index = size_idx + 1;
    layout->offset_metadata_index = size_idx + 2;
    layout->base_index = size_idx + 3;
    layout->base_metadata_index = size_idx + 5;
    layout->gpuaddr_index = size_idx + 7;
    layout->reserved_size_index =
            (size_idx + 9 < num_ints) ? size_idx + 9 : -1;
    layout->probe_format = a->format;
    layout->probe_usage = a->usage;
    layout->probe_width = (int)a->width;
    layout->probe_height = (int)a->height;
    layout->probe_stride = a->stride;
    layout->probe_flags = (flags_idx >= 0 && flags_idx < num_ints) ?
            a->ints[flags_idx] : 0;

    fprintf(stderr, "hybris-gralloc: calibrated dma-buf handle layout: "
            "numFds=%d numInts=%d magic=0x%08x (idx %d) width=%d height=%d "
            "uwidth=%d uheight=%d format=%d flags=%d usage=%d size=%d "
            "reserved=%d probe stride=%u flags=0x%x\n",
            layout->num_fds, layout->num_ints, (unsigned)layout->magic,
            layout->magic_index, layout->width_index, layout->height_index,
            layout->unaligned_width_index, layout->unaligned_height_index,
            layout->format_index, layout->flags_index, layout->usage_index,
            layout->size_index, layout->reserved_size_index,
            layout->probe_stride, (unsigned)layout->probe_flags);
    return 0;
}

static int hybris_dmabuf_calibrate(void)
{
    struct hybris_dmabuf_probe a, f, b, c, d, e;
    int ret;

    memset(&a, 0, sizeof(a));
    memset(&f, 0, sizeof(f));
    memset(&b, 0, sizeof(b));
    memset(&c, 0, sizeof(c));
    memset(&d, 0, sizeof(d));
    memset(&e, 0, sizeof(e));

    ret = hybris_dmabuf_ensure_gralloc();
    if (ret != 0)
        return ret;

    /* Two identical allocations back to back: the second one has
     * id == first id + 1, which locates the (64 bit) id field. */
    ret = hybris_dmabuf_probe_alloc(&a, 64, 64,
            HYBRIS_DMABUF_PROBE_FORMAT, HYBRIS_DMABUF_PROBE_USAGE);
    if (ret != 0)
        goto out;
    (void)hybris_dmabuf_probe_alloc(&f, 64, 64,
            HYBRIS_DMABUF_PROBE_FORMAT, HYBRIS_DMABUF_PROBE_USAGE);

    /* Different aligned/unaligned dimensions: locates width/height fields. */
    (void)hybris_dmabuf_probe_alloc(&b, 128, 96,
            HYBRIS_DMABUF_PROBE_FORMAT, HYBRIS_DMABUF_PROBE_USAGE);
    (void)hybris_dmabuf_probe_alloc(&c, 100, 40,
            HYBRIS_DMABUF_PROBE_FORMAT, HYBRIS_DMABUF_PROBE_USAGE);

    /* Different format: locates the format field. */
    (void)hybris_dmabuf_probe_alloc(&d, 64, 64,
            HAL_PIXEL_FORMAT_BGRA_8888, HYBRIS_DMABUF_PROBE_USAGE);

    /* Different usage: locates the usage field and the vendor flags field. */
    (void)hybris_dmabuf_probe_alloc(&e, 64, 64,
            HYBRIS_DMABUF_PROBE_FORMAT, GRALLOC_USAGE_HW_TEXTURE);

    ret = hybris_dmabuf_detect_layout(&a,
            f.handle != NULL ? &f : NULL,
            b.handle != NULL ? &b : NULL,
            c.handle != NULL ? &c : NULL,
            d.handle != NULL ? &d : NULL,
            e.handle != NULL ? &e : NULL,
            &hybris_dmabuf_layout);
out:
    hybris_dmabuf_probe_release(&e);
    hybris_dmabuf_probe_release(&d);
    hybris_dmabuf_probe_release(&c);
    hybris_dmabuf_probe_release(&b);
    hybris_dmabuf_probe_release(&f);
    hybris_dmabuf_probe_release(&a);
    return ret;
}

int hybris_gralloc_query_dmabuf_layout(struct hybris_gralloc_dmabuf_layout *layout)
{
    int ret;

    if (layout == NULL)
        return -EINVAL;

    pthread_mutex_lock(&hybris_dmabuf_mutex);
    if (hybris_dmabuf_layout_state == 0) {
        ret = hybris_dmabuf_calibrate();
        if (ret == 0)
            hybris_dmabuf_layout_state = 1;
        else
            hybris_dmabuf_layout_state = ret < 0 ? ret : -EIO;
    }
    if (hybris_dmabuf_layout_state == 1) {
        *layout = hybris_dmabuf_layout;
        ret = 0;
    } else {
        ret = hybris_dmabuf_layout_state;
    }
    pthread_mutex_unlock(&hybris_dmabuf_mutex);
    return ret;
}

/* Learn the vendor "flags" field for a given usage/format by allocating one
 * probe buffer with exactly those parameters.  Must be called with
 * hybris_dmabuf_mutex held. */
static int hybris_dmabuf_flags_for_locked(uint32_t usage, uint32_t hal_format,
        int *flags)
{
    struct hybris_dmabuf_probe probe;
    unsigned i;
    int ret;

    if (usage == hybris_dmabuf_layout.probe_usage &&
            hal_format == hybris_dmabuf_layout.probe_format) {
        *flags = hybris_dmabuf_layout.probe_flags;
        return 0;
    }

    for (i = 0; i < hybris_dmabuf_flags_cache_count; i++) {
        if (hybris_dmabuf_flags_cache[i].usage == usage &&
                hybris_dmabuf_flags_cache[i].format == hal_format) {
            *flags = hybris_dmabuf_flags_cache[i].flags;
            return 0;
        }
    }

    ret = hybris_dmabuf_probe_alloc(&probe, 64, 64, hal_format, usage);
    if (ret != 0) {
        /* We cannot learn the flags, but a handle with the flags of the
         * canonical probe is still more useful than a hard failure. */
        fprintf(stderr, "hybris-gralloc: cannot probe flags for usage=0x%x "
                "format=%u (%d), reusing probe flags 0x%x\n",
                usage, hal_format, ret,
                (unsigned)hybris_dmabuf_layout.probe_flags);
        *flags = hybris_dmabuf_layout.probe_flags;
        return 0;
    }

    if (hybris_dmabuf_layout.flags_index >= 0 &&
            hybris_dmabuf_layout.flags_index < probe.num_ints) {
        *flags = probe.ints[hybris_dmabuf_layout.flags_index];
    } else {
        *flags = hybris_dmabuf_layout.probe_flags;
    }

    i = hybris_dmabuf_flags_cache_next;
    if (i >= HYBRIS_DMABUF_FLAGS_CACHE_SIZE)
        i = 0;
    hybris_dmabuf_flags_cache[i].usage = usage;
    hybris_dmabuf_flags_cache[i].format = hal_format;
    hybris_dmabuf_flags_cache[i].flags = *flags;
    hybris_dmabuf_flags_cache_next = i + 1;
    if (hybris_dmabuf_flags_cache_count < HYBRIS_DMABUF_FLAGS_CACHE_SIZE)
        hybris_dmabuf_flags_cache_count++;

    hybris_dmabuf_probe_release(&probe);
    return 0;
}

int hybris_gralloc_create_dmabuf_handle_ex(int fd, int metadata_fd,
        uint32_t width, uint32_t height, uint32_t stride_bytes,
        uint32_t hal_format, uint32_t usage, uint32_t offset,
        buffer_handle_t *out_handle)
{
    struct hybris_gralloc_dmabuf_layout layout;
    native_handle_t *handle;
    int *ints;
    uint32_t bytes_per_pixel, stride_px;
    uint32_t size;
    uint64_t size64;
    off_t fd_size;
    int flags = 0, ret, i, id;

    if (fd < 0 || out_handle == NULL || width == 0 || height == 0 ||
            stride_bytes == 0)
        return -EINVAL;

    bytes_per_pixel = hybris_dmabuf_bytes_per_pixel(hal_format);
    if (bytes_per_pixel == 0) {
        fprintf(stderr, "hybris-gralloc: unsupported HAL format %u for "
                "dma-buf handle creation\n", hal_format);
        return -ENOTSUP;
    }
    if (stride_bytes % bytes_per_pixel != 0)
        return -EINVAL;
    stride_px = stride_bytes / bytes_per_pixel;
    if (stride_px < width)
        return -EINVAL;

    ret = hybris_gralloc_query_dmabuf_layout(&layout);
    if (ret != 0)
        return ret;

    pthread_mutex_lock(&hybris_dmabuf_mutex);
    ret = hybris_dmabuf_flags_for_locked(usage, hal_format, &flags);
    id = hybris_dmabuf_next_id++;
    pthread_mutex_unlock(&hybris_dmabuf_mutex);
    if (ret != 0)
        return ret;

    handle = native_handle_create(layout.num_fds, layout.num_ints);
    if (handle == NULL)
        return -ENOMEM;

    for (i = 0; i < layout.num_fds; i++) {
        int source;

        if (i == 0)
            source = fd;
        else if (metadata_fd >= 0)
            source = metadata_fd;
        else
            source = fd; /* EGL-only fabrication: duplicate the buffer fd */

        handle->data[i] = dup(source);
        if (handle->data[i] < 0) {
            ret = -errno;
            handle->numFds = i;
            goto error;
        }
        fcntl(handle->data[i], F_SETFD, FD_CLOEXEC);
    }

    ints = handle->data + layout.num_fds;
    memset(ints, 0, (size_t)layout.num_ints * sizeof(int));

    ints[layout.magic_index] = layout.magic;
    if (layout.flags_index >= 0)
        ints[layout.flags_index] = flags;
    ints[layout.width_index] = (int)stride_px;
    ints[layout.height_index] = (int)height;
    ints[layout.unaligned_width_index] = (int)width;
    ints[layout.unaligned_height_index] = (int)height;
    ints[layout.format_index] = (int)hal_format;
    if (layout.buffer_type_index >= 0)
        ints[layout.buffer_type_index] = 0;
    ints[layout.layer_count_index] = 1;
    ints[layout.id_index] = id;
    ints[layout.id_index + 1] = 0;
    ints[layout.usage_index] = (int)(usage & 0xffffffffU);
    ints[layout.usage_index + 1] = 0; /* 64 bit usage, high word */

    /* The vendor mapper overwrites size with lseek(fd), but the vendor EGL
     * looks at it too: report the real dma-buf size when available. */
    fd_size = lseek(fd, 0, SEEK_END);
    if (fd_size > 0) {
        size = (uint64_t)fd_size > UINT32_MAX ?
                UINT32_MAX : (uint32_t)fd_size;
    } else {
        size64 = (uint64_t)stride_bytes * height;
        size = size64 > UINT32_MAX ? UINT32_MAX : (uint32_t)size64;
    }
    ints[layout.size_index] = (int)size;
    ints[layout.offset_index] = (int)offset;
    ints[layout.offset_metadata_index] = 0;

    /* base/base_metadata/gpuaddr and the (optional) reserved tail int are
     * already zero from the memset above. */
    *out_handle = handle;
    return 0;

error:
    for (i = 0; i < handle->numFds; i++)
        close(handle->data[i]);
    native_handle_delete(handle);
    return ret;
}

int hybris_gralloc_create_dmabuf_handle(int fd, int metadata_fd,
        uint32_t width, uint32_t height, uint32_t stride_bytes,
        uint32_t hal_format, uint32_t usage, buffer_handle_t *out_handle)
{
    return hybris_gralloc_create_dmabuf_handle_ex(fd, metadata_fd, width,
            height, stride_bytes, hal_format, usage, 0, out_handle);
}

void hybris_gralloc_destroy_dmabuf_handle(buffer_handle_t handle)
{
    if (handle == NULL)
        return;
    native_handle_close((native_handle_t *)(uintptr_t)handle);
    native_handle_delete((native_handle_t *)(uintptr_t)handle);
}
