
#pragma once

#include <curl/curl.h>
#include <string>

namespace android {
class IPInfo {
public:
    IPInfo();
    ~IPInfo();
    std::string getIp();
    std::string getCountryAndCity(const std::string& ip);

private:
    CURL* m_pCURL = nullptr;
};
}
