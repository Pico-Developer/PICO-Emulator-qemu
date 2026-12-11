#include "hypervmanager.h"
#include "logger.h"
#include "win32utils.h"
#include "cpuaccelerator.h"

#include <stdio.h>
#include <fstream>
#include <iostream>
#include <thread>
#include <windows.h>


//log   C:\Users\Admin\AppData\Local\Temp\hypervOutput.txt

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
        dprint("do ProcessHandle create process fail");
        return -1;
    }

    WaitForSingleObject(pi.hProcess, INFINITE);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    dprint("do ProcessHandle wscript ok");
    return 0;
}

HyperVManager *HyperVManager::getInstance()
{
    static HyperVManager hypervMng;
    return &hypervMng;
}

HyperVManager::HyperVManager(QObject* parent)
    :QObject(parent)
{
    DWORD bufferSize = MAX_PATH;
    char* buffer = new char[bufferSize];
    std::memset(buffer, 0, bufferSize);
    if (GetTempPathA(bufferSize, buffer) > 0) {
        strcat(buffer, "hypervOutput.txt");
        std::cout << "Temporary directory path: " << buffer << std::endl;
    } else {
        std::cerr << "Failed to get temporary directory path." << std::endl;
    }
    strcpy(m_pOutputFile, buffer);
    delete[] buffer;

    dprint("HyperVManager::HyperVManager log output file is:%s", m_pOutputFile);
}

static int setCoreIsolation(int v) {
    LONG status;
    HKEY hKey;
    DWORD dwDisposition;

    status = RegCreateKeyExA(
                HKEY_LOCAL_MACHINE,
                "SYSTEM\\CurrentControlSet\\Control\\DeviceGuard\\Scenarios\\HypervisorEnforcedCodeIntegrity",
                0,
                NULL,
                REG_OPTION_NON_VOLATILE,
                KEY_ALL_ACCESS,
                NULL,
                &hKey,
                &dwDisposition
                );

    if (status != ERROR_SUCCESS) {
        dprint("Cannot open/create registry key: %s", status);
        return -1;
    }

    const char valueName[] = "Enabled";
    DWORD dwValue = v;
    status = RegSetValueExA(
                hKey,
                valueName,
                0,
                REG_DWORD,
                (BYTE*)&dwValue,
                sizeof(DWORD)
                );

    if (status != ERROR_SUCCESS) {
        dprint("Cannot set registry value: %s", status);
        RegCloseKey(hKey);
        return -1;
    }

    status = RegCloseKey(hKey);
    if (status != ERROR_SUCCESS) {
        dprint("Cannot close registry key: %s", status);
        return -1;
    }
    dprint("Registry value set successfully.");
    return 0;
}

static int doCloseHyperV(HyperVManager* mng) {
    {
        std::ofstream file(mng->m_pOutputFile);
        if (file.is_open()) {
            file.seekp(0);
            file.clear();
            file << "";
            file.close();
        } else {
            dprint("Unable to open file:%s", mng->m_pOutputFile);
        }
    }

    char command1[2048] = {0};
    snprintf(command1, sizeof (command1),
             "cmd /c dism.exe /Online /Disable-Feature:Containers-DisposableClientVM /NoRestart >> %s",
             mng->m_pOutputFile);
    doProcessHandle(command1);

    char command2[2048] = {0};
    snprintf(command2, sizeof (command2),
             "cmd /c dism.exe /Online /Disable-Feature:Windows-Defender-ApplicationGuard /NoRestart >> %s",
             mng->m_pOutputFile);
    doProcessHandle(command2);

    char command3[2048] = {0};
    snprintf(command3, sizeof (command3),
             "cmd /c dism.exe /Online /Disable-Feature:Microsoft-Hyper-V /NoRestart >> %s",
             mng->m_pOutputFile);
    doProcessHandle(command3);

    char command4[2048] = {0};
    snprintf(command4, sizeof (command4),
             "cmd /c bcdedit /set hypervisorlaunchtype off >> %s",
             mng->m_pOutputFile);
    doProcessHandle(command4);

    setCoreIsolation(0);
    bool rv = mng->closeHyperVFinished();
    int value = rv ? 1 : 0;
    dprint("after close core isolation, close hyperv finished,result is:%d, post WM_USER_MYMESSAGE to mainwindow", value);
    emit mng->sig_closeHyervFinsihed(value);
    return 0;
}

