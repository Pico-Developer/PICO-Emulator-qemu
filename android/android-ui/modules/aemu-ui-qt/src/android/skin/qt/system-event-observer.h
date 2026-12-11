#pragma once

typedef void (*SystemWakeUpCallback)(void);

void addSystemEventObserver(void* window, SystemWakeUpCallback callback);

void removeSystemEventObserver();
