// 模型校验（C2）的测试：纯函数、几 KB 夹具，不装模型、不联网。
//
// 钉的是下载器需要的那几件事：逐文件结果（好的坏的都要带回路径，坏的才好删）、
// 大小与哈希各一档、没有哈希时只比大小、取消不是“文件坏了”。
#include "dictation/ModelVerify.h"

#include "dictation/ModelStore.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QTest>

#include <atomic>

using namespace jiwei;
using namespace jiwei::dictation;

namespace
{

QString writeFile(const QString &path, const QByteArray &bytes)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return QString();
    }
    if (file.write(bytes) != bytes.size()) {
        return QString();
    }
    return path;
}

QString sha256Hex(const QByteArray &bytes)
{
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

} // namespace

class ModelVerifyTest : public QObject
{
    Q_OBJECT

private slots:
    void acceptsMatchingFiles()
    {
        QTemporaryDir dir;
        const QByteArray model = "fake-model-bytes";
        const QByteArray tokens = "fake-tokens";
        const QString modelPath = writeFile(dir.filePath("model.int8.onnx"), model);
        const QString tokensPath = writeFile(dir.filePath("tokens.txt"), tokens);

        const VerifyResult result = verifyFiles({
            VerifyTarget{QStringLiteral("model.int8.onnx"), modelPath, model.size(), sha256Hex(model)},
            VerifyTarget{QStringLiteral("tokens.txt"), tokensPath, tokens.size(), sha256Hex(tokens)},
        });

        QVERIFY(result.ok());
        QVERIFY(!result.cancelled);
        QCOMPARE(result.files.size(), 2);
        QVERIFY(result.files.at(0).ok);
        QVERIFY(result.files.at(1).ok);
        QVERIFY(result.firstError().isEmpty());
    }

    void rejectsWrongSize()
    {
        QTemporaryDir dir;
        const QByteArray model = "fake-model-bytes";
        const QString path = writeFile(dir.filePath("model.int8.onnx"), model);

        const VerifyResult result = verifyFiles({
            VerifyTarget{QStringLiteral("model.int8.onnx"), path, model.size() + 1, sha256Hex(model)},
        });

        QVERIFY(!result.ok());
        QCOMPARE(result.files.size(), 1);
        QVERIFY(!result.files.at(0).ok);
        QCOMPARE(result.files.at(0).path, path); // 调用方要拿它删坏文件
        QVERIFY(result.firstError().contains(QStringLiteral("不完整")));
    }

    void rejectsWrongHash()
    {
        QTemporaryDir dir;
        const QByteArray model = "fake-model-bytes";
        const QByteArray wrong(model.size(), 'x'); // 长度一样、内容不对
        const QString path = writeFile(dir.filePath("model.int8.onnx"), model);

        const VerifyResult result = verifyFiles({
            VerifyTarget{QStringLiteral("model.int8.onnx"), path, model.size(), sha256Hex(wrong)},
        });

        QVERIFY(!result.ok());
        QVERIFY(!result.files.at(0).ok);
        QVERIFY(result.firstError().contains(QStringLiteral("校验失败")));
    }

    /// 哈希按大小写不敏感比：manifest 里可能是大写 hex。
    void acceptsUppercaseHash()
    {
        QTemporaryDir dir;
        const QByteArray model = "fake-model-bytes";
        const QString path = writeFile(dir.filePath("model.int8.onnx"), model);

        const VerifyResult result = verifyFiles({
            VerifyTarget{QStringLiteral("model.int8.onnx"), path, model.size(),
                         sha256Hex(model).toUpper()},
        });

        QVERIFY(result.ok());
    }

    /// 没有期望哈希：只比大小（离线拷一个目录过来时走这一档）。
    void skipsHashWhenNoneIsGiven()
    {
        QTemporaryDir dir;
        const QByteArray model = "fake-model-bytes";
        const QString path = writeFile(dir.filePath("model.int8.onnx"), model);

        const VerifyResult result = verifyFiles({
            VerifyTarget{QStringLiteral("model.int8.onnx"), path, model.size(), QString()},
        });

        QVERIFY(result.ok());
    }

    void reportsMissingFile()
    {
        QTemporaryDir dir;
        const QString missing = dir.filePath(QStringLiteral("nope.onnx"));

        const VerifyResult result = verifyFiles({
            VerifyTarget{QStringLiteral("nope.onnx"), missing, 12, QStringLiteral("deadbeef")},
        });

        QVERIFY(!result.ok());
        QVERIFY(result.firstError().contains(QStringLiteral("缺失")));
        QCOMPARE(result.files.at(0).path, missing);
    }

    /// 一个坏、一个好：两个结果都要在，坏的带路径（下载器只删坏的那一个）。
    void reportsEveryFileSoTheCallerCanCleanup()
    {
        QTemporaryDir dir;
        const QByteArray good = "good";
        const QByteArray bad = "bad!";
        const QString goodPath = writeFile(dir.filePath("good.bin"), good);
        const QString badPath = writeFile(dir.filePath("bad.bin"), bad);

        const VerifyResult result = verifyFiles({
            VerifyTarget{QStringLiteral("good.bin"), goodPath, good.size(), sha256Hex(good)},
            VerifyTarget{QStringLiteral("bad.bin"), badPath, bad.size(), sha256Hex("other")},
        });

        QVERIFY(!result.ok());
        QCOMPARE(result.files.size(), 2);
        QVERIFY(result.files.at(0).ok);
        QVERIFY(!result.files.at(1).ok);
        QCOMPARE(result.files.at(1).path, badPath);
    }

    /// 取消：一个文件都不读，结果标记 cancelled，绝不是“文件都坏了”。
    void cancellationIsNotAFailureVerdict()
    {
        QTemporaryDir dir;
        const QByteArray model = "fake-model-bytes";
        const QString path = writeFile(dir.filePath("model.int8.onnx"), model);
        std::atomic_bool cancel{true};

        const VerifyResult result = verifyFiles(
            {VerifyTarget{QStringLiteral("model.int8.onnx"), path, model.size(), sha256Hex(model)}},
            &cancel);

        QVERIFY(result.cancelled);
        QVERIFY(!result.ok());
        QVERIFY(result.files.isEmpty());
        QVERIFY(result.firstError().isEmpty());
    }

    /// 读大文件也走流式：3 MB 跨过多个 1 MB 块，哈希要对；取消标志能中途停。
    void hashesALargeFileInChunks()
    {
        QTemporaryDir dir;
        QByteArray bytes(3 * 1024 * 1024 + 17, 'x');
        for (int i = 0; i < bytes.size(); i += 4096) {
            bytes[i] = char(i % 251);
        }
        const QString path = writeFile(dir.filePath("big.bin"), bytes);
        QVERIFY(!path.isEmpty());

        const VerifyResult result = verifyFiles({
            VerifyTarget{QStringLiteral("big.bin"), path, bytes.size(), sha256Hex(bytes)},
        });
        QVERIFY(result.ok());

        std::atomic_bool cancel{true};
        QString error;
        QVERIFY(sha256OfFile(path, &error, &cancel).isEmpty());
        QVERIFY2(error.isEmpty(), qPrintable(error));
    }
};

QTEST_MAIN(ModelVerifyTest)
#include "ModelVerifyTest.moc"
