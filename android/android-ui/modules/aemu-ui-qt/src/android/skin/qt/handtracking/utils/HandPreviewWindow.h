#pragma once

#include <QImage>
#include <QVector>
#include <QVector3D>
#include <QWidget>

class QLabel;
class QPaintEvent;
class QTimer;
class QCloseEvent;

class HandPreviewWindow final : public QWidget {
public:
    HandPreviewWindow();

    void repositionRelativeToEmulator();
    void setMode(int mode);
    void updateData(const QImage& frame,
                    const QVector<QVector3D>& landmarks,
                    bool isRight,
                    bool pinchActive,
                    float pinchStrength,
                    bool hasHand);

protected:
    void paintEvent(QPaintEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

private:
    void updateHandLabel();

    int mMode = 0;
    QImage mFrame;
    QVector<QVector3D> mLandmarks;
    bool mIsRight = false;
    bool mPinchActive = false;
    float mPinchStrength = 0.0f;
    bool mHasHand = false;

    QLabel* mHandLabel = nullptr;
    QLabel* mPinchLabel = nullptr;
    QTimer* mHideTimer = nullptr;
};
