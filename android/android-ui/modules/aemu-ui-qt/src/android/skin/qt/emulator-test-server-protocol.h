#ifndef EMULATOR_TEST_SERVER_PROTOCOL_H
#define EMULATOR_TEST_SERVER_PROTOCOL_H

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QtGlobal>

namespace emulator_test_server {

constexpr quint32 kLegacyCommand = 1;
constexpr quint32 kJsonCommand = 2;
constexpr quint32 kMaxPayloadSize = 64 * 1024;

enum class ParseStatus {
    NeedMoreData,
    FrameReady,
    UnsupportedCommand,
    PayloadTooLarge,
};

struct RequestFrame {
    quint32 command = 0;
    QByteArray payload;
};

struct ParseResult {
    ParseStatus status = ParseStatus::NeedMoreData;
    RequestFrame frame;
};

ParseResult takeRequest(QByteArray* buffer);
bool decodeJsonRequest(const QByteArray& payload,
                       QJsonObject* request,
                       QString* error);
QByteArray encodeResponse(const QByteArray& payload);
QByteArray encodeResponse(const QJsonObject& response);
QJsonObject capabilityManifest(bool languageStateSupported,
                               bool spatialHandInputSupported);

}  // namespace emulator_test_server

#endif  // EMULATOR_TEST_SERVER_PROTOCOL_H
