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
#pragma once

#include "android/utils/compiler.h"

#ifdef __cplusplus
#include <cstddef>  // for size_t
#include <cstdint>  // for uint8_t
#else
#include <stdbool.h>  // for bool
#include <stddef.h>   // for size_t
#include <stdint.h>   //for uint8_t
#endif

ANDROID_BEGIN_HEADER

typedef struct QAndroidPicoemuAgent {
    // Turns picoemu sharing on/off.
    void (*setEnabled)(bool enabled);

    // Registers a function to call when the guest's picoemu content changes
    // as a result of an action inside the guest. Note that multiple functions
    // can be registered.
    // |cb| is the pointer to the function
    void (*registerGuestPicoemuCallback)(const char* name,
                                         void (*cb)(void*,
                                                    const uint8_t*,
                                                    size_t),
                                         void* context);

    // Sets the contents of the guest picoemu.
    // |buf| is the content to pass, len is the number of bytes in |buf|.
    void (*sendGuestPicoemuContents)(const char* name,
                                     const uint8_t* buf,
                                     size_t len);
} QAndroidPicoemuAgent;

ANDROID_END_HEADER