bool HyperVManager::isHyperVEnabled()
{
    CpuAccelerator accel = GetCurrentCpuAccelerator();
    if(accel == CPU_ACCELERATOR_WHPX) {
        dprint("isHyperVEnabled accel is CPU_ACCELERATOR_WHPX, return true");
        return true;
    }
    dprint("isHyperVEnabled return false");
    return false;
}

void HyperVManager::closeHyperV()
{
    std::thread t(doCloseHyperV, this);
    t.detach();
}

bool HyperVManager::closeHyperVFinished()
{
    bool success = true;
    std::ifstream file(m_pOutputFile);
    if (!file.is_open()) {
        dprint("closeHyperVFinished can not open %s", m_pOutputFile);
        success = false;
    } else {
        std::string line;
        std::string zhErr = Win32Utils::UTF8ToGB("错误:");
        while (std::getline(file, line)) {
            dprint("closeHyperVFinished read file:%s", line.c_str());
            if (line.substr(0, 6) == "Error:" || line.substr(0, 5) == zhErr) {
                success = false;
            }
        }
        file.close();
    }
    return success;
}

static int doSetupHyperV(HyperVManager* mng) {
    {
        std::ofstream file(mng->m_pOutputFile);
        if (file.is_open()) {
            file.seekp(0);
            file.clear();
            file << "";
            file.close();
        } else {
            dprint("Unable to open file:%s", mng->m_pOutputFile);
        }
    }

    char command1[2048] = {0};
    snprintf(command1, sizeof (command1),
             "cmd /c dism.exe  /Online /Enable-Feature /All /FeatureName:Microsoft-Hyper-V /NoRestart >> %s",
             mng->m_pOutputFile);
    doProcessHandle(command1);

    char command2[2048] = {0};
    snprintf(command2, sizeof (command2),
             "cmd /c dism.exe /Online /Enable-Feature /All /FeatureName:HypervisorPlatform /NoRestart >> %s",
             mng->m_pOutputFile);
    doProcessHandle(command2);

    setCoreIsolation(1);
    bool rv = mng->setupHyperVFinished();
    int value = rv ? 1 : 0;
    dprint("after open core isolation, setup hyperv finished,result is:%d, "
           "post WM_USER_MYMESSAGE to mainwindow", value);
    emit mng->sig_setupHyervFinsihed(value);
    return 0;
}

void HyperVManager::setupHyperV()
{
    std::thread t(doSetupHyperV, this);
    t.detach();
}

bool HyperVManager::setupHyperVFinished()
{
    bool success = true;
    std::ifstream file(m_pOutputFile);
    if (!file.is_open()) {
        dprint("slot_dismFinished can not open %s", m_pOutputFile);
        success = false;
    } else {
        std::string line;
        std::string zhErr = Win32Utils::UTF8ToGB("错误:");
        while (std::getline(file, line)) {
            dprint("setupHyperVFinished read file:%s", line.c_str());
            if (line.substr(0, 6) == "Error:" || line.substr(0, 5) == zhErr) {
                success = false;
            }
        }
        file.close();
    }
    return success;
}

QString HyperVManager::getWindowsVersion()
{
    QString version =  QString::fromStdString(GetCurrentCpuAcceleratorVersion());
    return version;
}

AndroidCpuAcceleration HyperVManager::getCpuAcceleration()
{
    AndroidCpuAcceleration status = GetCurrentCpuAcceleratorStatusCode();
    dprint(" HyperVManager::getCpuAcceleration return:%d\n", status);
    return status;
}
