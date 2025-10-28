#ifndef VULKANINFO_H
#define VULKANINFO_H
#include <string>
namespace  emugl {
class VulkanInfo {
public:
    static VulkanInfo* getInstance();

    void setApiVersion(const std::string& version);
    void setDriverVersion(const std::string& driverVersion);
    void setVendorId(const std::string& vendorId);
    void setDeviceId(const std::string& deviceId);
    void setDeviceType(const std::string& deviceType);
    void setDeviceName(const std::string& deviceName);

    std::string getApiVersion() const{
        return m_vulApiVersion;
    }
    std::string getDriverVersion() const {
        return m_vulDriverVersion;
    }
    std::string getVendorId() const {
        return m_vulVendorId;
    }
    std::string getDeviceId() const {
        return m_vulDeviceId;
    }
    std::string getDeviceType() const {
        return m_vulDeviceType;
    }
    std::string getDeviceName() const {
        return m_vulDeviceName;
    }
private:
    VulkanInfo();
private:
    std::string m_vulApiVersion;
    std::string m_vulDriverVersion;
    std::string m_vulVendorId;
    std::string m_vulDeviceId;
    std::string m_vulDeviceType;
    std::string m_vulDeviceName;
};
}
#endif
