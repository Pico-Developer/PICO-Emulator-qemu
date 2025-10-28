
#ifndef JSON_OPERATION_H
#define JSON_OPERATION_H
#include <string>
#include <nlohmann/json.hpp>                          // for basic_json, bas...

#include "PlatformInfo.h"

class JsonOperation {
public:
    static JsonOperation* getInstance();
    bool setGlInfo(std::string& vendor,
                   std::string& renderer,
                   std::string& version,
                   std::string& request_version);
    bool setVulkanInfo(std::string& apiVersion,
                       std::string& driverVersion,
                       std::string& vendorId,
                       std::string& deviceId,
                       std::string& deviceType,
                       std::string& deviceName,
                       std::string& request_version);
    bool setCpuInfo(const std::string& cpuInfo);
    bool setMemoryInfo(const std::string& freeMem, const std::string& totalMem);
    bool setOsVersionInfo(const std::string& osVersion);
    bool setDiskInfo(android::DiskInfo* info);
    bool setMemoryInfo(android::MemoryInfo* info);
    bool setIpInfo(const std::string& ip,
                   const std::string& country,
                   const std::string& city);
    bool setResultMessage(int result, const std::string& message);
    bool saveToFile();

private:
    JsonOperation();

private:
    std::string m_jsonFile;
    nlohmann::json m_rootObject;
};

#endif
