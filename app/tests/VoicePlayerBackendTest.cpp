// 语音播放**真后端**（`windows/MediaPlayerBackend`）的测试：这一条真的要开一次解码器。
//
// 为什么非要有它（模型那一层的测试用的是假后端）：假后端验的是"判定"，验不到"这一层真的接得上"——
// 而这一层恰好是**唯一**碰 QtMultimedia 的地方。它要回答的四件事里，任何一件错了都是静默的：
//   - **时长真的量得出来**（票 10 的第三条验收）：量不出来时界面只能显示 `--:--`，
//     而"录了 30 秒放出来是 0:00"看起来像录音坏了；
//   - **定位真的跳**（第二条验收）：`setPosition` 在不支持 seek 的媒体上是空操作，
//     而进度条照样会动（控件层面的假象）；
//   - **暂停/接着放真的生效**（第一条验收）；
//   - **文件不在时有话说**（不是静默无声）。
//
// 音频夹具是**当场生成的 WAV**（正弦波 + 标准头）：不依赖麦克风、不依赖仓库里的音频资源，
// 时长与采样率由测试自己定，于是"量出来的时长对不对"有一个可核对的值。
#include "windows/MediaPlayerBackend.h"

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

#include <cmath>

using namespace jiwei;
using namespace jiwei::media_playback;

