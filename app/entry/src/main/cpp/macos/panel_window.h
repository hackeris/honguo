// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "panel_wire.h"
#include <cerrno>
#include <native_buffer/native_buffer.h>
#include <native_window/external_window.h>
#include <poll.h>
#include <unistd.h>

namespace honguo::panel {

// All OHNativeWindow calls happen on the receiver thread. ArkUI only
// publishes an ID. Surface recreation never drops the most recent picture.
class Window {
public:
    ~Window() { release(); }
    Window() = default;
    Window(const Window &) = delete;
    Window &operator=(const Window &) = delete;

    void release()
    {
        if (window) OH_NativeWindow_DestroyNativeWindow(window);
        window = nullptr;
        width = height = 0;
        stamps = {};
    }

    void discardBuffers()
    {
        if (window) (void)OH_NativeWindow_CleanCache(window);
        release();
    }

    int present(uint64_t id, const Decoder &decoder)
    {
        const Bitmap &frame = decoder.frame;
        if (!window || width != frame.width || height != frame.height) {
            release();
            if (int rc = configure(id, frame)) {
                release();
                return rc;
            }
        }
        OHNativeWindowBuffer *buffer = nullptr;
        int fence = -1;
        int rc = OH_NativeWindow_NativeWindowRequestBuffer(window, &buffer, &fence);
        if (fence >= 0) {
            pollfd pfd{fence, POLLIN, 0};
            if (!rc && (poll(&pfd, 1, 32) <= 0 || !(pfd.revents & POLLIN))) rc = -ETIMEDOUT;
            close(fence);
        }
        if (!buffer) return rc ? rc : -EIO;
        Stamp written;
        uint32_t sequence = 0;
        if (!rc) rc = fill(buffer, decoder, sequence, written);
        if (!rc) rc = OH_NativeWindow_NativeWindowFlushBuffer(window, buffer, -1, Region{});
        if (rc) {
            stamps = {};
            OH_NativeWindow_NativeWindowAbortBuffer(window, buffer);
        } else {
            stamps[sequence % stamps.size()] = {sequence, written};
        }
        return rc;
    }

private:
    OHNativeWindow *window = nullptr;
    uint32_t width = 0, height = 0;
    struct Record { uint32_t sequence{}; Stamp content; };
    // Native buffer sequence numbers identify storage across dequeues.
    // Conflicts only cost one full repaint. Do not retain native buffers.
    std::array<Record, 8> stamps{};

    int configure(uint64_t id, const Bitmap &frame)
    {
        int rc = OH_NativeWindow_CreateNativeWindowFromSurfaceId(id, &window);
        if (rc || !window) return rc ? rc : -EIO;
        width = frame.width;
        height = frame.height;
        rc = OH_NativeWindow_NativeWindowHandleOpt(window, SET_BUFFER_GEOMETRY, int(width), int(height));
        if (!rc) rc = OH_NativeWindow_NativeWindowHandleOpt(window, SET_FORMAT, NATIVEBUFFER_PIXEL_FMT_RGBA_8888);
        if (!rc) rc = OH_NativeWindow_NativeWindowHandleOpt(window, SET_USAGE,
            uint64_t(NATIVEBUFFER_USAGE_CPU_WRITE | NATIVEBUFFER_USAGE_MEM_DMA | NATIVEBUFFER_USAGE_MEM_MMZ_CACHE));
        if (!rc) rc = OH_NativeWindow_NativeWindowSetScalingModeV2(window, OH_SCALING_MODE_SCALE_TO_WINDOW_V2);
        if (!rc) rc = OH_NativeWindow_NativeWindowHandleOpt(window, SET_TIMEOUT, 16);
        return rc;
    }

    int fill(OHNativeWindowBuffer *buffer, const Decoder &decoder, uint32_t &sequence, Stamp &written)
    {
        auto *handle = OH_NativeWindow_GetBufferHandleFromNative(buffer);
        if (!handle || handle->width != int(width) || handle->height != int(height) ||
            handle->format != NATIVEBUFFER_PIXEL_FMT_RGBA_8888 || handle->stride < int(width * 4) ||
            handle->stride % 4 || handle->size < 0 ||
            size_t(handle->size) < size_t(height - 1) * handle->stride + width * 4) return -ERANGE;
        OH_NativeBuffer *native = nullptr;
        int rc = OH_NativeBuffer_FromNativeWindowBuffer(buffer, &native);
        if (rc || !native) return rc ? rc : -EIO;
        void *dst = nullptr;
        rc = OH_NativeBuffer_Map(native, &dst);
        if (rc) return rc;
        sequence = OH_NativeBuffer_GetSeqNum(native);
        const auto &record = stamps[sequence % stamps.size()];
        if (dst) decoder.copy(static_cast<uint8_t *>(dst), handle->stride,
            sequence == record.sequence ? record.content : Stamp{}, &written);
        rc = OH_NativeBuffer_Unmap(native);
        return dst ? rc : -EFAULT;
    }
};

} // namespace honguo::panel
