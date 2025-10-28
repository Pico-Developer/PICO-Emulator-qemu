#include "android/emulator-nativeInfo/IPInfo.h"

#include <iostream>

namespace android {

static size_t writeFunc(void* ptr, size_t size, size_t nmemb, char* userdata) {
    ((std::string*)userdata)->append(static_cast<char*>(ptr), size * nmemb);
    return size * nmemb;
}

android::IPInfo::IPInfo() {
    curl_global_init(CURL_GLOBAL_DEFAULT);
    m_pCURL = curl_easy_init();
}

android::IPInfo::~IPInfo() {
    if (m_pCURL) {
        curl_easy_cleanup(m_pCURL);
    }
    curl_global_cleanup();
}

std::string IPInfo::getIp() {
    std::string readBuffer;
    if (m_pCURL) {
        CURLcode res;
        curl_easy_setopt(m_pCURL, CURLOPT_TIMEOUT, 5L);
        curl_easy_setopt(m_pCURL, CURLOPT_CONNECTTIMEOUT, 5L);
        curl_easy_setopt(m_pCURL, CURLOPT_URL, "http://httpbin.org/ip");
        curl_easy_setopt(m_pCURL, CURLOPT_WRITEFUNCTION, writeFunc);
        curl_easy_setopt(m_pCURL, CURLOPT_WRITEDATA, &readBuffer);
        res = curl_easy_perform(m_pCURL);
        if(res != CURLE_OK) {
            std::cerr << "getIp curl_easy_perform() failed: "
                      << curl_easy_strerror(res) << std::endl;
        }
    }

    return readBuffer;
}

std::string IPInfo::getCountryAndCity(const std::string& ip) {
    std::string readBuffer;
    if(ip.empty()) {
        std::cerr << "getCountryAndCity ip is empty" << std::endl;
        return readBuffer;
    }

    if (m_pCURL) {
        CURLcode res;
        //std::string strUrl = std::string("http://ip-api.com/json/") + ip;
        std::string strUrl = std::string("http://ipinfo.io/") + ip;
        std::cout << "strUrl is:" << strUrl.c_str() << std::endl;
        curl_easy_setopt(m_pCURL, CURLOPT_TIMEOUT, 5L);
        curl_easy_setopt(m_pCURL, CURLOPT_CONNECTTIMEOUT, 5L);
        curl_easy_setopt(m_pCURL, CURLOPT_URL, strUrl.c_str());
        curl_easy_setopt(m_pCURL, CURLOPT_WRITEFUNCTION, writeFunc);
        curl_easy_setopt(m_pCURL, CURLOPT_WRITEDATA, &readBuffer);
        res = curl_easy_perform(m_pCURL);
        if(res != CURLE_OK) {
            std::cerr << "getCountryAndCity curl_easy_perform() failed: "
                      << curl_easy_strerror(res) << std::endl;
        }
    }
    return readBuffer;
}
}
