#include <string>  // for string
#include <stdio.h>
#include <cstdio>
#include <QObject>
#include <QTimer>
class AccountLogger: public QObject {
    Q_OBJECT
public:
    AccountLogger(const QString &logFilePath);
    ~AccountLogger();

public slots:
    void flushStdout();

private:
    QString mLogFilePath;
    static FILE* mFile;
    QTimer* mTimer;
};

