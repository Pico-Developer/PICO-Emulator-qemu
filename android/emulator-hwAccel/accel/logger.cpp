#include "logger.h"

#include <stdio.h>
#include <stdarg.h> // for va_list
#include <Windows.h>

#ifndef DEBUG_TO_STD
#define DEBUG_TO_STD 1
#endif

Logger* Logger::m_pLogger = nullptr;

Logger *Logger::instance()
{
    if(!m_pLogger) {
        m_pLogger = new Logger();
    }
    return m_pLogger;
}

Logger::Logger(const std::string &filePath): logFilePath(filePath) {
    if(logFilePath.empty()) {
        DWORD bufferSize = MAX_PATH;
        char* buffer = new char[bufferSize];
        std::memset(buffer, 0, bufferSize);
        if (GetTempPathA(bufferSize, buffer) > 0) {
            strcat(buffer, "hwAccelApp.txt");
            std::cout << "Temporary directory path: " << buffer << std::endl;
        } else {
            std::cerr << "Failed to get temporary directory path." << std::endl;
        }

        logFilePath = buffer;
        delete[] buffer;
        std::cout << "Logger::Logger output file is:" << logFilePath << std::endl;
    }
    logFile.open(logFilePath, std::ios::app);
    if (!logFile.is_open()) {
        std::cerr << "can't open file: " << logFilePath << std::endl;
    }
}

Logger::~Logger()
{
    if (logFile.is_open()) {
        logFile << "\n";
        logFile.flush();
        logFile.close();
    }
}

static void format_current_time(char* buffer, size_t buflen) {
    time_t rawtime;
    struct tm * timeinfo;

    time(&rawtime);
    timeinfo = localtime(&rawtime);

    strftime(buffer, buflen, "%Y-%m-%d %X", timeinfo);
}

void Logger::log(const std::string &message)
{
    if (logFile.is_open()) {
        std::ostringstream oss;

        char timeStr[80];
        format_current_time(timeStr, sizeof (timeStr));

        oss << timeStr << " - " << message;

        logFile << oss.str();
        logFile.flush();
#ifdef DEBUG_TO_STD
        std::cout << oss.str();
        std::flush(std::cout);
#endif
    }
}

extern "C" void __emu_log_print(const char *file, int line, const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    char msg[3072] = {0};
    vsnprintf(msg, sizeof(msg), fmt, args);
    va_end(args);

    char buffer[4096] = {0};
    snprintf(buffer, sizeof(buffer), "%s:%d  %s", file, line, msg);

    size_t len = strlen(buffer);
    if (buffer[len - 1] != '\n') {
        buffer[len] = '\n';
        buffer[len + 1] = '\0';
    }

    Logger::instance()->log(buffer);
}
