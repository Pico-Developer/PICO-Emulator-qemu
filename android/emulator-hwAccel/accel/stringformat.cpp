#include "stringformat.h"
#include <stdio.h>

std::string StringFormatRaw(const char* format, ...) {
    va_list args;
    va_start(args, format);
    auto result = StringFormatWithArgs(format, args);
    va_end(args);
    return  result;
}

std::string StringFormatWithArgs(const char* format, va_list args) {
    std::string result;
    StringAppendFormatWithArgs(&result, format, args);
    return result;
}

void StringAppendFormatRaw(std::string* string, const char* format, ...) {
    va_list args;
    va_start(args, format);
    StringAppendFormatWithArgs(string, format, args);
    va_end(args);
}

void StringAppendFormatWithArgs(std::string* string, const char* format, va_list args) {
    size_t cur_size = string->size();
    size_t extra = 0;
    for (;;) {
        va_list args2;
        va_copy(args2, args);
        int ret = vsnprintf(&(*string)[cur_size], extra, format, args2);
        va_end(args2);

        if(ret == 0) {
            //nothing to do here
            break;
        }
        if(ret > 0) {
            size_t ret_sz = static_cast<size_t>(ret);
            if(extra == 0) {
                //First pass, resize the string and try again
                extra = ret_sz + 1;
                string->resize(cur_size + extra);
                continue;
            }
            if(ret_sz < extra) {
                // second pass or later, success
                string->resize(cur_size + ret_sz);
                return;
            }
        }

        extra += (extra >> 1) + 32;
        string->resize(cur_size + extra);
    }
}
