// `windows/MediaFacts.h` 的测试：**读容器头**答"多长 / 多大"，不装载解码器。
//
// 这一层守的是一件**静默**的事：量错了不会报错，只会让用户看到错的数字或错的比例——而比例还
// 决定"这一行多高"（时间线的几何与"只建屏幕上的行"都拿它当准）。所以每条判据都对着**真字节**
// 断言：这里现拼出 WAV / MP4 的头（不是喂一个真文件），字段的偏移量本身就是被测的东西。
//
// 显示的宽高在 `tkhd` 里是 16.16 定点；**90/270 度旋转由矩阵表示，宽高要互换**——手机竖拍的
// 视频就是这一档，漏了它卡片上的缩略图会横过来（而"横过来"看起来像"这个视频就是这样"）。
#include "windows/MediaFacts.h"

#include <QDir>
#include <QFile>
#include <QtTest>

using namespace jiwei;

namespace
{

/// RIFF/WAVE 头：`fmt ` 的字节率、`data` 声明的长度，以及**实际写进去的字节数**
/// （两者不同就是"流式写"那一档：声明的长度不可信，按剩下的算）。
QByteArray wavHeader(quint32 byteRate, quint32 declaredDataBytes, quint32 availableDataBytes = 1,
                     int extraChunkBytes = 0)
{
    QByteArray body;
    const auto u32 = [](quint32 value) {
        return QByteArray(1, char(value & 0xFF)) + QByteArray(1, char((value >> 8) & 0xFF))
               + QByteArray(1, char((value >> 16) & 0xFF)) + QByteArray(1, char((value >> 24) & 0xFF));
    };
    const auto u16 = [](quint16 value) {
        return QByteArray(1, char(value & 0xFF)) + QByteArray(1, char((value >> 8) & 0xFF));
    };
    body += QByteArrayLiteral("fmt ") + u32(16) + u16(1) + u16(1) + u32(44100) + u32(byteRate)
            + u16(2) + u16(16);
    if (extraChunkBytes > 0) {
        body += QByteArrayLiteral("LIST") + u32(quint32(extraChunkBytes)) + QByteArray(extraChunkBytes, 'x');
    }
    body += QByteArrayLiteral("data") + u32(declaredDataBytes);
    body += QByteArray(int(availableDataBytes), 'x');
    return QByteArrayLiteral("RIFF") + u32(quint32(4 + body.size())) + QByteArrayLiteral("WAVE") + body;
}

/// 一个 ISO-BMFF box：4 字节大端长度 + 4 字节类型 + 负载。
QByteArray mp4Box(const char *type, const QByteArray &payload)
{
    const quint32 size = quint32(8 + payload.size());
    return QByteArray(1, char((size >> 24) & 0xFF)) + QByteArray(1, char((size >> 16) & 0xFF))
           + QByteArray(1, char((size >> 8) & 0xFF)) + QByteArray(1, char(size & 0xFF))
           + QByteArray(type) + payload;
}

/// 一个 box 声明的长度（头 4 字节大端）——用来把 `mp4Header` 的输出拆成 `ftyp` 与 `moov`。
int mp4BoxSize(const QByteArray &bytes, int offset)
{
    return int((quint32(quint8(bytes.at(offset))) << 24)
               | (quint32(quint8(bytes.at(offset + 1))) << 16)
               | (quint32(quint8(bytes.at(offset + 2))) << 8) | quint32(quint8(bytes.at(offset + 3))));
}

/// MP4 头：`ftyp` + `moov/mvhd`（时长）+ `trak/tkhd`（显示尺寸 + 旋转矩阵）。
QByteArray mp4Header(quint32 timescale, quint64 duration, bool version1 = false,
                     int width = 0, int height = 0, int rotationDegrees = 0)
{
    const auto be32 = [](quint32 value) {
        return QByteArray(1, char((value >> 24) & 0xFF)) + QByteArray(1, char((value >> 16) & 0xFF))
               + QByteArray(1, char((value >> 8) & 0xFF)) + QByteArray(1, char(value & 0xFF));
    };
    const auto fixed = [&be32](double value) {
        return be32(quint32(qint64(value * 65536.0) & 0xFFFFFFFFu));
    };

    QByteArray mvhd;
    if (version1) {
        mvhd = QByteArray(1, 1) + QByteArray(3, 0) + QByteArray(8, 0) + QByteArray(8, 0)
               + be32(timescale) + be32(quint32(duration >> 32)) + be32(quint32(duration & 0xFFFFFFFFu));
    } else {
        mvhd = QByteArray(1, 0) + QByteArray(3, 0) + be32(0) + be32(0) + be32(timescale)
               + be32(quint32(duration));
    }
    mvhd += QByteArray(80, 0); // 其余字段（本模块不看）

    // tkhd：version/flags + 时间字段（v1 各 8 字节）+ track_ID/保留/时长 … + 矩阵 + 宽高
    QByteArray tkhd = QByteArray(1, version1 ? 1 : 0) + QByteArray(3, 0);
    tkhd += version1 ? QByteArray(8 + 8 + 4 + 4 + 8, 0) : QByteArray(4 + 4 + 4 + 4 + 4, 0);
    tkhd += QByteArray(8 + 2 + 2 + 2 + 2, 0); // 保留 + layer/alternate_group/volume/保留
    // 矩阵（3x3，行主序，每条 16.16）：单位阵 / 90 / 180 / 270
    double a = 1, b = 0, c = 0, d = 1;
    if (rotationDegrees == 90) {
        a = 0; b = 1; c = -1; d = 0;
    } else if (rotationDegrees == 180) {
        a = -1; d = -1;
    } else if (rotationDegrees == 270) {
        a = 0; b = -1; c = 1; d = 0;
    }
    tkhd += fixed(a) + fixed(b) + be32(0) + fixed(c) + fixed(d) + be32(0) + be32(0) + be32(0)
            + fixed(1);
    tkhd += fixed(width) + fixed(height);

    QByteArray moov;
    if (!mvhd.isEmpty()) {
        moov += mp4Box("mvhd", mvhd);
    }
    if (width > 0 && height > 0) {
        moov += mp4Box("trak", mp4Box("tkhd", tkhd));
    }
    return mp4Box("ftyp", QByteArrayLiteral("isom") + QByteArray(4, 0)) + mp4Box("moov", moov);
}

/// **`moov` 在末尾**的 mp4（ffmpeg 默认的排布）：`ftyp` 后面垫一大段 `free`，`moov` 落在最后。
/// 用来钉"只读头 + 尾也能量出时长"（见 `media_facts::probeFacts`）——整段读的话读入量会随
/// `paddingBytes` 长大，而这个文件里该读的只有头尾那两段。
QByteArray mp4WithTrailingMoov(int paddingBytes, quint32 timescale, quint64 duration, int width,
                               int height)
{
    const QByteArray header = mp4Header(timescale, duration, false, width, height);
    const int ftypSize = mp4BoxSize(header, 0);
    return header.left(ftypSize) + mp4Box("free", QByteArray(paddingBytes, 'x'))
           + header.mid(ftypSize);
}

/// **`moov` 在末尾、而且自己比尾窗口还大**的 mp4：`mvhd` / `tkhd` 在 `moov` 开头，后面垫一大段
/// `free`（真实文件的 sample 表也长这样，只不过不是 `free`）。它钉的是"尾 64 KB 看不到 `mvhd`
/// 时，按顶层 box 跳到 `moov` 开头再读"这一条——相机直出的长视频就是这一档。
QByteArray mp4WithLargeTrailingMoov(int moovPaddingBytes, quint32 timescale, quint64 duration,
                                    int width, int height)
{
    const QByteArray header = mp4Header(timescale, duration, false, width, height);
    const int ftypSize = mp4BoxSize(header, 0);
    const QByteArray moov = header.mid(ftypSize);
    const QByteArray moovPayload = moov.mid(8) + mp4Box("free", QByteArray(moovPaddingBytes, 'x'));
    return header.left(ftypSize) + mp4Box("free", QByteArray(400 * 1024, 'x'))
           + mp4Box("moov", moovPayload);
}

/// 把 `bytes` 写成一份文件 → `probeFacts`（顺手把**真读了多少字节**带出来）。
media_facts::Facts probeWritten(const QString &path, const QByteArray &bytes, qint64 *read)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return media_facts::Facts{};
    }
    file.write(bytes);
    file.close();
    return media_facts::probeFacts(path, read);
}

