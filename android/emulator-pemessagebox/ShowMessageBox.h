/*
 * It's designed to display a prompt window in a console application, creating a
 * separate process with a Qt window internally

 * Copyright 2024 ByteDance Ltd. All rights reserved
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

#include <string>
#include <vector>

struct EmuMessageBox {
    enum class Icon {
        NoIcon = 0,
        Information = 1,
        Warning = 2,
        Critical = 3,
        Question = 4
    };

    enum class Button {
        NoButton = 0x00,
        Cancel = 0x01,
        Ok = 0x02,
        No = 0x04,
        Yes = 0x08,
        Escape = 0x10,
    };

    /**
     * Displays a message box with the specified text and title
     * and wait result
     * @param text The message text to be displayed in the message box
     * @param title The title of the message box
     * @param icon The icon to be displayed in the message box
     * @param textArgs Arguments used to replace placeholders in the message text
     * @return The result of the message box (e.g., user choice)
     */
    static Button show(std::string text,
                       std::string title = "Tip",
                       Icon icon = Icon::NoIcon,
                       std::vector<std::string> textArgs = {});

    static void configureInteractiveErrorDialog(int argc,
                                                char** argv,
                                                bool noQt = false);

    /**
     * Displays a message box with the specified text and title
     * and return immediately
     * @param text The message text to be displayed in the message box
     * @param title The title of the message box
     * @param icon The icon to be displayed in the message box
     * @return The result of the message box (e.g., user choice)
     */
    static void showNoWait(std::string text,
                       std::string title = "Tip",
                       Icon icon = Icon::NoIcon);
};