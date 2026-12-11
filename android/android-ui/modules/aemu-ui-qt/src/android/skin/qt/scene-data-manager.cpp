/*
 * Scene data and operation manager.
 *
 * Copyright (c) 2025 ByteDance Ltd. All rights reserved.
 */
#include "android/skin/qt/scene-data-manager.h"

#include "android/console.h"
#include "android/emulation/control/adb/AdbInterface.h"
#include "android/skin/qt/HdrSkyboxImage.h"
#include "android/skin/qt/pico-common.h"
#include "android/utils/debug.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QPainter>
#include <QPainterPath>
#include <QSaveFile>

#include <array>
#include <functional>
#include <utility>

namespace {

constexpr int kCustomSceneMinWidth = 1024;
constexpr int kCustomSceneMinHeight = 512;
constexpr int kCustomSceneMaxWidth = 4096;
constexpr int kCustomSceneMaxHeight = 2048;
constexpr int kCustomSceneThumbnailWidth = 160;
constexpr int kCustomSceneThumbnailHeight = 80;
constexpr qreal kCustomSceneThumbnailRadius = 10.0;
constexpr std::array<const char*, 6> kSceneNames{
        "bedroom_day",      "bedroom_night", "livingroom_day",
        "livingroom_night", "museum_day",    "museum_night",
};

enum class CustomSceneFileType {
    Unsupported = -1,
    Png = 0,
    Jpg = 1,
    Jpeg = 2,
    Hdr = 3,
};

CustomSceneFileType customSceneFileType(const QString& extension) {
    if (extension.compare("png", Qt::CaseInsensitive) == 0) {
        return CustomSceneFileType::Png;
    }
    if (extension.compare("jpg", Qt::CaseInsensitive) == 0) {
        return CustomSceneFileType::Jpg;
    }
    if (extension.compare("jpeg", Qt::CaseInsensitive) == 0) {
        return CustomSceneFileType::Jpeg;
    }
    if (extension.compare("hdr", Qt::CaseInsensitive) == 0) {
        return CustomSceneFileType::Hdr;
    }
    return CustomSceneFileType::Unsupported;
}

QString customSceneFileExtension(CustomSceneFileType fileType) {
    switch (fileType) {
        case CustomSceneFileType::Png:
            return QStringLiteral("png");
        case CustomSceneFileType::Jpg:
            return QStringLiteral("jpg");
        case CustomSceneFileType::Jpeg:
            return QStringLiteral("jpeg");
        case CustomSceneFileType::Hdr:
            return QStringLiteral("hdr");
        case CustomSceneFileType::Unsupported:
            return {};
    }
    return {};
}

QString customSceneFilePath(const QString& basePath, CustomSceneFileType fileType) {
    return QString("%1.%2").arg(basePath, customSceneFileExtension(fileType));
}

const char* customSceneWriterFormat(CustomSceneFileType fileType) {
    switch (fileType) {
        case CustomSceneFileType::Png:
            return "PNG";
        case CustomSceneFileType::Jpg:
        case CustomSceneFileType::Jpeg:
            return "JPG";
        case CustomSceneFileType::Hdr:
        case CustomSceneFileType::Unsupported:
            return nullptr;
    }
    return nullptr;
}

int encodeCustomSceneCode(int fileIndex, CustomSceneFileType fileType) {
    return fileIndex * SceneDataManager::kCustomSceneFileTypeRadix +
           static_cast<int>(fileType);
}

QSize normalizedCustomSceneSize(const QSize& sourceSize) {
    int targetWidth = qMin(sourceSize.width(), kCustomSceneMaxWidth);
    targetWidth = qMax(2, targetWidth - targetWidth % 2);
    const int targetHeight =
            qMin(targetWidth / 2, kCustomSceneMaxHeight);
    return QSize(targetHeight * 2, targetHeight);
}

}  // namespace

SceneDataManager& SceneDataManager::instance() {
    static SceneDataManager manager;
    return manager;
}

SceneDataManager::SceneDataManager() = default;

int SceneDataManager::currentScene() const {
    return mCurrentScene;
}

