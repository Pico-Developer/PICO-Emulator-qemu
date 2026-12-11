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

#include "media-conversion-task.h"
#include "aemu/base/ScopeGuard.h"
#include "android/utils/debug.h"

#include <QMetaObject>
#include <QThread>

// ------------------------- ConversionTaskBase -------------------------

ConversionTaskBase::ConversionTaskBase(const QString& inputPath,
                                       const QString& outputPath,
                                       const QSize& videoSize,
                                       int fps)
    : QObject(nullptr),
      inputPath_(inputPath),
      outputPath_(outputPath),
      videoSize_(videoSize),
      fps_(fps) {}

ConversionTaskBase::~ConversionTaskBase() = default;

void ConversionTaskBase::start() {
    // Run start logic in the task's thread. If already in that thread, call
    // directly; otherwise queue to the worker thread.
    auto runStart = [this]() {
        bool expected = false;
        if (!running_.compare_exchange_strong(expected, true,
                                              std::memory_order_acq_rel)) {
            // Another run is already active; ignore duplicate start.
            return;
        }

        if (isStopRequested()) {
            emit cancelled();
            emit finished(false, outputPath());
            running_.store(false, std::memory_order_release);
            return;
        }
        emit started();
        executeTask();
        running_.store(false, std::memory_order_release);
    };

    if (QThread::currentThread() == thread()) {
        runStart();
    } else {
        QMetaObject::invokeMethod(this, runStart, Qt::QueuedConnection);
    }
}

void ConversionTaskBase::stop() {
    // Thread-safe, idempotent cancellation request.
    stopRequested_.store(true, std::memory_order_release);
}

// ---------------------- FileCopyTask -----------------------

FileCopyTask::FileCopyTask(const QString& inputPath,
                           const QString& outputPath,
                           const QSize& videoSize,
                           int fps)
    : ConversionTaskBase(inputPath, outputPath, videoSize, fps) {}

void FileCopyTask::executeTask() {
    QFile sourceFile(inputPath());
    QFile destFile(outputPath());

    android::base::ScopeGuard exitAction([&sourceFile, &destFile]() {
        sourceFile.close();
        destFile.close();
    });

    if (!openFiles(sourceFile, destFile)) {
        emit finished(false, outputPath());
        return;
    }

    QByteArray buffer;
    const qint64 chunkSize = 512 * 1024;  // 512 KiB
    buffer.resize(static_cast<int>(chunkSize));

    int lastPercent = -1;
    qint64 bytesCopied = 0;
    qint64 totalBytes = sourceFile.size();

    Status status;
    do {
        status = copyOneChunk(sourceFile, destFile, buffer, bytesCopied,
                              totalBytes, lastPercent);
    } while (Status::Continue == status);

    switch (status) {
        case Status::Continue:
        case Status::ReachedEnd:
            emit progress(100);
            emit finished(true, outputPath());
            break;
        case Status::Cancelled:
            emit cancelled();
            emit finished(false, outputPath());
            break;
        case Status::Error:
            emit finished(false, outputPath());
            break;
    }
}

bool FileCopyTask::openFiles(QFile& sourceFile, QFile& destFile) {
    if (!sourceFile.open(QIODevice::ReadOnly)) {
        derror("Failed to open source file '%s' for reading: %s",
               qPrintable(sourceFile.fileName()),
               qPrintable(sourceFile.errorString()));
        return false;
    }

    if (!destFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        derror("Failed to open destination file '%s' for writing: %s",
               qPrintable(destFile.fileName()),
               qPrintable(destFile.errorString()));
        return false;
    }

    return true;
}

FileCopyTask::Status FileCopyTask::copyOneChunk(QFile& sourceFile,
                                                QFile& destFile,
                                                QByteArray& buffer,
                                                qint64& bytesCopied,
                                                qint64 totalBytes,
                                                int& lastPercent) {
    if (isStopRequested()) {
        return Status::Cancelled;
    }

    const qint64 bytesRead = sourceFile.read(buffer.data(), buffer.size());
    if (bytesRead == 0) {
        return Status::ReachedEnd;  // EOF
    }
    if (bytesRead < 0) {
        derror("Failed to read from source file '%s': %s",
               qPrintable(sourceFile.fileName()),
               qPrintable(sourceFile.errorString()));
        return Status::Error;
    }

    char* writePtr = buffer.data();
    qint64 bytesToWrite = bytesRead;
    while (bytesToWrite > 0) {
        const qint64 written = destFile.write(writePtr, bytesToWrite);
        if (written <= 0) {
            derror("Failed to write to destination file '%s': %s",
                   qPrintable(destFile.fileName()),
                   qPrintable(destFile.errorString()));
            return Status::Error;
        }
        writePtr += written;
        bytesToWrite -= written;
    }

    bytesCopied += bytesRead;

    const int percent = calcProgress(bytesCopied, totalBytes);
    if (percent >= 0 && percent < 100 && percent != lastPercent) {
        lastPercent = percent;
        emit progress(percent);
    }

    return Status::Continue;
}

int FileCopyTask::calcProgress(qint64 copied, qint64 total) const {
    if (total <= 0) {
        return -1;
    }

    if (copied <= 0) {
        return 0;
    }

    int percent = static_cast<int>((copied * 100) / total);
    if (percent < 0) {
        percent = 0;
    } else if (percent > 100) {
        percent = 100;
    }
    return percent;
}

// ---------------------- MediaTranscodeTask ----------------------

MediaTranscodeTask::MediaTranscodeTask(const QString& inputPath,
                                       const QString& outputPath,
                                       const QSize& videoSize,
                                       int fps)
    : ConversionTaskBase(inputPath, outputPath, videoSize, fps) {
    const auto inPath = inputPath.toStdString();
    const auto outPath = outputPath.toStdString();
    const auto sizeStr = QString("%1x%2")
                                 .arg(videoSize.width())
                                 .arg(videoSize.height())
                                 .toStdString();
    transcoder_ = std::make_unique<android::recording::MediaTranscoder>(
            inPath, outPath, sizeStr, static_cast<uint32_t>(fps));
}

void MediaTranscodeTask::stop() {
    ConversionTaskBase::stop();
    if (transcoder_) {
        transcoder_->stop();
    }
}

void MediaTranscodeTask::executeTask() {
    if (!transcoder_) {
        derror("Media transcoder not initialized");
        emit finished(false, outputPath());
        return;
    }

    bool isCancelled = false;
    android::recording::MediaTranscoder::ProgressNotifier notifier =
            [this, &isCancelled](int percent, bool) {
                if (isStopRequested()) {
                    isCancelled = true;
                    return;
                }
                if (percent >= 0 && percent <= 100) {
                    emit progress(percent);
                }
            };

    transcoder_->setProgressNotifier(notifier);
    const bool ok = transcoder_->run();
    if (isCancelled || isStopRequested()) {
        emit cancelled();
        emit finished(false, outputPath());
        return;
    }

    if (!ok) {
        derror("Media transcoding failed");
        emit finished(false, outputPath());
        return;
    }

    emit progress(100);
    emit finished(true, outputPath());
}
