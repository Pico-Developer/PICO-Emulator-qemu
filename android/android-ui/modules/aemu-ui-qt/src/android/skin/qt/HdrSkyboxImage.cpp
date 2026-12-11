/*
 * Utilities for importing and processing high-dynamic-range Skybox images.
 * Copyright (c) 2026 ByteDance Ltd. All rights reserved
 */

#include "HdrSkyboxImage.h"

#include <QFile>
#include <QIODevice>
#include <QSaveFile>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <memory>

#include <stb/stb_image.h>
#include <stb/stb_image_write.h>
#include "tinyexr.h"

namespace {

constexpr qint64 kMaxHdrFileBytes = 512LL * 1024 * 1024;
constexpr qint64 kMaxHdrSourcePixels = 80LL * 1024 * 1024;
constexpr float kPreviewMiddleGray = 0.18f;
constexpr float kPreviewGamma = 1.0f / 2.2f;

struct StbiPixelsDeleter {
    void operator()(float* pixels) const {
        stbi_image_free(pixels);
    }
};

struct ExrPixelsDeleter {
    void operator()(float* pixels) const {
        std::free(pixels);
    }
};

struct HdrWriteContext {
    QIODevice* device = nullptr;
    bool success = true;
};

void writeHdrData(void* context, void* data, int size) {
    auto* writeContext = static_cast<HdrWriteContext*>(context);
    if (!writeContext->success ||
        writeContext->device->write(static_cast<const char*>(data), size) !=
                size) {
        writeContext->success = false;
    }
}

void setError(QString* errorMessage, const QString& message) {
    if (errorMessage) {
        *errorMessage = message;
    }
}

QString takeExrError(const char*& exrError, const QString& fallback) {
    QString message = fallback;
    if (exrError && *exrError) {
        message.append(QStringLiteral("\n"))
                .append(QString::fromUtf8(exrError));
    }
    if (exrError) {
        FreeEXRErrorMessage(exrError);
        exrError = nullptr;
    }
    return message;
}

bool hasValidPixelCount(int width, int height) {
    return width > 0 && height > 0 &&
           static_cast<qint64>(width) * height <= kMaxHdrSourcePixels;
}

float sanitized(float value) {
    return std::isfinite(value) && value > 0.0f ? value : 0.0f;
}

bool resizeRgbFloat(const float* input,
                    int inputWidth,
                    int inputHeight,
                    float* output,
                    int outputWidth,
                    int outputHeight) {
    if (!input || !output || inputWidth <= 0 || inputHeight <= 0 ||
        outputWidth <= 0 || outputHeight <= 0) {
        return false;
    }

    const float scaleX =
            static_cast<float>(inputWidth) / outputWidth;
    const float scaleY =
            static_cast<float>(inputHeight) / outputHeight;
    for (int y = 0; y < outputHeight; ++y) {
        const float sourceY = std::clamp(
                (y + 0.5f) * scaleY - 0.5f, 0.0f,
                static_cast<float>(inputHeight - 1));
        const int y0 = static_cast<int>(std::floor(sourceY));
        const int y1 = std::min(y0 + 1, inputHeight - 1);
        const float fractionY = sourceY - y0;
        for (int x = 0; x < outputWidth; ++x) {
            const float sourceX = std::clamp(
                    (x + 0.5f) * scaleX - 0.5f, 0.0f,
                    static_cast<float>(inputWidth - 1));
            const int x0 = static_cast<int>(std::floor(sourceX));
            const int x1 = std::min(x0 + 1, inputWidth - 1);
            const float fractionX = sourceX - x0;
            for (int channel = 0; channel < STBI_rgb; ++channel) {
                const float topLeft =
                        input[(static_cast<size_t>(y0) * inputWidth + x0) * 3 +
                              channel];
                const float topRight =
                        input[(static_cast<size_t>(y0) * inputWidth + x1) * 3 +
                              channel];
                const float bottomLeft =
                        input[(static_cast<size_t>(y1) * inputWidth + x0) * 3 +
                              channel];
                const float bottomRight =
                        input[(static_cast<size_t>(y1) * inputWidth + x1) * 3 +
                              channel];
                const float top =
                        topLeft + (topRight - topLeft) * fractionX;
                const float bottom =
                        bottomLeft + (bottomRight - bottomLeft) * fractionX;
                output[(static_cast<size_t>(y) * outputWidth + x) * 3 +
                       channel] =
                        top + (bottom - top) * fractionY;
            }
        }
    }
    return true;
}

}  // namespace