QString tempPath(const QString &name)
{
    const QString dir = QDir::tempPath() + QStringLiteral("/jiwei-mediafacts");
    QDir().mkpath(dir);
    return dir + QLatin1Char('/') + name;
}

} // namespace

class MediaFactsTest : public QObject
{
    Q_OBJECT

private slots:
    /// WAV 的时长（字节率与 data 长度 → 时长），RIFF 里没有显示尺寸。
    void wavDurationOnly()
    {
        const media_facts::Facts facts = media_facts::factsFromBytes(wavHeader(1000, 3000, 3000));
        QCOMPARE(facts.durationMs, qint64(3000));
        QVERIFY(!facts.displaySize.isValid()); // WAV 没有"显示尺寸"这回事

        QCOMPARE(media_facts::factsFromBytes(wavHeader(1000, 5000, 5000)).durationMs, qint64(5000));
        // 别的 chunk（LIST…）不该算进时长
        QCOMPARE(media_facts::factsFromBytes(wavHeader(1000, 1000, 1000, 16)).durationMs, qint64(1000));
        // **流式写**：`data` 声明的长度大于实际剩下的字节 → 按剩下的算（声明不可信）
        QCOMPARE(media_facts::factsFromBytes(wavHeader(1000, 999999, 1000)).durationMs, qint64(1000));
        QCOMPARE(media_facts::factsFromBytes(wavHeader(1000, 0xFFFFFFFFu, 1000)).durationMs, qint64(1000));
    }