int SceneDataManager::sceneCodeForName(const QString& name) const {
    for (int sceneCode = 0;
         sceneCode < static_cast<int>(kSceneNames.size());
         ++sceneCode) {
        if (name == kSceneNames[sceneCode]) {
            return sceneCode;
        }
    }
    return -1;
}

QString SceneDataManager::sceneNameForCode(int sceneCode) const {
    if (sceneCode >= kFirstCustomSceneCode) {
        return QStringLiteral("custom");
    }
    if (sceneCode < 0 ||
        sceneCode >= static_cast<int>(kSceneNames.size())) {
        return {};
    }
    return QString::fromLatin1(kSceneNames[sceneCode]);
}

bool SceneDataManager::isValidScene(int sceneCode) const {
    return (sceneCode >= 0 &&
            sceneCode < static_cast<int>(kSceneNames.size())) ||
           sceneCode >= kFirstCustomSceneCode;
}

bool SceneDataManager::setScene(int sceneCode) {
    dinfo("%s: requested=%d current=%d", __func__, sceneCode, mCurrentScene);
    if (!isValidScene(sceneCode)) {
        dwarning("%s: rejected invalid sceneCode=%d", __func__, sceneCode);
        return false;
    }

    if (mCameraResetCallback) {
        dinfo("%s: reset camera sceneCode=%d", __func__, sceneCode);
        mCameraResetCallback();
    }

    const HostCommand hostCommand{
            HostCommandType::SWITCH_MR_SCENE,
            sceneCode,
    };
    getConsoleAgents()->picopipe->sendGuestPicoemuContents(
            "emuqtcommand", reinterpret_cast<const uint8_t*>(&hostCommand),
            sizeof(hostCommand));
    mCurrentScene = sceneCode;
    dinfo("%s: sent SWITCH_MR_SCENE sceneCode=%d", __func__, sceneCode);
    emit sceneChanged(mCurrentScene);
    return true;
}

void SceneDataManager::setCameraResetCallback(
        std::function<void()> callback) {
    dinfo("%s: callback=%s", __func__, callback ? "set" : "clear");
    mCameraResetCallback = std::move(callback);
}

void SceneDataManager::setAdbInterface(
        android::emulation::AdbInterface* adb) {
    dinfo("%s: adb=%p", __func__, static_cast<void*>(adb));
    mAdbInterface = adb;
}

void SceneDataManager::setCustomSceneStorageDirectory(const QString& directoryPath) {
    dinfo("%s: directory=%s", __func__, directoryPath.toUtf8().constData());
    mCustomSceneStorageBasePath.clear();
    mCustomSceneStoragePath.clear();
    mCustomSceneThumbnail = QImage();
    mHasCustomSceneImage = false;
    mCurrentCustomSceneCode = -1;
    if (directoryPath.isEmpty()) {
        dwarning("%s: empty directory", __func__);
        return;
    }

    mCustomSceneStorageBasePath = QDir(directoryPath).filePath(QStringLiteral("skybox"));
    dinfo("%s: custom scene basePath=%s", __func__,
          mCustomSceneStorageBasePath.toUtf8().constData());

    QFileInfo latestImageInfo;
    for (const CustomSceneFileType fileType :
         {CustomSceneFileType::Png, CustomSceneFileType::Jpg,
          CustomSceneFileType::Jpeg, CustomSceneFileType::Hdr}) {
        const QFileInfo candidate(customSceneFilePath(mCustomSceneStorageBasePath, fileType));
        dinfo("%s: scan custom scene path=%s exists=%d", __func__,
              candidate.filePath().toUtf8().constData(), candidate.exists());
        if (candidate.exists() && (!latestImageInfo.exists() ||
             candidate.lastModified() >= latestImageInfo.lastModified())) {
            latestImageInfo = candidate;
        }
    }
    if (!latestImageInfo.exists()) {
        dinfo("%s: no custom scene image found basePath=%s", __func__,
              mCustomSceneStorageBasePath.toUtf8().constData());
        return;
    }

    mCustomSceneStoragePath = latestImageInfo.filePath();
    const QImage thumbnail = createThumbnail(mCustomSceneStoragePath);
    if (!thumbnail.isNull()) {
        mHasCustomSceneImage = true;
        mCustomSceneThumbnail = thumbnail;
        dinfo("%s: loaded custom scene path=%s size=%dx%d", __func__,
              mCustomSceneStoragePath.toUtf8().constData(), thumbnail.width(),
              thumbnail.height());
        emit customSceneThumbnailChanged(thumbnail);
    } else {
        dwarning("%s: failed to create custom scene thumbnail path=%s",
                 __func__, mCustomSceneStoragePath.toUtf8().constData());
    }
}

