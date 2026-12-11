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

#ifndef SCENECONTAINER_H
#define SCENECONTAINER_H

#include <QDialog>
#include <QImage>
#include <QPixmap>

class QPushButton;

namespace Ui {
class SceneContainer;
}

class SceneContainer : public QDialog {
    Q_OBJECT
public:
    explicit SceneContainer(QWidget* parent = nullptr);
    ~SceneContainer();

    enum ModeIndex {
        BedroomDay = 0,
        BedroomNight = 1,
        LiveroomDay = 2,
        LiveroomNight = 3,
        MesumeDay = 4,
        MesumeNight = 5,
    };
    Q_ENUM(ModeIndex)

    void setImmerValue(int value);
    bool setScene(int sceneCode);

signals:
    void immerIsAvailable(bool);
    void updateImmer(int);
    void sceneContainerClosed();

public slots:
    void updateTranslateText(const QString&);

protected:
    void closeEvent(QCloseEvent *event) override;

private slots:
    void buttonClicked();
    void sliderValueChanged(int value);
    void lineeditEditingFinished();
    void onSelectScene(int sceneCode);
    void onChangeImmerStatus(bool isvalid);
    void onCustomSceneThumbnailChanged(const QImage& thumbnail);
    void onCustomSceneImagePushFinished(int sceneCode,
                                        bool success,
                                        const QString& errorMessage);

private:
    void initWidgetHeader();
    void initWidgetBody();
    void initWidgetFooter();
    bool handleWidgetHeaderEvent(QObject* watched, QEvent* event);
    bool handleDialogEvent(QObject* watched, QEvent* event);
    bool handleSliderEvent(QObject* watched, QEvent* event);
    bool handleLabelImgEvent(QObject* watched, QEvent* event);
    bool handleCustomSceneEvent();
    bool selectCustomSceneImage();
    void activateCustomScene();
    void deleteCustomSceneImage();
    void updateCustomSceneUploadIcon(bool hovered);
    QSize customSceneThumbnailSize() const;
    void setCustomSceneThumbnail(const QImage& thumbnail);
    void clearCustomSceneThumbnail();
    void updateCustomSceneControls();
    void resetWidgetImgState(bool isSelected);
    void toggleWidgetImgState(QWidget* widget, bool isSelected);
    void setSceneWidgetsEnabled(bool enabled);

private:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    Ui::SceneContainer* mUi;
    int mCurrentScene;
    int mImmerValue = 0;
    bool mSceneClickBlocked = false;
    bool mCustomScenePushInProgress = false;
    bool mHasCustomSceneImage = false;
    QPushButton* mCustomSceneUploadButton = nullptr;
    QPushButton* mCustomSceneEditButton = nullptr;
    QPushButton* mCustomSceneDeleteButton = nullptr;
};

#endif  // SCENECONTAINER_H
