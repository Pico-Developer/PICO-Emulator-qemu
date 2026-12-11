#ifndef EMULATOR_TEST_SERVER_UTILS_H
#define EMULATOR_TEST_SERVER_UTILS_H

#include <QJsonObject>
#include <QString>

namespace emulator_test_server {

constexpr int kProtocolVersion = 1;

QJsonObject errorResponse(const QJsonObject& request, const QString& error);

QJsonObject successResponse(const QJsonObject& request,
                            const QJsonObject& data);

QString requestOperation(const QJsonObject& request);

bool readBoundedInteger(const QJsonObject& request,
                        const QString& key,
                        int defaultValue,
                        int minimum,
                        int maximum,
                        int* result,
                        QString* error);

bool readBoundedNumber(const QJsonObject& request,
                       const QString& key,
                       double defaultValue,
                       double minimum,
                       double maximum,
                       double* result,
                       QString* error);

bool readTrajectoryBool(const QJsonObject& trajectory,
                        const QString& key,
                        bool defaultValue,
                        bool* result,
                        QString* error);

}  // namespace emulator_test_server

#endif  // EMULATOR_TEST_SERVER_UTILS_H
