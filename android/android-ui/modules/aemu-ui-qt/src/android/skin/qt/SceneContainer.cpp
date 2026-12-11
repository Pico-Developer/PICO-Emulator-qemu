/*
 * SceneContainer allows users to select a scene model.
 * Copyright (c) 2025 ByteDance Ltd. All rights reserved
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#include "SceneContainer.h"
#include "ui_SceneContainer.h"

#include "android/skin/qt/PEToolTip.h"
#include "android/skin/qt/scene-data-manager.h"
#include "android/utils/debug.h"

#include <QFileDialog>
#include <QIcon>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QRegularExpressionValidator>
#include <QStyle>
#include <QTimer>
#include <QWidgetAction>

#include <iterator>

static constexpr auto kSceneModeIndex = "SceneModeIndex";
static constexpr auto kWidgetSceneImg = "WidgetSceneImg";
static constexpr auto kCustomSceneEmpty = "CustomSceneEmpty";
static constexpr auto kSceneClickBlockMs = 500;
static constexpr qreal kSceneImageRadius = 10.0;
static constexpr int kCustomSceneActionSize = 24;
static constexpr int kCustomSceneActionIconSize = 16;
static constexpr int kCustomSceneActionMargin = 5;
static constexpr int kCustomSceneToolTipHeight = 48;
static constexpr int kCustomSceneToolTipGap = 6;
SceneContainer::SceneContainer(QWidget* parent)
    : QDialog(parent), mUi(new Ui::SceneContainer), mCurrentScene(BedroomDay) {
    mUi->setupUi(this);

    setWindowFlags(windowFlags() | Qt::FramelessWindowHint |
                   Qt::NoDropShadowWindowHint);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setAttribute(Qt::WA_StyledBackground, true);

    initWidgetHeader();
    initWidgetBody();
    initWidgetFooter();
    connect(&SceneDataManager::instance(), &SceneDataManager::sceneChanged,
            this, &SceneContainer::onSelectScene);
    connect(&SceneDataManager::instance(), &SceneDataManager::customSceneThumbnailChanged,
            this, &SceneContainer::onCustomSceneThumbnailChanged);
    connect(&SceneDataManager::instance(), &SceneDataManager::customScenePushFinished,
            this, &SceneContainer::onCustomSceneImagePushFinished, Qt::QueuedConnection);
    onSelectScene(SceneDataManager::instance().currentScene());
    const QImage thumbnail = SceneDataManager::instance().customSceneThumbnail();
    if (!thumbnail.isNull()) {
        onCustomSceneThumbnailChanged(thumbnail);
    }
}

SceneContainer::~SceneContainer() {
    delete mUi;
}

void SceneContainer::setImmerValue(int value) {
    mImmerValue = value;
}

bool SceneContainer::setScene(int sceneCode) {
    if (!SceneDataManager::instance().setScene(sceneCode)) {
        return false;
    }
    mCurrentScene = sceneCode;
    return true;
}

void SceneContainer::updateTranslateText(const QString&) {
    mUi->retranslateUi(this);
    const QString editText = tr("Replace custom scene image");
    const QString deleteText = tr("Delete custom scene image");
    mCustomSceneEditButton->setToolTip(editText);
    mCustomSceneEditButton->setAccessibleName(editText);
    mCustomSceneDeleteButton->setToolTip(deleteText);
    mCustomSceneDeleteButton->setAccessibleName(deleteText);
    const QString hintText = tr(
            "Please upload a panoramic image. Using a custom background\n"
            "may make some MR detection unavailable.");
    mUi->btnCustomSceneHint->setToolTip(hintText);
    mUi->btnCustomSceneHint->setAccessibleName(hintText);
}

void SceneContainer::buttonClicked() {
    this->close();
}

void SceneContainer::sliderValueChanged(int value) {
    mUi->lineEditImmer->setText(QString::number(value));
    emit updateImmer(value);
}

void SceneContainer::lineeditEditingFinished() {
    const QString& currentText = mUi->lineEditImmer->text();
    mUi->hSliderImmer->setValue(currentText.toInt());
}

void SceneContainer::onSelectScene(int sceneCode) {
    mCurrentScene = sceneCode;
    resetWidgetImgState(false);

    if (sceneCode >= SceneDataManager::kFirstCustomSceneCode) {
        toggleWidgetImgState(mUi->widgetSceneImgCustom, true);
        return;
    }

    switch (sceneCode) {
        case BedroomDay:
            toggleWidgetImgState(mUi->widgetSceneImg1, true);
            break;
        case BedroomNight:
            toggleWidgetImgState(mUi->widgetSceneImg2, true);
            break;
        case LiveroomDay:
            toggleWidgetImgState(mUi->widgetSceneImg3, true);
            break;
        case LiveroomNight:
            toggleWidgetImgState(mUi->widgetSceneImg4, true);
            break;
        case MesumeDay:
            toggleWidgetImgState(mUi->widgetSceneImg5, true);
            break;
        case MesumeNight:
            toggleWidgetImgState(mUi->widgetSceneImg6, true);
            break;
        default:
            break;
    }
}

void SceneContainer::onChangeImmerStatus(bool isvalid) {
    // When a change is detected in the application's immersion availability,
    // the relevant control states should be updated promptly. If the LineEdit
    // control is unavailable, it should default to displaying "--"; when it is
    // available, it should show an immersion value of 100%.
    if (isvalid) {
        mUi->widgetWarnTip->setVisible(false);
        mUi->hSliderImmer->setEnabled(true);
        mUi->hSliderImmer->setValue(mImmerValue);
        mUi->lineEditImmer->setEnabled(true);
    } else {
        mUi->widgetWarnTip->setVisible(true);
        mUi->hSliderImmer->setEnabled(false);
        mUi->hSliderImmer->setValue(0);
        mUi->lineEditImmer->setEnabled(false);
        mUi->lineEditImmer->setText("--");
    }
}

void SceneContainer::initWidgetHeader() {
    this->installEventFilter(this);
    qRegisterMetaType<SceneContainer::ModeIndex>("SceneContainer::ModeIndex");

    // Enable window dragging support
    mUi->widgetHeader->installEventFilter(this);
    connect(mUi->btnClose, &QPushButton::clicked, this,
            &SceneContainer::buttonClicked);
}

void SceneContainer::initWidgetBody() {
    // Bind scene index to each container and set up an event filter for them
    mUi->widgetSceneImg1->setProperty(kSceneModeIndex, BedroomDay);
    mUi->widgetSceneImg1->installEventFilter(this);
    mUi->widgetSceneImg2->setProperty(kSceneModeIndex, BedroomNight);
    mUi->widgetSceneImg2->installEventFilter(this);
    mUi->widgetSceneImg3->setProperty(kSceneModeIndex, LiveroomDay);
    mUi->widgetSceneImg3->installEventFilter(this);
    mUi->widgetSceneImg4->setProperty(kSceneModeIndex, LiveroomNight);
    mUi->widgetSceneImg4->installEventFilter(this);
    mUi->widgetSceneImg5->setProperty(kSceneModeIndex, MesumeDay);
    mUi->widgetSceneImg5->installEventFilter(this);
    mUi->widgetSceneImg6->setProperty(kSceneModeIndex, MesumeNight);
    mUi->widgetSceneImg6->installEventFilter(this);

    // ---------- Custom Scene Buttons begin ----------
    mUi->widgetSceneImgCustom->installEventFilter(this);
    mUi->labelSceneImgCustom->installEventFilter(this);
    mUi->labelSceneImgCustom->setAlignment(Qt::AlignCenter);
    mUi->btnCustomSceneHint->installEventFilter(this);
    const QString hintText = tr(
            "Please upload a panoramic image. Using a custom background\n"
            "may make some MR detection unavailable.");
    mUi->btnCustomSceneHint->setToolTip(hintText);
    mUi->btnCustomSceneHint->setAccessibleName(hintText);


    mCustomSceneUploadButton =
            new QPushButton(mUi->widgetSceneImgCustom);
    mCustomSceneUploadButton->setObjectName("btnCustomSceneUpload");
    const QMargins customMargins =
            mUi->vLayoutSceneImgCustom->contentsMargins();
    mCustomSceneUploadButton->setFixedSize(customSceneThumbnailSize());
    mCustomSceneUploadButton->move(customMargins.left(),
                                   customMargins.top());
    mCustomSceneUploadButton->setIconSize(QSize(36, 36));
    updateCustomSceneUploadIcon(false);
    mCustomSceneUploadButton->installEventFilter(this);

    mCustomSceneEditButton =
            new QPushButton(mUi->widgetSceneImgCustom);
    mCustomSceneEditButton->setObjectName("btnCustomSceneEdit");
    mCustomSceneEditButton->setFixedSize(kCustomSceneActionSize,
                                         kCustomSceneActionSize);
    mCustomSceneEditButton->move(kCustomSceneActionMargin,
                                 kCustomSceneActionMargin);
    mCustomSceneEditButton->setIcon(
            QIcon(":/pico-dark/custom_scene_edit"));
    mCustomSceneEditButton->setIconSize(
            QSize(kCustomSceneActionIconSize,
                  kCustomSceneActionIconSize));
    mCustomSceneEditButton->setToolTip(tr("Replace custom scene image"));
    mCustomSceneEditButton->setAccessibleName(
            tr("Replace custom scene image"));

    mCustomSceneDeleteButton =
            new QPushButton(mUi->widgetSceneImgCustom);
    mCustomSceneDeleteButton->setObjectName("btnCustomSceneDelete");
    mCustomSceneDeleteButton->setFixedSize(kCustomSceneActionSize,
                                           kCustomSceneActionSize);
    mCustomSceneDeleteButton->move(
            mUi->widgetSceneImgCustom->maximumWidth() -
                    kCustomSceneActionMargin - kCustomSceneActionSize,
            kCustomSceneActionMargin);
    mCustomSceneDeleteButton->setIcon(
            QIcon(":/pico-dark/custom_scene_delete"));
    mCustomSceneDeleteButton->setIconSize(
            QSize(kCustomSceneActionIconSize,
                  kCustomSceneActionIconSize));
    mCustomSceneDeleteButton->setToolTip(tr("Delete custom scene image"));
    mCustomSceneDeleteButton->setAccessibleName(
            tr("Delete custom scene image"));

    connect(mCustomSceneEditButton, &QPushButton::clicked, this,
            [this]() { selectCustomSceneImage(); });
    connect(mCustomSceneDeleteButton, &QPushButton::clicked, this,
            &SceneContainer::deleteCustomSceneImage);
    connect(mCustomSceneUploadButton, &QPushButton::clicked, this,
            [this]() { selectCustomSceneImage(); });
    updateCustomSceneControls();
    // ---------- Custom Scene Buttons end ----------

    // Receive external notifications to update immersion controls
    connect(this, &SceneContainer::immerIsAvailable, this,
            &SceneContainer::onChangeImmerStatus);
}

void SceneContainer::initWidgetFooter() {
    // Integer from 0 to 100, no leading zeros (e.g., 0x, 00x)
    QRegularExpression rgx("^(100|[1-9]?[0-9])?$");
    QRegularExpressionValidator* validator =
            new QRegularExpressionValidator(rgx, this);
    mUi->lineEditImmer->setValidator(validator);

    // Select default control with a % label for QLineEdit
    QLabel* labelPercent = new QLabel("%");
    labelPercent->setObjectName("labelPercent");
    labelPercent->setAlignment(Qt::AlignCenter);
    labelPercent->setCursor(Qt::ArrowCursor);
    QWidgetAction* action = new QWidgetAction(mUi->lineEditImmer);
    action->setDefaultWidget(labelPercent);
    mUi->lineEditImmer->addAction(action, QLineEdit::TrailingPosition);

    // Bi-directional binding of value changes
    connect(mUi->hSliderImmer, &QSlider::valueChanged, this,
            &SceneContainer::sliderValueChanged);
    connect(mUi->lineEditImmer, &QLineEdit::editingFinished, this,
            &SceneContainer::lineeditEditingFinished);

    // Clear focus actively when leave event coming
    mUi->lineEditImmer->installEventFilter(this);
    // Clear focus actively when leave event coming
    mUi->hSliderImmer->installEventFilter(this);

    auto policy = mUi->widgetWarnTip->sizePolicy();
    policy.setRetainSizeWhenHidden(true);
    mUi->widgetWarnTip->setSizePolicy(policy);

    // Control enabled upon receiving the notification
    onChangeImmerStatus(false);
}

bool SceneContainer::handleWidgetHeaderEvent(QObject* watched, QEvent* event) {
    static bool isMousePressed = false;
    static QPoint lastMousePoint(0, 0);
    QMouseEvent* mouseEvent = static_cast<QMouseEvent*>(event);
    if (mouseEvent->type() == QEvent::MouseButtonPress) {
        if (mouseEvent->button() == Qt::LeftButton) {
            isMousePressed = true;
            lastMousePoint = mouseEvent->globalPosition().toPoint() - pos();
            setCursor(Qt::SizeAllCursor);
        }
    } else if (mouseEvent->type() == QEvent::MouseButtonRelease) {
        isMousePressed = false;
        setCursor(Qt::ArrowCursor);
    } else if (mouseEvent->type() == QEvent::MouseMove) {
        if (isMousePressed && (mouseEvent->buttons() & Qt::LeftButton)) {
            move((mouseEvent->globalPosition() - lastMousePoint).toPoint());
            return true;
        }
    }
    return QDialog::eventFilter(watched, event);
}

void SceneContainer::closeEvent(QCloseEvent *event) {
    emit sceneContainerClosed();
}

bool SceneContainer::handleDialogEvent(QObject* watched, QEvent* event) {
    // Input box should focus on click and blur on hover
    if (event->type() == QEvent::MouseButtonPress) {
        mUi->lineEditImmer->clearFocus();
    }
    return QDialog::eventFilter(watched, event);
}

bool SceneContainer::handleSliderEvent(QObject* watched, QEvent* event) {
    // When the mouse clicks any point on the slider, we immediately move the
    // cabinet. This is inconsistent with the default page step behavior,
    // requiring a return of true to prevent event propagation.
    if (event->type() == QEvent::MouseMove ||
        event->type() == QEvent::MouseButtonPress) {
        QMouseEvent* mouseEvent = static_cast<QMouseEvent*>(event);
        if (mouseEvent->buttons() & Qt::LeftButton) {
            int max = mUi->hSliderImmer->maximum();
            int min = mUi->hSliderImmer->minimum();
            int width = mUi->hSliderImmer->width();
            int value = min + ((max - min) * mouseEvent->pos().x() / width);
            mUi->hSliderImmer->setValue(value);
            return true;
        }
    }
    return QDialog::eventFilter(watched, event);
}

bool SceneContainer::handleLabelImgEvent(QObject* watched, QEvent* event) {
    // During block period, ignore all clicks on scene widgets
    if (mSceneClickBlocked) {
        return true;
    }

    // Start block period and disable all scene widgets
    mSceneClickBlocked = true;
    setSceneWidgetsEnabled(false);

    // Confirm the selected index and update the style.
    if (QWidget* object = qobject_cast<QWidget*>(watched)) {
        int index = object->property(kSceneModeIndex).toInt();
        setScene(index);
    }

    // Schedule unblocking after the specified duration
    QTimer::singleShot(kSceneClickBlockMs, this, [this]() {
        mSceneClickBlocked = false;
        setSceneWidgetsEnabled(true);
    });

    return QDialog::eventFilter(watched, event);
}

bool SceneContainer::handleCustomSceneEvent() {
    if (mCustomScenePushInProgress) {
        return true;
    }

    if (!mHasCustomSceneImage) {
        return selectCustomSceneImage();
    }

    activateCustomScene();
    return true;
}
bool SceneContainer::selectCustomSceneImage() {
    if (mCustomScenePushInProgress) {
        return true;
    }

    const QString filePath = QFileDialog::getOpenFileName(
            this, tr("Select Skybox Image"), QString(),
            tr("Image Files (*.jpg *.jpeg *.png *.hdr *.exr *.JPG *.JPEG "
               "*.PNG *.HDR *.EXR)"));
    if (filePath.isEmpty()) {
        return true;
    }

    QString errorMessage;
    if (!SceneDataManager::instance().prepareCustomScene(filePath, &errorMessage)) {
        QMessageBox::warning(this, tr("Custom Scene"), errorMessage);
        return true;
    }

    mCustomScenePushInProgress = true;
    setSceneWidgetsEnabled(false);
    SceneDataManager::instance().startCustomScenePush();
    return true;
}

void SceneContainer::activateCustomScene() {
    if (!mHasCustomSceneImage || mCustomScenePushInProgress) {
        return;
    }

    if (SceneDataManager::instance().currentCustomSceneCode() >=
        SceneDataManager::kFirstCustomSceneCode) {
        SceneDataManager::instance().activateCustomScene();
        return;
    }

    mCustomScenePushInProgress = true;
    setSceneWidgetsEnabled(false);
    if (!SceneDataManager::instance().activateCustomScene()) {
        mCustomScenePushInProgress = false;
        setSceneWidgetsEnabled(true);
        QMessageBox::warning(
                this, tr("Custom Scene"),
                tr("Failed to activate the custom scene image."));
    }
}

void SceneContainer::deleteCustomSceneImage() {
    if (mCustomScenePushInProgress || !mHasCustomSceneImage) {
        return;
    }

    QString errorMessage;
    if (!SceneDataManager::instance().deleteCustomSceneImage(&errorMessage)) {
        QMessageBox::warning(this, tr("Custom Scene"), errorMessage);
        return;
    }
    clearCustomSceneThumbnail();
}

void SceneContainer::onCustomSceneThumbnailChanged(
        const QImage& thumbnail) {
    setCustomSceneThumbnail(thumbnail);
}

void SceneContainer::onCustomSceneImagePushFinished(
        int sceneCode, bool success, const QString& errorMessage) {
    mCustomScenePushInProgress = false;
    setSceneWidgetsEnabled(true);
    if (!success) {
        QString message = tr("Failed to push the custom scene image.");
        if (!errorMessage.trimmed().isEmpty()) {
            message.append("\n").append(errorMessage.trimmed());
        }
        QMessageBox::warning(this, tr("Custom Scene"), message);
        return;
    }
    Q_UNUSED(sceneCode);
}


QSize SceneContainer::customSceneThumbnailSize() const {
    const QSize itemSize = mUi->widgetSceneImgCustom->maximumSize();
    const QMargins margins = mUi->vLayoutSceneImgCustom->contentsMargins();
    return QSize(itemSize.width() - margins.left() - margins.right(),
                 itemSize.height() - margins.top() - margins.bottom());
}

void SceneContainer::updateCustomSceneUploadIcon(bool hovered) {
    mCustomSceneUploadButton->setIcon(
            QIcon(hovered ? ":/pico-dark/custom_scene_upload"
                          : ":/pico-dark/custom_scene_upload_normal"));
}

void SceneContainer::setCustomSceneThumbnail(const QImage& thumbnail) {
    mHasCustomSceneImage = true;
    mUi->labelSceneImgCustom->setProperty(kCustomSceneEmpty, false);
    mUi->labelSceneImgCustom->style()->unpolish(mUi->labelSceneImgCustom);
    mUi->labelSceneImgCustom->style()->polish(mUi->labelSceneImgCustom);
    mUi->labelSceneImgCustom->setText(QString());
    mUi->labelSceneImgCustom->setPixmap(QPixmap::fromImage(thumbnail));
    mUi->labelSceneImgCustom->setToolTip(QString());
    mUi->labelSceneImgCustom->update();
    updateCustomSceneControls();
}

void SceneContainer::clearCustomSceneThumbnail() {
    mHasCustomSceneImage = false;
    mUi->labelSceneImgCustom->clear();
    mUi->labelSceneImgCustom->setProperty(kCustomSceneEmpty, true);
    mUi->labelSceneImgCustom->style()->unpolish(mUi->labelSceneImgCustom);
    mUi->labelSceneImgCustom->style()->polish(mUi->labelSceneImgCustom);
    mUi->labelSceneImgCustom->update();
    updateCustomSceneControls();
}

void SceneContainer::updateCustomSceneControls() {
    mUi->widgetSceneImgCustom->setProperty(
            kCustomSceneEmpty, !mHasCustomSceneImage);
    mUi->widgetSceneImgCustom->style()->unpolish(
            mUi->widgetSceneImgCustom);
    mUi->widgetSceneImgCustom->style()->polish(
            mUi->widgetSceneImgCustom);
    mCustomSceneUploadButton->setVisible(!mHasCustomSceneImage);
    mCustomSceneEditButton->setVisible(mHasCustomSceneImage);
    mCustomSceneDeleteButton->setVisible(mHasCustomSceneImage);
    if (mHasCustomSceneImage) {
        mCustomSceneEditButton->raise();
        mCustomSceneDeleteButton->raise();
    } else {
        mCustomSceneUploadButton->raise();
    }
}

void SceneContainer::resetWidgetImgState(bool isSelected) {
    // Clear or select all controls and refresh immediately
    auto widgetLists = mUi->scWidgetContents->findChildren<QWidget*>();
    foreach (const auto& imgWidget, widgetLists) {
        auto attachProperty = imgWidget->property(kWidgetSceneImg);
        if (attachProperty.isValid()) {
            toggleWidgetImgState(imgWidget, isSelected);
        }
    }
}

void SceneContainer::toggleWidgetImgState(QWidget* widget, bool isSelected) {
    widget->setProperty(kWidgetSceneImg, isSelected);
    widget->style()->unpolish(widget);
    widget->style()->polish(widget);
    widget->update();
}

void SceneContainer::setSceneWidgetsEnabled(bool enabled) {
    auto widgetLists = mUi->scWidgetContents->findChildren<QWidget*>();
    foreach (const auto& imgWidget, widgetLists) {
        auto attachProperty = imgWidget->property(kWidgetSceneImg);
        if (attachProperty.isValid()) {
            imgWidget->setEnabled(enabled);
        }
    }
}

bool SceneContainer::eventFilter(QObject* watched, QEvent* event) {
    if (watched == mUi->btnCustomSceneHint) {
        if (event->type() == QEvent::ToolTip) {
            const QPoint globalPos =
                    mUi->btnCustomSceneHint->mapToGlobal(QPoint(0, 0));
            PEToolTip::showText(
                    QPoint(globalPos.x(),
                           globalPos.y() - kCustomSceneToolTipHeight -
                                   kCustomSceneToolTipGap),
                    mUi->btnCustomSceneHint->toolTip(),
                    mUi->btnCustomSceneHint,
                    mUi->btnCustomSceneHint->rect(), 0);
            return true;
        }
        if (event->type() == QEvent::Enter) {
            mUi->btnCustomSceneHint->activateWindow();
        } else if (event->type() == QEvent::Leave) {
            PEToolTip::hideText();
            mUi->btnCustomSceneHint->clearFocus();
        }
    }

    if (watched == mCustomSceneUploadButton) {
        if (event->type() == QEvent::Enter) {
            updateCustomSceneUploadIcon(true);
        } else if (event->type() == QEvent::Leave) {
            updateCustomSceneUploadIcon(false);
        }
    }

    if (watched == mUi->widgetHeader) {
        return handleWidgetHeaderEvent(watched, event);
    }

    if (watched == this) {
        return handleDialogEvent(watched, event);
    }

    if (watched == mUi->hSliderImmer && mUi->hSliderImmer->isEnabled()) {
        return handleSliderEvent(watched, event);
    }

    if ((event->type() == QEvent::MouseButtonPress ||
         event->type() == QEvent::MouseButtonDblClick)) {
        if (watched == mUi->widgetSceneImgCustom ||
            watched == mUi->labelSceneImgCustom) {
            return handleCustomSceneEvent();
        }
        if (watched == mUi->widgetSceneImg1 ||
            watched == mUi->widgetSceneImg2 ||
            watched == mUi->widgetSceneImg3 ||
            watched == mUi->widgetSceneImg4 ||
            watched == mUi->widgetSceneImg5 ||
            watched == mUi->widgetSceneImg6) {
            return handleLabelImgEvent(watched, event);
        }
    }
    return QDialog::eventFilter(watched, event);
}
