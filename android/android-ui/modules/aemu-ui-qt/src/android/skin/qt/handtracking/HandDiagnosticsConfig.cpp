#include "android/skin/qt/handtracking/HandDiagnosticsConfig.h"

std::atomic<bool> HandDiagnosticsConfig::s_filterStatsEnabled{false};
std::atomic<bool> HandDiagnosticsConfig::s_zFilterStatsEnabled{false};
std::atomic<bool> HandDiagnosticsConfig::s_pipelineLatencyStatsEnabled{false};
std::atomic<bool> HandDiagnosticsConfig::s_videoInputEnabled{false};
std::atomic<bool> HandDiagnosticsConfig::s_videoInputPlaying{false};
std::atomic<bool> HandDiagnosticsConfig::s_videoInputLooping{true};
std::atomic<bool> HandDiagnosticsConfig::s_videoInputMirrored{false};
std::atomic<uint64_t> HandDiagnosticsConfig::s_videoInputGeneration{0};
std::mutex HandDiagnosticsConfig::s_videoInputPathMutex;
std::string HandDiagnosticsConfig::s_videoInputPath;

bool HandDiagnosticsConfig::isFilterStatsEnabled() {
    return s_filterStatsEnabled.load();
}

void HandDiagnosticsConfig::setFilterStatsEnabled(bool enabled) {
    s_filterStatsEnabled.store(enabled);
}

bool HandDiagnosticsConfig::isZFilterStatsEnabled() {
    return s_zFilterStatsEnabled.load();
}

void HandDiagnosticsConfig::setZFilterStatsEnabled(bool enabled) {
    s_zFilterStatsEnabled.store(enabled);
}

bool HandDiagnosticsConfig::isPipelineLatencyStatsEnabled() {
    return s_pipelineLatencyStatsEnabled.load();
}

void HandDiagnosticsConfig::setPipelineLatencyStatsEnabled(bool enabled) {
    s_pipelineLatencyStatsEnabled.store(enabled);
}

bool HandDiagnosticsConfig::isVideoInputEnabled() {
    return s_videoInputEnabled.load();
}

void HandDiagnosticsConfig::setVideoInputEnabled(bool enabled) {
    if (s_videoInputEnabled.exchange(enabled) != enabled) {
        ++s_videoInputGeneration;
    }
}

std::string HandDiagnosticsConfig::getVideoInputPath() {
    std::lock_guard<std::mutex> lock(s_videoInputPathMutex);
    return s_videoInputPath;
}

void HandDiagnosticsConfig::setVideoInputPath(const std::string& path) {
    {
        std::lock_guard<std::mutex> lock(s_videoInputPathMutex);
        if (s_videoInputPath == path) {
            return;
        }
        s_videoInputPath = path;
    }
    ++s_videoInputGeneration;
}

bool HandDiagnosticsConfig::isVideoInputPlaying() {
    return s_videoInputPlaying.load();
}

void HandDiagnosticsConfig::setVideoInputPlaying(bool playing) {
    s_videoInputPlaying.store(playing);
}

bool HandDiagnosticsConfig::isVideoInputLooping() {
    return s_videoInputLooping.load();
}

void HandDiagnosticsConfig::setVideoInputLooping(bool looping) {
    s_videoInputLooping.store(looping);
}

bool HandDiagnosticsConfig::isVideoInputMirrored() {
    return s_videoInputMirrored.load();
}

void HandDiagnosticsConfig::setVideoInputMirrored(bool mirrored) {
    s_videoInputMirrored.store(mirrored);
}

uint64_t HandDiagnosticsConfig::getVideoInputGeneration() {
    return s_videoInputGeneration.load();
}

void HandDiagnosticsConfig::requestVideoInputRestart() {
    ++s_videoInputGeneration;
}
