#include "win32utils.h"
#include "win32unicodestring.h"
#include "stringformat.h"
#include "logger.h"
#include <stdio.h>
#include <Windows.h>
#include <Shellapi.h>


std::string Win32Utils::quoteCommandLine(std::string commandLine) {
    size_t n = strcspn(commandLine.data(), " \t\v\n");
    if(commandLine[n] == '\0') {
        return std::string(commandLine);
    }

    std::string out("\"");
    n = 0;
    while(commandLine[n]) {
        size_t num_backslashes = 0;
        while(commandLine[n] == '\\') {
            n++;
            num_backslashes++;
        }

        if(!commandLine[n]) {
            for(; num_backslashes > 0; num_backslashes--) {
                out += "\\\\";
            }
            break;
        }

        if(commandLine[n] == '"') {
            for(; num_backslashes > 0; num_backslashes--) {
                out += "\\\\";
            }
            out += "\\\"";
        } else {
            for(; num_backslashes > 0; num_backslashes--) {
                out += "\\";
            }
            out += commandLine[n];
        }
        n++;
    }
    out += '"';
    return out;
}

OSVERSIONINFOEXW Win32Utils::getWindowsVersion() {
    HMODULE hLib;
    OSVERSIONINFOEXW ver;
    ver.dwOSVersionInfoSize = sizeof (ver);
    typedef DWORD (WINAPI *RtlGetVersion_t) (OSVERSIONINFOEXW*);
    hLib = LoadLibraryW(L"Ntdll.dll");
    if(!hLib) {
        printf("load ntdll.dll failed\n");
        return {};
    }
    auto f_RtlGetVersion = (RtlGetVersion_t)GetProcAddress(hLib, "RtlGetVersion");
    if(!f_RtlGetVersion || f_RtlGetVersion(&ver)) {
        printf("getproc address rtlGerVersion fail\n");
        ver = {};
    }
    FreeLibrary(hLib);
    printf("getWindowsVersion get os version info success\n");
    return ver;
}

std::string Win32Utils::getErrorString(DWORD error_code) {
    std::string result;
    LPWSTR error_string = nullptr;
    DWORD format_result = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_ALLOCATE_BUFFER,
                                         nullptr, error_code, 0, (LPWSTR)&error_string, 2, nullptr);
    if(error_string) {
        result = Win32UnicodeString::convertToUtf8(error_string);
        ::LocalFree(error_string);
    } else {
        StringAppendFormat(&result, "Error Code: %li (FormatMessage result: %li)", error_code, format_result);
    }
    return result;
}

ServiceStatus Win32Utils::getServiceStatus(const char *srcName) {
    SC_HANDLE hsrc, hscm;
    SERVICE_STATUS_PROCESS ssStatus;
    DWORD dwBytesNeeded, ec;
    int result;

    hscm = OpenSCManager(NULL, NULL, SC_MANAGER_ENUMERATE_SERVICE);
    if (!hscm) {
        return SVC_ERROR_OPENSCMANAGER;
    }

    hsrc = OpenServiceA(hscm, srcName, SERVICE_QUERY_STATUS);
    if (!hsrc) {
        ec = GetLastError();
        CloseServiceHandle(hscm);
        if (ec == ERROR_SERVICE_DOES_NOT_EXIST)
            return SVC_NOT_FOUND;
        return SVC_ERROR_OPENSERVICE;
    }

    result = QueryServiceStatusEx(hsrc, SC_STATUS_PROCESS_INFO,
        (LPBYTE)&ssStatus, sizeof(ssStatus), &dwBytesNeeded);

    CloseServiceHandle(hsrc);
    CloseServiceHandle(hscm);

    if (result == 0) {
        return SVC_ERROR_QUERYSERVICE;
    }

    return static_cast<ServiceStatus>(ssStatus.dwCurrentState);
}


