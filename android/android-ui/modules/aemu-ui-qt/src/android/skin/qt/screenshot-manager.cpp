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

#include "android/skin/qt/screenshot-manager.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QSaveFile>

#include "android/emulation/control/ScreenCapturer.h"
#include "android/skin/qt/extended-pages/common.h"
#include "android/skin/qt/extended-pages/recording-manager.h"
#include "android/utils/debug.h"

#define TAG "screenshot-manager"

namespace {

QString trs(const char* text) {
    return QCoreApplication::translate("EmulatorQtWindow", text);
}

bool fail(QString* error, const QString& message) {
    dwarning("%s %s rejected: %s", TAG, __func__, qPrintable(message));
    if (error) {
        *error = message;
    }
    return false;
}

}  // namespace

ScreenshotManager& ScreenshotManager::instance() {
    static ScreenshotManager manager;
    return manager;
}

bool ScreenshotManager::capture(Source source,
                                const QString& requestedFilePath,
                                std::optional<bool> force16By9,
                                Result* result,
                                QString* error) {
    if (!result) {
        return fail(error, "Screenshot result unavailable");
    }
    *result = {};

    QString filePath;
    if (!resolveFilePath(requestedFilePath, &filePath, error)) {
        return false;
    }

    const bool shouldForce16By9 =
            force16By9.value_or(RecordingManager::instance().centerCrop());
    dinfo("%s %s requested: source=%s, path=%s, force16By9=%d", TAG,
          __func__, sourceToString(source), qPrintable(filePath),
          shouldForce16By9);
    auto captured = android::emulation::captureScreenshotImage();
    if (captured.getWidth() == 0 || captured.getHeight() == 0 ||
        captured.getChannels() != 3) {
        return fail(error, trs("Screenshot failed"));
    }

    const QImage imageView(captured.getPixelBuf(), captured.getWidth(),
                           captured.getHeight(), captured.getWidth() * 3,
                           QImage::Format_RGB888);
    const QImage image = imageView.copy();
    if (image.isNull()) {
        return fail(error, trs("Screenshot failed"));
    }

    const QImage output = applyCapturePolicy(image, shouldForce16By9);
    bool saved = !output.isNull() && saveImage(filePath, output);
    if (!saved && shouldForce16By9) {
        dwarning("%s %s 16:9 processing failed; saving original: path=%s",
                 TAG, __func__, qPrintable(filePath));
        saved = saveImage(filePath, image);
    }
    if (!saved) {
        return fail(error, trs("Screenshot failed"));
    }

    result->filePath = filePath;
    result->force16By9 = shouldForce16By9;
    result->previewImage = image;
    return true;
}

bool ScreenshotManager::resolveFilePath(const QString& requestedFilePath,
                                        QString* filePath,
                                        QString* error) const {
    if (requestedFilePath.isEmpty()) {
        const QString saveDirectory = getScreenshotSaveDirectory();
        if (saveDirectory.isEmpty()) {
            return fail(error, trs(
                    "The screenshot save location is not set.<br/>"
                    "Check the settings page and ensure the directory "
                    "exists and is writeable."));
        }
        *filePath = QDir(saveDirectory).absoluteFilePath(
                QDateTime::currentDateTime().toString(
                        "'Screenshot_'yyyyMMddHHmmss'.png'"));
        return true;
    }

    const QFileInfo fileInfo(requestedFilePath);
    if (!fileInfo.isAbsolute() || !requestedFilePath.endsWith(".png") ||
        fileInfo.isDir() || requestedFilePath.contains(QChar('\0'))) {
        return fail(error, trs(
                "filePath must be an absolute PNG file path ending in .png"));
    }
    if (!directoryIsWritable(fileInfo.absolutePath())) {
        return fail(error, trs(
                "Screenshot directory does not exist or is not writable"));
    }
    *filePath = requestedFilePath;
    return true;
}

QImage ScreenshotManager::applyCapturePolicy(const QImage& image,
                                             bool force16By9) const {
    if (image.isNull() || !force16By9) {
        return image;
    }

    const QRect cropRect = centeredCropRect(image.size());
    if (!cropRect.isValid()) {
        return {};
    }
    if (cropRect == image.rect()) {
        return image;
    }

    return image.copy(cropRect);
}

bool ScreenshotManager::saveImage(const QString& filePath,
                                  const QImage& image) const {
    QSaveFile outputFile(filePath);
    return !image.isNull() && outputFile.open(QIODevice::WriteOnly) &&
           image.save(&outputFile, "PNG") && outputFile.commit();
}

QRect ScreenshotManager::centeredCropRect(const QSize& imageSize) {
    const int aspectUnits =
            qMin(imageSize.width() / pico::capture::kAspectRatioWidth,
                 imageSize.height() / pico::capture::kAspectRatioHeight);
    if (aspectUnits <= 0) {
        return {};
    }

    const QSize cropSize(aspectUnits * pico::capture::kAspectRatioWidth,
                         aspectUnits * pico::capture::kAspectRatioHeight);
    const QPoint topLeft((imageSize.width() - cropSize.width()) / 2,
                         (imageSize.height() - cropSize.height()) / 2);
    return QRect(topLeft, cropSize);
}

const char* ScreenshotManager::sourceToString(Source source) {
    switch (source) {
        case Source::Ui:
            return "Ui";
        case Source::Command:
            return "Command";
    }
    return "UNKNOWN";
}
