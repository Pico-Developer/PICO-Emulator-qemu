#include "ray-offset-editor.h"
#include <QPainter>
#include <QProxyStyle>
#include <QStyleOption>
#include "android/skin/qt/PEToolTip.h"
#include "android/skin/qt/PEventHandler.h"
#include "android/skin/qt/language-manager.h"
#include "ui_ray-offset-editor.h"

/** Remove cursor blinking */
class NoCursorProxyStyle : public QProxyStyle {
public:
    int pixelMetric(PixelMetric metric,
                    const QStyleOption* option = nullptr,
                    const QWidget* widget = nullptr) const {
        if (metric == QStyle::PM_TextCursorWidth)
            return 0;

        return QProxyStyle::pixelMetric(metric, option, widget);
    }
};

/** Dynamic Placeholder Visibility Based on Character Count */
static constexpr int kMinNumberLimit = 2;
static constexpr int kMaxNumberLimit = 5;

/** Value of QSpinBox when first show if not change */
static constexpr int kDefaultOffset = 4;
static constexpr const char* kTipNameProp = "TipInfoProp";
static constexpr const char* kWindowClsName = "AngleOffsetFrame";
static constexpr const char* kTipKeyWords = "Reset value";

RayOffsetEditor::RayOffsetEditor(QWidget* parent)
    : QWidget(parent),
      mUi(new Ui::AngleOffsetFrame),
      mCharNumberLimit(kMinNumberLimit),
      mDefaultRayOffset(kDefaultOffset) {
    mUi->setupUi(this);
    mUi->spinBoxAngle->setStyle(new NoCursorProxyStyle);
    mUi->spinBoxAngle->setValue(mDefaultRayOffset);

    /** Preserve control's spatial position when hiding */
    QSizePolicy retainSp = mUi->pushBtnReset->sizePolicy();
    retainSp.setRetainSizeWhenHidden(true);
    mUi->pushBtnReset->setSizePolicy(retainSp);
    mUi->pushBtnReset->setVisible(false);
    mUi->pushBtnReset->setMouseTracking(true);
    mUi->pushBtnReset->setFocusPolicy(Qt::StrongFocus);
    /** Note: The prompts saved in the attributes are always in English */
    mUi->pushBtnReset->setToolTip(
            qApp->translate(kWindowClsName, kTipKeyWords));
    mUi->pushBtnReset->setProperty(kTipNameProp, kTipKeyWords);
    PEventHandler::ref().add(
            mUi->pushBtnReset, QEvent::ToolTip, [](QWidget* w, QEvent*) {
                QPoint globalPos = w->mapToGlobal(QPoint(0, 0));
                int x = globalPos.x() + w->width() + 8;
                int y = globalPos.y() + (w->height() - 32) / 2;
                PEToolTip::showText(QPoint(x, y), w->toolTip(), w,
                                    w->geometry(), 0);
            });
    PEventHandler::ref().add(mUi->pushBtnReset, QEvent::Enter,
                             [](QWidget* w, QEvent*) { w->activateWindow(); });

    connect(mUi->pushBtnReset, &QPushButton::clicked, this,
            &RayOffsetEditor::onPushBtnResetClicked);

#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    connect(mUi->spinBoxAngle, SIGNAL(valueChanged(const QString&)), this,
            SLOT(onSpinBoxAngleTextChanged(const QString&)));
#else
    connect(mUi->spinBoxAngle, &QSpinBox::textChanged, this,
            &RayOffsetEditor::onSpinBoxAngleTextChanged);
#endif

    connect(LANGUAGE_MANAGER, &LanguageManager::languageChanged, this,
            &RayOffsetEditor::onUpdateTranslationText);
}

RayOffsetEditor::~RayOffsetEditor() {
    delete mUi;
}

void RayOffsetEditor::setInitRayOffset(int val) {
    int minVal = mUi->spinBoxAngle->minimum();
    int maxVal = mUi->spinBoxAngle->maximum();
    if (val >= minVal && val <= maxVal) {
        mDefaultRayOffset = val;
    }

    mUi->spinBoxAngle->setValue(mDefaultRayOffset);
}

void RayOffsetEditor::setExpandThreshold(int charCount) {
    if (charCount >= kMinNumberLimit && charCount <= kMaxNumberLimit) {
        mCharNumberLimit = charCount;
    }
}

void RayOffsetEditor::setToolTips(const QString& info) {
    mUi->pushBtnReset->setToolTip(info);
}

int RayOffsetEditor::singleStep() const {
    return mUi->spinBoxAngle->singleStep();
}

void RayOffsetEditor::setSingleStep(int val) {
    mUi->spinBoxAngle->setSingleStep(val);
}

int RayOffsetEditor::minimum() const {
    return mUi->spinBoxAngle->minimum();
}

void RayOffsetEditor::setMinimum(int min) {
    mUi->spinBoxAngle->setMinimum(min);
}

int RayOffsetEditor::maximum() const {
    return mUi->spinBoxAngle->maximum();
}

void RayOffsetEditor::setMaximum(int max) {
    mUi->spinBoxAngle->setMaximum(max);
}

void RayOffsetEditor::setRange(int min, int max) {
    mUi->spinBoxAngle->setRange(min, max);
}

int RayOffsetEditor::value() const {
    return mUi->spinBoxAngle->value();
}

void RayOffsetEditor::setValue(int val) {
    mUi->spinBoxAngle->setValue(val);
}

void RayOffsetEditor::paintEvent(QPaintEvent* event) {
    Q_UNUSED(event)

    QStyleOption opt;
    opt.initFrom(this);
    QPainter p(this);
    style()->drawPrimitive(QStyle::PE_Widget, &opt, &p, this);
}

QSize RayOffsetEditor::sizeHint() const {
    return QSize(72, 28);
}

QSize RayOffsetEditor::minimumSizeHint() const {
    return QSize(72, 28);
}

void RayOffsetEditor::onSpinBoxAngleTextChanged(const QString& text) {
    int currentValue = mUi->spinBoxAngle->value();
    mUi->pushBtnReset->setVisible(currentValue != mDefaultRayOffset);

    // Format:-104°/104°/14°/4°, text length ranges from 2 to 5
    bool needMore = text.length() > mCharNumberLimit;
    emit widthExpand(needMore);
}

void RayOffsetEditor::onPushBtnResetClicked() {
    mUi->spinBoxAngle->setValue(mDefaultRayOffset);
    emit resetValue();
}

void RayOffsetEditor::onUpdateTranslationText(const QString&) {
    QString tip = mUi->pushBtnReset->property(kTipNameProp).toString();
    mUi->pushBtnReset->setToolTip(
            qApp->translate(kWindowClsName, qPrintable(tip)));
}
