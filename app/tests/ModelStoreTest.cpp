// 模型存放与校验（票 02）的测试。
//
// 这一层判错都是静默的：放错根目录 → 每次启动都当没下载；只比扩展名 → 坏模型到推理时才崩；
// manifest 与文件各说一套 → 下载器说"好了"、装载器说"坏了"。所以路径、状态、清单三样都钉住。
#include "dictation/ModelStore.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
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

/// 一个"文件齐了、还没 manifest"的模型目录。
struct ModelFixture
{
    QTemporaryDir temp;
    ModelPaths paths;

    explicit ModelFixture(const QString &root = QString())
        : paths(modelPaths(root.isEmpty() ? temp.path() : root, senseVoiceSmall()))
    {
        QDir().mkpath(paths.dir);
        for (const ModelFile &file : senseVoiceSmall().files) {
            writeFile(paths.file(file.name), "fake-" + file.name.toUtf8());
        }
    }
};

QString sha256Hex(const QByteArray &bytes)
{
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

} // namespace

class ModelStoreTest : public QObject
{
    Q_OBJECT

private slots:
    void modelsRootPrefersTheExeDirectory()
    {
        QCOMPARE(modelsRoot(QStringLiteral("D:/apps/jiwei"), QStringLiteral("C:/Users/x/AppData/Local"),
                            true),
                 QStringLiteral("D:/apps/jiwei/models"));
    }

    void modelsRootFallsBackWhenTheExeDirectoryIsNotWritable()
    {
        QCOMPARE(modelsRoot(QStringLiteral("C:/Program Files/jiwei"),
                            QStringLiteral("C:/Users/x/AppData/Local"), false),
                 QStringLiteral("C:/Users/x/AppData/Local/jiwei/models"));
    }

    void modelPathsAreTheAgreedShape()
    {
        const ModelPaths paths = modelPaths(QStringLiteral("D:/m"), senseVoiceSmall());
        QCOMPARE(paths.dir, QStringLiteral("D:/m/sense-voice-int8-2024-07-17"));
        QCOMPARE(paths.file(QStringLiteral("model.int8.onnx")),
                 QStringLiteral("D:/m/sense-voice-int8-2024-07-17/model.int8.onnx"));
        QCOMPARE(paths.manifest, QStringLiteral("D:/m/sense-voice-int8-2024-07-17/manifest.json"));
        QCOMPARE(paths.license, QStringLiteral("D:/m/sense-voice-int8-2024-07-17/LICENSE"));
    }

    /// 默认从 ModelScope 逐文件取；镜像前缀带不带尾斜杠都行。
    void resolveFileUrlUsesSourceOrMirror()
    {
        const ModelFile file = senseVoiceSmall().files.at(0);
        QCOMPARE(resolveFileUrl(senseVoiceSmall(), file, QString()),
                 senseVoiceSmall().sourceBaseUrl + QStringLiteral("/") + file.name);
        QCOMPARE(resolveFileUrl(senseVoiceSmall(), file, QStringLiteral("https://mirror.example/m")),
                 QStringLiteral("https://mirror.example/m/") + file.name);
        QCOMPARE(resolveFileUrl(senseVoiceSmall(), file, QStringLiteral("https://mirror.example/m/")),
                 QStringLiteral("https://mirror.example/m/") + file.name);

        // Qwen3：下载路径与落盘名不同（仓库里的 model_0.6B/… / tokenizer/…）。
        const ModelFile *conv = qwen3Asr().fileByRole(ModelFileRole::ConvFrontend);
        QVERIFY(conv != nullptr);
        QCOMPARE(resolveFileUrl(qwen3Asr(), *conv, QString()),
                 qwen3Asr().sourceBaseUrl + QStringLiteral("/model_0.6B/conv_frontend.onnx"));
        const ModelFile *tokenizer = qwen3Asr().fileByRole(ModelFileRole::Tokenizer);
        QVERIFY(tokenizer != nullptr);
        const ModelPaths qwenPaths = modelPaths(QStringLiteral("D:/m"), qwen3Asr());
        QCOMPARE(qwenPaths.file(tokenizer->name),
                 QStringLiteral("D:/m/qwen3-asr-0.6b-int8-2026-03-25/tokenizer/merges.txt"));
    }

