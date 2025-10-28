#include <string>  // for string
#include <stdio.h>
#include <cstdio>
#include <QObject>
#include <QTimer>
class TrackerLogger: public QObject {
    Q_OBJECT
public:
    TrackerLogger();
    ~TrackerLogger();

    // Return the path of tracker default log
    static std::string getDefaultDir();

public slots:
    void flushStdout();

private:
    static FILE* mFile;
    QTimer* mTimer;
};
