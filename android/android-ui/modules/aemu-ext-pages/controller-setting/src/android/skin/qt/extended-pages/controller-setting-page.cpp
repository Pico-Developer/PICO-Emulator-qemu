#include "android/skin/qt/extended-pages/controller-setting-page.h"
#include <QDir>
#include <QEventLoop>
#include <QHideEvent>
#include <QResizeEvent>
#include <QSettings>

#include "android/avd/info.h"                  // for AVDINFO_N...
#include "android/avd/util.h"                  // for path_getA...
#include "android/console.h"                   // for android_a...
#include "android/skin/qt/PicoAlertDialog.h"   // for PicoAlertDialog...
#include "android/skin/qt/language-manager.h"  // for Language switch...
#include "android/skin/qt/qt-settings.h"       // for SaveSnaps...
#include "ui_controller-setting-page.h"

/** The timeout duration for waiting for a signal */
static constexpr int kWaitMaxTime = 5000;

/** The duration for displaying toast tips */
static constexpr int kToastDisplayTime = 2000;
static constexpr int kToastTopMargin = 20;

/** LineEdit property for user data */
static constexpr char kUserDataProp[] = "UserData";

/** No key is being pressed */
static constexpr int kNullKey = 0;

/** Define left controller key mapping */
static constexpr char kLController[] = "Left_Controller";
static constexpr char kLcLeft[] = "LC_Left";
static constexpr char kLcRight[] = "LC_Right";
static constexpr char kLcUp[] = "LC_Up";
static constexpr char kLcDown[] = "LC_Down";
static constexpr char kLcMenu[] = "LC_Menu";
static constexpr char kLcHome[] = "LC_Home";
static constexpr char kLcX[] = "LC_X";
static constexpr char kLcY[] = "LC_Y";
static constexpr char kLcTrigger[] = "LC_Trigger";
static constexpr char kLcGrip[] = "LC_Grip";
static constexpr char kLcJoystick[] = "LC_Joystick";

/** Define right controller key mapping */
static constexpr char kRController[] = "Right_Controller";
static constexpr char kRcLeft[] = "RC_Left";
static constexpr char kRcRight[] = "RC_Right";
static constexpr char kRcUp[] = "RC_Up";
static constexpr char kRcDown[] = "RC_Down";
static constexpr char kRcCamera[] = "RC_Camera";
static constexpr char kRcHome[] = "RC_Home";
static constexpr char kRcA[] = "RC_A";
static constexpr char kRcB[] = "RC_B";
static constexpr char kRcTrigger[] = "RC_Trigger";
static constexpr char kRcGrip[] = "RC_Grip";
static constexpr char kRcJoystick[] = "RC_Joystick";

/** Define two controller ray offset mapping */
static constexpr char kSparrowLrRayOffset[] = "Sparrow_RayOffset";
static constexpr char kSpaceLrRayOffset[] = "Space_RayOffset";
static constexpr char kLcHorRayOffset[] = "LC_HorRayOffset";
static constexpr char kLcVerRayOffset[] = "LC_VerRayOffset";
static constexpr char kRcHorRayOffset[] = "RC_HorRayOffset";
static constexpr char kRcVerRayOffset[] = "RC_VerRayOffset";

/** The same with XR shell */
static int kLcHorDefaultValue;
static int kLcVerDefaultValue;
static int kRcHorDefaultValue;
static int kRcVerDefaultValue;

/** Use the macro to translate text */
#define TR(text) qApp->translate("ControllerSettingPage", text)

ControllerSettingPage::ControllerSettingPage(QWidget* parent)
    : QWidget(parent), mUi(new Ui::ControllerSettingPage) {
    mUi->setupUi(this);

    this->initForm();

    mToastTimer.reset(new QTimer(this));
    mToastTimer->setSingleShot(true);
    mToastTimer->setInterval(kToastDisplayTime);
    mToastTimer->setTimerType(Qt::PreciseTimer);
    connect(mToastTimer.get(), &QTimer::timeout, this,
            &ControllerSettingPage::onHideToastTip);

    connect(mUi->btnReset, &QPushButton::clicked, this,
            &ControllerSettingPage::onResetDefault);
    connect(mUi->btnSave, &QPushButton::clicked, this,
            &ControllerSettingPage::onSaveCurrent);

    connect(LANGUAGE_MANAGER, &LanguageManager::languageChanged, this,
            &ControllerSettingPage::onUpdateTranslationText);
}

