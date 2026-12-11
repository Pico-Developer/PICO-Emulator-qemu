#include "aemu/base/Version.h"
#include "aemu/base/Log.h"
#include "aemu/base/Compiler.h"                  // for DISALLOW_COPY_AND_ASSIGN
#include "aemu/base/files/PathUtils.h"           // for pj, PathUtils
#include "aemu/base/memory/LazyInstance.h"       // for LazyInstance, LAZY_IN...
#include "android/base/system/System.h"          // for System
#include "android/utils/path.h"
#include "android/utils/file_io.h"
#include "android/utils/dirscanner.h"

#include "aemu/base/LogSaveConfigSystem.h"

#include <stdlib.h>
#include <stdio.h>
#include <string>
#ifdef _MSC_VER
#include "msvc-posix.h"
#include <windows.h>
#else
#include <sys/time.h>  // for gettimeofday, timeval
#include <time.h>      // for localtime, tm, time_t
#endif

namespace android {
namespace base {

const constexpr char kLogDir[] = "qemu-log";

#ifdef _MSC_VER
static HANDLE hLogFile;
#endif

static bool fillLocalTime(time_t now, std::tm* local_time) {
#ifdef _MSC_VER
    return localtime_s(local_time, &now) == 0;
#else
    return localtime_r(&now, local_time) != nullptr;
#endif
}

class LogSaveConfig : public LogOutputHandle {

public:
    LogSaveConfig() {
        m_nInitilized = initialize();
    }
    ~LogSaveConfig() {
        if(m_pLogfd) {
            printf("======= log save config destruction close log fd\n");
            fclose(m_pLogfd);  // 关闭文件
        }
    }

    // Gets a handle to single instance of crash reporter
    static LogSaveConfig* get();

    void doHandle(const std::string& msg){
        //printf("====do handle m_nInitilized is %d, msg %s\n", m_nInitilized, msg.c_str());
        if(m_nInitilized) {
            fprintf(m_pLogfd, "%s", msg.c_str());
            fflush(m_pLogfd);
        }
    }
private:
    DISALLOW_COPY_AND_ASSIGN(LogSaveConfig);
    bool initialize() {
        int success = 0;
        //create  /tempDir/qemu-log directory
        std::string logDir = ::android::base::pj(System::get()->getTempDir(), kLogDir);
        if(!path_exists(logDir.c_str())) {
            success = path_mkdir_if_needed(logDir.c_str(), 0777);
        }
        if(success != 0) {
            printf("create qemu-log fail\n");
            return false;
        }

        // create /tempDir/qemu-log/emu-YYYYMMDD-HHMMSS.log file
        time_t now = time(nullptr);
        std::tm local_time = {};
        char logFileName[80] = "emu.log";
        if (fillLocalTime(now, &local_time)) {
            strftime(logFileName, sizeof(logFileName), "emu-%Y%m%d-%H%M%S.log",
                     &local_time);
        }
        std::string currentLogFile = ::android::base::pj(logDir, logFileName);
        printf("LogSaveConfig======   initialize currentLogFile  %s\n",
               currentLogFile.c_str());
#ifdef _MSC_VER
        auto normalized = PathUtils::recompose(PathUtils::decompose(currentLogFile));
        Win32UnicodeString wpath(normalized);
        const wchar_t* wide_path = wpath.c_str();
        hLogFile = CreateFileW(wide_path, GENERIC_WRITE,
                FILE_SHARE_READ,
                NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (hLogFile == INVALID_HANDLE_VALUE) {
            DWORD error = GetLastError();
            wprintf(L"CreateFileW %ls fail, errorcode: %lu \n", wide_path, error);
            return false;
        }

        int nHandle = _open_osfhandle((long)hLogFile, _O_WRONLY);
    if (nHandle != -1)
        m_pLogfd = _fdopen(nHandle, "w");
#else
        m_pLogfd = android_fopen(currentLogFile.c_str(), "w");
#endif

        System::get()->envSet("PICO_EMU_LOG_PATH", currentLogFile.c_str());
         
        if(m_pLogfd != nullptr && success == 0) {
            return true;
        }
        printf("log save config system initialize return false\n");
        return false;
    }

private:
    bool m_nInitilized = false;
    FILE* m_pLogfd = nullptr;
};

LazyInstance<LogSaveConfig> sLogSaveConfig = LAZY_INSTANCE_INIT;

LogSaveConfig* LogSaveConfig::get() {
    return sLogSaveConfig.ptr();
}

extern "C" {
void log_save_config_init(){
    printf("log__save config init\n");
    LogOutputHandle::setNewHandle(LogSaveConfig::get());
}

}
}
}
