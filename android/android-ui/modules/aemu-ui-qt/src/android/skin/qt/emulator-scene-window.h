#ifndef __EMULATORSCENEWINDOW_H__
#define __EMULATORSCENEWINDOW_H__

#include <QDialog>
#include <QListWidget>
#include <QMap>

QT_BEGIN_NAMESPACE
namespace Ui {
class EmulatorSceneWindow;
}
QT_END_NAMESPACE

class ListItemImage : public QWidget {
    Q_OBJECT
public:
    explicit ListItemImage(QWidget* parent = nullptr);
    explicit ListItemImage(const QString& filePath, QWidget* parent = nullptr);

    void setImageFile(const QString& filePath);
    QString getImageFile() const;
    void setBorderWidth(int borderWidth);
    void setBorderRadius(int borderRadius);
    void setBorderColor(const QColor& borderColor);
    void setTextFont(const QFont& textFont);
    void setTextHeight(int textHeight);

public slots:
    void checkedWidget(QWidget* w);

signals:
    void imageFileChanged();
    void borderWidthChanged();
    void borderRadiusChanged();
    void borderColorChanged();
    void textFontChanged();
    void textHeightChanged();
    void pressWidget(QWidget*);

protected:
    void paintEvent(QPaintEvent* event) override;
    void drawImage(QPainter* painter);
    void drawText(QPainter* painter);
    void drawBorder(QPainter* painter);

    void mousePressEvent(QMouseEvent* event) override;
    QSize sizeHint() const Q_DECL_OVERRIDE;

private:
    QString imageFile;
    QImage imageBackground;

    int borderWidth;
    int borderRadius;
    QColor borderColor;

    int textHeight;
    QFont textFont;
    QColor textColor;

    bool imageSelected;
};

class EmulatorSceneWindow : public QDialog {
    Q_OBJECT
public:
    EmulatorSceneWindow(QWidget* parent = nullptr);
    ~EmulatorSceneWindow();

public:
    virtual bool eventFilter(QObject* watched, QEvent* event) override;

private slots:
    void onListItemSelected(QWidget*);
    void onBtnCloseClickedSlot();
    void onUpdateTranslationText(const QString& language);

signals:
    void pressWidget(QWidget*);
    void currentScene(const QString&);

private:
    void initListWidget();
    void loadSceneImages();
    void readConfig();
    void writeConfig();
    void setFirstSelect();

private:
    Ui::EmulatorSceneWindow* mUi;

    // The image path and user data associated
    static QMap<QString, QString> sMapImage2Data;

    // The scene that which is selected
    QString mCurrentSelect;
};

#endif  // !__EMULATORSCENEWINDOW_H__
