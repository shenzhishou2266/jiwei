// 更新检查的网络层：本地 HTTP 服务器上只发 1 个 GET、不请求 zip、404 = 暂无发布、
// 坏 JSON / 非 2xx = 失败。不访问真实 GitHub（ADR-0142 / 验收票 11）。
#include <QHostAddress>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUrl>
#include <QtTest>

#include "update/UpdateChecker.h"

using namespace jiwei::update;

namespace
{
class MiniHttpServer : public QTcpServer
{
public:
    QByteArray body;
    int status = 200;
    int requestCount = 0;
    QByteArray lastRequest;

protected:
    void incomingConnection(qintptr socketDescriptor) override
    {
        auto *socket = new QTcpSocket(this);
        socket->setSocketDescriptor(socketDescriptor);
        connect(socket, &QTcpSocket::readyRead, socket, [this, socket]() {
            const QByteArray request = socket->readAll();
            if (!request.contains("\r\n\r\n")) {
                return;
            }
            lastRequest = request;
            ++requestCount;
            const QByteArray reason = status == 404 ? "Not Found" : "OK";
            QByteArray response = "HTTP/1.1 " + QByteArray::number(status) + " " + reason + "\r\n";
            response += "Content-Type: application/json\r\n";
            response += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
            response += "Connection: close\r\n\r\n";
            response += body;
            socket->write(response);
            socket->flush();
            socket->disconnectFromHost();
        });
    }
};
} // namespace

class UpdateCheckerTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        qRegisterMetaType<jiwei::update::UpdateCheckResult>();
    }

    void fetchesManifestWithExactlyOneGet()
    {
        MiniHttpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        server.body = R"({"version":"0.2.0","notes":"新版本","revoked":false})";

        UpdateChecker checker;
        checker.setManifestUrl(
            QUrl(QStringLiteral("http://127.0.0.1:%1/releases/version.json")
                     .arg(server.serverPort())));
        checker.setUserAgent(QStringLiteral("jiwei/0.1.0"));
        QSignalSpy spy(&checker, &UpdateChecker::finished);
        checker.check();
        QVERIFY(spy.wait(5000));
        QCOMPARE(spy.count(), 1);

        const auto result = spy.at(0).at(0).value<UpdateCheckResult>();
        QCOMPARE(result.kind, UpdateCheckResult::Kind::Success);
        QCOMPARE(result.manifest.version, QStringLiteral("0.2.0"));
        QCOMPARE(server.requestCount, 1);
        QVERIFY(server.lastRequest.startsWith("GET /releases/version.json"));
        QVERIFY2(server.lastRequest.toLower().contains("user-agent: jiwei/0.1.0"),
                 server.lastRequest.constData());
        QVERIFY(!server.lastRequest.contains(".zip"));
        QVERIFY(!server.lastRequest.contains("api.github.com"));
    }

    void fourOhFourMeansNoRelease()
    {
        MiniHttpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        server.status = 404;
        server.body = R"({"message":"Not Found"})";

        UpdateChecker checker;
        checker.setManifestUrl(QUrl(QStringLiteral("http://127.0.0.1:%1/version.json")
                                        .arg(server.serverPort())));
        QSignalSpy spy(&checker, &UpdateChecker::finished);
        checker.check();
        QVERIFY(spy.wait(5000));
        const auto result = spy.at(0).at(0).value<UpdateCheckResult>();
        QCOMPARE(result.kind, UpdateCheckResult::Kind::NoRelease);
        QCOMPARE(result.httpStatus, 404);
    }

    void badJsonIsFailure()
    {
        MiniHttpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        server.body = "{not json";

        UpdateChecker checker;
        checker.setManifestUrl(QUrl(QStringLiteral("http://127.0.0.1:%1/version.json")
                                        .arg(server.serverPort())));
        QSignalSpy spy(&checker, &UpdateChecker::finished);
        checker.check();
        QVERIFY(spy.wait(5000));
        const auto result = spy.at(0).at(0).value<UpdateCheckResult>();
        QCOMPARE(result.kind, UpdateCheckResult::Kind::Failure);
        QCOMPARE(result.error, QStringLiteral("更新信息格式不正确"));
    }

    void serverErrorIsFailureWithCode()
    {
        MiniHttpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        server.status = 503;
        server.body = "{}";

        UpdateChecker checker;
        checker.setManifestUrl(QUrl(QStringLiteral("http://127.0.0.1:%1/version.json")
                                        .arg(server.serverPort())));
        QSignalSpy spy(&checker, &UpdateChecker::finished);
        checker.check();
        QVERIFY(spy.wait(5000));
        const auto result = spy.at(0).at(0).value<UpdateCheckResult>();
        QCOMPARE(result.kind, UpdateCheckResult::Kind::Failure);
        QCOMPARE(result.error, QStringLiteral("服务器返回 503"));
    }

    void connectionFailureIsShortReason()
    {
        UpdateChecker checker;
        // 本机一个几乎不可能监听的端口：连不上要落到「无法连接更新服务器」，不堆栈。
        checker.setManifestUrl(QUrl(QStringLiteral("http://127.0.0.1:1/version.json")));
        QSignalSpy spy(&checker, &UpdateChecker::finished);
        checker.check();
        QVERIFY(spy.wait(8000));
        const auto result = spy.at(0).at(0).value<UpdateCheckResult>();
        QCOMPARE(result.kind, UpdateCheckResult::Kind::Failure);
        QVERIFY(!result.error.isEmpty());
        QVERIFY(!result.error.contains(QLatin1Char('\n')));
    }
};

QTEST_MAIN(UpdateCheckerTest)
#include "UpdateCheckerTest.moc"
