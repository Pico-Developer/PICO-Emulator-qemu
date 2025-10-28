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
#include <cstdlib>
#include <string>

#include "android/utils/system.h"
#import "android/skin/qt/mac-native-window.h"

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
    [window setCollectionBehavior:NSWindowCollectionBehaviorFullScreenAuxiliary];
}

int numHeldMouseButtons() {
    return (int) [NSEvent pressedMouseButtons];
}

void nsWindowAdopt(void *ns_parent, void *ns_child) {
    NSWindow *parent = (NSWindow*)ns_parent, *child = (NSWindow*)ns_child;
    [parent addChildWindow:child ordered:NSWindowAbove];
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