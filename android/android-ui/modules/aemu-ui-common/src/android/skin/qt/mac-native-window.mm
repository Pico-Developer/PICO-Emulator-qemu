/* Copyright (C) 2015 The Android Open Source Project
 **
 ** This software is licensed under the terms of the GNU General Public
 ** License version 2, as published by the Free Software Foundation, and
 ** may be copied, distributed, and modified under those terms.
 **
 ** This program is distributed in the hope that it will be useful,
 ** but WITHOUT ANY WARRANTY; without even the implied warranty of
 ** MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 ** GNU General Public License for more details.
 */

#include <Carbon/Carbon.h>
#include <Cocoa/Cocoa.h>
#include <QuartzCore/QuartzCore.h>
#import <CoreGraphics/CoreGraphics.h>
#include <algorithm>
#include <cstdlib>
#include <string>
#include <unistd.h>
#include <time.h>
#include <sys/time.h>

#include "android/utils/system.h"
#import "android/skin/qt/mac-native-window.h"
#import "android/skin/qt/vsync-adjust.h"
#import "android/utils/debug.h"

#define WINDOW_LAYER_THRESHOLD kCGDockWindowLevel
#define TOLARENCE_SIZE 1
#define FULLY_OBSCURED_RATIO 0.9
#define DEBUG 0

static void dlogWithTime(int level, const char* fmt, ...) {
#if DEBUG
    struct timeval tv;
    gettimeofday(&tv, NULL);
    time_t now = tv.tv_sec;
    tm* ltm = localtime(&now);
    char timestamp[30];
    size_t len = strftime(timestamp, sizeof(timestamp), "%H:%M:%S", ltm);
    snprintf(timestamp + len, sizeof(timestamp) - len, ".%03d", (int)(tv.tv_usec / 1000));

    char message[1024];
    va_list args;
    va_start(args, fmt);
    vsnprintf(message, sizeof(message), fmt, args);
    va_end(args);

    if (level == 0) {
        dinfo("[%s] %s", timestamp, message);
    } else {
        dwarning("[%s] %s", timestamp, message);
    }
#endif
}

void* getNSWindow(void* ns_view) {
    NSView *view = (NSView *)ns_view;
    if (!view) {
        return NULL;
    }
    Class viewClass = [view class];
    Class nsviewClass = [NSView class];
    if ([viewClass isSubclassOfClass:nsviewClass ]) {
        return [view window];
    } else {
        return view;
    }

}

void nsWindowHideWindowButtons(void* ns_window) {
    NSWindow *window = (NSWindow *)ns_window;
    if (!window) {
        return;
    }
    [[window standardWindowButton:NSWindowCloseButton] setHidden:false];
    [[window standardWindowButton:NSWindowMiniaturizeButton] setHidden:false];
    [[window standardWindowButton:NSWindowZoomButton] setHidden:false];
    [[window standardWindowButton:NSWindowZoomButton] setEnabled:false];
    [window setCollectionBehavior:NSWindowCollectionBehaviorFullScreenAuxiliary];
}

int numHeldMouseButtons() {
    return (int) [NSEvent pressedMouseButtons];
}

void nsWindowAdopt(void *ns_parent, void *ns_child) {
    NSWindow *parent = (NSWindow*)ns_parent, *child = (NSWindow*)ns_child;
    if (!parent || !child || parent == child) {
        return;
    }
    NSWindow* currentParent = [child parentWindow];
    if (currentParent) {
        [currentParent removeChildWindow:child];
    }
    [parent addChildWindow:child ordered:NSWindowAbove];
}

void nsWindowSetContentRoundedCorners(void* ns_window,
                                      float radius,
                                      bool top_left,
                                      bool top_right,
                                      bool bottom_left,
                                      bool bottom_right) {
    NSWindow* window = (NSWindow*)ns_window;
    if (!window) {
        return;
    }

    NSView* contentView = [window contentView];
    if (!contentView) {
        return;
    }

    [contentView setWantsLayer:YES];
    CALayer* layer = [contentView layer];
    if (!layer) {
        return;
    }

    CACornerMask maskedCorners = 0;
    if (top_left) {
        maskedCorners |= kCALayerMinXMinYCorner;
    }
    if (top_right) {
        maskedCorners |= kCALayerMaxXMinYCorner;
    }
    if (bottom_left) {
        maskedCorners |= kCALayerMinXMaxYCorner;
    }
    if (bottom_right) {
        maskedCorners |= kCALayerMaxXMaxYCorner;
    }

    layer.cornerRadius = std::max(0.0f, radius);
    layer.maskedCorners = maskedCorners;
    layer.masksToBounds = radius > 0.0f && maskedCorners != 0;
}

bool isOptionKeyHeld() {
    return (NSEventModifierFlagOption & [NSEvent modifierFlags]) != 0;
}

const char* keyboard_host_layout_name_macImpl() {
    TISInputSourceRef inputSource = TISCopyCurrentKeyboardLayoutInputSource();
    NSString* inputSourceID = (NSString*)TISGetInputSourceProperty(
            inputSource, kTISPropertyInputSourceID);
    return [inputSourceID UTF8String];
}

