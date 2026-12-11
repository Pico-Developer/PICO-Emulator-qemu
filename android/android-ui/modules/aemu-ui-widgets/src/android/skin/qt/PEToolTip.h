/*
 * PEToolTip used for tooltips in the PICO Emulator
 * Copyright (c) 2024 ByteDance Ltd. All rights reserved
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

#ifndef PETOOLTIP_H
#define PETOOLTIP_H

#include <QPoint>
#include <QRect>
#include <QString>
#include <QWidget>

/**
 * @class PEToolTip
 * @brief A utility class for managing tooltip display in a Qt application.
 *
 * The PEToolTip class provides static methods to show, hide, and check the
 * visibility of tooltips within a Qt application. It is intended for use
 * as a utility class; therefore, it cannot be instantiated.
 *
 * Usage Example:
 *   PEToolTip::showText(QPoint(100, 100), "This is a tooltip!", parentWidget);
 *
 * This class relies on Qt's QToolTip for actual tooltip rendering and
 * management.
 */
class PEToolTip {
    // Not do instantiation
    PEToolTip() = delete;

public:
    /**
     * Displays a tooltip at the specified position with given text.
     *
     * @param pos The position (QPoint) where the tooltip will be displayed.
     * @param text The text (QString) content of the tooltip.
     * @param w Optional parent widget (QWidget) for the tooltip. Default is
     * nullptr.
     * @param rect Optional rectangle (QRect) for positioning the tooltip.
     * Default is an empty rectangle.
     * @param msecDisplayTime Optional display time in milliseconds.
     *                        If -1, the tooltip remains until the user moves
     * the mouse away.
     */
    static void showText(const QPoint& pos,
                         const QString& text,
                         QWidget* w = nullptr,
                         const QRect& rect = {},
                         int msecDisplayTime = -1);

    /**
     * Hides the currently visible tooltip.
     */
    static void hideText();

    /**
     * Checks if the tooltip is currently visible.
     *
     * @return true if the tooltip is visible, otherwise false.
     */
    static bool isVisible();

    /**
     * Retrieves the text currently displayed in the tooltip.
     *
     * @return The text (QString) of the tooltip.
     */
    static QString text();
};

#endif  // PETOOLTIP_H
