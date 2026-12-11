/*
 * MacTitlebarHelper: macOS titlebar customization helper for Qt applications
 * (Cocoa + Qt bridge), Public C-style API for Qt integration; Objective-C
 * implementation encapsulated in .mm

 * Copyright (c) 2025 ByteDance Ltd. All rights reserved
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#include "MacTitlebarHelper.h"

#import <Cocoa/Cocoa.h>
#import <objc/runtime.h>
#include <QImage>
#include <QWidget>

// Title bar icon resource paths (centralized management)
#define kTitlebarIconPath_Inactive    @":/pico-dark/mac_titlebar_inactive"
#define kTitlebarIconPath_Active      @":/pico-dark/mac_titlebar_active"
#define kTitlebarIconPath_Max         @":/pico-dark/mac_titlebar_max"
#define kTitlebarIconPath_Restore     @":/pico-dark/mac_titlebar_restore"

// Associates maxinum button delegate instance
static const void *kAssocKey_MaxBtnDelegate = &kAssocKey_MaxBtnDelegate;
// Associates close button delegate instance
static const void *kAssocKey_CloseBtnDelegate = &kAssocKey_CloseBtnDelegate;

#pragma mark - TransparentHoverView
@interface TransparentHoverView : NSView
@end

@implementation TransparentHoverView
- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
}

- (NSView *)hitTest:(NSPoint)aPoint {
    (void)aPoint;
    return nil;
}
@end

#pragma mark - MacTitleBtnBaseDelegate
@interface MacTitleBtnBaseDelegate : NSObject
@property(nonatomic, retain) NSButton *btn;
@property(nonatomic, retain) NSWindow *window;
@property(nonatomic, assign) TransparentHoverView *hoverContainer;
@property(nonatomic, retain) NSImage *inactiveIcon;
@property(nonatomic, retain) NSImage *activeIcon;
@property(nonatomic, assign) BOOL isHovered;
@property(nonatomic, assign) void* windowPtr;
@property(nonatomic, assign) MacTitleBtnCallback cb;
@property(nonatomic, assign) BOOL useNative;


- (instancetype)initWithBtn:(NSButton *)btn
                     window:(NSWindow *)window
              systemButtons:(NSArray<NSButton *> *)systemBtns
                  windowPtr:(void*)windowPtr
                         cb:(MacTitleBtnCallback)cb
                  useNative:(BOOL)useNative;
- (void)configNativeStyle;
- (void)loadIcons:(NSString *)inactivePath activePath:(NSString *)activePath;
- (void)createHoverContainer:(NSArray<NSButton *> *)systemBtns;
- (void)addHoverTrackingArea;
- (void)registerWindowNotifications;
- (void)updateBtnStyle;
@end

@implementation MacTitleBtnBaseDelegate
- (void)setBtn:(NSButton *)btn {
    [_btn release];
    _btn = [btn retain];
}

- (void)setWindow:(NSWindow *)window {
    [_window release];
    _window = [window retain];
}

- (void)setInactiveIcon:(NSImage *)inactiveIcon {
    [_inactiveIcon release];
    _inactiveIcon = [inactiveIcon retain];
}

- (void)setActiveIcon:(NSImage *)activeIcon {
    [_activeIcon release];
    _activeIcon = [activeIcon retain];
}

- (instancetype)initWithBtn:(NSButton *)btn
                     window:(NSWindow *)window
              systemButtons:(NSArray<NSButton *> *)systemBtns
                  windowPtr:(void*)windowPtr
                         cb:(MacTitleBtnCallback)cb
                  useNative:(BOOL)useNative {
    self = [super init];
    if (self) {
        self.btn = btn;
        self.window = window;
        self.windowPtr = windowPtr;
        self.cb = cb;
        self.useNative = useNative;
        self.isHovered = NO;

        [self configNativeStyle];
        [self createHoverContainer:systemBtns];
        [self addHoverTrackingArea];
        [self registerWindowNotifications];
        [self updateBtnStyle];
    }
    return self;
}

- (void)configNativeStyle {
    NSButton *btn = self.btn;
    [btn setBordered:NO];
    [btn setBezelStyle:NSBezelStyleShadowlessSquare];
    [btn setFont:[NSFont systemFontOfSize:0]];
    [btn setImagePosition:NSImageOnly];
    [btn setButtonType:NSButtonTypeMomentaryPushIn];
}

- (void)loadIcons:(NSString *)inactivePath activePath:(NSString *)activePath {
    void (^loadIcon)(NSString *path, NSImage **outIcon) = ^(NSString *path, NSImage **outIcon) {
        QImage qtImg(QString::fromNSString(path));
        if (qtImg.isNull()) {
            NSLog(@"Icon load failed: %@", path);
            *outIcon = nil;
            return;
        }

        CGImageRef cgImg = qtImg.toCGImage();
        *outIcon = [[NSImage alloc] initWithCGImage:cgImg size:NSMakeSize(13, 13)];
        [(*outIcon) setTemplate:NO];
        CGImageRelease(cgImg);
    };

    NSImage *inactiveIcon = nil;
    NSImage *activeIcon = nil;
    loadIcon(inactivePath, &inactiveIcon);
    loadIcon(activePath, &activeIcon);

    self.inactiveIcon = inactiveIcon;
    self.activeIcon = activeIcon;

    [inactiveIcon release];
    [activeIcon release];
}

- (void)createHoverContainer:(NSArray<NSButton *> *)systemBtns {
    if (systemBtns.count == 0) return;

    NSButton *firstBtn = systemBtns.firstObject;
    NSRect firstFrame = firstBtn.frame;
    CGFloat minX = firstFrame.origin.x;
    CGFloat maxX = firstFrame.origin.x + firstFrame.size.width;
    CGFloat y = firstFrame.origin.y;
    CGFloat height = firstFrame.size.height;

    for (NSButton *btn in systemBtns) {
        NSRect frame = btn.frame;
        minX = MIN(minX, frame.origin.x);
        maxX = MAX(maxX, frame.origin.x + frame.size.width);
    }

    TransparentHoverView *container = [[TransparentHoverView alloc] initWithFrame:NSMakeRect(minX, y, maxX - minX, height)];
    [container setWantsLayer:NO];
    [firstBtn.superview addSubview:container positioned:NSWindowBelow relativeTo:firstBtn];

    self.hoverContainer = container;
    [container release];
}

- (void)addHoverTrackingArea {
    if (!self.hoverContainer) return;

    NSTrackingAreaOptions options = NSTrackingMouseEnteredAndExited
    | NSTrackingActiveAlways
    | NSTrackingInVisibleRect
    | NSTrackingEnabledDuringMouseDrag;

    NSTrackingArea *trackingArea = [[NSTrackingArea alloc] initWithRect:self.hoverContainer.bounds
                                                                options:options
                                                                  owner:self
                                                               userInfo:nil];

    [self.hoverContainer addTrackingArea:trackingArea];
    [trackingArea autorelease];
}

- (void)registerWindowNotifications {
    NSNotificationCenter *center = [NSNotificationCenter defaultCenter];
    [center addObserver:self
               selector:@selector(windowActivated:)
                   name:NSWindowDidBecomeKeyNotification
                 object:self.window];
    [center addObserver:self
               selector:@selector(windowDeactivated:)
                   name:NSWindowDidResignKeyNotification
                 object:self.window];
}

- (void)windowActivated:(NSNotification *)note {
    (void)note;
    [self updateBtnStyle];
}

- (void)windowDeactivated:(NSNotification *)note {
    (void)note;
    [self updateBtnStyle];
}

- (void)mouseEntered:(NSEvent *)event {
    (void)event;
    self.isHovered = YES;
    [self.btn setHighlighted:YES];
    [self updateBtnStyle];
}

- (void)mouseExited:(NSEvent *)event {
    (void)event;
    self.isHovered = NO;
    [self.btn setHighlighted:NO];
    [self updateBtnStyle];
}

- (void)updateBtnStyle {
    NSAssert(NO, @"Subclass must override updateBtnStyle");
}

- (void)dealloc {
    [[NSNotificationCenter defaultCenter] removeObserver:self];

    [_btn release];
    [_window release];
    [_inactiveIcon release];
    [_activeIcon release];

    [super dealloc];
}
@end

#pragma mark - MacTitleMaxBtnDelegate
@interface MacTitleMaxBtnDelegate : MacTitleBtnBaseDelegate
@property(nonatomic, retain) NSImage *hoverMaxIcon;
@property(nonatomic, retain) NSImage *hoverRestoreIcon;
@property(nonatomic, assign) BOOL isMaxed;

- (instancetype)initWithWindow:(NSWindow *)window
                 systemZoomBtn:(NSButton *)systemZoomBtn
                 systemButtons:(NSArray<NSButton *> *)systemBtns
                     windowPtr:(void*)windowPtr
                            cb:(MacTitleBtnCallback)cb
                     useNative:(BOOL)useNative;
- (void)maxClicked:(NSButton *)btn;
@end

@implementation MacTitleMaxBtnDelegate
- (void)setHoverMaxIcon:(NSImage *)hoverMaxIcon {
    [_hoverMaxIcon release];
    _hoverMaxIcon = [hoverMaxIcon retain];
}

- (void)setHoverRestoreIcon:(NSImage *)hoverRestoreIcon {
    [_hoverRestoreIcon release];
    _hoverRestoreIcon = [hoverRestoreIcon retain];
}

- (instancetype)initWithWindow:(NSWindow *)window
                 systemZoomBtn:(NSButton *)systemZoomBtn
                 systemButtons:(NSArray<NSButton *> *)systemBtns
                     windowPtr:(void*)windowPtr
                            cb:(MacTitleBtnCallback)cb
                     useNative:(BOOL) useNative {
    NSRect btnFrame = systemZoomBtn.frame;
    NSButton *customBtn = [[NSButton alloc] initWithFrame:btnFrame];

    self = [super initWithBtn:customBtn window:window systemButtons:systemBtns windowPtr:windowPtr cb:cb useNative:useNative];
    if (self) {
        self.isMaxed = [window isZoomed];
        [self loadMaxIcons];
        [self.btn setTarget:self];
        [self.btn setAction:@selector(maxClicked:)];

        [systemZoomBtn setHidden:YES];
        [systemZoomBtn.superview addSubview:self.btn positioned:NSWindowAbove relativeTo:systemZoomBtn];
    }
    [customBtn release];
    return self;
}

- (void)loadMaxIcons {
    [super loadIcons:kTitlebarIconPath_Inactive activePath:kTitlebarIconPath_Active];

    void (^loadIcon)(NSString *path, NSImage **outIcon) = ^(NSString *path, NSImage **outIcon) {
        QImage qtImg(QString::fromNSString(path));
        if (qtImg.isNull()) {
            NSLog(@"Max icon load failed: %@", path);
            *outIcon = nil;
            return;
        }

        CGImageRef cgImg = qtImg.toCGImage();
        *outIcon = [[NSImage alloc] initWithCGImage:cgImg size:NSMakeSize(12, 12)];
        [(*outIcon) setTemplate:NO];
        CGImageRelease(cgImg);
    };

    NSImage *hoverMax = nil;
    NSImage *hoverRestore = nil;
    loadIcon(kTitlebarIconPath_Max, &hoverMax);
    loadIcon(kTitlebarIconPath_Restore, &hoverRestore);

    self.hoverMaxIcon = hoverMax;
    self.hoverRestoreIcon = hoverRestore;

    [hoverMax release];
    [hoverRestore release];
}

- (void)updateBtnStyle {
    if (!self.btn || !self.window) return;

    BOOL isActive = [self.window isKeyWindow];
    BOOL isHovered = self.isHovered;
    NSImage *targetIcon = nil;

    if (isHovered) {
        targetIcon = self.isMaxed ? self.hoverRestoreIcon : self.hoverMaxIcon;
    } else {
        targetIcon = isActive ? self.activeIcon : self.inactiveIcon;
    }

    [self.btn setImage:targetIcon];
}

- (void)maxClicked:(NSButton *)btn {
    (void)btn;

    if (!self.window) return;

    if (self.useNative) {
        [self.window zoom:nil];
        self.isMaxed = [self.window isZoomed];
    } else {
        self.isMaxed = !self.isMaxed;
    }

    [self updateBtnStyle];
    if (self.cb) {
        self.cb(self.windowPtr, self.isMaxed);
    }
}

- (void)dealloc {
    [_hoverMaxIcon release];
    [_hoverRestoreIcon release];
    [super dealloc];
}
@end

#pragma mark - MacTitleCloseBtnDelegate
@interface MacTitleCloseBtnDelegate : NSObject
@property(nonatomic, retain) NSWindow *window;
@property(nonatomic, retain) NSButton *systemCloseBtn;
@property(nonatomic, assign) id systemTarget;
@property(nonatomic, assign) SEL systemAction;
@property(nonatomic, assign) void* windowPtr;
@property(nonatomic, assign) MacTitleBtnCallback cb;
@property(nonatomic, assign) BOOL useNative;

- (instancetype)initWithWindow:(NSWindow *)window windowPtr:(void*)windowPtr cb:(MacTitleBtnCallback)cb useNative:(BOOL)useNative;
- (void)closeClicked:(NSButton *)btn;
@end

@implementation MacTitleCloseBtnDelegate
- (void)setWindow:(NSWindow *)window {
    [_window release];
    _window = [window retain];
}

- (void)setSystemCloseBtn:(NSButton *)systemCloseBtn {
    [_systemCloseBtn release];
    _systemCloseBtn = [systemCloseBtn retain];
}

- (instancetype)initWithWindow:(NSWindow *)window windowPtr:(void*)windowPtr cb:(MacTitleBtnCallback)cb useNative:(BOOL)useNative {
    self = [super init];
    if (self) {
        self.window = window;
        self.windowPtr = windowPtr;
        self.cb = cb;
        self.useNative = useNative;
        self.systemCloseBtn = [window standardWindowButton:NSWindowCloseButton];

        self.systemTarget = self.systemCloseBtn.target;
        self.systemAction = self.systemCloseBtn.action;

        [self.systemCloseBtn setTarget:self];
        [self.systemCloseBtn setAction:@selector(closeClicked:)];
    }
    return self;
}

- (void)closeClicked:(NSButton *)btn {
    (void)btn;

    if (self.cb) {
        self.cb(self.windowPtr, YES);
    }

    // Uncomment to retain system close behavior
    if (self.useNative) {
        if (self.systemTarget && self.systemAction &&
            [self.systemTarget respondsToSelector:self.systemAction]) {
            [self.systemTarget performSelector:self.systemAction withObject:btn];
        }
    }
}

- (void)dealloc {
    if (self.systemCloseBtn && self.systemTarget && self.systemAction) {
        [self.systemCloseBtn setTarget:self.systemTarget];
        [self.systemCloseBtn setAction:self.systemAction];
    }

    [_window release];
    [_systemCloseBtn release];
    [super dealloc];
}
@end

static NSWindow* GetNSWindow(void* windowPtr) {
    if (!windowPtr) {
        NSLog(@"GetNSWindow: Null QWidget* (windowPtr)");
        return nil;
    }

    QWidget* widget = reinterpret_cast<QWidget*>(windowPtr);
    if (!widget || !widget->winId()) {
        NSLog(@"GetNSWindow: Invalid QWidget or winId");
        return nil;
    }

    NSView* toNSView = reinterpret_cast<NSView*>(widget->winId());
    if (!toNSView) {
        NSLog(@"GetNSWindow: Failed to cast winId to NSView*");
        return nil;
    }

    return [toNSView window];
}

#pragma mark - Public API Implementation
void MacTitleBar_ReplaceMaxBtn(void *windowPtr, MacTitleBtnCallback cb, bool useNative) {
    NSWindow *window = GetNSWindow(windowPtr);
    if (!window) return;

    NSButton *closeBtn = [window standardWindowButton:NSWindowCloseButton];
    NSButton *minBtn = [window standardWindowButton:NSWindowMiniaturizeButton];
    NSButton *zoomBtn = [window standardWindowButton:NSWindowZoomButton];
    if (!closeBtn || !minBtn || !zoomBtn) {
        NSLog(@"Failed to get system title bar buttons");
        return;
    }

    NSArray *systemBtns = @[closeBtn, minBtn, zoomBtn];
    MacTitleBtnBaseDelegate *delegate = [[MacTitleMaxBtnDelegate alloc] initWithWindow:window
                                                                         systemZoomBtn:zoomBtn
                                                                         systemButtons:systemBtns
                                                                             windowPtr:windowPtr
                                                                                    cb:cb
                                                                             useNative:useNative
    ];
    objc_setAssociatedObject(window, kAssocKey_MaxBtnDelegate, delegate, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    (void)delegate;
}

void MacTitleBar_TriggerMaxBtnClick(void *windowPtr) {
    NSWindow *window = GetNSWindow(windowPtr);
    if (!window) return;

    MacTitleMaxBtnDelegate *delegate = objc_getAssociatedObject(window, kAssocKey_MaxBtnDelegate);
    if (!delegate) {
        NSLog(@"Max button delegate not found (call MacTitleBar_ReplaceMaxBtn first)");
        return;
    }

    [delegate maxClicked:nil];
}

void MacTitleBar_InterceptCloseBtn(void* windowPtr, MacTitleBtnCallback cb, bool useNative) {
    NSWindow *window = GetNSWindow(windowPtr);
    if (!window) return;

    MacTitleCloseBtnDelegate *delegate = [[MacTitleCloseBtnDelegate alloc] initWithWindow:window windowPtr:windowPtr cb:cb useNative:useNative];
    objc_setAssociatedObject(window, kAssocKey_CloseBtnDelegate, delegate, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