ControllerSettingPage::~ControllerSettingPage() {
    if (!mToastTimer.isNull() && mToastTimer->isActive()) {
        mToastTimer->stop();
    }

    if (mUi->widgetTop->parentWidget() != this) {
        mUi->widgetTop->setParent(this);
    }

    delete mUi;
}

void ControllerSettingPage::updateTheme(const QString& qss) {
    this->setStyleSheet(qss);
    mUi->widgetTop->setStyleSheet(qss);
}

QHash<int, QPair<int, int>> ControllerSettingPage::getKeyMapping() const {
    return mHashMappingKey;
}

QHash<int, int> ControllerSettingPage::getRayOffsetMapping() const {
    return mHashRayOffset;
}

void ControllerSettingPage::detectKeyChange() {
    if (!hasKeyChanged() && !hasRayOffsetChanged()) {
        return;
    }

    /**
     * First, calculate the global coordinates of the center point of the parent
     * window in the screen. Then subtract the relative offset to obtain the
     * coordinates of the top left corner of the child window, and move it there
     */

    PicoAlertDialog dialog(this);
    dialog.setLabelText(TR("Save changes?"));
    dialog.setMcdButtons({PicoAlertDialog::Ok, PicoAlertDialog::Cancel});
    dialog.button(PicoAlertDialog::Ok)->setText(TR("Save"));
    dialog.button(PicoAlertDialog::Cancel)->setText(TR("Cancel"));

    QPoint localCenterPos = this->geometry().center();
    QPoint globalCenterPos = this->mapToGlobal(localCenterPos);
    int offX = globalCenterPos.x() - dialog.width() / 2;
    int offY = globalCenterPos.y() - dialog.height() / 2;
    dialog.move(offX, offY);
    if (QDialog::Accepted == dialog.exec()) {
        onSaveCurrent();
    } else {
        restorePreviousKey();
        restorePreviousRayOffset();
    }
}

void ControllerSettingPage::mousePressEvent(QMouseEvent* event) {
    setFocus();
    QWidget::mousePressEvent(event);
}

void ControllerSettingPage::showEvent(QShowEvent* event) {
    updateToastGeometry();
    setFocus();
    QWidget::showEvent(event);
}

void ControllerSettingPage::hideEvent(QHideEvent* event) {
    if (!mToastTimer.isNull()) {
        mToastTimer->stop();
    }
    mUi->widgetTop->setVisible(false);
    mUi->labelToast->setVisible(false);
    QWidget::hideEvent(event);
}

void ControllerSettingPage::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    updateToastGeometry();
}

void ControllerSettingPage::ensureToastParent() {
    QWidget* toastParent = window();
    if (toastParent == nullptr || toastParent == this ||
        mUi->widgetTop->parentWidget() == toastParent) {
        return;
    }

    mUi->widgetTop->setParent(toastParent);
    mUi->widgetTop->setStyleSheet(styleSheet());
}

void ControllerSettingPage::updateToastGeometry() {
    ensureToastParent();

    QWidget* pageContainer = parentWidget();
    QWidget* toastParent = mUi->widgetTop->parentWidget();
    if (pageContainer == nullptr || toastParent == nullptr ||
        !toastParent->isAncestorOf(pageContainer)) {
        return;
    }

    const QPoint containerPosition =
            pageContainer->mapTo(toastParent, QPoint(0, 0));
    mUi->widgetTop->setGeometry(containerPosition.x(), kToastTopMargin,
                                pageContainer->width(),
                                mUi->widgetTop->height());
}

