#ifndef DEBUGGING_PAGE_H
#define DEBUGGING_PAGE_H

#include <QClipboard>
#include <QMenu>
#include <QWidget>

#include "android/skin/qt/pico-common.h"
#include "android/skin/qt/qt-style-helper.h"

namespace Ui {
class DebuggingPage;
}

class QObject;
class QEvent;
class QShowEvent;

class DebuggingPage : public QWidget {
    Q_OBJECT

public:
    explicit DebuggingPage(QWidget* parent = nullptr);
    ~DebuggingPage();

public slots:
    void onResetDefault();
    void resetFov(int fov);
    void setDebugUICheckState(SystemPropType type, bool checked);
    void setRenderType(int value);
    void updateTheme(const QString& styleString);
    void activeTheme(pico::UiTheme theme);

signals:
    void changeTheme(const QString&);
    void windowScaleChangeRequested(const QString& value);

public slots:
    void setWindowScale(const QString& value);
    void restoreWindowScaleSelection();

private slots:
    void onThemeComboBoxSlot(int index);
    void onLanguageComboBoxSlot(int index);
    void onRenderEyeComboBoxSlot(int index);
    void onWindowScaleComboBoxSlot(int index);
    void onAudioCheckBoxSlot(int state);
    void onAxesCheckBoxSlot(int state);
    void onCollisionBoundsCheckBoxSlot(int state);
    void onModelBoundsCheckBoxSlot(int state);
    void onContainerBoundsCheckBoxSlot(int state);
    void onContainerClippingCheckBoxSlot(int state);
    void onPlaneDetectionCheckBoxSlot(int state);
    void onSpatialAnchorCheckBoxSlot(int state);
    void onSpatialMeshCheckBoxSlot(int state);
    void onCentralFieldCheckBoxSlot(int state);
    void onTransparentLayerCheckBoxSlot(int state);
    void onShowFovCurrentValue(int cv);
    void onUpdateTranslationText(const QString&);
    void onContextMenuAboutToShow();
    void onRequestContextMenu();
    void onLineEditSelectionChanged();
    void onUpdateHoriFovTooltip(bool hasTick,
                                int value,
                                int index,
                                const QPoint& pos);

private:
    void initForm();
    void addCustomContextMenu();
    void requestDebugUiConfig();
    QString trs(const QString& key);

private:
    Ui::DebuggingPage* mUi;
    QAction* mCopyAction;
    QAction* mSelectAllAction;
    QMenu* mDeviceIdMenu;
    QString mAcceptedWindowScale;
    bool mDebugUiConfigRequestSent = false;
};

#endif  // DEBUGGING_PAGE_H
