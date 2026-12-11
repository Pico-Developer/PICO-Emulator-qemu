#ifndef LOGGER_H
#define LOGGER_H

#include <iostream>
#include <fstream>
#include <string>
#include <sstream>
#include <ctime>

#ifdef __cplusplus
extern "C" {
#endif

void __emu_log_print(const char* file,
                     int line,
                     const char* fmt,
                     ...);

#define dprint(fmt, ...)                                \
     __emu_log_print(__FILE__, __LINE__, fmt, ##__VA_ARGS__);
#ifdef __cplusplus
}
#endif

class Logger
{
public:
    static Logger* instance();
    ~Logger();
    void log(const std::string& message);

private:
    Logger(const std::string& filePath = std::string());
private:
    std::ofstream logFile;
    std::string logFilePath;

private:
    static Logger* m_pLogger;
};

#endif // LOGGER_H