void ControllerSettingPage::initForm() {
    mUi->widgetTop->setVisible(false);
    mUi->labelToast->setVisible(false);

    kLcHorDefaultValue = 0;
    kLcVerDefaultValue = 0;
    kRcHorDefaultValue = 0;
    kRcVerDefaultValue = 0;

    initLineEdit();
    initRayOffsetEditor();
    initKeyMappingFilePath();

    if (!QFileInfo(mKeyMappingIniFile).exists()) {
        onResetDefault();
    } else {
        loadKeyMappingFile();
        updateUserKeyData();

        // Previous saved value
        loadRayOffset();
        updateRayOffsetData();
    }
    mUi->btnSave->setFocus();
}

void ControllerSettingPage::initLineEdit() {
    QIcon icon(":/pico-dark/control_keyboard");
    auto lineEditList = mUi->widgetCenter->findChildren<ControllerLineEdit*>();
    foreach (auto lineEdit, lineEditList) {
        lineEdit->setAlignment(Qt::AlignLeft);
        lineEdit->setClearButtonEnabled(false);
        lineEdit->addAction(icon, QLineEdit::LeadingPosition);
        lineEdit->setAttribute(Qt::WA_InputMethodEnabled, false);
        connect(lineEdit, &ControllerLineEdit::editFocusIn, this,
                &ControllerSettingPage::onShowTotastTip);
        connect(lineEdit, &ControllerLineEdit::editingFinished, this,
                &ControllerSettingPage::onCheckDuplicateKeys);
    }
}

void ControllerSettingPage::initRayOffsetEditor() {
    connect(mUi->rayOffsetEditorLh, &RayOffsetEditor::widthExpand, this,
            [&](bool visible) { mUi->spanWidgetLh->setHidden(visible); });
    connect(mUi->rayOffsetEditorLv, &RayOffsetEditor::widthExpand, this,
            [&](bool visible) { mUi->spanWidgetLv->setHidden(visible); });
    connect(mUi->rayOffsetEditorRh, &RayOffsetEditor::widthExpand, this,
            [&](bool visible) { mUi->spanWidgetRh->setHidden(visible); });
    connect(mUi->rayOffsetEditorRv, &RayOffsetEditor::widthExpand, this,
            [&](bool visible) { mUi->spanWidgetRv->setHidden(visible); });

    mUi->rayOffsetEditorLh->setExpandThreshold(3);
    mUi->rayOffsetEditorLh->setInitRayOffset(kLcHorDefaultValue);
    mUi->rayOffsetEditorRh->setExpandThreshold(3);
    mUi->rayOffsetEditorRh->setInitRayOffset(kRcHorDefaultValue);
    mUi->rayOffsetEditorLv->setExpandThreshold(3);
    mUi->rayOffsetEditorLv->setInitRayOffset(kLcVerDefaultValue);
    mUi->rayOffsetEditorRv->setExpandThreshold(3);
    mUi->rayOffsetEditorRv->setInitRayOffset(kRcVerDefaultValue);
}

void ControllerSettingPage::loadRayOffset() {
    QSettings setting(mKeyMappingIniFile, QSettings::IniFormat);

    getConsoleAgents()->emu->isSpaceOS()
            ? setting.beginGroup(kSpaceLrRayOffset)
            : setting.beginGroup(kSparrowLrRayOffset);
    int lHorRayOffset =
            setting.value(kLcHorRayOffset, kLcHorDefaultValue).toInt();
    mUi->rayOffsetEditorLh->setValue(lHorRayOffset);
    int lVerRayOffset =
            setting.value(kLcVerRayOffset, kLcVerDefaultValue).toInt();
    mUi->rayOffsetEditorLv->setValue(lVerRayOffset);
    int rHorRayOffset =
            setting.value(kRcHorRayOffset, kRcHorDefaultValue).toInt();
    mUi->rayOffsetEditorRh->setValue(rHorRayOffset);
    int rVerRayOffset =
            setting.value(kRcVerRayOffset, kRcVerDefaultValue).toInt();
    mUi->rayOffsetEditorRv->setValue(rVerRayOffset);
    setting.endGroup();
}

