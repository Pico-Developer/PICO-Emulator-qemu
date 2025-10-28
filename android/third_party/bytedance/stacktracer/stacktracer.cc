/*
 * Utility stacktrace functions for external/qemu/{android,android-qemu2-glue}
 *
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

#include "android/third_party/bytedance/stacktracer/stacktracer.h"

#ifndef _WIN32
#include <execinfo.h>
#endif
#include <algorithm>
#include <cassert>
#include <iostream>
#include <memory>
#include <string_view>
#include <vector>

#ifndef _WIN32
namespace {

struct FreeDeleter {
    void operator()(char** ptr) {
        if (!ptr) {
            return;
        }
        free(ptr);
    }
};

void __attribute__((noinline))
print_stacktrace_at(const char* func, int line_num, int stack_size) {
    std::vector<void*> callstack(stack_size + 1);
    callstack.back() = nullptr;

    const int n_frames = backtrace(callstack.data(), stack_size);
    std::unique_ptr<char*, FreeDeleter> lines(
            backtrace_symbols(callstack.data(), n_frames));
    if (!lines) {
        std::cerr << "backtrace_symbols() failed in " << func << ":" << line_num
                  << std::endl;
        assert(lines);
    }
    /*
     * Skipping this stack frame, and printStackTrace/print_stack_trace.
     *
     * Note that the two functions might be inlined (likely not, but by linking
     * time optimization)
     */
    const int kNumSkips = std::min(2, n_frames);
    for (int i = 1; i < kNumSkips; i++) {
        auto* borrowed_ptr = (lines.get())[i];
        std::string_view this_line(borrowed_ptr);
        if (this_line.find("print_stacktrace") == std::string_view::npos) {
            std::cerr << this_line << std::endl;
        }
    }
    for (int i = kNumSkips; i < n_frames; i++) {
        std::cerr << (lines.get())[i] << std::endl;
    }
}

}  // end of namespace

#else
void print_stacktrace_at(const char*, int, int) {}
#endif  // endif _WIN32

namespace bytedance {
void printStackTrace(int stack_size) {
    print_stacktrace_at(__func__, __LINE__, stack_size);
}
}  // end of namespace bytedance

void print_stacktrace() {
    print_stacktrace_at(__func__, __LINE__, bytedance::kStackDefaultSize);
}

void print_stacktrace2(int stack_size) {
    print_stacktrace_at(__func__, __LINE__, stack_size);
}
