#ifndef __RAY_OFFSET_EDITOR_H__
#define __RAY_OFFSET_EDITOR_H__

#include <QWidget>

namespace Ui {
class AngleOffsetFrame;
}

class RayOffsetEditor : public QWidget {
    Q_OBJECT
public:
    explicit RayOffsetEditor(QWidget* parent = nullptr);
    ~RayOffsetEditor();

    void setInitRayOffset(int val);
    void setExpandThreshold(int charCount);
    void setToolTips(const QString& info);

    int singleStep() const;
    void setSingleStep(int val);

    int minimum() const;
    void setMinimum(int min);

    int maximum() const;
    void setMaximum(int max);

    void setRange(int min, int max);

    int value() const;
    void setValue(int val);
    
    // QWidget interface
protected:
    void paintEvent(QPaintEvent* event) override;
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

signals:
    void widthExpand(bool);
    void resetValue();

private slots:
    void onSpinBoxAngleTextChanged(const QString& text);
    void onPushBtnResetClicked();
    void onUpdateTranslationText(const QString& language);

private:
    Ui::AngleOffsetFrame* mUi;

    int mCharNumberLimit;
    int mDefaultRayOffset;
};

#endif  // !__RAY_OFFSET_EDITOR_H__
