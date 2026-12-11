#ifndef __CONTROLLERSETTINGPAGE_H__
#define __CONTROLLERSETTINGPAGE_H__

#include <QHash>
#include <QTimer>
#include <QWidget>

namespace Ui {
class ControllerSettingPage;
}

class ControllerSettingPage : public QWidget {
    Q_OBJECT

public:
    explicit ControllerSettingPage(QWidget* parent = nullptr);
    ~ControllerSettingPage();

    void updateTheme(const QString& qss);
    QHash<int, QPair<int, int>> getKeyMapping() const;
    QHash<int, int> getRayOffsetMapping() const;

    /** Controller flag */
    enum ControllerType { LEFT = 0, RIGHT = 1 };
    Q_ENUM(ControllerType)

    enum HookkeyType {
        // Runtime convention, do not modify lightly
        HOOKKEY_HOME = 0,
        HOOKKEY_APP = 1,
        HOOKKEY_AX = 2,
        HOOKKEY_BY = 3,
        HOOKKEY_GRIP = 4,
        HOOKKEY_ROCKER = 5,
        HOOKKEY_TRIGGER_VALUE = 6,
        HOOKKEY_GRIP_VALUE = 7,
        HOOKKEY_BATTERY = 8,
        HOOKKEY_ISCHARGING = 9,
        HOOKKEY_TOUCH_AX = 10,
        HOOKKEY_TOUCH_BY = 11,
        HOOKKEY_TOUCH_ROCKER = 12,
        HOOKKEY_TOUCH_TRIGGER = 13,
        HOOKKEY_TOUCH_THUMBREST = 14,
        HOOKKEY_ROCKER_X = 15,
        HOOKKEY_ROCKER_Y = 16,
        HOOKKEY_TRIGGER = 17,

        // Left controller key
        HOOKKEY_LC_LEFT = 20,
        HOOKKEY_LC_RIGHT = 21,
        HOOKKEY_LC_DOWN = 22,
        HOOKKEY_LC_UP = 23,
        // Right controller key
        HOOKKEY_RC_LEFT = 25,
        HOOKKEY_RC_RIGHT = 26,
        HOOKKEY_RC_DOWN = 27,
        HOOKKEY_RC_UP = 28,
    };
    Q_ENUM(HookkeyType)

    enum RayOffsetT {
        LEFT_HORI = 0, 
        LEFT_VERI = 1,
        RIGHT_HORI = 2,
        RIGHT_VERI = 3
    };
    Q_ENUM(RayOffsetT)

public slots:
    void detectKeyChange();

    // QWidget interface
protected:
    virtual void mousePressEvent(QMouseEvent* event) override;
    virtual void showEvent(QShowEvent* event) override;
    virtual void hideEvent(QHideEvent* event) override;
    virtual void resizeEvent(QResizeEvent* event) override;

private:
    void initForm();
    void ensureToastParent();
    void updateToastGeometry();
    void initLineEdit();
    void initRayOffsetEditor();
    void initKeyMappingFilePath();
    void loadKeyMappingFile();
    void loadRayOffset();

    QString getKeyString(int keycode);
    int getKeyCode(const QString& keystr);

    bool hasKeyChanged();
    void updateUserKeyData();
    void restorePreviousKey();
    void updateKeyMapping();

    bool hasRayOffsetChanged();
    void updateRayOffsetData();
    void restorePreviousRayOffset();

private slots:
    void onShowTotastTip();
    void onHideToastTip();
    void onCheckDuplicateKeys();
    void onResetDefault();
    void onSaveCurrent();
    void onUpdateTranslationText(const QString& language);

private:
    Ui::ControllerSettingPage* mUi;

    QScopedPointer<QTimer> mToastTimer;
    QString mKeyMappingIniFile;

    /** key: physical keycode value: L/R, real code */
    QHash<int, QPair<int, int>> mHashMappingKey;

    /** key: L/R(0 or 1) value: offset */
    QHash<int, int> mHashRayOffset;
};

#endif  // !__CONTROLLERSETTINGPAGE_H__
