#ifndef __DPIAWAREWINDOW_H__
#define __DPIAWAREWINDOW_H__

#include <QBoxLayout>
#include <QFormLayout>
#include <QGridLayout>
#include <QSpacerItem>
#include <QVector2D>
#include <QWidget>

class DpiAwareWindow : public QObject {
    Q_OBJECT

public:
    explicit DpiAwareWindow(QWidget* widget, QObject* parent = nullptr);

    QVector2D scaleFactor() const;
    static QVector2D scaleFactor(QWidget* widget);

    static QString adjustPixelSize(const QString& qss, qreal scaleFactor);

public slots:
    void themeChanged(const QString& styleQss);
    void screenNumberChanged();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void adjustSizeAndPosition();
    void adjustWidgetAndChildren(QWidget* widget, const QVector2D& scaleBy);
    void scaleWidgetBy(QWidget* widget, const QVector2D& scaleBy);
    void adjustLayoutSpacing(QLayout* layout, const QVector2D& scaleBy);
    void adjustLayoutItems(QLayout* layout, const QVector2D& scaleBy);
    void adjustSpacerItem(QSpacerItem* spacerItem, const QVector2D& scaleBy);

signals:
    void adjustFinished();

private:
    static constexpr qreal BaselineDpi = 96.0;

private:
    QWidget* mSubjectWidget;
    QVector2D mCurrentScaleFactor;
    QString mCurrentStyleStr;
};

#endif  // !__DPIAWAREWINDOW_H__
