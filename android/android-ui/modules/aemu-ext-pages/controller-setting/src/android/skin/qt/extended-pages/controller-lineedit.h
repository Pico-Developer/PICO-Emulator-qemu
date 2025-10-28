#ifndef __CONTROLLER_LINEEDIT_H__
#define __CONTROLLER_LINEEDIT_H__

#include <QKeyEvent>
#include <QLineEdit>
#include <QProxyStyle>

class LineEditProxyStyle : public QProxyStyle {
public:
    int pixelMetric(PixelMetric metric,
                    const QStyleOption* option = 0,
                    const QWidget* widget = 0) const override {
        if (metric == QStyle::PM_TextCursorWidth)
            return 0;

        if (metric == QStyle::PM_SmallIconSize)
            return 16;

        return QProxyStyle::pixelMetric(metric, option, widget);
    }
};

class ControllerLineEdit : public QLineEdit {
    Q_OBJECT
public:
    explicit ControllerLineEdit(QWidget* parent = nullptr) : QLineEdit(parent) {
        setStyle(new LineEditProxyStyle());
    }

protected:
    void mousePressEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void focusInEvent(QFocusEvent* event) override;

signals:
    void editFocusIn();
};

#endif  // !__CONTROLLER_LINEEDIT_H__
