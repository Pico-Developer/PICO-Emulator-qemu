#include "pemessage-localization.h"

#include <QAbstractButton>
#include <QApplication>
#include <QCoreApplication>
#include <QLocale>
#include <QSettings>
#include <QTranslator>

#include "android/skin/qt/pemessagebox.h"

namespace {

struct LocalizedMessage {
    const char* key;
    const char* english;
};

constexpr LocalizedMessage kLocalizedMessages[] = {
        {"pemessagebox.title.error", "Error"},
        {"pemessagebox.title.tip", "Tip"},
        {"pemessagebox.button.ok", "OK"},
        {"pemessagebox.button.cancel", "Cancel"},
        {"pemessagebox.button.yes", "Yes"},
        {"pemessagebox.button.no", "No"},
        {"pemessagebox.startup.macos_version_too_old",
         "PICO Emulator requires macOS %1 or higher. Current version is %2. "
         "Please upgrade your operating system."},
        {"pemessagebox.startup.windows_version_too_old",
         "Windows 7 or newer is required to run the PICO Emulator. Please "
         "upgrade your operating system."},
        {"pemessagebox.startup.avd_in_use",
         "The emulator cannot start because this Android Virtual Device is "
         "already in use. Close the other emulator instance, or start this "
         "Android Virtual Device in read-only mode."},
        {"pemessagebox.startup.avd_low_disk_space",
         "The emulator cannot start Android Virtual Device [%1] because the "
         "disk is low on free space. Free up disk space for the Android "
         "Virtual Device data folder, then try again: %2."},
        {"pemessagebox.startup.userdata_partition_low_disk_space",
         "The emulator cannot create the user data partition because there is "
         "not enough free disk space. Free up space in the Android Virtual "
         "Device data folder, then try again: %1. Available: %2 MB. Required: "
         "%3 MB."},
        {"pemessagebox.startup.avd_dir_not_writable",
         "The emulator cannot write to the Android Virtual Device data "
         "folder: %1. Check the folder permissions and try again, or start "
         "this Android Virtual Device in read-only mode."},
        {"pemessagebox.startup.system_image_kernel_missing",
         "Kernel file missing (%1). Please re-download."},
        {"pemessagebox.startup.system_image_kernel_invalid",
         "Kernel file missing or invalid (%1). Please re-download."},
        {"pemessagebox.startup.image_verify_missing",
         "Verification file missing (%1). Please re-download."},
        {"pemessagebox.startup.system_image_integrity_check_failed",
         "File verification failed (%1). Please re-download."},
        {"pemessagebox.startup.system_image_ramdisk_missing",
         "Boot file missing (%1). Please re-download."},
        {"pemessagebox.startup.system_image_verified_boot_missing",
         "Verified Boot parameters file missing (%1). Please re-download."},
        {"pemessagebox.startup.unknown_avd",
         "The data folder for Android Virtual Device [%1] was not found. "
         "Check whether this folder exists: %2. %3"},
        {"pemessagebox.startup.avd_root_solution.configure_android_avd_home",
         "Configure the ANDROID_AVD_HOME environment variable to point to the "
         "correct AVD root path."},
        {"pemessagebox.startup.avd_root_solution.configure_android_sdk_home",
         "Configure the ANDROID_SDK_HOME environment variable to point to the "
         "correct AVD root path."},
        {"pemessagebox.startup.avd_root_solution.redownload_data_package",
         "If it does not exist, re-download the system image."},
};

QString currentLanguage() {
    QSettings settings;
    const QString userLanguage =
            settings.value(QStringLiteral("set/language")).toString();
    if (userLanguage == QStringLiteral("en")) {
        return QStringLiteral("en_US");
    }
    if (userLanguage == QStringLiteral("zh")) {
        return QStringLiteral("zh_CN");
    }

    const QStringList languages = QLocale::system().uiLanguages();
    if (!languages.isEmpty() &&
        languages.constFirst().startsWith(QStringLiteral("zh"),
                                          Qt::CaseInsensitive)) {
        return QStringLiteral("zh_CN");
    }
    return QStringLiteral("en_US");
}

}  // namespace

namespace android {
namespace emulator {
namespace pemessagebox {

void installTranslator(QTranslator* translator) {
    const QString translationFile =
            QStringLiteral(":/translations/emulator_%1").arg(currentLanguage());
    if (translator->load(translationFile)) {
        qApp->installTranslator(translator);
    }
}

static QString replacePlaceholders(const QString& text,
                                   const QStringList& args) {
    QString result;
    result.reserve(text.size());

    for (qsizetype index = 0; index < text.size();) {
        if (text.at(index) != QLatin1Char('%') ||
            index + 1 >= text.size() ||
            !text.at(index + 1).isDigit()) {
            result.append(text.at(index));
            ++index;
            continue;
        }

        qsizetype placeholderEnd = index + 1;
        int placeholderNumber = 0;
        while (placeholderEnd < text.size() &&
               text.at(placeholderEnd).isDigit()) {
            placeholderNumber =
                    placeholderNumber * 10 +
                    text.at(placeholderEnd).digitValue();
            ++placeholderEnd;
        }

        if (placeholderNumber > 0 && placeholderNumber <= args.size()) {
            result.append(args.at(placeholderNumber - 1));
        } else {
            result.append(text.mid(index, placeholderEnd - index));
        }
        index = placeholderEnd;
    }

    return result;
}

QString localizedText(const char* textOrKey, const QStringList& args) {
    const QString input = QString::fromUtf8(textOrKey);
    for (const auto& message : kLocalizedMessages) {
        if (input == QLatin1String(message.key)) {
            const QString translated = QCoreApplication::translate(
                    "EmulatorPEMessageBox", message.english);
            QStringList localizedArgs;
            localizedArgs.reserve(args.size());
            for (const QString& arg : args) {
                const QByteArray argUtf8 = arg.toUtf8();
                localizedArgs.append(localizedText(argUtf8.constData()));
            }
            return replacePlaceholders(translated, localizedArgs);
        }
    }
    return input;
}

void localizeButtons(PEMessageBox* messageBox) {
    const struct {
        PEMessageBox::AlertButton button;
        const char* key;
    } buttons[] = {
            {PEMessageBox::Ok, "pemessagebox.button.ok"},
            {PEMessageBox::Cancel, "pemessagebox.button.cancel"},
            {PEMessageBox::Yes, "pemessagebox.button.yes"},
            {PEMessageBox::No, "pemessagebox.button.no"},
    };

    for (const auto& entry : buttons) {
        if (QAbstractButton* button = messageBox->button(entry.button)) {
            button->setText(localizedText(entry.key));
        }
    }
}

}  // namespace pemessagebox
}  // namespace emulator
}  // namespace android