int openWithDialog(const char* filePath) {
    std::string script = "set filePath to \"" + std::string(filePath) + "\"\n"
                         "set posixPath to POSIX file filePath\n"
                         "tell application \"Finder\"\n"
                         "    open information window of file (posixPath as alias)\n"
                         "end tell";
    std::string command = "osascript -e '" + script + "'";
    return std::system(command.c_str());
}

static NSArray<NSValue*>* subtractRect(NSRect original, NSRect toSubtract) {
    NSRect intersection = NSIntersectionRect(original, toSubtract);
    if (NSIsEmptyRect(intersection)) {
        return @[[NSValue valueWithRect:original]];
    }

    NSMutableArray<NSValue*>* result = [NSMutableArray array];

    // 1. Top rect (part of original above intersection)
    NSRect topRect = NSMakeRect(original.origin.x, original.origin.y,
                                original.size.width,
                                intersection.origin.y - original.origin.y);
    if (topRect.size.height > TOLARENCE_SIZE) {
        [result addObject:[NSValue valueWithRect:topRect]];
    }

    // 2. Bottom rect (part of original below intersection)
    NSRect bottomRect = NSMakeRect(original.origin.x, NSMaxY(intersection),
                                   original.size.width,
                                   NSMaxY(original) - NSMaxY(intersection));
    if (bottomRect.size.height > TOLARENCE_SIZE) {
        [result addObject:[NSValue valueWithRect:bottomRect]];
    }

    // 3. Left rect (part of original to the left of intersection)
    NSRect leftRect = NSMakeRect(original.origin.x, intersection.origin.y,
                                 intersection.origin.x - original.origin.x,
                                 intersection.size.height);
    if (leftRect.size.width > TOLARENCE_SIZE) {
        [result addObject:[NSValue valueWithRect:leftRect]];
    }

    // 4. Right rect (part of original to the right of intersection)
    NSRect rightRect = NSMakeRect(NSMaxX(intersection), intersection.origin.y,
                                  NSMaxX(original) - NSMaxX(intersection),
                                  intersection.size.height);
    if (rightRect.size.width > TOLARENCE_SIZE) {
        [result addObject:[NSValue valueWithRect:rightRect]];
    }

    return result;
}

static bool isFullyTransparentWindow(NSDictionary* info) {
    NSNumber* alpha = info[(id)kCGWindowAlpha];
    // Preserve existing behavior when the window metadata omits alpha.
    return alpha && [alpha doubleValue] <= 0.0;
}

