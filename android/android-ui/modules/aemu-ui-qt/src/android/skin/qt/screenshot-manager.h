/*
 * Copyright (c) 2026 ByteDance Ltd.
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

#include <QImage>
#include <QRect>
#include <QString>

#include <optional>

// UI 和命令共用截图业务，窗口展示由调用方决定。
class ScreenshotManager {
public:
    enum class Source { Ui, Command };

    struct Result {
        QString filePath;
        QImage previewImage;
        bool force16By9 = false;
    };

    static ScreenshotManager& instance();

    bool capture(Source source,
                 const QString& requestedFilePath,
                 std::optional<bool> force16By9,
                 Result* result,
                 QString* error = nullptr);

    static QRect centeredCropRect(const QSize& imageSize);
    static const char* sourceToString(Source source);

private:
    ScreenshotManager() = default;

    bool resolveFilePath(const QString& requestedFilePath,
                         QString* filePath,
                         QString* error) const;
    QImage applyCapturePolicy(const QImage& image, bool force16By9) const;
    bool saveImage(const QString& filePath, const QImage& image) const;
};