void Win32Utils::enumerateServices() {
    SC_HANDLE hSCManager;
    //SC_HANDLE hService;
    DWORD dwBytesNeeded;
    DWORD dwServicesReturned;
    DWORD dwResumeHandle = 0;
    LPENUM_SERVICE_STATUS pServices;
    DWORD i;
#ifdef UNICODE
    printf("enumerateServices  defined UNICODE\n");
#else
    printf("enumerateServices  not defined UNICODE\n");
#endif
    hSCManager = OpenSCManager(NULL, NULL, SC_MANAGER_ENUMERATE_SERVICE);
    if(hSCManager == NULL) {
        printf("OpenSCManager failed:%lu\n", GetLastError());
        return;
    }

    dwBytesNeeded = 0;
    if(!EnumServicesStatus(hSCManager, SERVICE_WIN32, SERVICE_STATE_ALL, NULL, 0,
                           &dwBytesNeeded, &dwServicesReturned, &dwResumeHandle)) {
        if(GetLastError() != ERROR_MORE_DATA) {
            printf("111 EnumServiceStatus failed:%lu\n", GetLastError());
            CloseServiceHandle(hSCManager);
            return;
        }

        printf("dwBytesNeded is:%ld; dwServicesReturned:%ld\n", dwBytesNeeded, dwServicesReturned);
        pServices = (LPENUM_SERVICE_STATUS)malloc(dwBytesNeeded);
        if(pServices == NULL) {
            printf("out of memory\n");
            CloseServiceHandle(hSCManager);
            return;
        }

        if(!EnumServicesStatus(hSCManager, SERVICE_WIN32, SERVICE_STATE_ALL, pServices, dwBytesNeeded,
                               &dwBytesNeeded, &dwServicesReturned, &dwResumeHandle)) {
            printf("222 EnumServiceStatus failed %lu\n", GetLastError());
            free(pServices);
            CloseServiceHandle(hSCManager);
            return;
        }
        printf("dwBytesNeded is:%ld; dwServicesReturned:%ld\n", dwBytesNeeded, dwServicesReturned);

        for(i = 0; i < dwServicesReturned; i++) {
            wprintf(L"%-20s %-30s %d\n",
                               pServices[i].lpServiceName,
                               pServices[i].lpDisplayName,
                               pServices[i].ServiceStatus.dwCurrentState);
        }
        free(pServices);
    }
    CloseServiceHandle(hSCManager);
}

bool Win32Utils::isRunAsAdmin()
{
    BOOL b;
    SID_IDENTIFIER_AUTHORITY sia = SECURITY_NT_AUTHORITY;
    PSID pSid = NULL;
    if(!AllocateAndInitializeSid(&sia, 2,
                                 SECURITY_BUILTIN_DOMAIN_RID,
                                 DOMAIN_ALIAS_RID_ADMINS,
                                 0, 0, 0, 0, 0, 0, &pSid)) {
        return  FALSE;
    }

    if(!CheckTokenMembership(NULL, pSid, &b)) {
        FreeSid(pSid);
        return FALSE;
    }

    FreeSid(pSid);
    return !!b;
}

bool Win32Utils::startAsAdmin(const char* params)
{
     char modulePath[MAX_PATH];
    if (GetModuleFileNameA(NULL, modulePath, MAX_PATH) == 0) {
        dprint("start as admin can't find file path\n");
        return false;
    }

    dprint("start As Admin app name is:%s", modulePath);

    SHELLEXECUTEINFOA sei = { sizeof(sei) };
    sei.lpVerb = "runas";
    sei.lpFile = modulePath;
    if(params) {
        sei.lpParameters = params;
    }
    sei.hwnd = NULL;
    sei.nShow = SW_NORMAL;

    bool runAsAdmin = false;
    if (!ShellExecuteExA(&sei)) {
        if (GetLastError() == ERROR_CANCELLED) {
            dprint("start As Admin The user refused to allow privileges elevation Elevation Canceled");
        }
    } else {
        dprint("start As Admin Running as Administrator");
        runAsAdmin = true;
    }
    return runAsAdmin;
}

bool Win32Utils::biosVtxEnabled()
{
    BOOL vtxEnable = IsProcessorFeaturePresent(PF_VIRT_FIRMWARE_ENABLED);
    return vtxEnable == TRUE;
}

std::string Win32Utils::UTF8ToGB(const char *str)
{
    std::string result;
    WCHAR *strSrc;
    LPSTR szRes;

    // 获得临时变量的大小
    int i = MultiByteToWideChar(CP_UTF8, 0, str, -1, NULL, 0);
    strSrc = new WCHAR[i + 1];
    MultiByteToWideChar(CP_UTF8, 0, str, -1, strSrc, i);

    // 获得临时变量的大小
    i = WideCharToMultiByte(CP_ACP, 0, strSrc, -1, NULL, 0, NULL, NULL);
    szRes = new CHAR[i + 1];
    WideCharToMultiByte(CP_ACP, 0, strSrc, -1, szRes, i, NULL, NULL);

    result = szRes;
    delete[] strSrc;
    delete[] szRes;

    return result;
}