    /// MP4 的时长（`mvhd` 的 timescale / duration），两个版本都要认。
    void mp4Duration()
    {
        QCOMPARE(media_facts::factsFromBytes(mp4Header(48000, 960000)).durationMs, qint64(20000));
        QCOMPARE(media_facts::factsFromBytes(mp4Header(48000, 3360000)).durationMs, qint64(70000));
        QCOMPARE(media_facts::factsFromBytes(mp4Header(48000, 960000, true)).durationMs, qint64(20000));
    }

    /// **显示尺寸**：`tkhd` 的 16.16 宽高——这是"这一段画出来多大"，不装载解码器就答得出。
    void mp4DisplaySize()
    {
        const media_facts::Facts facts =
            media_facts::factsFromBytes(mp4Header(48000, 960000, false, 320, 240));
        QCOMPARE(facts.displaySize, QSize(320, 240));
        QCOMPARE(facts.durationMs, qint64(20000)); // 两件事同一次读头都拿得到

        QCOMPARE(media_facts::factsFromBytes(mp4Header(48000, 960000, true, 1920, 1080)).displaySize,
                 QSize(1920, 1080));
        // 只有 mvhd、没有 trak 的文件：时长有、尺寸无效（不该凭空造一个）
        QVERIFY(!media_facts::factsFromBytes(mp4Header(48000, 960000)).displaySize.isValid());
    }

    /// **90/270 度旋转要互换宽高**（手机竖拍那一档）：tkhd 里存的仍是编码时的宽高，
    /// 矩阵负责把它转正。漏了这条，卡片上的缩略图就横过来了——而"横过来"看着像"视频本来就这样"。
    void mp4RotationSwapsTheDisplaySize()
    {
        const auto size = [](int degrees) {
            return media_facts::factsFromBytes(
                       mp4Header(48000, 960000, false, 1920, 1080, degrees))
                .displaySize;
        };
        QCOMPARE(size(0), QSize(1920, 1080));
        QCOMPARE(size(90), QSize(1080, 1920));   // 互换
        QCOMPARE(size(180), QSize(1920, 1080));  // 不互换
        QCOMPARE(size(270), QSize(1080, 1920));  // 互换
    }

