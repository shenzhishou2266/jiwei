// 模型下载器（票 02 修订）的测试：本地 HTTP 服务器上逐文件下载、续传、404、哈希不符。
#include "dictation/ModelDownloader.h"
#include "dictation/ModelStore.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QHostAddress>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>

using namespace jiwei;
using namespace jiwei::dictation;

namespace
{

void writeFile(const QString &path, const QByteArray &bytes)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    QVERIFY2(file.open(QIODevice::WriteOnly), qPrintable(path));
    file.write(bytes);
    file.close();
}

QString sha256Hex(const QByteArray &bytes)
{
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

/// 只认 GET 的小服务器：按路径最后一段找文件，支持 Range。
class MiniHttpServer : public QTcpServer
{
public:
    explicit MiniHttpServer(QObject *parent = nullptr)
        : QTcpServer(parent)
    {
    }

    QHash<QString, QByteArray> bodies;
    QByteArray lastRange;

protected:
    void incomingConnection(qintptr handle) override
    {
        auto *socket = new QTcpSocket(this);
        socket->setSocketDescriptor(handle);
        connect(socket, &QTcpSocket::readyRead, socket, [this, socket]() {
            QByteArray &buffer = m_buffers[socket];
            buffer += socket->readAll();
            if (!buffer.contains("\r\n\r\n")) {
                return;
            }
            const QByteArray request = buffer;
            buffer.clear();

            const QByteArray firstLine = request.left(request.indexOf("\r\n"));
            const QList<QByteArray> requestParts = firstLine.split(' ');
            const QString path = QString::fromUtf8(requestParts.value(1));
            const QString name = path.section(QLatin1Char('/'), -1);
            const QByteArray body = bodies.value(name);

            QByteArray range;
            for (const QByteArray &line : request.split('\n')) {
                if (line.toLower().startsWith("range:")) {
                    range = line.mid(6).trimmed();
                }
            }

            int code = body.isEmpty() ? 404 : 200;
            QByteArray payload = body;
            QByteArray contentRange;
            if (code == 200 && !range.isEmpty() && range.startsWith("bytes=")) {
                lastRange = range;
                const int start = range.mid(6).split('-').first().toInt();
                payload = body.mid(start);
                code = 206;
                contentRange = "Content-Range: bytes " + QByteArray::number(start) + "-"
                               + QByteArray::number(body.size() - 1) + "/"
                               + QByteArray::number(body.size()) + "\r\n";
            }

            QByteArray response = "HTTP/1.1 " + QByteArray::number(code) + " X\r\n";
            response += "Content-Length: " + QByteArray::number(payload.size()) + "\r\n";
            response += "Accept-Ranges: bytes\r\n";
            response += contentRange;
            response += "Connection: close\r\n\r\n";
            socket->write(response);
            socket->write(payload);
            socket->disconnectFromHost();
        });
        connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
    }

private:
    QHash<QTcpSocket *, QByteArray> m_buffers;
};

ModelSpec testSpec(const QString &base, const QByteArray &model, const QByteArray &tokens)
{
    ModelSpec spec;
    spec.id = QStringLiteral("test-model");
    spec.displayName = QStringLiteral("Test");
    spec.version = QStringLiteral("1");
    spec.sourceBaseUrl = base;
    spec.licenseName = QStringLiteral("test");
    spec.files = {
        ModelFile{QStringLiteral("model.int8.onnx"), model.size(), sha256Hex(model), true},
        ModelFile{QStringLiteral("tokens.txt"), tokens.size(), sha256Hex(tokens), true},
    };
    return spec;
}

QString baseUrl(const MiniHttpServer &server)
{
    return QStringLiteral("http://127.0.0.1:%1/files").arg(server.serverPort());
}

} // namespace