int SceneDataManager::currentCustomSceneCode() const {
    return mCurrentCustomSceneCode;
}

QImage SceneDataManager::customSceneThumbnail() const {
    return mCustomSceneThumbnail;
}

bool SceneDataManager::prepareCustomScene(const QString& sourcePath,
                                          QString* errorMessage) {
    dinfo("%s: sourcePath=%s", __func__, sourcePath.toUtf8().constData());
    if (!errorMessage || mCustomSceneStorageBasePath.isEmpty()) {
        dwarning("%s: unavailable storage errorMessage=%p basePath=%s", __func__,
                 static_cast<void*>(errorMessage),
                 mCustomSceneStorageBasePath.toUtf8().constData());
        if (errorMessage) {
            *errorMessage = QStringLiteral(
                    "Unable to access the AVD data directory.");
        }
        return false;
    }

    QImage thumbnail;
    const QString suffix = QFileInfo(sourcePath).suffix();
    const bool isHdr = suffix.compare("hdr", Qt::CaseInsensitive) == 0;
    const bool isExr = suffix.compare("exr", Qt::CaseInsensitive) == 0;
    bool success = false;
    if (isHdr || isExr) {
        dinfo("%s: prepare custom HDR branch suffix=%s isExr=%d", __func__,
              suffix.toUtf8().constData(), isExr);
        success = normalizeAndSaveHdrCustomSceneImage(
                sourcePath, isExr, &thumbnail, errorMessage);
    } else {
        dinfo("%s: prepare custom raster branch suffix=%s", __func__,
              suffix.toUtf8().constData());
        success = normalizeAndSaveRasterCustomSceneImage(
                sourcePath, &thumbnail, errorMessage);
    }
    if (success) {
        mHasCustomSceneImage = true;
        mCustomSceneThumbnail = thumbnail;
        dinfo("%s: custom scene prepared path=%s thumbnail=%dx%d", __func__,
              mCustomSceneStoragePath.toUtf8().constData(), thumbnail.width(),
              thumbnail.height());
        emit customSceneThumbnailChanged(thumbnail);
    } else {
        dwarning("%s: custom scene preparation failed sourcePath=%s error=%s",
                 __func__, sourcePath.toUtf8().constData(),
                 errorMessage ? errorMessage->toUtf8().constData() : "");
    }
    return success;
}

bool SceneDataManager::activateCustomScene() {
    dinfo("%s: hasImage=%d custom scene Code=%d storagePath= %s", __func__,
          mHasCustomSceneImage, mCurrentCustomSceneCode,
          mCustomSceneStoragePath.toUtf8().constData());
    if (!mHasCustomSceneImage) {
        dwarning("%s: no custom scene image", __func__);
        return false;
    }
    if (mCurrentCustomSceneCode >= kFirstCustomSceneCode) {
        dinfo("%s: activate existing custom scene sceneCode=%d", __func__,
              mCurrentCustomSceneCode);
        return setScene(mCurrentCustomSceneCode);
    }

    dinfo("%s: activate custom scene requires ADB push", __func__);
    return startCustomScenePush();
}

