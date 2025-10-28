#ifndef OPENGLINFO_H
#define OPENGLINFO_H

#include <string>
namespace emugl {

class OpenglInfo {
public:
    static OpenglInfo* getInstance();

    std::string  getGlVendor() {
        return m_glVendor;
    }
    std::string getGlRenderer() {
        return m_glRenderer;
    }

    std::string getGlVersion() {
        return m_glVersion;
    }
private:
    OpenglInfo();
private:
    std::string m_glVendor;
    std::string m_glRenderer;
    std::string m_glVersion;
};

}
#endif
