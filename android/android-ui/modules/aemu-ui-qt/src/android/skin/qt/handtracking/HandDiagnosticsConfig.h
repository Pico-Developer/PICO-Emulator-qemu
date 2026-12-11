#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

class HandDiagnosticsConfig {
public:
    static bool isFilterStatsEnabled();
    static void setFilterStatsEnabled(bool enabled);

    static bool isZFilterStatsEnabled();
    static void setZFilterStatsEnabled(bool enabled);

    static bool isPipelineLatencyStatsEnabled();
    static void setPipelineLatencyStatsEnabled(bool enabled);

    static bool isVideoInputEnabled();
    static void setVideoInputEnabled(bool enabled);
    static std::string getVideoInputPath();
    static void setVideoInputPath(const std::string& path);
    static bool isVideoInputPlaying();
    static void setVideoInputPlaying(bool playing);
    static bool isVideoInputLooping();
    static void setVideoInputLooping(bool looping);
    static bool isVideoInputMirrored();
    static void setVideoInputMirrored(bool mirrored);
    static uint64_t getVideoInputGeneration();
    static void requestVideoInputRestart();

private:
    static std::atomic<bool> s_filterStatsEnabled;
    static std::atomic<bool> s_zFilterStatsEnabled;
    static std::atomic<bool> s_pipelineLatencyStatsEnabled;
    static std::atomic<bool> s_videoInputEnabled;
    static std::atomic<bool> s_videoInputPlaying;
    static std::atomic<bool> s_videoInputLooping;
    static std::atomic<bool> s_videoInputMirrored;
    static std::atomic<uint64_t> s_videoInputGeneration;
    static std::mutex s_videoInputPathMutex;
    static std::string s_videoInputPath;
};