bool SceneDataManager::startCustomScenePush(QString* errorMessage) {
    dinfo("%s: hasImage=%d custom scene Code=%d storagePath= %s", __func__,
          mHasCustomSceneImage, mCurrentCustomSceneCode,
          mCustomSceneStoragePath.toUtf8().constData());
    if (!mHasCustomSceneImage || mCustomSceneStoragePath.isEmpty()) {
        dwarning("%s: custom scene push unavailable path=%s", __func__,
                 mCustomSceneStoragePath.toUtf8().constData());
        const QString error =
                QStringLiteral("Custom scene image is unavailable.");
        if (errorMessage) {
            *errorMessage = error;
        }
        emit customScenePushFinished(-1, false, error);
        return false;
    }
    int fileIndex = kCustomSceneFileStartIndex;
    if (mCurrentCustomSceneCode >= kFirstCustomSceneCode) {
        fileIndex = mCurrentCustomSceneCode / kCustomSceneFileTypeRadix + 1;
    }
    dinfo("%s: custom scene push currentSceneCode=%d fileIndex=%d",
          __func__, mCurrentCustomSceneCode, fileIndex);
    return pushCustomSceneImage(
            mCustomSceneStoragePath, fileIndex, errorMessage);
}

bool SceneDataManager::pushCustomSceneImage(const QString& filePath,
                                            int fileIndex,
                                            QString* errorMessage) {
    dinfo("%s: filePath=%s fileIndex=%d", __func__,
          filePath.toUtf8().constData(), fileIndex);
    const CustomSceneFileType fileType =
            customSceneFileType(QFileInfo(filePath).suffix());
    if (fileType == CustomSceneFileType::Unsupported) {
        dwarning("%s: unsupported custom scene file path=%s", __func__,
                 filePath.toUtf8().constData());
        const QString error =
                QStringLiteral("Unsupported custom scene image format.");
        if (errorMessage) {
            *errorMessage = error;
        }
        emit customScenePushFinished(-1, false, error);
        return false;
    }
    const int sceneCode = encodeCustomSceneCode(fileIndex, fileType);
    if (!mAdbInterface) {
        dwarning("%s: custom scene push has no ADB interface filePath=%s "
                 "fileIndex=%d sceneCode=%d",
                 __func__, filePath.toUtf8().constData(), fileIndex, sceneCode);
        const QString error = QStringLiteral("ADB is not available.");
        if (errorMessage) {
            *errorMessage = error;
        }
        emit customScenePushFinished(sceneCode, false, error);
        return false;
    }

    const QString guestPath = QString("%1/%2.%3")
                    .arg(kCustomSkyboxGuestDir)
                    .arg(fileIndex)
                    .arg(customSceneFileExtension(fileType));
    dinfo("%s: ADB push source=%s guestPath=%s sceneCode=%d", __func__,
          filePath.toUtf8().constData(), guestPath.toUtf8().constData(),
          sceneCode);
    mAdbInterface->runAdbCommand(
            {"push", filePath.toStdString(), guestPath.toStdString()},
            std::bind(&SceneDataManager::handleCustomScenePushResult, this,
                      sceneCode, std::placeholders::_1),
            kCustomSkyboxAdbTimeoutMs, true);
    return true;
}

void SceneDataManager::handleCustomScenePushResult(int sceneCode,
        const android::emulation::OptionalAdbCommandResult& result) {
    const bool success = result && result->exit_code == 0;
    dinfo("%s: custom scene push result sceneCode=%d success=%d exitCode=%d "
          "hasResult=%d",
          __func__, sceneCode, success, result ? result->exit_code : -1,
          result.hasValue());
    QString errorMessage;
    if (!success && result && result->output) {
        const std::string output{
                std::istreambuf_iterator<char>(*result->output),
                std::istreambuf_iterator<char>()};
        errorMessage = QString::fromStdString(output).trimmed();
    }
    if (success) {
        mCurrentCustomSceneCode = sceneCode;
        dinfo("%s: custom scene push succeeded sceneCode=%d, switching scene",
              __func__, sceneCode);
        setScene(sceneCode);
    } else {
        dwarning("%s: custom scene push failed sceneCode=%d error=%s", __func__,
                 sceneCode, errorMessage.toUtf8().constData());
    }
    emit customScenePushFinished(sceneCode, success, errorMessage);
}

