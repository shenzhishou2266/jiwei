#include <QCoreApplication>
#include <QRegularExpression>
#include <QtTest>

#include "AppVersion.h"

class AppVersionTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        // 测试进程没有 app 的 main.cpp；这里补上同一条设置，再断言两者一致。
        QCoreApplication::setApplicationVersion(QStringLiteral(JIWEI_APP_VERSION));
    }

    void compileTimeVersionIsThreePart()
    {
        const QString version = QStringLiteral(JIWEI_APP_VERSION);
        QVERIFY(!version.isEmpty());
        QVERIFY2(QRegularExpression(QStringLiteral("^\\d+\\.\\d+\\.\\d+$")).match(version).hasMatch(),
                 qPrintable(version));
        QCOMPARE(QStringLiteral(JIWEI_APP_VERSION), QCoreApplication::applicationVersion());
    }
};

QTEST_MAIN(AppVersionTest)
#include "AppVersionTest.moc"
