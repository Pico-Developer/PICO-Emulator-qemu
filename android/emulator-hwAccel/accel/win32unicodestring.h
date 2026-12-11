#ifndef WIN32UNICODESTRING_H
#define WIN32UNICODESTRING_H

#include <string>
#include <wchar.h>

class Win32UnicodeString
{
public:
    Win32UnicodeString();
    Win32UnicodeString(const char* str, size_t len);
    explicit Win32UnicodeString(const char* str);
    explicit Win32UnicodeString(const std::string& str);

    explicit Win32UnicodeString(size_t size);
    explicit Win32UnicodeString(const wchar_t* str);

    Win32UnicodeString(const Win32UnicodeString& other);

    ~Win32UnicodeString();

    Win32UnicodeString &operator=(const Win32UnicodeString& other);
    Win32UnicodeString &operator=(const wchar_t* str);

    const wchar_t* c_str() const {return mStr ? mStr : L"";}

    wchar_t *data();

    size_t size() const {return mSize;}

    std::string toString() const;
    wchar_t operator[](size_t index) const {return mStr[index];}
    void reset(const char* str, size_t len);
    void reset(const char* str);
    void resize(size_t newSize);

    void append(const wchar_t* other);
    void append(const wchar_t* other, size_t len);
    void append(const Win32UnicodeString& other);

    wchar_t* release();
    static std::string convertToUtf8(const wchar_t* str, int len = -1);

    static int calcUtf8BufferLength(const wchar_t* str, int len = -1);
    static int calcUtf16BufferLength(const char* str, int len = -1);

    static int convertToUtf8(char* outStr, int outLen, const wchar_t* str, int len = -1);
    static int convertFromUtf8(wchar_t* outStr, int outLen, const char* str, int len = -1);

private:
    wchar_t* mStr;
    size_t mSize;
};

#endif // WIN32UNICODESTRING_H
