#ifndef __EXTERNALFONTLOADER_H__
#define __EXTERNALFONTLOADER_H__

#include <QFont>
#include <QFontDatabase>
#include <QString>
#include <QStringList>

class ExternalFontLoader {
public:
    static ExternalFontLoader& getInstance();

    /**
     * Loads a font from the specified file path and adds it to the
     * application's font database.
     * @param fontFilePath The path to the font file.
     * @return True if the font is loaded successfully, false otherwise.
     */
    bool loadFont(const QString& fontFilePath);

    /**
     * Loads a font from the specified file path and adds it to the
     * application's font database.
     * @param fontFilePath The path to the font file.
     * @param fontFamily [out] The font family name of the loaded font.
     * @return True if the font is loaded successfully, false otherwise.
     */
    static bool loadFont(const QString& fontFilePath, QString& fontFamily);

    /**
     * Checks if a font with the specified family name is already loaded.
     * @param fontFamily The name of the font family.
     * @return True if the font is loaded, false otherwise.
     */
    bool isFontLoaded(const QString& fontFamily) const;

    /**
     * Retrieves a list of all the loaded font families.
     * @return QStringList containing the names of the loaded font families.
     */
    QStringList getLoadedFonts() const;

    /**
     * Retrieves a QFont object with the specified properties.
     * @param family The name of the font family.
     * @param pointSize The point size of the font. If not specified, -1 is
     * used.
     * @param weight The weight of the font. If not specified, -1 is used.
     * @param italic Specifies whether the font is italic or not. If not
     * specified, false is used.
     * @return QFont object with the specified properties.
     */
    QFont getFont(const QString& fontFamily,
                  int pointSize = -1,
                  int weight = -1,
                  bool italic = false) const;

private:
    ExternalFontLoader() = default;
    ~ExternalFontLoader() = default;
    ExternalFontLoader(const ExternalFontLoader&) = delete;
    ExternalFontLoader& operator=(const ExternalFontLoader&) = delete;
};

#endif  // __EXTERNALFONTLOADER_H__
