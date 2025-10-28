/*
 * Copyright (c) 2024 ByteDance Ltd.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#include <cstddef>  // for size_t
#include <cstdint>  // for uint8_t

#include "android/emulation/PicoemuPipe.h"            // for PicoemuPipe
#include "android/emulation/control/picoemu_agent.h"  // for QAndroidPicoemu...

static void set_guest_picoemu_callback(const char* name,
                                       void (*cb)(void*,
                                                  const uint8_t*,
                                                  size_t),
                                       void* context) {
    android::emulation::PicoemuPipeManager::registerGuestPicoemuCallback(
            name, [cb, context](const uint8_t* data, size_t size) {
                cb(context, data, size);
            });
}

static void set_guest_picoemu_contents(const char* name,
                                       const uint8_t* buf,
                                       size_t len) {
    const auto pipe = android::emulation::PicoemuPipeManager::getPicoPipe(name);
    if (pipe) {
        pipe->sendGuestPicoemuContents(buf, len);
    }
}

static const QAndroidPicoemuAgent picoemuAgent = {
        .setEnabled = &android::emulation::PicoemuPipeManager::setEnabled,
        .registerGuestPicoemuCallback = set_guest_picoemu_callback,
        .sendGuestPicoemuContents = set_guest_picoemu_contents};

extern "C" const QAndroidPicoemuAgent* const gQAndroidPicoemuAgent =
        &picoemuAgent;
