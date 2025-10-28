#include "JsonOperation.h"

#include "aemu/base/files/PathUtils.h"           // for pj, PathUtils
#include "android/base/system/System.h"          // for System
#include "android/utils/path.h"
#include "android/utils/file_io.h"

#include <sstream>


JsonOperation *JsonOperation::getInstance()
{
    static JsonOperation mJsonOperation;
    return &mJsonOperation;
}

bool JsonOperation::setGlInfo(std::string &vendor,
                              std::string &renderer,
                              std::string &version,
                              std::string& request_version)
{
    size_t pos = vendor.find("(");
    if (pos != std::string::npos) {
        vendor = vendor.substr(pos + 1);
        vendor.erase(vendor.length() - 1);
    }

    pos = renderer.find("(");
    if (pos != std::string::npos) {
        renderer = renderer.substr(pos + 1);
        renderer.erase(renderer.length() - 1);
    }

    pos = version.find("(");
    if (pos != std::string::npos) {
        version = version.substr(pos + 1);
        version.erase(version.length() - 1);
    }


    nlohmann::json glObj = nlohmann::json::object();
    glObj["version"] = version;
    glObj["vendor"] = vendor;
    glObj["renderer"] = renderer;
    glObj["request_version"] = request_version;

    m_rootObject["opengl_info"] = glObj;
    return true;
}

bool JsonOperation::setVulkanInfo(std::string &apiVersion,
                                  std::string &driverVersion,
                                  std::string &vendorId,
                                  std::string &deviceId,
                                  std::string &deviceType,
                                  std::string &deviceName,
                                  std::string& request_version)
{
    nlohmann::json vulkanObj = nlohmann::json::object();
    vulkanObj["api_version"] = apiVersion;
    vulkanObj["driver_version"] = driverVersion;
    vulkanObj["vendor_id"] = vendorId;
    vulkanObj["device_id"] = deviceId;
    vulkanObj["device_type"] = deviceType;
    vulkanObj["device_name"] = deviceName;
    vulkanObj["request_version"] = request_version;
    m_rootObject["vulkan_info"] = vulkanObj;
    return true;
}

bool JsonOperation::setCpuInfo(const std::string &cpuInfo)
{
    m_rootObject["cpu_info"] = cpuInfo;
    return true;
}

bool JsonOperation::setMemoryInfo(const std::string &freeMem, const std::string &totalMem)
{
    nlohmann::json memObj = nlohmann::json::object();
    memObj["total_memory"] = totalMem;
    memObj["free_memory"] = freeMem;
    m_rootObject["memory_info"] = memObj;
    return true;
}

bool JsonOperation::setOsVersionInfo(const std::string &osVersion)
{
    m_rootObject["os_version"] = osVersion;
    return true;
}

static std::string capacityToStr(uint64_t size) {
    if(size > (1024 * 1024 * 1024LU)) {
        double capacity = ((double)size) / (1024 * 1024 * 1024LU);
        std::stringstream ss;
        ss << std::fixed << std::setprecision(1) << capacity << "T";
        return ss.str();
    }

    if(size > (1024 * 1024LU)) {
        double capacity = (double)size / (1024 * 1024LU);
        std::stringstream ss;
        ss << std::fixed << std::setprecision(1) << capacity << "G";
        return ss.str();
    }

    if(size > 1024) {
        double capacity = (double)size / 1024;
        std::stringstream ss;
        ss << std::fixed << std::setprecision(1) << capacity << "M";
        return ss.str();
    }

    std::stringstream ss;
    ss << size << "K";
    return ss.str();
}

bool JsonOperation::setDiskInfo(android::DiskInfo *info)
{
    m_rootObject["disk_info"] = nlohmann::json::array();

    nlohmann::json totalObj = nlohmann::json::object();

    totalObj["disk_name"] = info->allItem.diskName;
    totalObj["total_capacity"] = capacityToStr(info->allItem.diskTotal);
    totalObj["free_capacity"] = capacityToStr(info->allItem.diskTotal - info->allItem.diskUse);
    std::stringstream ss;
    ss << info->allItem.diskUsePer << "%";
    totalObj["use_percent"] = ss.str();
    m_rootObject["disk_info"].push_back(totalObj);

    for(int i=0; i<info->items.size(); i++) {
        nlohmann::json itemObj = nlohmann::json::object();

        itemObj["disk_name"] = info->items.at(i).diskName;
        itemObj["total_capacity"] = capacityToStr(info->items.at(i).diskTotal);
        itemObj["free_capacity"] = capacityToStr(info->items.at(i).diskTotal - info->items.at(i).diskUse);
        std::stringstream ss;
        ss << info->items.at(i).diskUsePer << "%";
        itemObj["use_percent"] = ss.str();
        m_rootObject["disk_info"].push_back(itemObj);
    }
    return true;
}

bool JsonOperation::setMemoryInfo(android::MemoryInfo *info)
{
    nlohmann::json memObj = nlohmann::json::object();
    memObj["total_memory"] = capacityToStr(info->totalMemory);
    memObj["free_memory"] = capacityToStr(info->availMemory);
    m_rootObject["memory_info"] = memObj;
    return true;
}

bool JsonOperation::setIpInfo(const std::string &ip,
                              const std::string& country,
                              const std::string& city) {
    nlohmann::json ipObj = nlohmann::json::object();
    ipObj["ip"] = ip;
    ipObj["country"] = country;
    ipObj["city"] = city;
    m_rootObject["ip_info"] = ipObj;
    return true;
}

bool JsonOperation::setResultMessage(int result, const std::string& message)
{
    m_rootObject["message"] = message;
    m_rootObject["result"] = result;
    return true;
}

bool JsonOperation::saveToFile()
{
    std::string filePath = ::android::base::pj(::android::base::System::get()->getTempDir(), "nativeInfo.json");

    if(path_exists(filePath.c_str())) {
        ::android::base::System::get()->deleteFile(filePath);
    }

#ifdef _MSC_VER
    auto normalized = ::android::base::PathUtils::recompose(::android::base::PathUtils::decompose(filePath));
    ::android::base::Win32UnicodeString wpath(normalized);
    const wchar_t* wide_path = wpath.c_str();
    HANDLE hLogFile = CreateFileW(wide_path, GENERIC_WRITE,
                           FILE_SHARE_READ,
                           NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hLogFile == INVALID_HANDLE_VALUE) {
        DWORD error = GetLastError();
        wprintf(L"CreateFileW %ls fail, errorcode: %lu \n", wide_path, error);
        return false;
    }

    int nHandle = _open_osfhandle((long)hLogFile, _O_WRONLY);
    if (nHandle != -1) {
        FILE*  jsonfd = _fdopen(nHandle, "w");
        fprintf(jsonfd, "%s", m_rootObject.dump().c_str());
        fflush(jsonfd);
        fclose(jsonfd);  // 关闭文件
    }

#else
    FILE*  jsonfd = android_fopen(filePath.c_str(), "w");
    fprintf(jsonfd, "%s", m_rootObject.dump().c_str());
    fflush(jsonfd);
    fclose(jsonfd);  // 关闭文件

#endif
    return true;
}

JsonOperation::JsonOperation()
{
    m_rootObject = nlohmann::json::object();
}
