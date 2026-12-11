#pragma once

#include <stdlib.h>

#include "android/console.h"
#include "android/cmdline-option.h"

#define MAX_FPS 60
#define MID_FPS 24
#define MIN_FPS 1
#define CONFIG_NUMS 3
#define MAX_FPS_CONFIG 2
#define MID_FPS_CONFIG 1
#define MIN_FPS_CONFIG 0
#define WAIT_INTERVAL_MS 400
#define WAIT_TIMES_COUNT 25
#define DETECT_DELAY_MS 10000

inline int getMaxFps() {
    if (getConsoleAgents() && getConsoleAgents()->settings &&
        getConsoleAgents()->settings->android_cmdLineOptions() &&
        getConsoleAgents()->settings->android_cmdLineOptions()->vsync_rate) {
        const char* vsyncRate = getConsoleAgents()->settings->android_cmdLineOptions()->vsync_rate;
        int rate = atoi(vsyncRate);
        return (rate > MID_FPS) ? rate : MID_FPS;  // the minimum value of the max fps is MID_FPS
    }
    return MAX_FPS;
}