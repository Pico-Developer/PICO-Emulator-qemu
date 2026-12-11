#pragma once

#include <QString>
#include <QStringList>

class QTranslator;
class PEMessageBox;

namespace android {
namespace emulator {
namespace pemessagebox {

void installTranslator(QTranslator* translator);
QString localizedText(const char* textOrKey, const QStringList& args = {});
void localizeButtons(PEMessageBox* messageBox);

}  // namespace pemessagebox
}  // namespace emulator
}  // namespace android
