#include "android/skin/qt/system-event-observer.h"

#ifdef __APPLE__

#import <AppKit/AppKit.h>

static SystemWakeUpCallback gWakeUpCallback = NULL;

@interface MacSystemEventObserver : NSObject
- (void)systemWillSleep:(NSNotification *)notification;
- (void)systemDidWake:(NSNotification *)notification;
@end

@implementation MacSystemEventObserver

- (void)systemWillSleep:(NSNotification *)notification {
}

- (void)systemDidWake:(NSNotification *)notification {
    if (gWakeUpCallback) {
        gWakeUpCallback();
    }
}

@end

static MacSystemEventObserver *sEventObserver = nil;

void addSystemEventObserver(void* window, SystemWakeUpCallback callback) {
    // window is not used, but it's required by the interface.
    if (sEventObserver) {
        return;
    }

    sEventObserver = [[MacSystemEventObserver alloc] init];

    gWakeUpCallback = callback;

    NSNotificationCenter *center = [[NSWorkspace sharedWorkspace] notificationCenter];

    [center addObserver:sEventObserver
                 selector:@selector(systemWillSleep:)
                     name:NSWorkspaceWillSleepNotification
                   object:nil];

    [center addObserver:sEventObserver
                 selector:@selector(systemDidWake:)
                     name:NSWorkspaceDidWakeNotification
                   object:nil];
}

void removeSystemEventObserver() {
    if (!sEventObserver) {
        return;
    }

    [[[NSWorkspace sharedWorkspace] notificationCenter] removeObserver:sEventObserver];
    [sEventObserver release];
    sEventObserver = nil;
    gWakeUpCallback = NULL;
}

#endif // __APPLE__