#include "android/skin/qt/external-font-loader.h"

ExternalFontLoader& ExternalFontLoader::getInstance() {
    static ExternalFontLoader instance;
    return instance;
}

bool ExternalFontLoader::loadFont(const QString& fontFilePath) {
    QFontDatabase fontDatabase;
    int fontId = fontDatabase.addApplicationFont(fontFilePath);
    return (fontId != -1);
}

bool ExternalFontLoader::loadFont(const QString& fontFilePath,
                                  QString& fontFamily) {
    QFontDatabase fontDatabase;
    int fontId = fontDatabase.addApplicationFont(fontFilePath);
    if (fontId != -1) {
        QStringList loadedFontFamilies =
                fontDatabase.applicationFontFamilies(fontId);
        if (!loadedFontFamilies.isEmpty()) {
            fontFamily = loadedFontFamilies.first();
            return true;
        }
    }
    return false;
}

bool ExternalFontLoader::isFontLoaded(const QString& fontFamily) const {
    QStringList loadedFontFamilies = getLoadedFonts();
    return loadedFontFamilies.contains(fontFamily);
}

QStringList ExternalFontLoader::getLoadedFonts() const {
    QFontDatabase fontDatabase;
    return fontDatabase.families();
}

QFont ExternalFontLoader::getFont(const QString& fontFamily,
                                  int pointSize,
                                  int weight,
                                  bool italic) const {
    QFont font;
    font.setFamily(fontFamily);
    if (pointSize != -1) {
        font.setPointSize(pointSize);
    }
    if (weight != -1) {
        font.setWeight((QFont::Weight)weight);
    }
    font.setItalic(italic);
    return font;
}