void ControllerSettingPage::initKeyMappingFilePath() {
    const char* avdPath = path_getAvdContentPath(
            getConsoleAgents()->settings->hw()->avd_name);
    if (!QDir(avdPath).exists()) {
        avdPath = QDir::homePath().toUtf8().data();
    }

    mKeyMappingIniFile =
            avdPath + QString(Ui::Settings::PER_CONTROLLER_SETTINGS_NAME);
}

void ControllerSettingPage::loadKeyMappingFile() {
    QSettings setting(mKeyMappingIniFile, QSettings::IniFormat);

    setting.beginGroup(kLController);
    int lleftCode = setting.value(kLcLeft, Qt::Key_A).toInt();
    mUi->lineEditLcLeft->setText(getKeyString(lleftCode));
    int lRightCode = setting.value(kLcRight, Qt::Key_D).toInt();
    mUi->lineEditLcRight->setText(getKeyString(lRightCode));
    int lupCode = setting.value(kLcUp, Qt::Key_W).toInt();
    mUi->lineEditLcUp->setText(getKeyString(lupCode));
    int ldownCode = setting.value(kLcDown, Qt::Key_S).toInt();
    mUi->lineEditLcDown->setText(getKeyString(ldownCode));
    int lmenuCode = setting.value(kLcMenu, Qt::Key_M).toInt();
    mUi->lineEditLcMenu->setText(getKeyString(lmenuCode));
    int lhomeCode = setting.value(kLcHome, kNullKey).toInt();
    mUi->lineEditLcHome->setText(getKeyString(lhomeCode));
    int lxCode = setting.value(kLcX, Qt::Key_X).toInt();
    mUi->lineEditLcX->setText(getKeyString(lxCode));
    int lyCode = setting.value(kLcY, Qt::Key_Z).toInt();
    mUi->lineEditLcY->setText(getKeyString(lyCode));
    int ltriggerCode = setting.value(kLcTrigger, Qt::Key_Q).toInt();
    mUi->lineEditLcTrigger->setText(getKeyString(ltriggerCode));
    int lgripCode = setting.value(kLcGrip, Qt::Key_E).toInt();
    mUi->lineEditLcGrip->setText(getKeyString(lgripCode));
    int ljoystickCode = setting.value(kLcJoystick, Qt::Key_R).toInt();
    mUi->lineEditLcJoystick->setText(getKeyString(ljoystickCode));
    setting.endGroup();

    setting.beginGroup(kRController);
    int rleftCode = setting.value(kRcLeft, Qt::Key_J).toInt();
    mUi->lineEditRcLeft->setText(getKeyString(rleftCode));
    int rRightCode = setting.value(kRcRight, Qt::Key_L).toInt();
    mUi->lineEditRcRight->setText(getKeyString(rRightCode));
    int rupCode = setting.value(kRcUp, Qt::Key_I).toInt();
    mUi->lineEditRcUp->setText(getKeyString(rupCode));
    int rdownCode = setting.value(kRcDown, Qt::Key_K).toInt();
    mUi->lineEditRcDown->setText(getKeyString(rdownCode));
    int rcameraCode = setting.value(kRcCamera, Qt::Key_C).toInt();
    mUi->lineEditRcCamera->setText(getKeyString(rcameraCode));
    int rhomeCode = setting.value(kRcHome, kNullKey).toInt();
    mUi->lineEditRcHome->setText(getKeyString(rhomeCode));
    int raCode = setting.value(kRcA, Qt::Key_Space).toInt();
    mUi->lineEditRcA->setText(getKeyString(raCode));
    int rbCode = setting.value(kRcB, Qt::Key_Delete).toInt();
    mUi->lineEditRcB->setText(getKeyString(rbCode));
    int rtriggerCode = setting.value(kRcTrigger, Qt::Key_U).toInt();
    mUi->lineEditRcTrigger->setText(getKeyString(rtriggerCode));
    int rgripCode = setting.value(kRcGrip, Qt::Key_O).toInt();
    mUi->lineEditRcGrip->setText(getKeyString(rgripCode));
    int rjoystickCode = setting.value(kRcJoystick, Qt::Key_Y).toInt();
    mUi->lineEditRcJoystick->setText(getKeyString(rjoystickCode));
    setting.endGroup();
}

