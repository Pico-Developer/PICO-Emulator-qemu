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

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Title bar button callback (max/close)
 * @param windowPtr Qt QWidget* (cast to void*, identifies target window)
 * @param active Max: YES=max/NO=restore; Close: always YES
 */
typedef void (*MacTitleBtnCallback)(void* windowPtr, bool active);

/**
 * @brief Intercept system max button + set callback + native switch
 * @param windowPtr Qt QWidget* (cast to void*, window identifier)
 * @param cb Callback (param1: windowPtr=QWidget*, param2: isMaxed)
 * @param useNative NO=Custom logic only (default)，YES=Use system max/restore
 */
void MacTitleBar_ReplaceMaxBtn(void* windowPtr,
                               MacTitleBtnCallback cb,
                               bool useNative = false);

/**
 * @brief Intercept system close button + set callback + native switch
 * @param windowPtr Qt QWidget* (cast to void*, window identifier)
 * @param cb Callback (param1: windowPtr=QWidget*, param2: active=YES)
 * @param useNative NO=Only custom callback (after callback, default),
 * YES=Retain system close
 */
void MacTitleBar_InterceptCloseBtn(void* windowPtr,
                                   MacTitleBtnCallback cb,
                                   bool useNative = false);

/**
 * @brief Trigger max button click logic externally (same as user clicking the
 * button)
 * @param windowPtr Qt QWidget* (cast to void*, window identifier)
 * @note Will trigger callback and execute max/restore logic (based on useNative
 * configuration)
 */
void MacTitleBar_TriggerMaxBtnClick(void* windowPtr);

#ifdef __cplusplus
}
#endif
