#include <QAbstractButton>
#include <QApplication>
#include "dpi-aware-window.h"

#if QT_VERSION < 0x060000
#include <QDesktopWidget>
#else
#include <QRegularExpression>
#endif

#include <QEvent>
#include <QScreen>
#include <QStyle>
#include <QtMath>

constexpr qreal DpiAwareWindow::BaselineDpi;

DpiAwareWindow::DpiAwareWindow(QWidget* widget, QObject* parent)
    : QObject(parent), mSubjectWidget(widget), mCurrentScaleFactor(1.0, 1.0) {
    if (mSubjectWidget) {
        mSubjectWidget->installEventFilter(this);
    }
    connect(qApp, &QGuiApplication::screenAdded, this,
            &DpiAwareWindow::screenNumberChanged);
    connect(qApp, &QGuiApplication::screenRemoved, this,
            &DpiAwareWindow::screenNumberChanged);
    screenNumberChanged();
}

void DpiAwareWindow::screenNumberChanged() {
    // Note: The user may perform multiple plug-in and removal operations on the
    // same display panel. Each display panel should be identifiable by a unique
    // identifier, but in this case, there is no deduplication process, and each
    // insertion of a display panel is treated as a new connection
    for (QScreen* screen : QGuiApplication::screens()) {
        connect(screen, &QScreen::logicalDotsPerInchChanged,
                [this, screen](int) {
                    QScreen* thisScreen = qApp->screenAt(mSubjectWidget->pos());
                    if (thisScreen == screen) {
                        adjustSizeAndPosition();
                    }
                });
    }
}

QVector2D DpiAwareWindow::scaleFactor() const {
    return scaleFactor(mSubjectWidget);
}

QVector2D DpiAwareWindow::scaleFactor(QWidget* widget) {
#ifdef Q_OS_MAC
    return QVector2D(1.0, 1.0);
#else
    return QVector2D(1.0, 1.0);
    // if (!widget)
    //     return QVector2D(1.0, 1.0);

    // int screenNumber = QApplication::desktop()->screenNumber(widget);
    // if (screenNumber < 0)
    //     screenNumber = 0;

    // if (screenNumber >= QApplication::screens().size())
    //     return QVector2D(1.0, 1.0);

    // QScreen* screen = QApplication::screens().at(screenNumber);
    // if (!screen)
    //     return QVector2D(1.0, 1.0);

    // qreal dpiX = screen->logicalDotsPerInchX();
    // qreal dpiY = screen->logicalDotsPerInchY();

    // return QVector2D(dpiX / BaselineDpi, dpiY / BaselineDpi);
#endif
}

void DpiAwareWindow::themeChanged(const QString& styleQss) {
    mCurrentStyleStr = styleQss;
    adjustSizeAndPosition();
}

bool DpiAwareWindow::eventFilter(QObject* watched, QEvent* event) {
    QEvent::Type etype = event->type();
    if (watched == mSubjectWidget &&
        (QEvent::Show == etype || QEvent::ScreenChangeInternal == etype)) {
        adjustSizeAndPosition();
    }

    return QObject::eventFilter(watched, event);
}

QString DpiAwareWindow::adjustPixelSize(const QString& qss, qreal factor) {
    QString tmpQssContent = qss;
#if QT_VERSION < 0x060000
    int pos = 0;
    QRegExp pattern("(\\d+)px");

    while ((pos = pattern.indexIn(tmpQssContent, pos)) != -1) {
        QString match = pattern.cap(0);
        int oldValue = pattern.cap(1).toInt();

        // Result may be a floating-point number, so round it down
        QString newValue = QString::number(qFloor(oldValue * factor)) + "px";
        tmpQssContent.replace(pos, match.length(), newValue);
        pos += newValue.length();
    }
#else
    QRegularExpression pattern("(\\d+)px");
    QRegularExpressionMatchIterator matchIterator =
            pattern.globalMatch(tmpQssContent);

    while (matchIterator.hasNext()) {
        QRegularExpressionMatch match = matchIterator.next();
        int oldValue = match.captured(1).toInt();

        // Result may be a floating-point number, so round it down
        QString newValue = QString::number(qFloor(oldValue * factor)) + "px";
        tmpQssContent.replace(match.capturedStart(), match.capturedLength(),
                              newValue);
    }

#endif
    return tmpQssContent;
}

void DpiAwareWindow::adjustSizeAndPosition() {
#ifndef Q_OS_MAC
    // Pay attention to events that involve internal changes to the screen,
    // such as resolution, scaling factor, or other properties being
    // modified, or the main window being moved from one screen to another
    QVector2D curScaleFactor = scaleFactor();
    QVector2D scaleBy = curScaleFactor / mCurrentScaleFactor;
    if (qFuzzyCompare(static_cast<double>(scaleBy.x()), 1.0) &&
        qFuzzyCompare(static_cast<double>(scaleBy.y()), 1.0)) {
        emit adjustFinished();
        return;
    }

    adjustWidgetAndChildren(mSubjectWidget, scaleBy);
    mCurrentScaleFactor = curScaleFactor;
#endif

#ifdef _STYLE_HERE_
    // Load the stylesheet information
    mSubjectWidget->setStyleSheet(mCurrentStyleStr);
#endif

    emit adjustFinished();
}

