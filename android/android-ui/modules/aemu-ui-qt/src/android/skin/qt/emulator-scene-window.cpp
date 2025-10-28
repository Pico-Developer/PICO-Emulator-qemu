#include "android/skin/qt/emulator-scene-window.h"
#include "android/skin/qt/language-manager.h"
#include "ui_emulator-scene-window.h"

#include <QFileInfo>
#include <QListWidgetItem>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QSettings>

ListItemImage::ListItemImage(QWidget* parent) : QWidget(parent) {
    this->setMinimumSize(200, 158);

    imageFile = "";

    borderWidth = 2;
    borderRadius = 11;
    borderColor = QColor(QRgb(0x564DFF));

    textHeight = 31;
    textFont.setPixelSize(12);
    textFont.setWeight(QFont::Medium);
    textColor = QColor(255, 255, 255, 192);

    imageSelected = false;
}

ListItemImage::ListItemImage(const QString& filePath, QWidget* parent)
    : ListItemImage(parent) {
    this->imageFile = filePath;
    setImageFile(filePath);
}

void ListItemImage::paintEvent(QPaintEvent* event) {
    Q_UNUSED(event);

    QPainter painter(this);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);

    drawImage(&painter);
    drawBorder(&painter);
    drawText(&painter);
}

void ListItemImage::drawImage(QPainter* painter) {
    painter->save();

    QPainterPath path;
    QRect imgRect(0, 0, width(), height() - textHeight);
    path.addRoundedRect(imgRect, borderRadius, borderRadius);
    painter->setClipPath(path);
    painter->drawImage(imgRect, imageBackground);

    painter->restore();
}

void ListItemImage::drawText(QPainter* painter) {
    painter->save();

    painter->setFont(textFont);
    painter->setPen(textColor);
    QString baseName = QFileInfo(this->imageFile).baseName();
    QRect textRect(0, height() - textHeight, width(), textHeight);
    painter->drawText(textRect, Qt::AlignCenter, baseName);

    painter->restore();
}

void ListItemImage::drawBorder(QPainter* painter) {
    painter->save();

    if (imageSelected) {
        QRect borderRect(0, 0, width(), height() - textHeight);
        painter->setPen(QPen(borderColor, borderWidth));
        painter->setBrush(Qt::NoBrush);
        painter->drawRoundedRect(borderRect.adjusted(1, 1, -1, -1),
                                 borderRadius, borderRadius);
    }
    painter->restore();
}

void ListItemImage::setImageFile(const QString& filePath) {
    QFileInfo fileInfo(filePath);
    if (!fileInfo.exists()) {
        return;
    }

    int imgWidth = this->width();
    int imgHeight = this->height() - textHeight;
    QImage imageBg(filePath);
    if (imageBg.width() > imgWidth || imageBg.height() > imgHeight) {
        imageBg = imageBg.scaled(imgWidth, imgHeight, Qt::KeepAspectRatio,
                                 Qt::SmoothTransformation);
    }

    this->imageFile = filePath;
    this->imageBackground = imageBg;
    this->update();
    emit imageFileChanged();
}

QString ListItemImage::getImageFile() const {
    return this->imageFile;
}

void ListItemImage::setBorderWidth(int borderWidth) {
    if (borderWidth == this->borderWidth)
        return;

    this->borderWidth = borderWidth;
    this->update();
    emit borderWidthChanged();
}

void ListItemImage::setBorderRadius(int borderRadius) {
    if (borderRadius == this->borderRadius)
        return;

    this->borderRadius = borderRadius;
    this->update();
    emit borderRadiusChanged();
}

void ListItemImage::setBorderColor(const QColor& borderColor) {
    if (borderColor == this->borderColor)
        return;

    this->borderColor = borderColor;
    this->update();
    emit borderColorChanged();
}

void ListItemImage::setTextFont(const QFont& textFont) {
    if (textFont == this->textFont)
        return;
    this->textFont = textFont;
    this->update();
    emit textFontChanged();
}

void ListItemImage::setTextHeight(int textHeight) {
    if (textHeight == this->textHeight) {
        return;
    }

    const int TextMinHeight = 30;
    const int TextMaxHeight = 45;
    if (textHeight > TextMinHeight && textHeight < TextMaxHeight) {
        this->textHeight = textHeight;
        this->update();
    }
    emit textHeightChanged();
}

void ListItemImage::checkedWidget(QWidget* w) {
    this->imageSelected = (w == this);
    this->update();
}

void ListItemImage::mousePressEvent(QMouseEvent* event) {
    Q_UNUSED(event);

    emit pressWidget(this);
}

QSize ListItemImage::sizeHint() const {
    return QSize(200, 158);
}