bool SceneDataManager::deleteCustomSceneImage(QString* errorMessage) {
    dinfo("%s: hasImage=%d basePath=%s", __func__, mHasCustomSceneImage,
          mCustomSceneStorageBasePath.toUtf8().constData());
    if (!mHasCustomSceneImage) {
        dinfo("%s: delete custom scene skipped: no image", __func__);
        return true;
    }
    bool removeFailed = false;
    for (const CustomSceneFileType fileType :
         {CustomSceneFileType::Png, CustomSceneFileType::Jpg,
          CustomSceneFileType::Jpeg, CustomSceneFileType::Hdr}) {
        const QString path =
                customSceneFilePath(mCustomSceneStorageBasePath, fileType);
        const bool exists = !path.isEmpty() && QFile::exists(path);
        if (!exists) {
            continue;
        }
        const bool removed = QFile::remove(path);
        dinfo("%s: delete custom scene path=%s exists=%d removed=%d", __func__,
              path.toUtf8().constData(), exists, removed);
        if (!removed) {
            removeFailed = true;
        }
    }
    if (removeFailed) {
        dwarning("%s: failed to delete custom scene basePath=%s", __func__,
                 mCustomSceneStorageBasePath.toUtf8().constData());
        if (errorMessage) {
            *errorMessage = QStringLiteral(
                    "Failed to delete the custom scene image.");
        }
        return false;
    }

    mCustomSceneStoragePath.clear();
    mCustomSceneThumbnail = QImage();
    mCurrentCustomSceneCode = -1;
    mHasCustomSceneImage = false;
    dinfo("%s: custom scene state cleared, switching to sceneCode=0", __func__);
    return setScene(0);
}

bool SceneDataManager::normalizeAndSaveHdrCustomSceneImage(
        const QString& sourcePath, bool isExr,
        QImage* thumbnail, QString* errorMessage) {
    dinfo("%s: source=%s isExr=%d", __func__, sourcePath.toUtf8().constData(),
          isExr);
    HdrSkyboxImage hdrImage;
    QString hdrError;
    const bool loaded = isExr
            ? loadExrSkyboxImage(sourcePath, &hdrImage, &hdrError)
            : loadHdrSkyboxImage(sourcePath, &hdrImage, &hdrError);
    if (!loaded) {
        dwarning("%s: failed to load %s image source=%s error=%s", __func__,
                 isExr ? "EXR" : "HDR", sourcePath.toUtf8().constData(),
                 hdrError.toUtf8().constData());
        *errorMessage = isExr
                ? QStringLiteral("Failed to read the selected EXR image.")
                : QStringLiteral("Failed to read the selected HDR image.");
        if (!hdrError.isEmpty()) {
            errorMessage->append("\n").append(hdrError);
        }
        return false;
    }

    const QSize sourceSize(hdrImage.width, hdrImage.height);
    dinfo("%s: loaded HDR image source=%s size=%dx%d", __func__,
          sourcePath.toUtf8().constData(), sourceSize.width(),
          sourceSize.height());
    if (!validateCustomSceneMinimumSize(sourceSize, errorMessage)) {
        return false;
    }
    QString resizeError;
    if (!resizeHdrSkyboxImage(
                &hdrImage, normalizedCustomSceneSize(sourceSize), &resizeError)) {
        dwarning("%s: failed to resize HDR image source=%s target=%dx%d "
                 "error=%s",
                 __func__, sourcePath.toUtf8().constData(),
                 normalizedCustomSceneSize(sourceSize).width(),
                 normalizedCustomSceneSize(sourceSize).height(),
                 resizeError.toUtf8().constData());
        *errorMessage = QStringLiteral("Failed to resize the custom scene image.");
        if (!resizeError.isEmpty()) {
            errorMessage->append("\n").append(resizeError);
        }
        return false;
    }

    const QString outputPath = customSceneFilePath(
            mCustomSceneStorageBasePath, CustomSceneFileType::Hdr);
    QString saveError;
    if (!saveHdrSkyboxImage(outputPath, hdrImage, &saveError)) {
        dwarning("%s: failed to save HDR image output=%s error=%s", __func__,
                 outputPath.toUtf8().constData(),
                 saveError.toUtf8().constData());
        *errorMessage = QStringLiteral(
                "Failed to save the custom scene image.");
        if (!saveError.isEmpty()) {
            errorMessage->append("\n").append(saveError);
        }
        return false;
    }
    *thumbnail = createThumbnail(
            createHdrSkyboxPreview(
                    hdrImage,
                    QSize(kCustomSceneThumbnailWidth,
                          kCustomSceneThumbnailHeight)));
    if (thumbnail->isNull()) {
        dwarning("%s: failed to create HDR thumbnail output=%s", __func__,
                 outputPath.toUtf8().constData());
        *errorMessage = QStringLiteral("Failed to create the image preview.");
        return false;
    }
    for (const CustomSceneFileType fileType :
         {CustomSceneFileType::Png, CustomSceneFileType::Jpg,
          CustomSceneFileType::Jpeg}) {
        QFile::remove(customSceneFilePath(mCustomSceneStorageBasePath,
                                             fileType));
    }
    mCustomSceneStoragePath = outputPath;
    dinfo("%s: saved HDR custom scene output=%s", __func__,
          outputPath.toUtf8().constData());
    return true;
}

