#include "android/skin/qt/emulator-test-server-utils.h"

#include <cmath>
#include <limits>

namespace emulator_test_server {

QJsonObject errorResponse(const QJsonObject& request, const QString& error) {
    QJsonObject response;
    response.insert("protocolVersion", kProtocolVersion);
    response.insert("ok", false);
    response.insert("error", error);
    if (request.contains("requestId")) {
        response.insert("requestId", request.value("requestId"));
    }
    return response;
}

QJsonObject successResponse(const QJsonObject& request,
                            const QJsonObject& data) {
    QJsonObject response;
    response.insert("protocolVersion", kProtocolVersion);
    response.insert("ok", true);
    response.insert("data", data);
    response.insert("result", data);
    if (request.contains("requestId")) {
        response.insert("requestId", request.value("requestId"));
    }
    return response;
}

QString requestOperation(const QJsonObject& request) {
    QString operation = request.value("op").toString();
    if (operation.isEmpty()) {
        operation = request.value("action").toString();
    }
    return operation;
}

bool readBoundedInteger(const QJsonObject& request,
                        const QString& key,
                        int defaultValue,
                        int minimum,
                        int maximum,
                        int* result,
                        QString* error) {
    const QJsonValue value = request.value(key);
    if (value.isUndefined()) {
        *result = defaultValue;
        return true;
    }

    const double number = value.toDouble(-1.0);
    if (!value.isDouble() || !std::isfinite(number) ||
        std::floor(number) != number || number < minimum || number > maximum) {
        *error = QString("%1 must be an integer between %2 and %3")
                         .arg(key)
                         .arg(minimum)
                         .arg(maximum);
        return false;
    }
    *result = static_cast<int>(number);
    return true;
}

bool readBoundedNumber(const QJsonObject& request,
                       const QString& key,
                       double defaultValue,
                       double minimum,
                       double maximum,
                       double* result,
                       QString* error) {
    const QJsonValue value = request.value(key);
    if (value.isUndefined()) {
        *result = defaultValue;
        return true;
    }

    const double number =
            value.toDouble(std::numeric_limits<double>::quiet_NaN());
    if (!value.isDouble() || !std::isfinite(number) || number < minimum ||
        number > maximum) {
        *error = QString("%1 must be a number between %2 and %3")
                         .arg(key)
                         .arg(minimum)
                         .arg(maximum);
        return false;
    }
    *result = number;
    return true;
}
bool readTrajectoryBool(const QJsonObject& trajectory,
                        const QString& key,
                        bool defaultValue,
                        bool* result,
                        QString* error) {
    const QJsonValue value = trajectory.value(key);
    if (value.isUndefined()) {
        *result = defaultValue;
        return true;
    }
    if (!value.isBool()) {
        *error = QString("%1 must be boolean").arg(key);
        return false;
    }
    *result = value.toBool();
    return true;
}

}  // namespace emulator_test_server
