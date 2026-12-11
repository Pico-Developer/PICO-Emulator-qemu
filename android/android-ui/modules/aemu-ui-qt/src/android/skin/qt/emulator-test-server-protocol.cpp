#include "android/skin/qt/emulator-test-server-protocol.h"

#include <QJsonDocument>
#include <QJsonParseError>
#include <QtEndian>

namespace emulator_test_server {
namespace {

QJsonObject capabilityDescriptor(bool supported,
                                 const QString& reason = QString()) {
    QJsonObject descriptor;
    descriptor.insert("supported", supported);
    descriptor.insert("version", 1);
    if (!reason.isEmpty()) {
        descriptor.insert("reason", reason);
    }
    return descriptor;
}

}  // namespace

ParseResult takeRequest(QByteArray* buffer) {
    ParseResult result;
    if (!buffer || buffer->size() < static_cast<int>(sizeof(quint32))) {
        return result;
    }

    const auto* data = reinterpret_cast<const uchar*>(buffer->constData());
    const quint32 command = qFromBigEndian<quint32>(data);
    result.frame.command = command;

    if (command == kLegacyCommand) {
        buffer->remove(0, sizeof(quint32));
        result.status = ParseStatus::FrameReady;
        return result;
    }

    if (command != kJsonCommand) {
        buffer->remove(0, sizeof(quint32));
        result.status = ParseStatus::UnsupportedCommand;
        return result;
    }

    constexpr int kHeaderSize = 2 * sizeof(quint32);
    if (buffer->size() < kHeaderSize) {
        return result;
    }

    const quint32 payloadSize = qFromBigEndian<quint32>(data + sizeof(quint32));
    if (payloadSize > kMaxPayloadSize) {
        buffer->clear();
        result.status = ParseStatus::PayloadTooLarge;
        return result;
    }

    const qsizetype frameSize =
            static_cast<qsizetype>(kHeaderSize) + payloadSize;
    if (buffer->size() < frameSize) {
        return result;
    }

    result.frame.payload = buffer->mid(kHeaderSize, payloadSize);
    buffer->remove(0, frameSize);
    result.status = ParseStatus::FrameReady;
    return result;
}

bool decodeJsonRequest(const QByteArray& payload,
                       QJsonObject* request,
                       QString* error) {
    QJsonParseError parseError;
    const QJsonDocument document =
            QJsonDocument::fromJson(payload, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        if (error) {
            *error = QStringLiteral("Invalid JSON request: %1")
                             .arg(parseError.errorString());
        }
        return false;
    }
    if (!document.isObject()) {
        if (error) {
            *error = QStringLiteral("JSON request must be an object");
        }
        return false;
    }
    if (request) {
        *request = document.object();
    }
    return true;
}

QByteArray encodeResponse(const QByteArray& payload) {
    QByteArray frame(sizeof(quint32), Qt::Uninitialized);
    qToBigEndian<quint32>(static_cast<quint32>(payload.size()),
                          reinterpret_cast<uchar*>(frame.data()));
    frame.append(payload);
    return frame;
}

QByteArray encodeResponse(const QJsonObject& response) {
    return encodeResponse(
            QJsonDocument(response).toJson(QJsonDocument::Compact));
}

QJsonObject capabilityManifest(bool languageStateSupported,
                               bool spatialHandInputSupported) {
    QJsonObject capabilities;
    capabilities.insert("schemaVersion", 1);
    capabilities.insert(
            "recording_info_v1",
            capabilityDescriptor(false,
                                 "recording backend metrics are not exposed"));
    capabilities.insert(
            "immersive_test_mode_v1",
            capabilityDescriptor(
                    false, "guest immersive acknowledgement is not exposed"));
    capabilities.insert(
            "input_result_v1",
            capabilityDescriptor(false, "guest input markers are not exposed"));
    capabilities.insert("scene_control_v1", capabilityDescriptor(true));
    capabilities.insert("advanced_settings_control_v1",
                        capabilityDescriptor(true));
    capabilities.insert("interaction_mode_control_v1",
                        capabilityDescriptor(true));
    capabilities.insert("hmd_pose_control_v1", capabilityDescriptor(true));
    capabilities.insert("hand_model_visibility_control_v1",
                        capabilityDescriptor(spatialHandInputSupported));
    capabilities.insert("guest_pointer_drag_v1", capabilityDescriptor(true));
    capabilities.insert("guest_pointer_tap_v1", capabilityDescriptor(true));
    capabilities.insert("audio_output_metrics_v1", capabilityDescriptor(true));
    capabilities.insert("guest_audio_config_ack_v1",
                        capabilityDescriptor(true));
    capabilities.insert("camera_frame_marker_v1",
                        capabilityDescriptor(
                                false, "camera frame markers are not exposed"));
    capabilities.insert(
            "camera_record_marker_v1",
            capabilityDescriptor(false,
                                 "camera recording markers are not exposed"));
    capabilities.insert(
            "language_state_v1",
            capabilityDescriptor(
                    languageStateSupported,
                    languageStateSupported
                            ? QString()
                            : QStringLiteral("language state is unavailable")));
    capabilities.insert(
            "safe_process_identity_v1",
            capabilityDescriptor(
                    false, "process identity is verified by the harness"));
    capabilities.insert(
            "frame_health_probe_v1",
            capabilityDescriptor(false,
                                 "renderer frame markers are not exposed"));
    capabilities.insert(
            "spatial_hand_input_v1",
            capabilityDescriptor(
                    spatialHandInputSupported,
                    spatialHandInputSupported
                            ? QString()
                            : QStringLiteral(
                                      "synthetic hand input is unavailable")));
    capabilities.insert(
            "hand_joint_keyframes_v1",
            capabilityDescriptor(
                    spatialHandInputSupported,
                    spatialHandInputSupported
                            ? QString()
                            : QStringLiteral(
                                      "joint keyframes are unavailable")));
    capabilities.insert("hand_root_transform_v1",
                        capabilityDescriptor(spatialHandInputSupported));
    capabilities.insert("hand_playback_rate_v1",
                        capabilityDescriptor(spatialHandInputSupported));
    capabilities.insert("hand_pose_reference_v1",
                        capabilityDescriptor(spatialHandInputSupported));
    capabilities.insert("hand_pose_preview_v1",
                        capabilityDescriptor(spatialHandInputSupported));
    capabilities.insert("hand_bimanual_pose_v1",
                        capabilityDescriptor(spatialHandInputSupported));
    capabilities.insert("hand_skeleton_constraint_v1",
                        capabilityDescriptor(spatialHandInputSupported));
    capabilities.insert("hand_plan_checks_v1",
                        capabilityDescriptor(spatialHandInputSupported));
    capabilities.insert("hand_send_diagnostics_v1",
                        capabilityDescriptor(spatialHandInputSupported));
    capabilities.insert("hand_action_stop_v1",
                        capabilityDescriptor(spatialHandInputSupported));
    capabilities.insert(
            "gaze_input_v1",
            capabilityDescriptor(
                    spatialHandInputSupported,
                    spatialHandInputSupported
                            ? QString()
                            : QStringLiteral("synthetic gaze is unavailable")));
    capabilities.insert(
            "vst_control_v1",
            capabilityDescriptor(false,
                                 "VST backend acknowledgement is not exposed"));
    return capabilities;
}

}  // namespace emulator_test_server