bool SceneDataManager::normalizeAndSaveRasterCustomSceneImage(
        const QString& sourcePath,
        QImage* thumbnail,
        QString* errorMessage) {
    dinfo("%s: source=%s", __func__, sourcePath.toUtf8().constData());
    QImageReader reader(sourcePath);
    reader.setAutoTransform(true);
    if (!reader.canRead() || !reader.size().isValid()) {
        dwarning("%s: failed to read raster image source=%s error=%s", __func__,
                 sourcePath.toUtf8().constData(),
                 reader.errorString().toUtf8().constData());
        *errorMessage = QStringLiteral("The selected file is not a valid image.");
        return false;
    }
    const QSize sourceSize = reader.size();
    dinfo("%s: raster image source=%s size=%dx%d", __func__,
          sourcePath.toUtf8().constData(), sourceSize.width(),
          sourceSize.height());
    if (!validateCustomSceneMinimumSize(sourceSize, errorMessage)) {
        return false;
    }
    const QSize targetSize = normalizedCustomSceneSize(sourceSize);
    reader.setScaledSize(targetSize);
    QImage image = reader.read();
    if (image.isNull()) {
        dwarning("%s: failed to decode raster image source=%s error=%s",
                 __func__, sourcePath.toUtf8().constData(),
                 reader.errorString().toUtf8().constData());
        *errorMessage = QStringLiteral("Failed to read the selected image.");
        if (!reader.errorString().isEmpty()) {
            errorMessage->append("\n").append(reader.errorString());
        }
        return false;
    }
    if (image.size() != targetSize) {
        image = image.scaled(targetSize, Qt::IgnoreAspectRatio,
                             Qt::SmoothTransformation);
    }

    const CustomSceneFileType fileType =
            customSceneFileType(QFileInfo(sourcePath).suffix());
    const char* outputFormat = customSceneWriterFormat(fileType);
    if (!outputFormat) {
        dwarning("%s: unsupported raster image format source=%s", __func__,
                 sourcePath.toUtf8().constData());
        *errorMessage = QStringLiteral("Unsupported custom scene image format.");
        return false;
    }
    const QString outputPath =
            customSceneFilePath(mCustomSceneStorageBasePath, fileType);
    QSaveFile outputFile(outputPath);
    if (!outputFile.open(QIODevice::WriteOnly) ||
        !image.save(&outputFile, outputFormat) || !outputFile.commit()) {
        dwarning("%s: failed to save raster image output=%s format=%s "
                 "error=%s",
                 __func__, outputPath.toUtf8().constData(), outputFormat,
                 outputFile.errorString().toUtf8().constData());
        *errorMessage = QStringLiteral(
                "Failed to save the custom scene image.");
        if (!outputFile.errorString().isEmpty()) {
            errorMessage->append("\n").append(outputFile.errorString());
        }
        return false;
    }

    *thumbnail = createThumbnail(image);
    if (thumbnail->isNull()) {
        dwarning("%s: failed to create raster thumbnail output=%s", __func__,
                 outputPath.toUtf8().constData());
        *errorMessage = QStringLiteral("Failed to create the image preview.");
        return false;
    }
    for (const CustomSceneFileType fileType :
         {CustomSceneFileType::Png, CustomSceneFileType::Jpg,
          CustomSceneFileType::Jpeg, CustomSceneFileType::Hdr}) {
        const QString stalePath =
                customSceneFilePath(mCustomSceneStorageBasePath, fileType);
        if (stalePath != outputPath) {
            QFile::remove(stalePath);
        }
    }
    mCustomSceneStoragePath = outputPath;
    dinfo("%s: saved raster custom scene output=%s format=%s",
          __func__, outputPath.toUtf8().constData(), outputFormat);
    return true;
}

