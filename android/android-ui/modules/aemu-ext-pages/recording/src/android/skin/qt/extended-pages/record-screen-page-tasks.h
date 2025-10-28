// Copyright (C) 2017 The Android Open Source Project
//
// This software is licensed under the terms of the GNU General Public
// License version 2, as published by the Free Software Foundation, and
// may be copied, distributed, and modified under those terms.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
#pragma once

#include <QFile>
#include <QObject>

#include "android/recording/GifConverter.h"
#include "android/recording/MediaTranscoder.h"
#include "host-common/record_screen_agent.h"

#include <atomic>
#include <memory>

class StopRecordingTask : public QObject {
    Q_OBJECT
public:
    StopRecordingTask(const QAndroidRecordScreenAgent* agent);

public slots:
    void run();

signals:
    void started();
    void finished(bool success);

private:
    const QAndroidRecordScreenAgent* mRecordScreenAgent;
};

class ConvertingTask : public QObject {
    Q_OBJECT
public:
    ConvertingTask(const QString& srcFile, const QString& destFile)
        : mStartFilename(srcFile), mEndFilename(destFile) {}
    ~ConvertingTask() {}

public slots:
    virtual void run() = 0;
    virtual void stop() = 0;

signals:
    void started();
    void progress(int, bool);
    void finished(bool, bool, QString);

protected:
    QString mStartFilename;
    QString mEndFilename;
};

class CopyFileTask : public ConvertingTask {
    Q_OBJECT
public:
    CopyFileTask(const QString& startFilename, const QString& endFilename);

public slots:
    void run() override;
    void stop() override;

private:
    std::atomic<bool> mIsCancelled;
};

class MediaTranscoderTask : public ConvertingTask {
    Q_OBJECT
public:
    MediaTranscoderTask(const QString& startFilename,
                        const QString& endFilename,
                        const QString& videosize,
                        quint32 fps);
public slots:
    void run() override;
    void stop() override;

private:
    android::recording::MediaTranscoder mMediaTranscoder;
};

class ConvertGifTask : public ConvertingTask {
    Q_OBJECT
public:
    ConvertGifTask(const QString& startFilename,
                   const QString& endFilename,
                   const QString& videosize,
                   quint32 fps);
public slots:
    void run() override;
    void stop() override;

private:
    std::unique_ptr<android::recording::GifConverter> mGifTranscoder;
};