QString ControllerSettingPage::getKeyString(int keycode) {
    if (keycode < Qt::Key_Space || keycode >= Qt::Key_unknown) {
        return QString("");
    }

    if (keycode == Qt::Key_Delete) {
        return QString("Del");
    } else {
        return QKeySequence(keycode).toString();
    }
}

int ControllerSettingPage::getKeyCode(const QString& keystr) {
    QKeySequence keySeq(keystr, QKeySequence::NativeText);
#if QT_VERSION >= 0x060000
    return (keySeq[0].key() == Qt::Key_unknown) ? kNullKey : keySeq[0].key();
#else
    return (keySeq[0] == Qt::Key_unknown) ? kNullKey : keySeq[0];
#endif
}

bool ControllerSettingPage::hasKeyChanged() {
    auto lineEditList = mUi->widgetCenter->findChildren<ControllerLineEdit*>();
    foreach (auto lineEdit, lineEditList) {
        QString showText = lineEdit->text();
        QString userData = lineEdit->property(kUserDataProp).toString();
        if (0 != showText.compare(userData)) {
            return true;
        }
    }

    return false;
}

void ControllerSettingPage::updateUserKeyData() {
    auto lineEditList = mUi->widgetCenter->findChildren<ControllerLineEdit*>();
    foreach (auto lineEdit, lineEditList) {
        const QString& text = lineEdit->text();
        lineEdit->setProperty(kUserDataProp, text);
    }

    updateKeyMapping();
}

void ControllerSettingPage::restorePreviousKey() {
    auto lineEditList = mUi->widgetCenter->findChildren<ControllerLineEdit*>();
    foreach (auto lineEdit, lineEditList) {
        QString userData = lineEdit->property(kUserDataProp).toString();
        lineEdit->setText(userData);
    }
}

void ControllerSettingPage::updateKeyMapping() {
    mHashMappingKey.clear();
    int lleftCode = getKeyCode(mUi->lineEditLcLeft->text());
    mHashMappingKey.insert(lleftCode, qMakePair(LEFT, HOOKKEY_LC_LEFT));
    int lRightCode = getKeyCode(mUi->lineEditLcRight->text());
    mHashMappingKey.insert(lRightCode, qMakePair(LEFT, HOOKKEY_LC_RIGHT));
    int lupCode = getKeyCode(mUi->lineEditLcUp->text());
    mHashMappingKey.insert(lupCode, qMakePair(LEFT, HOOKKEY_LC_UP));
    int ldownCode = getKeyCode(mUi->lineEditLcDown->text());
    mHashMappingKey.insert(ldownCode, qMakePair(LEFT, HOOKKEY_LC_DOWN));
    int lmenuCode = getKeyCode(mUi->lineEditLcMenu->text());
    mHashMappingKey.insert(lmenuCode, qMakePair(LEFT, HOOKKEY_APP));
    int lhomeCode = getKeyCode(mUi->lineEditLcHome->text());
    mHashMappingKey.insert(lhomeCode, qMakePair(LEFT, HOOKKEY_HOME));
    int lxCode = getKeyCode(mUi->lineEditLcX->text());
    mHashMappingKey.insert(lxCode, qMakePair(LEFT, HOOKKEY_AX));
    int lyCode = getKeyCode(mUi->lineEditLcY->text());
    mHashMappingKey.insert(lyCode, qMakePair(LEFT, HOOKKEY_BY));
    int ltriggerCode = getKeyCode(mUi->lineEditLcTrigger->text());
    mHashMappingKey.insert(ltriggerCode, qMakePair(LEFT, HOOKKEY_TRIGGER));
    int lgripCode = getKeyCode(mUi->lineEditLcGrip->text());
    mHashMappingKey.insert(lgripCode, qMakePair(LEFT, HOOKKEY_GRIP));
    int ljoystickCode = getKeyCode(mUi->lineEditLcJoystick->text());
    mHashMappingKey.insert(ljoystickCode, qMakePair(LEFT, HOOKKEY_ROCKER));

    int rleftCode = getKeyCode(mUi->lineEditRcLeft->text());
    mHashMappingKey.insert(rleftCode, qMakePair(RIGHT, HOOKKEY_RC_LEFT));
    int rRightCode = getKeyCode(mUi->lineEditRcRight->text());
    mHashMappingKey.insert(rRightCode, qMakePair(RIGHT, HOOKKEY_RC_RIGHT));
    int rupCode = getKeyCode(mUi->lineEditRcUp->text());
    mHashMappingKey.insert(rupCode, qMakePair(RIGHT, HOOKKEY_RC_UP));
    int rdownCode = getKeyCode(mUi->lineEditRcDown->text());
    mHashMappingKey.insert(rdownCode, qMakePair(RIGHT, HOOKKEY_RC_DOWN));
    int rcameraCode = getKeyCode(mUi->lineEditRcCamera->text());
    mHashMappingKey.insert(rcameraCode, qMakePair(RIGHT, HOOKKEY_APP));
    int rhomeCode = getKeyCode(mUi->lineEditRcHome->text());
    mHashMappingKey.insert(rhomeCode, qMakePair(RIGHT, HOOKKEY_HOME));
    int raCode = getKeyCode(mUi->lineEditRcA->text());
    mHashMappingKey.insert(raCode, qMakePair(RIGHT, HOOKKEY_AX));
    int rbCode = getKeyCode(mUi->lineEditRcB->text());
    mHashMappingKey.insert(rbCode, qMakePair(RIGHT, HOOKKEY_BY));
    int rtriggerCode = getKeyCode(mUi->lineEditRcTrigger->text());
    mHashMappingKey.insert(rtriggerCode, qMakePair(RIGHT, HOOKKEY_TRIGGER));
    int rgripCode = getKeyCode(mUi->lineEditRcGrip->text());
    mHashMappingKey.insert(rgripCode, qMakePair(RIGHT, HOOKKEY_GRIP));
    int rjoystickCode = getKeyCode(mUi->lineEditRcJoystick->text());
    mHashMappingKey.insert(rjoystickCode, qMakePair(RIGHT, HOOKKEY_ROCKER));
}

