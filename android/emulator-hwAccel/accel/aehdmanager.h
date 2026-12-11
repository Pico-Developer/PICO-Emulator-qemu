#ifndef AEHDMANAGER_H
#define AEHDMANAGER_H

#include <utility>
#include <string>

class AEHDManager
{
public:
    enum AEHD_ACTION {
        ACTION_CHECK,
        ACTION_INSTALL,
        ACTION_UNINSTALL,
    };
    static AEHDManager* getInstance();
    std::pair<int, std::string> doAEHDAction(AEHD_ACTION action);
private:
    AEHDManager();

public:
    char m_pOutputFile[2048] = {0};
};

#endif // AEHDMANAGER_H