class ModelDownloaderTest : public QObject
{
    Q_OBJECT

private slots:
    void downloadsFilesAndInstalls()
    {
        const QByteArray model = "fake-model-bytes";
        const QByteArray tokens = "fake-tokens";

        MiniHttpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        server.bodies.insert(QStringLiteral("model.int8.onnx"), model);
        server.bodies.insert(QStringLiteral("tokens.txt"), tokens);

        QTemporaryDir root;
        const ModelSpec spec = testSpec(baseUrl(server), model, tokens);
        const ModelPaths paths = modelPaths(root.path(), spec);

        ModelDownloader downloader;
        QSignalSpy finished(&downloader, &ModelDownloader::finished);
        QSignalSpy failed(&downloader, &ModelDownloader::failed);
        downloader.start(paths, spec, QString());
        QTRY_VERIFY_WITH_TIMEOUT(finished.count() + failed.count() > 0, 30000);

        QCOMPARE(failed.count(), 0);
        QCOMPARE(finished.count(), 1);
        QCOMPARE(inspect(paths, spec, true, nullptr), ModelState::Ready);
        QVERIFY(QFileInfo(paths.manifest).exists());
        QVERIFY(!QFileInfo(downloadDir(paths, spec)).exists());

        QFile installed(paths.file(QStringLiteral("model.int8.onnx")));
        QVERIFY(installed.open(QIODevice::ReadOnly));
        QCOMPARE(installed.readAll(), model);
    }

    /// 文件名带子目录（Qwen3 的 `tokenizer/…`）：临时目录与安装目录都要建父目录。
    void installsFilesInSubdirectories()
    {
        const QByteArray vocab = "{\"a\":1}";
        const QByteArray merges = "a b";

        MiniHttpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        server.bodies.insert(QStringLiteral("vocab.json"), vocab);
        server.bodies.insert(QStringLiteral("merges.txt"), merges);

        QTemporaryDir root;
        ModelSpec spec;
        spec.id = QStringLiteral("nested-model");
        spec.displayName = QStringLiteral("Nested");
        spec.version = QStringLiteral("1");
        spec.sourceBaseUrl = baseUrl(server);
        spec.licenseName = QStringLiteral("test");
        spec.files = {
            ModelFile{QStringLiteral("tokenizer/vocab.json"), vocab.size(), sha256Hex(vocab),
                      true, ModelFileRole::Tokenizer},
            ModelFile{QStringLiteral("tokenizer/merges.txt"), merges.size(), sha256Hex(merges),
                      true, ModelFileRole::Tokenizer},
        };
        const ModelPaths paths = modelPaths(root.path(), spec);

        ModelDownloader downloader;
        QSignalSpy finished(&downloader, &ModelDownloader::finished);
        QSignalSpy failed(&downloader, &ModelDownloader::failed);
        downloader.start(paths, spec, QString());
        QTRY_VERIFY_WITH_TIMEOUT(finished.count() + failed.count() > 0, 30000);

        QCOMPARE(failed.count(), 0);
        QCOMPARE(inspect(paths, spec, true, nullptr), ModelState::Ready);
        QFile installed(paths.file(QStringLiteral("tokenizer/vocab.json")));
        QVERIFY(installed.open(QIODevice::ReadOnly));
        QCOMPARE(installed.readAll(), vocab);
    }

    /// `.part` 在 → 发 Range → 服务器回 206 → 从断点接着写。
    void resumesFromAPartFile()
    {
        const QByteArray model(200, 'm');
        const QByteArray tokens = "fake-tokens";

        MiniHttpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        server.bodies.insert(QStringLiteral("model.int8.onnx"), model);
        server.bodies.insert(QStringLiteral("tokens.txt"), tokens);

        QTemporaryDir root;
        const ModelSpec spec = testSpec(baseUrl(server), model, tokens);
        const ModelPaths paths = modelPaths(root.path(), spec);
        writeFile(downloadPartPath(paths, spec, spec.files.at(0)), model.left(100));

        ModelDownloader downloader;
        QSignalSpy finished(&downloader, &ModelDownloader::finished);
        QSignalSpy failed(&downloader, &ModelDownloader::failed);
        downloader.start(paths, spec, QString());
        QTRY_VERIFY_WITH_TIMEOUT(finished.count() + failed.count() > 0, 30000);

        QCOMPARE(failed.count(), 0);
        QCOMPARE(server.lastRange, QByteArray("bytes=100-"));
        QCOMPARE(inspect(paths, spec, true, nullptr), ModelState::Ready);
    }