namespace
{

/// 写一个 `seconds` 秒的 16 位单声道 WAV（440Hz 正弦）。Qt 的 ffmpeg 后端能直接解它。
QString writeToneWav(const QString &path, int seconds, int sampleRate = 44100)
{
    const int samples = seconds * sampleRate;
    QByteArray pcm;
    pcm.reserve(samples * 2);
    for (int i = 0; i < samples; ++i) {
        const double value = std::sin(2.0 * 3.14159265358979 * 440.0 * double(i) / double(sampleRate));
        const qint16 sample = qint16(value * 12000.0);
        pcm.append(char(sample & 0xFF));
        pcm.append(char((sample >> 8) & 0xFF));
    }

    QByteArray file;
    const auto put32 = [&file](quint32 value) {
        file.append(char(value & 0xFF));
        file.append(char((value >> 8) & 0xFF));
        file.append(char((value >> 16) & 0xFF));
        file.append(char((value >> 24) & 0xFF));
    };
    const auto put16 = [&file](quint16 value) {
        file.append(char(value & 0xFF));
        file.append(char((value >> 8) & 0xFF));
    };
    file.append("RIFF");
    put32(quint32(36 + pcm.size()));
    file.append("WAVEfmt ");
    put32(16);
    put16(1);                                 // PCM
    put16(1);                                 // 单声道
    put32(quint32(sampleRate));
    put32(quint32(sampleRate * 2));           // 字节率
    put16(2);                                 // 块对齐
    put16(16);                                // 位深
    file.append("data");
    put32(quint32(pcm.size()));
    file.append(pcm);

    QFile out(path);
    if (!out.open(QIODevice::WriteOnly)) {
        return QString();
    }
    out.write(file);
    out.close();
    return path;
}

/// 让事件循环跑 `ms` 毫秒（解码器的事件是异步来的：装好了、量出时长、位置在走都要等它）。
void pump(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

/// 找仓库根：同时含 `app/` 与 `rust/` 的那一层（与 `ProbeCatalogTest` 同一套做法）。
///
/// **不写死绝对路径**：这个仓库被搬过一次（README 里记着那次"搬完必须 cargo clean"的教训），
/// 而写死的路径在别人的机器上只会让这条测试静默地跑不到那段 m4a。
QString repositoryRoot()
{
    QStringList starts;
    starts << QDir::currentPath() << QCoreApplication::applicationDirPath();
    for (const QString &start : starts) {
        QDir dir(start);
        while (true) {
            if (dir.exists(QStringLiteral("app/src/windows/MediaPlayerBackend.cpp"))
                && dir.exists(QStringLiteral("rust"))) {
                return dir.absolutePath();
            }
            if (!dir.cdUp()) {
                break;
            }
        }
    }
    return QString();
}

/// 等某个条件成立（最多 `timeoutMs`），成立返回 true。
template <typename Predicate>
bool waitFor(Predicate done, int timeoutMs = 4000)
{
    const int step = 50;
    for (int waited = 0; waited <= timeoutMs; waited += step) {
        if (done()) {
            return true;
        }
        pump(step);
    }
    return done();
}

} // namespace

class VoicePlayerBackendTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QVERIFY2(m_dir.isValid(), "临时目录建不出来");
        m_tone = writeToneWav(m_dir.filePath(QStringLiteral("tone.wav")), 3);
        QVERIFY(!m_tone.isEmpty());
        // 探针夹具（真机上那条验收用的 m4a）也在时**顺带**跑一遍：录音落下来的正是它，
        // 而"这一条真的放得出来"是票 10 的前提；不在就只跑 WAV（不因为这个夹具缺席而失败）。
        const QString root = repositoryRoot();
        if (root.isEmpty()) {
            return; // 打包环境里没有源码树：下面那条靠 QSKIP 跳过
        }
        const QDir probeDir(root + QStringLiteral("/build/tmp-voice-attach/积微/recordings"));
        const QStringList probeFiles =
            probeDir.entryList(QStringList{QStringLiteral("*.m4a")}, QDir::Files);
        if (!probeFiles.isEmpty()) {
            m_m4a = probeDir.filePath(probeFiles.first());
        }
    }

    /// 装上一条语音：时长真的量得出来，状态从"装上了"走到"在放"。
    void loadingReportsDurationAndPlaybackState()
    {
        MediaPlayerBackend backend;
        QString id;
        qint64 duration = -1;
        QList<MediaPlaybackState> states;
        backend.onState = [&](const QString &, MediaPlaybackState state) { states << state; };
        backend.onDuration = [&](const QString &voice, qint64 ms) {
            id = voice;
            duration = ms;
        };
        backend.onPosition = [](const QString &, qint64) {};

        backend.load(QStringLiteral("a"), m_tone);
        QVERIFY(waitFor([&]() { return duration > 0; }));
        QCOMPARE(id, QStringLiteral("a"));
        // 3 秒的 WAV：量出来该在 3000ms 上下（容器给的是毫秒整数，容一点偏差）
        QVERIFY2(duration > 2500 && duration < 3500,
                 qPrintable(QStringLiteral("时长量出来是 %1 ms").arg(duration)));
        QVERIFY(states.contains(MediaPlaybackState::Ready));

        backend.play();
        QVERIFY(waitFor([&]() { return backend.isPlaying(); }));
        QVERIFY(waitFor([&]() { return states.contains(MediaPlaybackState::Playing); }));

        // 位置在走（真的在解码：`positionChanged` 是解码器给的，不是我们掐的表）
        qint64 position = 0;
        backend.onPosition = [&](const QString &, qint64 ms) { position = ms; };
        QVERIFY(waitFor([&]() { return position > 0; }, 3000));

        backend.pause();
        QVERIFY(waitFor([&]() { return !backend.isPlaying(); }));
        backend.stop();
    }

    /// 定位真的跳（票 10 第二条验收）：暂停时定位之后位置就在那儿（不是"控件动了、播放器没动"）。
    void seekMovesThePlayerForReal()
    {
        MediaPlayerBackend backend;
        qint64 duration = -1;
        backend.onDuration = [&](const QString &, qint64 ms) { duration = ms; };
        backend.onPosition = [](const QString &, qint64) {};
        backend.load(QStringLiteral("a"), m_tone);
        QVERIFY(waitFor([&]() { return duration > 0; }));

        backend.seek(2000);
        QVERIFY(waitFor([&]() { return backend.position() >= 1500; }));
        QVERIFY2(backend.position() <= 3000,
                 qPrintable(QStringLiteral("定位之后位置是 %1 ms").arg(backend.position())));
        backend.stop();
    }

    /// **换条续播**：`load()` 之后立刻 seek（这时 source 往往还在 loading）也要真的落下去。
    /// 模型切回上一条时正是这一拍——没有挂起，`setPosition()` 会被丢掉、从头开始。
    void seekRightAfterLoadLandsWhenTheMediaIsReady()
    {
        MediaPlayerBackend backend;
        qint64 duration = -1;
        backend.onDuration = [&](const QString &, qint64 ms) { duration = ms; };
        backend.onPosition = [](const QString &, qint64) {};

        backend.load(QStringLiteral("a"), m_tone);
        backend.seek(2000); // 不等 LoadedMedia：模拟模型"换条后立刻回到上次位置"
        QVERIFY(waitFor([&]() { return duration > 0; }));
        QVERIFY(waitFor([&]() { return backend.position() >= 1500; }));
        QVERIFY2(backend.position() <= 3000,
                 qPrintable(QStringLiteral("续播定位之后位置是 %1 ms").arg(backend.position())));
        backend.stop();
    }

    /// 换条续播（真解码器那一侧）：A 放到一半 → 切 B → 切回 A，A 从刚才的位置继续。
    /// 模型层已由假后端钉住"记了续播点"，这一条验它真的落到了 `QMediaPlayer` 上。
    void switchingBackResumesAtTheRememberedPosition()
    {
        const QString a = writeToneWav(m_dir.filePath(QStringLiteral("a.wav")), 6);
        const QString b = writeToneWav(m_dir.filePath(QStringLiteral("b.wav")), 6);
        QVERIFY(!a.isEmpty() && !b.isEmpty());

        media_playback::MediaPlayback playback;
        playback.setBackend(std::unique_ptr<media_playback::MediaBackend>(
            new MediaPlayerBackend));
        media_playback::MediaPlaybackOwner owner;

        playback.toggle(&owner, a, a, MediaKind::Audio);
        QVERIFY(waitFor([&]() {
            return playback.duration() > 0 && playback.position() > 900;
        }, 6000));
        const qint64 leftAt = playback.position();
        QCOMPARE(playback.state(), media_playback::MediaPlaybackState::Playing);
        QVERIFY2(playback.rememberedPosition(a) > 0,
                 qPrintable(QStringLiteral("播放中记下的续播点 %1")
                                .arg(playback.rememberedPosition(a))));

        playback.toggle(&owner, b, b, MediaKind::Audio);
        QVERIFY2(playback.rememberedPosition(a) >= leftAt - 300,
                 qPrintable(QStringLiteral("记下的续播点 %1（离开时 %2）")
                                .arg(playback.rememberedPosition(a))
                                .arg(leftAt)));
        QVERIFY(waitFor([&]() { return playback.duration() > 0; }, 6000));
        playback.toggle(&owner, a, a, MediaKind::Audio);
        QCOMPARE(playback.currentId(), a);
        // 切回来这一拍界面上就该是离开时的位置（不被加载期的 0 打回去）。
        QVERIFY2(playback.position() >= leftAt - 300,
                 qPrintable(QStringLiteral("续播位置 %1，离开时 %2")
                                .arg(playback.position())
                                .arg(leftAt)));
        QVERIFY2(waitFor([&]() { return playback.position() > leftAt; }, 4000),
                 "切回来之后没有从续播点继续播放");
        playback.stop();
    }

    /// 文件不在：**有话说**（那一句话由模型收进 `error()`，界面与探针读的是同一份），
    /// 而且不许崩、不许一直停在"装上了"。
    void missingFileReportsAnError()
    {
        MediaPlayerBackend backend;
        QString error;
        backend.onError = [&](const QString &, const QString &message) { error = message; };
        backend.onPosition = [](const QString &, qint64) {};
        backend.load(QStringLiteral("a"), m_dir.filePath(QStringLiteral("nope.m4a")));
        QVERIFY(!error.isEmpty());
        QVERIFY(!backend.isPlaying());
    }

    /// 录音落下来的那一段（m4a/AAC）**真的放得出来**——这是票 10 的前提：录完放不了的话
    /// 内联播放条画得再对也没有意义。夹具来自 `build/tmp-voice-attach`（`--debug-voice-recording`
    /// 与端到端脚本产出的那一份），不在时这条跳过。
    void recordedM4aIsPlayable()
    {
        if (m_m4a.isEmpty()) {
            QSKIP("没有录音夹具（先跑 build/tools/test-voice-recording.py）");
        }
        MediaPlayerBackend backend;
        qint64 duration = -1;
        QString error;
        backend.onDuration = [&](const QString &, qint64 ms) { duration = ms; };
        backend.onError = [&](const QString &, const QString &message) { error = message; };
        backend.onPosition = [](const QString &, qint64) {};
        backend.load(QStringLiteral("a"), m_m4a);
        QVERIFY2(waitFor([&]() { return duration > 0 || !error.isEmpty(); }),
                 "既没量出时长也没报错");
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QVERIFY(duration > 0);
        backend.stop();
    }

private:
    QTemporaryDir m_dir;
    QString m_tone;
    QString m_m4a;
};

QTEST_MAIN(VoicePlayerBackendTest)
#include "VoicePlayerBackendTest.moc"