bool ControllerSettingPage::hasRayOffsetChanged() {
    auto rayOffsetEditorList =
            mUi->widgetCenter->findChildren<RayOffsetEditor*>();
    foreach (auto rayOffsetEditor, rayOffsetEditorList) {
        int curVal = rayOffsetEditor->value();
        int userData = rayOffsetEditor->property(kUserDataProp).toInt();
        if (curVal != userData) {
            return true;
        }
    }

    return false;
}

void ControllerSettingPage::updateRayOffsetData() {
    int lhUserData = mUi->rayOffsetEditorLh->value();
    mUi->rayOffsetEditorLh->setProperty(kUserDataProp, lhUserData);
    mHashRayOffset.insert(LEFT_HORI, lhUserData);

    int lvUserData = mUi->rayOffsetEditorLv->value();
    mUi->rayOffsetEditorLv->setProperty(kUserDataProp, lvUserData);
    mHashRayOffset.insert(LEFT_VERI, lvUserData);

    int rhUserData = mUi->rayOffsetEditorRh->value();
    mUi->rayOffsetEditorRh->setProperty(kUserDataProp, rhUserData);
    mHashRayOffset.insert(RIGHT_HORI, rhUserData);

    int rvUserData = mUi->rayOffsetEditorRv->value();
    mUi->rayOffsetEditorRv->setProperty(kUserDataProp, rvUserData);
    mHashRayOffset.insert(RIGHT_VERI, rvUserData);
}

void ControllerSettingPage::restorePreviousRayOffset() {
    int lhRayOffset = mUi->rayOffsetEditorLh->property(kUserDataProp).toInt();
    mUi->rayOffsetEditorLh->setValue(lhRayOffset);
    int lvRayOffset = mUi->rayOffsetEditorLv->property(kUserDataProp).toInt();
    mUi->rayOffsetEditorLv->setValue(lvRayOffset);
    int rhRayOffset = mUi->rayOffsetEditorRh->property(kUserDataProp).toInt();
    mUi->rayOffsetEditorRh->setValue(rhRayOffset);
    int rvRayOffset = mUi->rayOffsetEditorRv->property(kUserDataProp).toInt();
    mUi->rayOffsetEditorRv->setValue(rvRayOffset);
}