    /// 下载中的文件在模型目录**外面**：下到一半不会被 inspect 当成模型。
    void downloadPartsStayOutsideTheModelDir()
    {
        const ModelPaths paths = modelPaths(QStringLiteral("D:/m"), senseVoiceSmall());
        const QString dir = downloadDir(paths, senseVoiceSmall());
        QCOMPARE(dir, QStringLiteral("D:/m/.download-sense-voice-int8-2024-07-17"));
        const QString part =
            downloadPartPath(paths, senseVoiceSmall(), senseVoiceSmall().files.at(0));
        QCOMPARE(part, dir + QStringLiteral("/model.int8.onnx.part"));
        QVERIFY(!part.startsWith(paths.dir + QLatin1Char('/')));
    }

    /// manifest 直接来自已知的大小/哈希（下载器用），不读磁盘。
    void manifestFromSpecCarriesKnownHashes()
    {
        const Manifest manifest = manifestFromSpec(senseVoiceSmall(), QStringLiteral("src"));
        QCOMPARE(manifest.id, senseVoiceSmall().id);
        QCOMPARE(manifest.files.size(), senseVoiceSmall().files.size());
        QCOMPARE(manifest.files.at(0).name, QStringLiteral("model.int8.onnx"));
        QCOMPARE(manifest.files.at(0).bytes, qint64(239233841));
        QCOMPARE(manifest.files.at(0).sha256,
                 QStringLiteral("c71f0ce00bec95b07744e116345e33d8cbbe08cef896382cf907bf4b51a2cd51"));
    }

    void inspectIsMissingWhenTheDirectoryIsGone()
    {
        QTemporaryDir temp;
        const ModelPaths paths = modelPaths(temp.path(), senseVoiceSmall());
        QString reason;
        QCOMPARE(inspect(paths, senseVoiceSmall(), false, &reason), ModelState::Missing);
        QVERIFY(!reason.isEmpty());
    }

    void inspectIsIncompleteWhenAFileIsMissing()
    {
        ModelFixture fixture;
        QFile::remove(fixture.paths.file(QStringLiteral("tokens.txt")));
        QString reason;
        QCOMPARE(inspect(fixture.paths, senseVoiceSmall(), false, &reason), ModelState::Incomplete);
        QVERIFY(reason.contains(QStringLiteral("tokens.txt")));
    }

    void inspectIsIncompleteWhenAFileIsEmpty()
    {
        ModelFixture fixture;
        writeFile(fixture.paths.file(QStringLiteral("tokens.txt")), QByteArray());
        QString reason;
        QCOMPARE(inspect(fixture.paths, senseVoiceSmall(), false, &reason), ModelState::Incomplete);
        QVERIFY(reason.contains(QStringLiteral("空文件")));
    }

    /// 离线安装：整个目录拷过来、没有 manifest，文件齐就算可用（正常装载不验哈希）。
    void inspectIsReadyWithoutManifestWhenNotVerifyingHashes()
    {
        ModelFixture fixture;
        QString reason;
        QCOMPARE(inspect(fixture.paths, senseVoiceSmall(), false, &reason), ModelState::Ready);
        QVERIFY(reason.isEmpty());

        QCOMPARE(inspect(fixture.paths, senseVoiceSmall(), true, &reason), ModelState::Corrupt);
        QVERIFY(reason.contains(QStringLiteral("manifest.json")));
    }

    void manifestRoundTrips()
    {
        QTemporaryDir temp;
        const QString path = QDir(temp.path()).filePath(QStringLiteral("manifest.json"));
        Manifest written;
        written.id = QStringLiteral("sense-voice-int8-2024-07-17");
        written.version = QStringLiteral("2024-07-17");
        written.source = QStringLiteral("https://example.invalid/model");
        written.license = QStringLiteral("FunASR Model Open Source License v1.1");
        written.files = {
            ManifestEntry{QStringLiteral("model.int8.onnx"), 12, QStringLiteral("aa")},
            ManifestEntry{QStringLiteral("tokens.txt"), 3, QStringLiteral("bb")},
        };

        QString error;
        QVERIFY2(writeManifest(path, written, &error), qPrintable(error));
        Manifest read;
        QVERIFY2(readManifest(path, &read, &error), qPrintable(error));

        QCOMPARE(read.id, written.id);
        QCOMPARE(read.version, written.version);
        QCOMPARE(read.source, written.source);
        QCOMPARE(read.license, written.license);
        QCOMPARE(read.files.size(), 2);
        QCOMPARE(read.files.at(0).name, QStringLiteral("model.int8.onnx"));
        QCOMPARE(read.files.at(0).bytes, qint64(12));
        QCOMPARE(read.files.at(0).sha256, QStringLiteral("aa"));
    }

