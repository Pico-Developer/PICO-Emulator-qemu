#include "aehdmanager.h"
#include "logger.h"

#include <stdio.h>  //for snprintf
#include <fstream>
#include <windows.h>
#include <Shlwapi.h>
#include <algorithm> //for std::remove_if

//log   C:\Users\Admin\AppData\Local\Temp\aehdOutput.txt

static int doProcessHandle(char *command) {
    dprint("beign do ProcessHandle:%s\n", command);

    STARTUPINFOA si;
    PROCESS_INFORMATION pi;

    ZeroMemory(&si, sizeof (si));
    si.cb = sizeof (si);
    si.dwFlags = STARTF_USESHOWWINDOW | STARTF_USESTDHANDLES;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = NULL;

    ZeroMemory(&pi, sizeof(pi));

    if(!CreateProcessA(NULL, command, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
        dprint("do ProcessHandle create process fail\n");
        return -1;
    }

    WaitForSingleObject(pi.hProcess, INFINITE);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    dprint("do ProcessHandle ok\n");
    return 0;
}

AEHDManager *AEHDManager::getInstance()
{
    static AEHDManager aehdMng;
    return &aehdMng;
}

AEHDManager::AEHDManager()
{
    DWORD bufferSize = MAX_PATH;
    char* buffer = new char[bufferSize];
    std::memset(buffer, 0, bufferSize);
    if (GetTempPathA(bufferSize, buffer) > 0) {
        strcat(buffer, "aehdOutput.txt");
    } else {
        dprint("AEHDManager::AEHDManager Failed to get temporary directory path");
    }

    strcpy(m_pOutputFile, buffer);
    delete[] buffer;

    dprint("AEHDManager::AEHDManager log output file is:%s\n", m_pOutputFile);
}

std::pair<int, std::string> AEHDManager::doAEHDAction(AEHD_ACTION action)
{
    char modulePath[MAX_PATH];
    if (GetModuleFileNameA(NULL, modulePath, MAX_PATH) == 0) {
        dprint("start as admin can't find file path\n");
        std::pair<int, std::string> resultPair = std::make_pair(1, "STOPPED");
        return resultPair;
    }

    PathRemoveFileSpecA(modulePath);
    std::string aehdPath = std::string(modulePath) + "\\aehd";

    dprint("doAEHDAction aehd dir is:%s\n", aehdPath.c_str());

    char command[2048] = {0};
    switch (action) {
    case ACTION_CHECK:
        snprintf(command, sizeof (command),
                 "cmd /c %s\\silent_install_safe.bat -v > %s",aehdPath.c_str(), m_pOutputFile);
        break;
    case ACTION_INSTALL:
        snprintf(command, sizeof (command),
                 "cmd /c %s\\silent_install_safe.bat > %s",aehdPath.c_str(), m_pOutputFile);
        break;
    case ACTION_UNINSTALL:
        snprintf(command, sizeof (command),
                 "cmd /c %s\\silent_install_safe.bat -u > %s",aehdPath.c_str(), m_pOutputFile);
        break;
    default:
        snprintf(command, sizeof (command),
                 "cmd /c %s\\silent_install_safe.bat -v > %s",aehdPath.c_str(), m_pOutputFile);
    }

    doProcessHandle(command);

    std::pair<int, std::string> resultPair = std::make_pair(1, "STOPPED");

    std::ifstream file(m_pOutputFile);
    if (!file.is_open()) {
        dprint("check AEHD can not open %s", m_pOutputFile);
    } else {
        std::string line;
        while (std::getline(file, line)) {
            dprint("check AEHD read file:%s", line.c_str());

            size_t pos = line.find("STATE");
            if(pos != std::string::npos) {
                line.erase(std::remove_if(line.begin(), line.end(), isspace), line.end());
                size_t colonPos = line.find(':');
                if (colonPos != std::string::npos) {
                    std::string numberStr = line.substr(colonPos + 1);
                    resultPair.first = std::stoi(numberStr);
                    resultPair.second = line.substr(colonPos + 2);

                    dprint("check AEHD status is:%d, discription: %s",
                           resultPair.first, resultPair.second.c_str());

                }
            }
        }
        file.close();
    }

    return resultPair;
}