void DpiAwareWindow::adjustWidgetAndChildren(QWidget* widget,
                                             const QVector2D& scaleBy) {
    if (nullptr == widget) {
        return;
    }

    // Require special handling of the button icon size
    if (QAbstractButton* absBtn = qobject_cast<QAbstractButton*>(widget)) {
        QSize iconSize = absBtn->iconSize();
        iconSize.setWidth(iconSize.width() * scaleBy.x());
        iconSize.setHeight(iconSize.height() * scaleBy.y());
        absBtn->setIconSize(iconSize);
    }

    // Resize control and position
    scaleWidgetBy(widget, scaleBy);
    if (QLayout* layout = widget->layout()) {
        adjustLayoutItems(layout, scaleBy);
    }
}

void DpiAwareWindow::scaleWidgetBy(QWidget* widget, const QVector2D& scaleBy) {
    QSize size = widget->size();
    QSizePolicy sizePolicy = widget->sizePolicy();

    // When window is set to FixedSize in horizontal, changing its width
    if (sizePolicy.horizontalPolicy() == QSizePolicy::Fixed) {
        widget->setFixedWidth(size.width() * scaleBy.x());
    }

    // If window is set to FixedSize in vertical, changing its height
    if (sizePolicy.verticalPolicy() == QSizePolicy::Fixed) {
        widget->setFixedHeight(size.height() * scaleBy.y());
    }

    QMargins currentMargin = widget->contentsMargins();
    int left = currentMargin.left() * scaleBy.x();
    int top = currentMargin.top() * scaleBy.y();
    int right = currentMargin.right() * scaleBy.x();
    int bottom = currentMargin.bottom() * scaleBy.y();
    widget->setContentsMargins(left, top, right, bottom);

    // It seems a bit redundant here, let's write it for now
    widget->resize(widget->size());
    widget->move(widget->x() / scaleBy.x(), widget->y() / scaleBy.y());
}

void DpiAwareWindow::adjustLayoutSpacing(QLayout* layout,
                                         const QVector2D& scaleBy) {
    if (QHBoxLayout* hLayout = dynamic_cast<QHBoxLayout*>(layout)) {
        int spacing = qFloor(hLayout->spacing() * scaleBy.x());
        hLayout->setSpacing(spacing);
    } else if (QVBoxLayout* vLayout = dynamic_cast<QVBoxLayout*>(layout)) {
        int spacing = qFloor(vLayout->spacing() * scaleBy.y());
        vLayout->setSpacing(spacing);
    } else if (QGridLayout* gLayout = dynamic_cast<QGridLayout*>(layout)) {
        int horSpaceVal = qFloor(gLayout->horizontalSpacing() * scaleBy.x());
        int verSpaceVal = qFloor(gLayout->verticalSpacing() * scaleBy.y());
        gLayout->setHorizontalSpacing(horSpaceVal);
        gLayout->setVerticalSpacing(verSpaceVal);
    } else if (QFormLayout* fLayout = dynamic_cast<QFormLayout*>(layout)) {
        int horSpaceVal = qFloor(fLayout->horizontalSpacing() * scaleBy.x());
        int verSpaceVal = qFloor(fLayout->verticalSpacing() * scaleBy.y());
        fLayout->setHorizontalSpacing(horSpaceVal);
        fLayout->setVerticalSpacing(verSpaceVal);
    }
}

void DpiAwareWindow::adjustLayoutItems(QLayout* layout,
                                       const QVector2D& scaleBy) {
    // Adjust margin value
    QMargins currentMargin = layout->contentsMargins();
    int left = currentMargin.left() * scaleBy.x();
    int top = currentMargin.top() * scaleBy.y();
    int right = currentMargin.right() * scaleBy.x();
    int bottom = currentMargin.bottom() * scaleBy.y();
    layout->setContentsMargins(left, top, right, bottom);

    // Adjust spacing value
    adjustLayoutSpacing(layout, scaleBy);
    for (int i = 0; i < layout->count(); ++i) {
        QLayoutItem* item = layout->itemAt(i);
        if (QWidget* childWidget = item->widget()) {
            adjustWidgetAndChildren(childWidget, scaleBy);
        } else if (QLayout* childLayout = item->layout()) {
            adjustLayoutItems(childLayout, scaleBy);
        } else if (QSpacerItem* spacerItem = item->spacerItem()) {
            adjustSpacerItem(spacerItem, scaleBy);
        }
    }
}

void DpiAwareWindow::adjustSpacerItem(QSpacerItem* spacerItem,
                                      const QVector2D& scaleBy) {
    QSizePolicy sizePolicy = spacerItem->sizePolicy();
    QSizePolicy::Policy horPolicy = sizePolicy.horizontalPolicy();
    QSizePolicy::Policy verPolicy = sizePolicy.verticalPolicy();

    // Only scale height or width of springs that have FixedSize policy
    QSize size = spacerItem->sizeHint();
    if (QSizePolicy::Fixed == horPolicy) {
        size.setWidth(size.width() * scaleBy.x());
    }
    if (QSizePolicy::Fixed == verPolicy) {
        size.setHeight(size.height() * scaleBy.y());
    }
    spacerItem->changeSize(size.width(), size.height(), horPolicy, verPolicy);
}
