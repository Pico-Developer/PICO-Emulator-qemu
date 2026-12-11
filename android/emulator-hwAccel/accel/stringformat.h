#ifndef STRINGFORMAT_H
#define STRINGFORMAT_H
#include <string>
#include <type_traits>
#include <utility>
#include <stdarg.h>

std::string StringFormatRaw(const char* format, ...);

std::string StringFormatWithArgs(const char* format, va_list args);

void StringAppendFormatRaw(std::string* string, const char* format, ...);

void StringAppendFormatWithArgs(std::string* string, const char* format, va_list args);

inline const char* unpackFormatArg(const std::string& str){
    return str.c_str();
}

template <class T>
constexpr T&& unpackFormatArg(T&& t,
                              typename std::enable_if< std::is_pod<typename std::decay<T>::type >::value >::type* = nullptr) {
    return std::forward<T>(t);
}

template <class... Args>
std::string StringFormat(const char* format, Args&&... args) {
    return StringFormatRaw(format, unpackFormatArg(std::forward<Args>(args))...);
}

template <class... Args>
void StringFormat(std::string* string, const char* format, Args&&... args) {
    StringAppendFormatRaw(string, format, unpackFormatArg(std::forward<Args>(args))...);
}

template <class... Args>
void StringAppendFormat(std::string* string,
                        const char* format,
                        Args&&... args) {
    StringAppendFormatRaw(string, format,
                          unpackFormatArg(std::forward<Args>(args))...);
}
#endif // STRINGFORMAT_H
