#include "android/skin/qt/emulator-test-server-protocol.h"

#include <QJsonDocument>
#include <QtEndian>

#include <gtest/gtest.h>

namespace emulator_test_server {
namespace {

QByteArray encodeUint32(quint32 value) {
    QByteArray encoded(sizeof(value), Qt::Uninitialized);
    qToBigEndian(value, reinterpret_cast<uchar*>(encoded.data()));
    return encoded;
}

QByteArray jsonRequest(const QJsonObject& request) {
    const QByteArray payload =
            QJsonDocument(request).toJson(QJsonDocument::Compact);
    return encodeUint32(kJsonCommand) +
           encodeUint32(static_cast<quint32>(payload.size())) + payload;
}

TEST(EmulatorTestServerProtocol, WaitsForCompleteLegacyCommand) {
    QByteArray buffer = encodeUint32(kLegacyCommand).left(3);

    EXPECT_EQ(ParseStatus::NeedMoreData, takeRequest(&buffer).status);
    EXPECT_EQ(3, buffer.size());

    buffer.append(encodeUint32(kLegacyCommand).right(1));
    const ParseResult result = takeRequest(&buffer);
    EXPECT_EQ(ParseStatus::FrameReady, result.status);
    EXPECT_EQ(kLegacyCommand, result.frame.command);
    EXPECT_TRUE(result.frame.payload.isEmpty());
    EXPECT_TRUE(buffer.isEmpty());
}

TEST(EmulatorTestServerProtocol, WaitsForCompleteJsonPayload) {
    const QJsonObject request{
            {"version", 1},
            {"op", "get_state"},
    };
    const QByteArray frame = jsonRequest(request);
    QByteArray buffer = frame.left(frame.size() - 1);

    EXPECT_EQ(ParseStatus::NeedMoreData, takeRequest(&buffer).status);
    EXPECT_EQ(frame.size() - 1, buffer.size());

    buffer.append(frame.right(1));
    const ParseResult result = takeRequest(&buffer);
    ASSERT_EQ(ParseStatus::FrameReady, result.status);
    EXPECT_EQ(kJsonCommand, result.frame.command);

    QJsonObject decoded;
    QString error;
    ASSERT_TRUE(decodeJsonRequest(result.frame.payload, &decoded, &error));
    EXPECT_EQ(request, decoded);
    EXPECT_TRUE(error.isEmpty());
    EXPECT_TRUE(buffer.isEmpty());
}

TEST(EmulatorTestServerProtocol, ParsesConsecutiveFrames) {
    const QJsonObject request{
            {"version", 1},
            {"op", "query"},
    };
    QByteArray buffer = encodeUint32(kLegacyCommand) + jsonRequest(request);

    EXPECT_EQ(ParseStatus::FrameReady, takeRequest(&buffer).status);
    const ParseResult second = takeRequest(&buffer);
    ASSERT_EQ(ParseStatus::FrameReady, second.status);
    EXPECT_EQ(kJsonCommand, second.frame.command);
    EXPECT_TRUE(buffer.isEmpty());
}

TEST(EmulatorTestServerProtocol, RejectsOversizedPayloadAndClearsBuffer) {
    QByteArray buffer = encodeUint32(kJsonCommand) +
                        encodeUint32(kMaxPayloadSize + 1) + "trailing";

    EXPECT_EQ(ParseStatus::PayloadTooLarge, takeRequest(&buffer).status);
    EXPECT_TRUE(buffer.isEmpty());
}

TEST(EmulatorTestServerProtocol, RejectsUnknownCommandWithoutLosingNextFrame) {
    QByteArray buffer = encodeUint32(99) + encodeUint32(kLegacyCommand);

    EXPECT_EQ(ParseStatus::UnsupportedCommand, takeRequest(&buffer).status);
    EXPECT_EQ(ParseStatus::FrameReady, takeRequest(&buffer).status);
    EXPECT_TRUE(buffer.isEmpty());
}

TEST(EmulatorTestServerProtocol, RejectsMalformedAndNonObjectJson) {
    QJsonObject request;
    QString error;
    EXPECT_FALSE(decodeJsonRequest("{", &request, &error));
    EXPECT_TRUE(error.startsWith("Invalid JSON request:"));

    error.clear();
    EXPECT_FALSE(decodeJsonRequest("[]", &request, &error));
    EXPECT_EQ("JSON request must be an object", error);
}

TEST(EmulatorTestServerProtocol, EncodesUtf8PayloadByteLength) {
    const QJsonObject response{
            {"ok", true},
            {"label", QString(QChar(0x6D4B))},
    };
    const QByteArray frame = encodeResponse(response);
    ASSERT_GE(frame.size(), static_cast<int>(sizeof(quint32)));

    const quint32 payloadSize = qFromBigEndian<quint32>(
            reinterpret_cast<const uchar*>(frame.constData()));
    EXPECT_EQ(frame.size() - static_cast<int>(sizeof(quint32)),
              static_cast<int>(payloadSize));

    const QByteArray payload = frame.mid(sizeof(quint32));
    EXPECT_EQ(response, QJsonDocument::fromJson(payload).object());
}

TEST(EmulatorTestServerProtocol, AdvertisesOnlyAvailableCapabilities) {
    const QJsonObject unavailable = capabilityManifest(false, false);
    EXPECT_EQ(1, unavailable.value("schemaVersion").toInt());
    EXPECT_FALSE(unavailable.value("language_state_v1")
                         .toObject()
                         .value("supported")
                         .toBool());
    EXPECT_FALSE(unavailable.value("frame_health_probe_v1")
                         .toObject()
                         .value("supported")
                         .toBool());
    EXPECT_TRUE(unavailable.value("audio_output_metrics_v1")
                        .toObject()
                        .value("supported")
                        .toBool());
    EXPECT_TRUE(unavailable.value("guest_audio_config_ack_v1")
                        .toObject()
                        .value("supported")
                        .toBool());
    EXPECT_TRUE(unavailable.value("guest_pointer_tap_v1")
                        .toObject()
                        .value("supported")
                        .toBool());
    EXPECT_TRUE(unavailable.value("scene_control_v1")
                        .toObject()
                        .value("supported")
                        .toBool());
    EXPECT_TRUE(unavailable.value("interaction_mode_control_v1")
                        .toObject()
                        .value("supported")
                        .toBool());
    EXPECT_TRUE(unavailable.value("guest_pointer_drag_v1")
                        .toObject()
                        .value("supported")
                        .toBool());
    EXPECT_FALSE(unavailable.value("spatial_hand_input_v1")
                         .toObject()
                         .value("supported")
                         .toBool());
    EXPECT_FALSE(unavailable.contains("spatial_audio_state_v1"));

    const QJsonObject available = capabilityManifest(true, true);
    const QJsonObject language =
            available.value("language_state_v1").toObject();
    EXPECT_TRUE(language.value("supported").toBool());
    EXPECT_EQ(1, language.value("version").toInt());
    EXPECT_TRUE(available.value("spatial_hand_input_v1")
                        .toObject()
                        .value("supported")
                        .toBool());
    EXPECT_FALSE(available.value("recording_info_v1")
                         .toObject()
                         .value("supported")
                         .toBool());
}

TEST(EmulatorTestServerProtocol, HandSequenceExtensionsFollowHandTrackingSupport) {
    for (bool supported : {false, true}) {
        const QJsonObject capabilities = capabilityManifest(false, supported);
        for (const char* name : {"hand_playback_rate_v1",
                                 "hand_pose_reference_v1",
                                 "hand_model_visibility_control_v1"}) {
            ASSERT_TRUE(capabilities.contains(name));
            const QJsonObject descriptor = capabilities.value(name).toObject();
            EXPECT_EQ(supported, descriptor.value("supported").toBool());
            EXPECT_EQ(1, descriptor.value("version").toInt());
        }
    }
}

}  // namespace
}  // namespace emulator_test_server