bool loadHdrSkyboxImage(const QString& filePath,
                        HdrSkyboxImage* image,
                        QString* errorMessage) {
    if (!image) {
        setError(errorMessage, QStringLiteral("HDR output image is null."));
        return false;
    }

    QFile input(filePath);
    if (!input.open(QIODevice::ReadOnly) || input.size() <= 0 ||
        input.size() > kMaxHdrFileBytes) {
        setError(errorMessage, QStringLiteral("Unable to read the HDR image."));
        return false;
    }

    const QByteArray encoded = input.readAll();
    if (encoded.isEmpty() ||
        encoded.size() > std::numeric_limits<int>::max()) {
        setError(errorMessage, QStringLiteral("Unable to read the HDR image."));
        return false;
    }

    const auto* bytes =
            reinterpret_cast<const stbi_uc*>(encoded.constData());
    const int byteCount = encoded.size();
    int width = 0;
    int height = 0;
    int channels = 0;
    if (!stbi_is_hdr_from_memory(bytes, byteCount) ||
        !stbi_info_from_memory(bytes, byteCount, &width, &height, &channels)) {
        setError(errorMessage,
                 QStringLiteral("The selected file is not a valid HDR image."));
        return false;
    }
    if (!hasValidPixelCount(width, height)) {
        setError(errorMessage, QStringLiteral("The HDR image is too large."));
        return false;
    }

    std::unique_ptr<float, StbiPixelsDeleter> pixels(
            stbi_loadf_from_memory(bytes, byteCount, &width, &height,
                                   &channels, STBI_rgb));
    if (!pixels) {
        const char* reason = stbi_failure_reason();
        QString message = QStringLiteral("Failed to decode the HDR image.");
        if (reason && *reason) {
            message.append(QStringLiteral("\n"))
                    .append(QString::fromUtf8(reason));
        }
        setError(errorMessage, message);
        return false;
    }

    const size_t componentCount =
            static_cast<size_t>(width) * height * STBI_rgb;
    image->width = width;
    image->height = height;
    image->rgb.assign(pixels.get(), pixels.get() + componentCount);
    for (float& component : image->rgb) {
        component = sanitized(component);
    }
    return true;
}

bool loadExrSkyboxImage(const QString& filePath,
                        HdrSkyboxImage* image,
                        QString* errorMessage) {
    if (!image) {
        setError(errorMessage, QStringLiteral("EXR output image is null."));
        return false;
    }

    QFile input(filePath);
    if (!input.open(QIODevice::ReadOnly) || input.size() <= 0 ||
        input.size() > kMaxHdrFileBytes) {
        setError(errorMessage, QStringLiteral("Unable to read the EXR image."));
        return false;
    }

    const QByteArray encoded = input.readAll();
    if (encoded.isEmpty()) {
        setError(errorMessage, QStringLiteral("Unable to read the EXR image."));
        return false;
    }

    const auto* bytes =
            reinterpret_cast<const unsigned char*>(encoded.constData());
    const size_t byteCount = static_cast<size_t>(encoded.size());
    EXRVersion version{};
    if (ParseEXRVersionFromMemory(&version, bytes, byteCount) !=
        TINYEXR_SUCCESS) {
        setError(errorMessage,
                 QStringLiteral("The selected file is not a valid EXR image."));
        return false;
    }
    if (version.multipart || version.non_image) {
        setError(errorMessage,
                 QStringLiteral("Multipart and deep EXR images are not "
                                "supported."));
        return false;
    }

    EXRHeader header;
    InitEXRHeader(&header);
    const char* exrError = nullptr;
    const int headerResult = ParseEXRHeaderFromMemory(
            &header, &version, bytes, byteCount, &exrError);
    if (headerResult != TINYEXR_SUCCESS) {
        FreeEXRHeader(&header);
        setError(errorMessage,
                 takeExrError(
                         exrError,
                         QStringLiteral("Failed to read the EXR header.")));
        return false;
    }

    const qint64 parsedWidth =
            static_cast<qint64>(header.data_window[2]) -
            header.data_window[0] + 1;
    const qint64 parsedHeight =
            static_cast<qint64>(header.data_window[3]) -
            header.data_window[1] + 1;
    FreeEXRHeader(&header);
    if (exrError) {
        FreeEXRErrorMessage(exrError);
        exrError = nullptr;
    }
    if (parsedWidth <= 0 || parsedHeight <= 0 ||
        parsedWidth > std::numeric_limits<int>::max() ||
        parsedHeight > std::numeric_limits<int>::max() ||
        !hasValidPixelCount(static_cast<int>(parsedWidth),
                            static_cast<int>(parsedHeight))) {
        setError(errorMessage, QStringLiteral("The EXR image is too large."));
        return false;
    }

    float* decodedPixels = nullptr;
    int width = 0;
    int height = 0;
    const int loadResult =
            LoadEXRFromMemory(&decodedPixels, &width, &height, bytes,
                              byteCount, &exrError);
    std::unique_ptr<float, ExrPixelsDeleter> pixels(decodedPixels);
    if (loadResult != TINYEXR_SUCCESS || !pixels) {
        setError(errorMessage,
                 takeExrError(
                         exrError,
                         QStringLiteral("Failed to decode the EXR image.")));
        return false;
    }
    if (exrError) {
        FreeEXRErrorMessage(exrError);
        exrError = nullptr;
    }
    if (!hasValidPixelCount(width, height) ||
        width != parsedWidth || height != parsedHeight) {
        setError(errorMessage, QStringLiteral("The EXR image is invalid."));
        return false;
    }

    const size_t pixelCount = static_cast<size_t>(width) * height;
    image->width = width;
    image->height = height;
    image->rgb.resize(pixelCount * STBI_rgb);
    for (size_t pixel = 0; pixel < pixelCount; ++pixel) {
        image->rgb[pixel * 3] = sanitized(pixels.get()[pixel * 4]);
        image->rgb[pixel * 3 + 1] =
                sanitized(pixels.get()[pixel * 4 + 1]);
        image->rgb[pixel * 3 + 2] =
                sanitized(pixels.get()[pixel * 4 + 2]);
    }
    return true;
}