    /// 读不出来 / 不像话的输入一律**说不出数**（不是错误，是"量不出来"）：
    /// 调用方据此显示 `--:--` / 回落成 16:9 兜底盒。
    void unreadableInputsReportNothing()
    {
        for (const QByteArray &bytes : {QByteArray(), QByteArrayLiteral("this is not a container"),
                                        QByteArrayLiteral("RIFF"), QByteArrayLiteral("RIFFxxxxWAVE")}) {
            const media_facts::Facts facts = media_facts::factsFromBytes(bytes);
            QCOMPARE(facts.durationMs, qint64(-1));
            QVERIFY(!facts.displaySize.isValid());
        }
        // timescale / duration 为 0：量不出来（而不是"长度 0"）
        QCOMPARE(media_facts::factsFromBytes(mp4Header(0, 960000)).durationMs, qint64(-1));
        QCOMPARE(media_facts::factsFromBytes(mp4Header(48000, 0)).durationMs, qint64(-1));
        // 时长荒唐（超过 24 小时）= 解析错了
        QCOMPARE(media_facts::factsFromBytes(mp4Header(1, 0xFFFFFFFFu)).durationMs, qint64(-1));
        // 尺寸为 0 / 荒唐 = 解析错了
        QVERIFY(!media_facts::factsFromBytes(mp4Header(48000, 960000, false, 0, 0)).displaySize.isValid());
        QVERIFY(!media_facts::factsFromBytes(mp4Header(48000, 960000, false, 40000, 100))
                     .displaySize.isValid());
    }

    /// 文件这一层：真写一份 MP4 头到盘上 → `probeFacts` 读得到；文件不在 → 全无效（不报错）。
    void probesRealFilesAndMissingOnes()
    {
        const QString path = tempPath(QStringLiteral("clip.mp4"));
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(mp4Header(48000, 960000, false, 640, 480));
        file.close();

        const media_facts::Facts facts = media_facts::probeFacts(path);
        QCOMPARE(facts.durationMs, qint64(20000));
        QCOMPARE(facts.displaySize, QSize(640, 480));
        QCOMPARE(media_facts::probeDurationMs(path), qint64(20000));

        const media_facts::Facts missing = media_facts::probeFacts(path + QStringLiteral(".gone"));
        QCOMPARE(missing.durationMs, qint64(-1));
        QVERIFY(!missing.displaySize.isValid());
        QCOMPARE(media_facts::probeDurationMs(QString()), qint64(-1));
        QFile::remove(path);
    }

    /// **`moov` 在末尾也量得出，且不整段读**（架构审查候选 4）：`moov` 在末尾是 mp4 的常态，
    /// 一段几 MB 的录音不能为量一个时长整段读进来。读入量停在**头 + 尾**（与文件大小无关）。
    void measuresTrailingMoovWithoutReadingItAll()
    {
        const QString path = tempPath(QStringLiteral("tail-moov.m4a"));
        // `free` 垫得比"头 64 KB + 尾 64 KB"还大：`moov` 一定落在尾那一段里、头那一段里没有
        const QByteArray bytes = mp4WithTrailingMoov(400 * 1024, 48000, 3360000, 1280, 720);
        qint64 read = -1;
        const media_facts::Facts facts = probeWritten(path, bytes, &read);
        QCOMPARE(facts.durationMs, qint64(70000));
        QCOMPARE(facts.displaySize, QSize(1280, 720));
        QVERIFY(read > 0);
        // **读入量封顶在头 + 尾**，而且远小于整个文件（整段读会是 `bytes.size()`）
        QVERIFY(read <= media_facts::kProbeHeadBytes + media_facts::kProbeTailBytes);
        QVERIFY(read < qint64(bytes.size()));
        QFile::remove(path);
    }