    /// 一个文件 404：模型目录与 manifest 都不留。
    void httpErrorLeavesNoModel()
    {
        const QByteArray model = "fake-model-bytes";
        const QByteArray tokens = "fake-tokens";

        MiniHttpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        server.bodies.insert(QStringLiteral("model.int8.onnx"), model);
        // tokens.txt 不提供 → 404

        QTemporaryDir root;
        const ModelSpec spec = testSpec(baseUrl(server), model, tokens);
        const ModelPaths paths = modelPaths(root.path(), spec);

        ModelDownloader downloader;
        QSignalSpy finished(&downloader, &ModelDownloader::finished);
        QSignalSpy failed(&downloader, &ModelDownloader::failed);
        downloader.start(paths, spec, QString());
        QTRY_VERIFY_WITH_TIMEOUT(finished.count() + failed.count() > 0, 30000);

        QCOMPARE(finished.count(), 0);
        QCOMPARE(failed.count(), 1);
        QVERIFY(!QFileInfo(paths.dir).exists());
        QVERIFY(!QFileInfo(paths.manifest).exists());
    }

    /// 校验在工作线程：校验阶段取消 → 临时目录与模型目录都不留，晚到的结果不再安装。
    void cancelDuringVerificationLeavesNoModel()
    {
        const QByteArray model(4 * 1024 * 1024, 'm');
        const QByteArray tokens = "fake-tokens";

        MiniHttpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        server.bodies.insert(QStringLiteral("model.int8.onnx"), model);
        server.bodies.insert(QStringLiteral("tokens.txt"), tokens);

        QTemporaryDir root;
        const ModelSpec spec = testSpec(baseUrl(server), model, tokens);
        const ModelPaths paths = modelPaths(root.path(), spec);

        ModelDownloader downloader;
        QSignalSpy cancelled(&downloader, &ModelDownloader::cancelled);
        QSignalSpy finished(&downloader, &ModelDownloader::finished);
        QSignalSpy failed(&downloader, &ModelDownloader::failed);
        connect(&downloader, &ModelDownloader::stageChanged, &downloader,
                [&downloader](ModelDownloader::Stage stage) {
                    if (stage == ModelDownloader::Stage::Verifying) {
                        downloader.cancel();
                    }
                });

        downloader.start(paths, spec, QString());
        QTRY_VERIFY_WITH_TIMEOUT(cancelled.count() + failed.count() + finished.count() > 0, 30000);

        QCOMPARE(cancelled.count(), 1);
        QCOMPARE(finished.count(), 0);
        QCOMPARE(failed.count(), 0);
        QVERIFY(!QFileInfo(paths.dir).exists());
        QVERIFY(!QFileInfo(paths.manifest).exists());
        QVERIFY(!QFileInfo(downloadDir(paths, spec)).exists());
    }

    /// 大小对、哈希不对：同样不安装。
    void hashMismatchLeavesNoModel()
    {
        const QByteArray model = "fake-model-bytes";
        const QByteArray tokens = "fake-tokens";
        const QByteArray wrong(tokens.size(), 'x'); // 长度一样，内容不对

        MiniHttpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        server.bodies.insert(QStringLiteral("model.int8.onnx"), model);
        server.bodies.insert(QStringLiteral("tokens.txt"), wrong);

        QTemporaryDir root;
        const ModelSpec spec = testSpec(baseUrl(server), model, tokens);
        const ModelPaths paths = modelPaths(root.path(), spec);

        ModelDownloader downloader;
        QSignalSpy finished(&downloader, &ModelDownloader::finished);
        QSignalSpy failed(&downloader, &ModelDownloader::failed);
        downloader.start(paths, spec, QString());
        QTRY_VERIFY_WITH_TIMEOUT(finished.count() + failed.count() > 0, 30000);

        QCOMPARE(finished.count(), 0);
        QCOMPARE(failed.count(), 1);
        QVERIFY(!QFileInfo(paths.dir).exists());
        QVERIFY(!QFileInfo(paths.manifest).exists());
    }
};

QTEST_MAIN(ModelDownloaderTest)
#include "ModelDownloaderTest.moc"
