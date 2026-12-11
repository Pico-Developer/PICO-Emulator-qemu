/*
 * Scene data and operation manager.
 *
 * Copyright (c) 2025 ByteDance Ltd. All rights reserved.
 */
#ifndef SCENE_DATA_MANAGER_H
#define SCENE_DATA_MANAGER_H

#include <QImage>
#include <QObject>
#include <QString>

#include "android/emulation/control/adb/AdbInterface.h"

#include <functional>

class SceneDataManager final : public QObject {
    Q_OBJECT

public:
    // Built-in scenes use the same indices as SceneContainer. Values >= 10000
    // are reserved for uploaded custom scenes.
    static constexpr int kFirstCustomSceneCode = 10000;
    static constexpr int kCustomSceneFileStartIndex = 1000;
    static constexpr int kCustomSceneFileTypeRadix = 10;
    static constexpr const char* kCustomSkyboxGuestDir =
            "/sdcard/Android/data/com.pxr.scenarioprovider/files";
    static constexpr int kCustomSkyboxAdbTimeoutMs = 30000;

    static SceneDataManager& instance();

    int currentScene() const;
    int sceneCodeForName(const QString& name) const;
    QString sceneNameForCode(int sceneCode) const;
    bool setScene(int sceneCode);
    bool isValidScene(int sceneCode) const;
    void setCameraResetCallback(std::function<void()> callback);

    void setAdbInterface(android::emulation::AdbInterface* adb);
    void setCustomSceneStorageDirectory(const QString& directoryPath);
    int currentCustomSceneCode() const;
    QImage customSceneThumbnail() const;
    bool prepareCustomScene(const QString& sourcePath,
                            QString* errorMessage);
    bool activateCustomScene();
    bool startCustomScenePush(QString* errorMessage = nullptr);
    bool deleteCustomSceneImage(QString* errorMessage);

signals:
    void sceneChanged(int sceneCode);
    void customSceneThumbnailChanged(const QImage& thumbnail);
    void customScenePushFinished(int sceneCode,
                                 bool success,
                                 const QString& errorMessage);

private:
    SceneDataManager();

    bool normalizeAndSaveHdrCustomSceneImage(const QString& sourcePath,
                                             bool isExr,
                                             QImage* thumbnail,
                                             QString* errorMessage);
    bool normalizeAndSaveRasterCustomSceneImage(const QString& sourcePath,
                                                QImage* thumbnail,
                                                QString* errorMessage);
    bool validateCustomSceneMinimumSize(const QSize& sourceSize,
                                        QString* errorMessage) const;
    QImage createThumbnail(const QString& filePath) const;
    QImage createThumbnail(const QImage& image) const;
    bool pushCustomSceneImage(const QString& filePath,
                              int fileIndex,
                              QString* errorMessage);
    void handleCustomScenePushResult(
            int sceneCode,
            const android::emulation::OptionalAdbCommandResult& result);

    int mCurrentScene = 0;
    bool mHasCustomSceneImage = false;
    int mCurrentCustomSceneCode = -1;
    QString mCustomSceneStorageBasePath;
    QString mCustomSceneStoragePath;
    QImage mCustomSceneThumbnail;
    android::emulation::AdbInterface* mAdbInterface = nullptr;
    std::function<void()> mCameraResetCallback;
};

#endif  // SCENE_DATA_MANAGER_H