    /// **`moov` 自己比尾窗口还大**（长视频的常态）：尾 64 KB 只看到 `moov` 后半截时，按顶层 box
    /// 跳到 `moov` 开头。这条是"时间线视频角标变回 `--:--`"那个回归的判据——生产缩略图源
    /// （Shell）不给时长，少了这一步就没有第二个来源。
    void measuresLargeTrailingMoovBeyondTheTailWindow()
    {
        const QString path = tempPath(QStringLiteral("large-tail-moov.mp4"));
        const QByteArray bytes =
            mp4WithLargeTrailingMoov(200 * 1024, 48000, 3360000, 3200, 2000);
        QVERIFY(bytes.size() > 400 * 1024);
        qint64 read = -1;
        const media_facts::Facts facts = probeWritten(path, bytes, &read);
        QCOMPARE(facts.durationMs, qint64(70000));
        QCOMPARE(facts.displaySize, QSize(3200, 2000));
        // 仍然是"几个窗口"，不是整段读：头 + 尾 + moov 头一段（+ 顶层 box 的几十字节头）
        QVERIFY(read > 0);
        QVERIFY(read < qint64(3 * media_facts::kProbeHeadBytes) + 4096);
        QVERIFY(read < qint64(bytes.size()));
        QFile::remove(path);
    }

    /// 读入量只与**探针的窗口**有关、与**文件大小**无关（候选 4 的判据）：两段同样"`moov` 在
    /// 末尾"的 mp4，一小一大（差**几十 MB**），读入量一样。
    void bytesReadDoesNotFollowFileSize()
    {
        const QByteArray small = mp4WithTrailingMoov(200 * 1024, 48000, 960000, 640, 480);
        const QByteArray large = mp4WithTrailingMoov(24 * 1024 * 1024, 48000, 960000, 640, 480);
        QVERIFY(large.size() > small.size() + 1024 * 1024);

        qint64 smallRead = -1;
        qint64 largeRead = -1;
        const QString smallPath = tempPath(QStringLiteral("small-tail.m4a"));
        const QString largePath = tempPath(QStringLiteral("large-tail.m4a"));
        const media_facts::Facts smallFacts = probeWritten(smallPath, small, &smallRead);
        const media_facts::Facts largeFacts = probeWritten(largePath, large, &largeRead);
        QCOMPARE(smallFacts.durationMs, qint64(20000));
        QCOMPARE(largeFacts.durationMs, qint64(20000));
        QCOMPARE(smallFacts.displaySize, QSize(640, 480));
        QCOMPARE(largeFacts.displaySize, QSize(640, 480));
        QCOMPARE(smallRead, largeRead); // 文件大了 4 MB，读入量分毫不动
        QVERIFY(largeRead <= media_facts::kProbeHeadBytes + media_facts::kProbeTailBytes);
        QFile::remove(smallPath);
        QFile::remove(largePath);
    }

    /// `moov` 就在头一段里时**不读第二遍**（小文件）：一次把头读到文件尾。
    void readsOnlyOnceWhenMoovIsUpfront()
    {
        const QString path = tempPath(QStringLiteral("upfront-moov.m4a"));
        const QByteArray bytes = mp4Header(48000, 960000, false, 320, 240); // ftyp + moov，几十字节
        qint64 read = -1;
        const media_facts::Facts facts = probeWritten(path, bytes, &read);
        QCOMPARE(facts.durationMs, qint64(20000));
        QCOMPARE(facts.displaySize, QSize(320, 240));
        QCOMPARE(read, qint64(bytes.size())); // 比头一段还小：一次读完，没有第二次
        QFile::remove(path);
    }

    /// 认得的容器名单：MP4 家族 + WAV（其余读不出头，探针据此说明"哪个文件读不出来"）。
    void knownContainers()
    {
        QVERIFY(media_facts::isKnownContainer(QStringLiteral("a.m4a")));
        QVERIFY(media_facts::isKnownContainer(QStringLiteral("C:/x/y/tone.WAV")));
        QVERIFY(media_facts::isKnownContainer(QStringLiteral("clip.mp4")));
        QVERIFY(media_facts::isKnownContainer(QStringLiteral("clip.MOV")));
        QVERIFY(!media_facts::isKnownContainer(QStringLiteral("song.mp3")));
        QVERIFY(!media_facts::isKnownContainer(QStringLiteral("movie.mkv")));
        QVERIFY(!media_facts::isKnownContainer(QStringLiteral("notes.docx")));
    }
};

QTEST_APPLESS_MAIN(MediaFactsTest)
#include "MediaFactsTest.moc"