    void inspectIsCorruptWhenASizeDoesNotMatch()
    {
        ModelFixture fixture;
        Manifest manifest = manifestFor(fixture.paths, senseVoiceSmall(), QStringLiteral("src"));
        manifest.files[0].bytes += 1;
        QString error;
        QVERIFY2(writeManifest(fixture.paths.manifest, manifest, &error), qPrintable(error));

        QString reason;
        QCOMPARE(inspect(fixture.paths, senseVoiceSmall(), false, &reason), ModelState::Corrupt);
        QVERIFY(reason.contains(QStringLiteral("大小")));
    }

    void inspectIsCorruptWhenAHashDoesNotMatchOnlyIfVerifying()
    {
        ModelFixture fixture;
        Manifest manifest = manifestFor(fixture.paths, senseVoiceSmall(), QStringLiteral("src"));
        manifest.files[0].sha256 = QStringLiteral("deadbeef");
        QString error;
        QVERIFY2(writeManifest(fixture.paths.manifest, manifest, &error), qPrintable(error));

        QCOMPARE(inspect(fixture.paths, senseVoiceSmall(), false, nullptr), ModelState::Ready);
        QString reason;
        QCOMPARE(inspect(fixture.paths, senseVoiceSmall(), true, &reason), ModelState::Corrupt);
        QVERIFY(reason.contains(QStringLiteral("sha256")));
    }

    void inspectIsCorruptWhenTheManifestIsUnreadable()
    {
        ModelFixture fixture;
        writeFile(fixture.paths.manifest, "{ not json");
        QString reason;
        QCOMPARE(inspect(fixture.paths, senseVoiceSmall(), false, &reason), ModelState::Corrupt);
        QVERIFY(reason.contains(QStringLiteral("JSON")));
    }

    void inspectIsCorruptWhenTheManifestIdDiffers()
    {
        ModelFixture fixture;
        Manifest manifest = manifestFor(fixture.paths, senseVoiceSmall(), QStringLiteral("src"));
        manifest.id = QStringLiteral("some-other-model");
        QString error;
        QVERIFY2(writeManifest(fixture.paths.manifest, manifest, &error), qPrintable(error));

        QString reason;
        QCOMPARE(inspect(fixture.paths, senseVoiceSmall(), false, &reason), ModelState::Corrupt);
        QVERIFY(reason.contains(QStringLiteral("some-other-model")));
    }

    void inspectIsCorruptWhenTheManifestMissesARequiredFile()
    {
        ModelFixture fixture;
        Manifest manifest = manifestFor(fixture.paths, senseVoiceSmall(), QStringLiteral("src"));
        manifest.files.removeLast(); // 少了 LICENSE
        QString error;
        QVERIFY2(writeManifest(fixture.paths.manifest, manifest, &error), qPrintable(error));

        QString reason;
        QCOMPARE(inspect(fixture.paths, senseVoiceSmall(), false, &reason), ModelState::Corrupt);
        QVERIFY(reason.contains(QStringLiteral("LICENSE")));
    }

    void manifestForReadsTheActualFiles()
    {
        ModelFixture fixture;
        const Manifest manifest =
            manifestFor(fixture.paths, senseVoiceSmall(), QStringLiteral("https://example.invalid/x"));

        QCOMPARE(manifest.id, senseVoiceSmall().id);
        QCOMPARE(manifest.version, senseVoiceSmall().version);
        QCOMPARE(manifest.license, senseVoiceSmall().licenseName);
        QCOMPARE(manifest.files.size(), senseVoiceSmall().files.size());

        const QByteArray modelBytes = "fake-model.int8.onnx";
        QCOMPARE(manifest.files.at(0).name, QStringLiteral("model.int8.onnx"));
        QCOMPARE(manifest.files.at(0).bytes, qint64(modelBytes.size()));
        QCOMPARE(manifest.files.at(0).sha256, sha256Hex(modelBytes));
    }

    void sha256MatchesAKnownValue()
    {
        QTemporaryDir temp;
        const QString path = QDir(temp.path()).filePath(QStringLiteral("abc.bin"));
        writeFile(path, "abc");
        QString error;
        QCOMPARE(sha256OfFile(path, &error), sha256Hex("abc"));
        QVERIFY(error.isEmpty());
    }

    void modelStateNamesAreStable()
    {
        QCOMPARE(modelStateName(ModelState::Missing), QStringLiteral("missing"));
        QCOMPARE(modelStateName(ModelState::Incomplete), QStringLiteral("incomplete"));
        QCOMPARE(modelStateName(ModelState::Corrupt), QStringLiteral("corrupt"));
        QCOMPARE(modelStateName(ModelState::Ready), QStringLiteral("ready"));
    }
};

QTEST_MAIN(ModelStoreTest)
#include "ModelStoreTest.moc"