bool resizeHdrSkyboxImage(HdrSkyboxImage* image,
                          const QSize& targetSize,
                          QString* errorMessage) {
    if (!image || image->rgb.empty() || image->width <= 0 ||
        image->height <= 0 || !targetSize.isValid()) {
        setError(errorMessage, QStringLiteral("The HDR image is invalid."));
        return false;
    }
    if (image->width == targetSize.width() &&
        image->height == targetSize.height()) {
        return true;
    }

    std::vector<float> resizedBuf(
            static_cast<size_t>(targetSize.width()) * targetSize.height() *
            STBI_rgb);
    if (!resizeRgbFloat(image->rgb.data(), image->width, image->height,
                        resizedBuf.data(), targetSize.width(),
                        targetSize.height())) {
        setError(errorMessage, QStringLiteral("Failed to resize the HDR image."));
        return false;
    }

    for (float& component : resizedBuf) {
        component = sanitized(component);
    }
    image->width = targetSize.width();
    image->height = targetSize.height();
    image->rgb.swap(resizedBuf);
    return true;
}

bool saveHdrSkyboxImage(const QString& filePath,
                        const HdrSkyboxImage& image,
                        QString* errorMessage) {
    if (image.width <= 0 || image.height <= 0 || image.rgb.empty()) {
        setError(errorMessage, QStringLiteral("The HDR image is invalid."));
        return false;
    }

    QSaveFile output(filePath);
    if (!output.open(QIODevice::WriteOnly)) {
        setError(errorMessage, output.errorString());
        return false;
    }

    HdrWriteContext context{&output, true};
    const int written = stbi_write_hdr_to_func(
            writeHdrData, &context, image.width, image.height, STBI_rgb,
            image.rgb.data());
    if (!written || !context.success || !output.commit()) {
        const QString outputError = output.errorString();
        output.cancelWriting();
        setError(errorMessage,
                 outputError.isEmpty()
                         ? QStringLiteral("Failed to encode the HDR image.")
                         : outputError);
        return false;
    }
    return true;
}

QImage createHdrSkyboxPreview(const HdrSkyboxImage& image,
                              const QSize& targetSize) {
    if (image.width <= 0 || image.height <= 0 || image.rgb.empty() ||
        !targetSize.isValid()) {
        return {};
    }

    std::vector<float> preview(
            static_cast<size_t>(targetSize.width()) * targetSize.height() *
            STBI_rgb);
    if (!resizeRgbFloat(image.rgb.data(), image.width, image.height,
                        preview.data(), targetSize.width(),
                        targetSize.height())) {
        return {};
    }

    double logLuminanceSum = 0.0;
    const size_t pixelCount =
            static_cast<size_t>(targetSize.width()) * targetSize.height();
    for (size_t pixel = 0; pixel < pixelCount; ++pixel) {
        const float red = sanitized(preview[pixel * 3]);
        const float green = sanitized(preview[pixel * 3 + 1]);
        const float blue = sanitized(preview[pixel * 3 + 2]);
        const float luminance =
                0.2126f * red + 0.7152f * green + 0.0722f * blue;
        logLuminanceSum += std::log(1.0e-6f + luminance);
    }
    const float logAverage = static_cast<float>(
            std::exp(logLuminanceSum / std::max<size_t>(pixelCount, 1)));
    const float exposure =
            std::clamp(kPreviewMiddleGray / std::max(logAverage, 1.0e-6f),
                       1.0f / 64.0f, 64.0f);

    QImage result(targetSize, QImage::Format_RGB32);
    for (int y = 0; y < targetSize.height(); ++y) {
        auto* row = reinterpret_cast<QRgb*>(result.scanLine(y));
        for (int x = 0; x < targetSize.width(); ++x) {
            const size_t offset =
                    (static_cast<size_t>(y) * targetSize.width() + x) * 3;
            auto toneMap = [exposure](float value) {
                const float exposed = sanitized(value) * exposure;
                const float mapped = exposed / (1.0f + exposed);
                return static_cast<int>(
                        std::lround(std::pow(mapped, kPreviewGamma) * 255.0f));
            };
            row[x] = qRgb(toneMap(preview[offset]),
                          toneMap(preview[offset + 1]),
                          toneMap(preview[offset + 2]));
        }
    }
    return result;
}
