#ifndef WIN32UTILS_H
#define WIN32UTILS_H


#include <memory> // 包含智能指针头文件
#include <Windows.h>
#include <string>
#include <string_view>
#include <optional>

typedef enum {
    SVC_ERROR_OPENSCMANAGER = -3,
    SVC_ERROR_OPENSERVICE = -2,
    SVC_ERROR_QUERYSERVICE = -1,
    SVC_NOT_FOUND = 0,
    SVC_STOPPED = SERVICE_STOPPED,
    SVC_START_PENDING = SERVICE_START_PENDING,
    SVC_STOP_PENDING = SERVICE_STOP_PENDING,
    SVC_RUNNING = SERVICE_RUNNING,
    SVC_CONTINUE_PENDING = SERVICE_CONTINUE_PENDING,
    SVC_PAUSE_PENDING = SERVICE_PAUSE_PENDING,
    SVC_PAUSED = SERVICE_PAUSED,
} ServiceStatus;

class Win32Utils
{
public:
    static std::string quoteCommandLine(std::string commandLine);
    static std::string getErrorString(DWORD error_code);
    static OSVERSIONINFOEXW getWindowsVersion();
    static void enumerateServices();
    static bool isRunAsAdmin();
    static bool startAsAdmin(const char* params);
    static bool biosVtxEnabled();

    struct HandleCloser {
        void operator()(HANDLE h) const {::CloseHandle(h);}
    };

    using ScopedHandle = std::unique_ptr<void, HandleCloser>;

    static ServiceStatus getServiceStatus(const char* srcName);
    static std::string UTF8ToGB(const char *str);
};

#endif // WIN32UTILS_H