static int calculateObscureStateOnMainThread(void* ns_view) {
    NSView* view = nil;
    NSWindow* currentWindow = nil;
    id obj = (id)ns_view;
    if ([obj isKindOfClass:[NSWindow class]]) {
        currentWindow = (NSWindow*)obj;
        view = [currentWindow contentView];
    } else if ([obj isKindOfClass:[NSView class]]) {
        view = (NSView*)obj;
        currentWindow = [view window];
    }

    if (!view || !currentWindow) {
        dlogWithTime(1, "window handle is nil");
        return INVALID_STATE;
    }
    bool isMiniaturized = [currentWindow isMiniaturized];
    bool isVisible = currentWindow.occlusionState & NSWindowOcclusionStateVisible;
    if (isMiniaturized || !isVisible) {
        dlogWithTime(1, "window is minimized or fully obscured with occlusionState");
        return FULLY_OBSCURED_STATE;
    }

    BOOL isKeyWindow = [currentWindow isKeyWindow];
    if (isKeyWindow) {
        dlogWithTime(1, "is key window: no obscured");
        return NO_OBSCURED_STATE;
    }

    NSRect contentRectInWindowCoords = [[currentWindow contentView] frame];
    NSRect currentRect = [currentWindow convertRectToScreen:contentRectInWindowCoords];
    pid_t currentPID = getpid();
    dlogWithTime(1, "Current window rect: %s", NSStringFromRect(currentRect).UTF8String);

    NSArray<NSScreen*>* screens = [NSScreen screens];
    if (screens.count == 0) {
        return INVALID_STATE;
    }
    // Core Graphics uses the primary display's top-left as its global origin.
    const CGFloat primaryScreenTop = NSMaxY([screens.firstObject frame]);
    NSMutableArray<NSValue*>* realScreenVisibleRects = [NSMutableArray array];
    // Intersect with each screen to exclude gaps in the desktop layout.
    for (NSScreen *screen in screens) {
        NSRect screenFrame = [screen frame];
        NSRect screenIntersection = NSIntersectionRect(currentRect, screenFrame);
        if (!NSIsEmptyRect(screenIntersection)) {
            [realScreenVisibleRects addObject:[NSValue valueWithRect:screenIntersection]];
            dlogWithTime(1, "Screen: %@, frame: %s, window intersection: %s",
                          [screen localizedName] ? [[screen localizedName] UTF8String] : "(null)",
                          NSStringFromRect(screenFrame).UTF8String,
                          NSStringFromRect(screenIntersection).UTF8String);
        }
    }

    CFArrayRef windowInfoArray = CGWindowListCopyWindowInfo(
            kCGWindowListOptionOnScreenAboveWindow, currentWindow.windowNumber);
    if (!windowInfoArray) {
        return INVALID_STATE;
    }
    if (CFArrayGetCount(windowInfoArray) == 0) {
        CFRelease(windowInfoArray);
        return NO_OBSCURED_STATE;
    }
    NSArray *windows = CFBridgingRelease(windowInfoArray);

    // Use the effective area as the initial visible rectangle
    NSMutableArray<NSValue*>* visibleRects = [realScreenVisibleRects mutableCopy];

    // Traverse the window list from bottom to top and calculate the intersection of the window and the valid area
    for (NSDictionary *windowInfo in [windows reverseObjectEnumerator]) {
        NSNumber *ownerPID = windowInfo[(id)kCGWindowOwnerPID];
        if (!ownerPID || [ownerPID integerValue] == currentPID) {
            continue;
        }

        NSNumber *layer = windowInfo[(id)kCGWindowLayer];
        NSString *ownerName = windowInfo[(id)kCGWindowOwnerName];
        NSString *windowName = windowInfo[(id)kCGWindowName];

        if ([layer integerValue] > WINDOW_LAYER_THRESHOLD) {
            continue;
        }

        if ([ownerName isEqualToString:@"Dock"] || [ownerName isEqualToString:@"程序坞"] ||
            [ownerName isEqualToString:@"ControlCenter"] || [ownerName isEqualToString:@"控制中心"] ||
            [ownerName isEqualToString:@"NotificationCenter"] || [ownerName isEqualToString:@"通知中心"] ||
            [ownerName isEqualToString:@"ScreenShot"] || [ownerName isEqualToString:@"截屏"]) {
            continue;
        }

        if ([windowName isEqualToString:@"Menubar"]) {
            continue;
        }

        if (isFullyTransparentWindow(windowInfo)) {
            continue;
        }

        NSDictionary *boundsDict = windowInfo[(id)kCGWindowBounds];
        if (!boundsDict) {
            continue;
        }

        CGRect cgRect;
        if (CGRectMakeWithDictionaryRepresentation((CFDictionaryRef)boundsDict, &cgRect)) {
            NSRect obscuringRect = NSRectFromCGRect(cgRect);
            dlogWithTime(1, "Obscuring rect: %s windowName: %s ownerName: %s pid: %d layer: %d",
                 NSStringFromRect(obscuringRect).UTF8String,
                 windowName ? windowName.UTF8String : "(null)",
                 ownerName ? ownerName.UTF8String : "(null)",
                 (int)[ownerPID integerValue], (int)[layer integerValue]);

            // Convert from Core Graphics (top-left origin) to Cocoa (bottom-left origin)
            obscuringRect.origin.y = primaryScreenTop - obscuringRect.origin.y - obscuringRect.size.height;

            NSMutableArray<NSValue*>* nextVisibleRects = [NSMutableArray array];

            for (NSValue* visibleRectValue in visibleRects) {
                NSRect visibleRect = [visibleRectValue rectValue];
                NSArray<NSValue*>* remainingRects = subtractRect(visibleRect, obscuringRect);
                [nextVisibleRects addObjectsFromArray:remainingRects];
            }
            visibleRects = nextVisibleRects;

            if (visibleRects.count == 0) {
                break;
            }
        }
    }

    if (visibleRects.count == 0) {
        dlogWithTime(0, "Fully obscured");
        return FULLY_OBSCURED_STATE;
    }

    CGFloat initialArea = currentRect.size.width * currentRect.size.height;
    CGFloat visibleArea = 0;
    for (NSValue* rectValue in visibleRects) {
        NSRect visibleRect = [rectValue rectValue];
        dlogWithTime(0, "Visible rect %d: %s", (int)[visibleRects indexOfObject:rectValue], NSStringFromRect(visibleRect).UTF8String);
        visibleArea += [rectValue rectValue].size.width * [rectValue rectValue].size.height;
    }
    dlogWithTime(0, "Visible area: %f, initial area: %f", visibleArea, initialArea);
    if (visibleArea <= initialArea * (1 - FULLY_OBSCURED_RATIO)) {
        dlogWithTime(0, "Fully obscured, 10 percent visible");
        return FULLY_OBSCURED_STATE;
    } else if (visibleArea < initialArea) {
        dlogWithTime(0, "Partially obscured");
        return PARTIAL_OBSCURED_STATE;
    }
    dlogWithTime(0, "No obscured");
    return NO_OBSCURED_STATE;
}

int calculateObscureState(void* ns_view) {
    if ([NSThread isMainThread]) {
        @autoreleasepool {
            return calculateObscureStateOnMainThread(ns_view);
        }
    }
    __block int state = INVALID_STATE;
    dispatch_sync(dispatch_get_main_queue(), ^{
        state = calculateObscureState(ns_view);
    });
    return state;
}