void ControllerSettingPage::onShowTotastTip() {
    mUi->labelToast->setText(TR("Press a key to set"));
    mUi->labelToast->adjustSize();
    updateToastGeometry();
    mUi->widgetTop->raise();
    mUi->widgetTop->setVisible(true);
    mUi->labelToast->setVisible(true);
    mToastTimer->start();
}

void ControllerSettingPage::onHideToastTip() {
    mUi->widgetTop->setVisible(false);
    mUi->labelToast->setHidden(true);
}

void ControllerSettingPage::onCheckDuplicateKeys() {
    ControllerLineEdit* obj = qobject_cast<ControllerLineEdit*>(sender());
    Q_ASSERT(obj != nullptr);

    QString oStr = obj->text().trimmed();
    auto lineEditList = mUi->widgetCenter->findChildren<ControllerLineEdit*>();
    foreach (auto lineEdit, lineEditList) {
        QString leStr = lineEdit->text().trimmed();
        if ((lineEdit != obj) && (leStr == oStr)) {
            lineEdit->setText(QString(""));
            mUi->labelToast->setText(TR("Key has been set"));
            mUi->labelToast->adjustSize();
            updateToastGeometry();
            mUi->widgetTop->raise();
            mUi->widgetTop->setVisible(true);
            mUi->labelToast->setVisible(true);
            mToastTimer->start();
        }
    }
}

void ControllerSettingPage::onResetDefault() {
    QSettings setting(mKeyMappingIniFile, QSettings::IniFormat);

    setting.beginGroup(kLController);
    setting.setValue(kLcLeft, Qt::Key_A);
    setting.setValue(kLcRight, Qt::Key_D);
    setting.setValue(kLcUp, Qt::Key_W);
    setting.setValue(kLcDown, Qt::Key_S);
    setting.setValue(kLcMenu, Qt::Key_M);
    setting.setValue(kLcHome, kNullKey);
    setting.setValue(kLcX, Qt::Key_X);
    setting.setValue(kLcY, Qt::Key_Z);
    setting.setValue(kLcTrigger, Qt::Key_Q);
    setting.setValue(kLcGrip, Qt::Key_E);
    setting.setValue(kLcJoystick, Qt::Key_R);
    setting.endGroup();

    setting.beginGroup(kRController);
    setting.setValue(kRcLeft, Qt::Key_J);
    setting.setValue(kRcRight, Qt::Key_L);
    setting.setValue(kRcUp, Qt::Key_I);
    setting.setValue(kRcDown, Qt::Key_K);
    setting.setValue(kRcCamera, Qt::Key_C);
    setting.setValue(kRcHome, kNullKey);
    setting.setValue(kRcA, Qt::Key_Space);
    setting.setValue(kRcB, Qt::Key_Delete);
    setting.setValue(kRcTrigger, Qt::Key_U);
    setting.setValue(kRcGrip, Qt::Key_O);
    setting.setValue(kRcJoystick, Qt::Key_Y);
    setting.endGroup();

    getConsoleAgents()->emu->isSpaceOS()
            ? setting.beginGroup(kSpaceLrRayOffset)
            : setting.beginGroup(kSparrowLrRayOffset);
    setting.setValue(kLcHorRayOffset, kLcHorDefaultValue);
    setting.setValue(kLcVerRayOffset, kLcVerDefaultValue);
    setting.setValue(kRcHorRayOffset, kRcHorDefaultValue);
    setting.setValue(kRcVerRayOffset, kRcVerDefaultValue);
    setting.endGroup();

    loadKeyMappingFile();
    updateUserKeyData();

    loadRayOffset();
    updateRayOffsetData();
}

