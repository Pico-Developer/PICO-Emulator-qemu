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

/**
 * @file: Utility stacktrace functions for external/qemu/android*
 *
 * print stacktrace, for host-side debugging on Linux and Mac
 *
 * This requires android/rebuild.sh to be executed with the following:
 *
 *  --cmake_option CMAKE_CXX_LINK_FLAGS="-rdynamic" \
 *  --cmake_option CMAKE_C_LINK_FLAGS="-rdynamic"
 *
 * As long as -rdynamic is not given, the function is not really useful and
 * does not have runtime-performance implications. It increases the start-up
 * time marginally only if "-rdynamic" is given at the build time, which is
 * not the case in the production code.
 */

#ifdef __cplusplus
/*
 * C++ client should not use these C versions.
 *
 * These C APIs are exposed for C clients only.
 */
extern "C" {
void print_stacktrace();
void print_stacktrace2(int stack_size);
}

namespace bytedance {
static constexpr int kStackDefaultSize = 256;
/*
 * C++ client should use these C++ versions.
 */
void printStackTrace(int stack_size = kStackDefaultSize);
}  // end of namespace bytedance
#else
void print_stacktrace();
/**
 * Prints stacktrace, overriding the default stack frame size.
 */
void print_stacktrace2(int stack_size);
#endif
