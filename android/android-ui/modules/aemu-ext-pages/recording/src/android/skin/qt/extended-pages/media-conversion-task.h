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
#include <QFile>
#include <QObject>
#include <QSize>
#include <QString>
#include <atomic>
#include <memory>

#include "android/recording/MediaTranscoder.h"

// Base class for long-running media conversion tasks (copy, transcode, etc.).
// Instances are typically moved to a worker QThread; signals are emitted
// from the task object's thread.
class ConversionTaskBase : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString inputPath READ inputPath CONSTANT)
    Q_PROPERTY(QString outputPath READ outputPath CONSTANT)
    Q_PROPERTY(QSize videoSize READ videoSize CONSTANT)
    Q_PROPERTY(int fps READ fps CONSTANT)

public:
    explicit ConversionTaskBase(const QString& inputPath,
                                const QString& outputPath,
                                const QSize& videoSize,
                                int fps);
    ~ConversionTaskBase() override;

    // Immutable task parameters.
    QString inputPath() const { return inputPath_; }
    QString outputPath() const { return outputPath_; }
    QSize videoSize() const { return videoSize_; }
    int fps() const { return fps_; }

    // Asynchronously start the task in the object's thread.
    // Uses a queued connection so callers can invoke start() from any thread.
    virtual Q_INVOKABLE void start();

    // Request cooperative cancellation. Thread-safe and idempotent.
    // Implementations must check isStopRequested() at sensible points.
    virtual Q_INVOKABLE void stop();

signals:
    // Emitted once when work begins in the task thread.
    void started();

    // Progress percentage in [0..100]. 100 is reserved for successful
    // completion.
    void progress(int percent);

    // Emitted when the task stops for any reason.
    void finished(bool success, const QString& outputPath);

    // Emitted when a cancellation request has been honored, just before
    // finished(false, true, ...).
    void cancelled();

protected:
    // Runs in the task's thread after started() is emitted. Implementations
    // must:
    //  - check isStopRequested() to honor cancellation
    //  - emit progress() as needed (100 only on success)
    //  - emit exactly one finished(...) in all code paths
    //  - on errors: emit error(message) then finished(false, false,
    //  outputPath())
    virtual void executeTask() = 0;

    // Returns true when stop() has been requested from any thread.
    bool isStopRequested() const noexcept {
        return stopRequested_.load(std::memory_order_acquire);
    }

    // Reset the cancellation flag before a new run if the task is re-used.
    void clearStopRequest() noexcept {
        stopRequested_.store(false, std::memory_order_release);
    }

    // True while executeTask() is active.
    bool isRunning() const noexcept {
        return running_.load(std::memory_order_acquire);
    }

private:
    const QString inputPath_;
    const QString outputPath_;
    const QSize videoSize_;
    const int fps_;

    std::atomic<bool> stopRequested_{false};
    std::atomic<bool> running_{false};
};

// Copies inputPath() to outputPath() with 0..100 progress. Runs in the
// worker thread that owns it.
class FileCopyTask : public ConversionTaskBase {
    Q_OBJECT
public:
    explicit FileCopyTask(const QString& inputPath,
                          const QString& outputPath,
                          const QSize& videoSize,
                          int fps);

protected:
    void executeTask() override;

private:
    enum class Status { Continue, ReachedEnd, Error, Cancelled };
    bool openFiles(QFile& sourceFile, QFile& destFile);
    Status copyOneChunk(QFile& sourceFile,
                        QFile& destFile,
                        QByteArray& buffer,
                        qint64& bytesCopied,
                        qint64 totalBytes,
                        int& lastPercent);
    int calcProgress(qint64 copied, qint64 total) const;
};

// Thin stub for transcoding. A real backend can be wired into executeTask();
// the stub reports a "not implemented" error while following the same
// signal contract.
class MediaTranscodeTask : public ConversionTaskBase {
    Q_OBJECT
public:
    explicit MediaTranscodeTask(const QString& inputPath,
                                const QString& outputPath,
                                const QSize& videoSize,
                                int fps);

protected:
    Q_INVOKABLE void stop() override;
    void executeTask() override;

private:
    std::unique_ptr<android::recording::MediaTranscoder> transcoder_;
};