void ControllerSettingPage::onSaveCurrent() {
    QSettings setting(mKeyMappingIniFile, QSettings::IniFormat);

    setting.beginGroup(kLController);
    int lleftCode = getKeyCode(mUi->lineEditLcLeft->text());
    setting.setValue(kLcLeft, lleftCode);
    int lRightCode = getKeyCode(mUi->lineEditLcRight->text());
    setting.setValue(kLcRight, lRightCode);
    int lupCode = getKeyCode(mUi->lineEditLcUp->text());
    setting.setValue(kLcUp, lupCode);
    int ldownCode = getKeyCode(mUi->lineEditLcDown->text());
    setting.setValue(kLcDown, ldownCode);
    int lmenuCode = getKeyCode(mUi->lineEditLcMenu->text());
    setting.setValue(kLcMenu, lmenuCode);
    int lhomeCode = getKeyCode(mUi->lineEditLcHome->text());
    setting.setValue(kLcHome, lhomeCode);
    int lxCode = getKeyCode(mUi->lineEditLcX->text());
    setting.setValue(kLcX, lxCode);
    int lyCode = getKeyCode(mUi->lineEditLcY->text());
    setting.setValue(kLcY, lyCode);
    int ltriggerCode = getKeyCode(mUi->lineEditLcTrigger->text());
    setting.setValue(kLcTrigger, ltriggerCode);
    int lgripCode = getKeyCode(mUi->lineEditLcGrip->text());
    setting.setValue(kLcGrip, lgripCode);
    setting.endGroup();

    setting.beginGroup(kRController);
    int rleftCode = getKeyCode(mUi->lineEditRcLeft->text());
    setting.setValue(kRcLeft, rleftCode);
    int rRightCode = getKeyCode(mUi->lineEditRcRight->text());
    setting.setValue(kRcRight, rRightCode);
    int rupCode = getKeyCode(mUi->lineEditRcUp->text());
    setting.setValue(kRcUp, rupCode);
    int rdownCode = getKeyCode(mUi->lineEditRcDown->text());
    setting.setValue(kRcDown, rdownCode);
    int rcameraCode = getKeyCode(mUi->lineEditRcCamera->text());
    setting.setValue(kRcCamera, rcameraCode);
    int rhomeCode = getKeyCode(mUi->lineEditRcHome->text());
    setting.setValue(kRcHome, rhomeCode);
    int raCode = getKeyCode(mUi->lineEditRcA->text());
    setting.setValue(kRcA, raCode);
    int rbCode = getKeyCode(mUi->lineEditRcB->text());
    setting.setValue(kRcB, rbCode);
    int rtriggerCode = getKeyCode(mUi->lineEditRcTrigger->text());
    setting.setValue(kRcTrigger, rtriggerCode);
    int rgripCode = getKeyCode(mUi->lineEditRcGrip->text());
    setting.setValue(kRcGrip, rgripCode);
    setting.endGroup();

    getConsoleAgents()->emu->isSpaceOS()
            ? setting.beginGroup(kSpaceLrRayOffset)
            : setting.beginGroup(kSparrowLrRayOffset);
    setting.setValue(kLcHorRayOffset, mUi->rayOffsetEditorLh->value());
    setting.setValue(kLcVerRayOffset, mUi->rayOffsetEditorLv->value());
    setting.setValue(kRcHorRayOffset, mUi->rayOffsetEditorRh->value());
    setting.setValue(kRcVerRayOffset, mUi->rayOffsetEditorRv->value());
    setting.endGroup();

    updateUserKeyData();
    updateRayOffsetData();
    mUi->labelToast->setText(TR("Settings have been saved"));
    mUi->labelToast->adjustSize();
    updateToastGeometry();
    mUi->widgetTop->raise();
    mUi->widgetTop->setVisible(true);
    mUi->labelToast->setVisible(true);
    mToastTimer->start();
}

void ControllerSettingPage::onUpdateTranslationText(const QString& language) {
    Q_UNUSED(language)
    mUi->retranslateUi(this);

    // Some controls may require manual translation for display content.
    QString currentText = mUi->labelToast->text();
    mUi->labelToast->setText(TR(currentText.toUtf8().data()));
    mUi->labelToast->adjustSize();
}
