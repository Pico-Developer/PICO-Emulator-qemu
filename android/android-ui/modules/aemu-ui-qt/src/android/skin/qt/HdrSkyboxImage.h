/*
 * Utilities for importing and processing high-dynamic-range Skybox images.
 * Copyright (c) 2026 ByteDance Ltd. All rights reserved
 */

#ifndef HDRSKYBOXIMAGE_H
#define HDRSKYBOXIMAGE_H

#include <QImage>
#include <QSize>
#include <QString>

#include <vector>

struct HdrSkyboxImage {
    int width = 0;
    int height = 0;
    std::vector<float> rgb;
};

bool loadHdrSkyboxImage(const QString& filePath,
                        HdrSkyboxImage* image,
                        QString* errorMessage);
bool loadExrSkyboxImage(const QString& filePath,
                        HdrSkyboxImage* image,
                        QString* errorMessage);
bool resizeHdrSkyboxImage(HdrSkyboxImage* image,
                          const QSize& targetSize,
                          QString* errorMessage);
bool saveHdrSkyboxImage(const QString& filePath,
                        const HdrSkyboxImage& image,
                        QString* errorMessage);
QImage createHdrSkyboxPreview(const HdrSkyboxImage& image,
                              const QSize& targetSize);

#endif  // HDRSKYBOXIMAGE_H