bool SceneDataManager::validateCustomSceneMinimumSize(
        const QSize& sourceSize, QString* errorMessage) const {
    if (sourceSize.width() >= kCustomSceneMinWidth &&
        sourceSize.height() >= kCustomSceneMinHeight) {
        dinfo("%s: custom scene size accepted size=%dx%d", __func__,
              sourceSize.width(), sourceSize.height());
        return true;
    }
    dwarning("%s: custom scene size rejected size=%dx%d minimum=%dx%d",
             __func__, sourceSize.width(), sourceSize.height(),
             kCustomSceneMinWidth, kCustomSceneMinHeight);
    *errorMessage = QStringLiteral(
            "The selected image resolution must be at least 1024 x 512.");
    return false;
}

QImage SceneDataManager::createThumbnail(const QString& filePath) const {
    dinfo("%s: filePath=%s", __func__, filePath.toUtf8().constData());
    if (QFileInfo(filePath).suffix().compare(
                "hdr", Qt::CaseInsensitive) == 0) {
        HdrSkyboxImage hdrImage;
        if (!loadHdrSkyboxImage(filePath, &hdrImage, nullptr)) {
            dwarning("%s: failed to load HDR thumbnail source=%s", __func__,
                     filePath.toUtf8().constData());
            return {};
        }
        return createThumbnail(createHdrSkyboxPreview(
                hdrImage,
                QSize(kCustomSceneThumbnailWidth,
                      kCustomSceneThumbnailHeight)));
    }
    return createThumbnail(QImage(filePath));
}

QImage SceneDataManager::createThumbnail(const QImage& image) const {
    if (image.isNull()) {
        dwarning("%s: cannot create thumbnail from null image", __func__);
        return {};
    }
    const QSize targetSize(kCustomSceneThumbnailWidth,
                           kCustomSceneThumbnailHeight);
    const QImage scaled = image.scaled(
            targetSize, Qt::KeepAspectRatioByExpanding,
            Qt::SmoothTransformation);
    const int offsetX = qMax(0, (scaled.width() - targetSize.width()) / 2);
    const int offsetY = qMax(0, (scaled.height() - targetSize.height()) / 2);
    const QImage cropped = scaled.copy(
            offsetX, offsetY, targetSize.width(), targetSize.height());
    QImage thumbnail(targetSize, QImage::Format_ARGB32_Premultiplied);
    thumbnail.fill(Qt::transparent);
    QPainter painter(&thumbnail);
    painter.setRenderHint(QPainter::Antialiasing);
    QPainterPath clipPath;
    clipPath.addRoundedRect(QRectF(thumbnail.rect()),
                            kCustomSceneThumbnailRadius,
                            kCustomSceneThumbnailRadius);
    painter.setClipPath(clipPath);
    painter.drawImage(0, 0, cropped);
    dinfo("%s: created thumbnail source=%dx%d result=%dx%d", __func__,
          image.width(), image.height(), thumbnail.width(), thumbnail.height());
    return thumbnail;
}