EmulatorSceneWindow::EmulatorSceneWindow(QWidget* parent)
    : QDialog(parent), mUi(new Ui::EmulatorSceneWindow) {
    mUi->setupUi(this);

    setWindowFlags(windowFlags() | Qt::FramelessWindowHint |
                   Qt::NoDropShadowWindowHint);
    setAttribute(Qt::WA_OpaquePaintEvent, true);
    setAttribute(Qt::WA_NoSystemBackground, true);
    setAttribute(Qt::WA_TranslucentBackground, true);

    mUi->labelTitle->setWindowTitle(tr("Emulator scenes"));
    mUi->titelWidget->setProperty("canMove", "true");
    mUi->titelWidget->installEventFilter(this);

    connect(mUi->btnClose, &QPushButton::clicked, this,
            &EmulatorSceneWindow::onBtnCloseClickedSlot);

    connect(LANGUAGE_MANAGER, &LanguageManager::languageChanged, this,
            &EmulatorSceneWindow::onUpdateTranslationText);

    readConfig();
    initListWidget();
    loadSceneImages();
    setFirstSelect();
}

EmulatorSceneWindow::~EmulatorSceneWindow() {
    delete mUi;
}

bool EmulatorSceneWindow::eventFilter(QObject* watched, QEvent* event) {
    static QPoint dragPosition;
    static bool isDragging = false;

    QMouseEvent* mouseEvent = static_cast<QMouseEvent*>(event);
    if (mouseEvent->type() == QEvent::MouseButtonPress) {
        if (mouseEvent->button() == Qt::LeftButton) {
            isDragging = true;
            dragPosition = mouseEvent->globalPos() - frameGeometry().topLeft();
        }
    } else if (mouseEvent->type() == QEvent::MouseButtonRelease) {
        isDragging = false;
    } else if (mouseEvent->type() == QEvent::MouseMove) {
        if (isDragging) {
            move(mouseEvent->globalPos() - dragPosition);
            return true;
        }
    }

    return QObject::eventFilter(watched, event);
}

QMap<QString, QString> EmulatorSceneWindow::sMapImage2Data = {
        {":/emulatorscen/Day", "Day"},
        {":/emulatorscen/Night", "Night"}};

void EmulatorSceneWindow::initListWidget() {
    mUi->listWidget->setSpacing(0);
    mUi->listWidget->setViewMode(QListView::ListMode);
    mUi->listWidget->setFlow(QListView::LeftToRight);
    mUi->listWidget->setResizeMode(QListView::Fixed);
    mUi->listWidget->setMovement(QListView::Static);
    mUi->listWidget->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    mUi->listWidget->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    mUi->listWidget->setFocusPolicy(Qt::NoFocus);
}

void EmulatorSceneWindow::loadSceneImages() {
    QMap<QString, QString>::iterator itr(sMapImage2Data.begin());
    for (; itr != sMapImage2Data.end(); ++itr) {
        if (itr != sMapImage2Data.begin()) {
            QListWidgetItem* spaceItem = new QListWidgetItem();
            spaceItem->setSizeHint(QSize(18, 158));
            mUi->listWidget->addItem(spaceItem);
        }

        QListWidgetItem* item = new QListWidgetItem;
        ListItemImage* contentWidget = new ListItemImage(this);
        contentWidget->setImageFile(itr.key());
        item->setSizeHint(QSize(200, 158));
        mUi->listWidget->addItem(item);
        mUi->listWidget->setItemWidget(item, (QWidget*)contentWidget);

        connect(contentWidget, &ListItemImage::pressWidget, this,
                [this](QWidget* w) {
                    ListItemImage* itemWidget = qobject_cast<ListItemImage*>(w);
                    if (itemWidget) {
                        mCurrentSelect = itemWidget->getImageFile();
                        writeConfig();
                        emit pressWidget(itemWidget);
                    }
                });
        connect(this, &EmulatorSceneWindow::pressWidget, contentWidget,
                &ListItemImage::checkedWidget);
    }
}

void EmulatorSceneWindow::readConfig() {
    QSettings settings;
    mCurrentSelect = settings.value("set/scene", "").toString();
}

void EmulatorSceneWindow::writeConfig() {
    QSettings settings;
    settings.setValue("set/scene", mCurrentSelect);
}

void EmulatorSceneWindow::setFirstSelect() {
    auto allItems = mUi->listWidget->findItems("*", Qt::MatchWildcard);
    foreach (QListWidgetItem* item, allItems) {
        auto widget = (ListItemImage*)mUi->listWidget->itemWidget(item);
        if (widget == nullptr) {  // Space Item
            continue;
        }

        if (mCurrentSelect == widget->getImageFile()) {
            emit pressWidget(widget);
        }
    }
}

void EmulatorSceneWindow::onListItemSelected(QWidget* w) {
    ListItemImage* itemWidget = qobject_cast<ListItemImage*>(w);
    if (itemWidget != nullptr) {
        mCurrentSelect = itemWidget->getImageFile();

        writeConfig();
        emit pressWidget(itemWidget);
        emit currentScene(mCurrentSelect);
    }
}

void EmulatorSceneWindow::onBtnCloseClickedSlot() {
    this->close();
}

void EmulatorSceneWindow::onUpdateTranslationText(const QString& language) {
    Q_UNUSED(language)
    mUi->retranslateUi(this);
}