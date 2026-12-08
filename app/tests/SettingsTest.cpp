// 设置这条缝的单元测试：读快照、单字段合并写、以及两个文本字段的编解码。
//
// 这一层此前**完全测不到**：`Settings.cpp` 只编进 WIN32 可执行目标（测试链接不到），
// 路径写死成 `%APPDATA%/积微/settings.json`（只能靠"进程级改 APPDATA"做端到端）。
// 现在 `Settings::setFilePathProvider()` 可以把位置指到临时目录，于是这条缝第一次
// 可以直接断言——本文件就是那个"第一次"。
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QTemporaryDir>
#include <QtTest>

#include "data/Settings.h"
#include "data/SettingsText.h"
#include "data/SoundSources.h"
#include "appcontext.h"

using namespace jiwei;
namespace
{
QString settingsPathIn(const QTemporaryDir &dir)
{
    return dir.path() + QStringLiteral("/settings.json");
}

QJsonObject readJson(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QJsonDocument::fromJson(file.readAll()).object();
}

void writeJson(const QString &path, const QJsonObject &object)
{
    QFile file(path);
    QVERIFY2(file.open(QIODevice::WriteOnly | QIODevice::Truncate), qPrintable(path));
    file.write(QJsonDocument(object).toJson(QJsonDocument::Indented));
    file.close();
}

// "文件在不在"这个磁盘事实的两个替身：多数用例只关心口径，不关心磁盘。
bool nothingExists(const QString &) { return false; }
bool everythingExists(const QString &) { return true; }

/// 建一个"文件都在"的声音来源（默认计时槽预设 = 音效一）。
/// 测试与调用方走**同一道缝**：`data/SoundSources` 的 interface（ADR-0025）。
SoundSources soundsWith(const QString &text, const QString &presetName = QStringLiteral("音效一"))
{
    return SoundSources::fromText(text, presetName, everythingExists);
}
} // namespace

class SettingsTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        m_dir = new QTemporaryDir;
        QVERIFY(m_dir->isValid());
        Settings::setFilePathProvider([this]() { return settingsPathIn(*m_dir); });
    }

    void cleanupTestCase()
    {
        Settings::setFilePathProvider(nullptr); // 恢复默认位置
        delete m_dir;
        m_dir = nullptr;
    }

    void init()
    {
        // 上一条用例可能留下挂起的预览：先丢掉，免得它在本条用例的第一次提交里跟着落盘。
        Settings::instance().discardPendingWrites();
        QFile::remove(settingsPathIn(*m_dir));
        Settings::instance().reload();
        Settings::instance().current(); // 预先装配一次快照：各用例的"没写文件时读到什么"才有基准
    }

    // ---- 读：默认值与外部改动 ----

    void revisionChangesOnlyWhenTheSnapshotIsRebuilt()
    {
        Settings &settings = Settings::instance();
        settings.current();
        const quint64 base = settings.revision();
        settings.current(); // 同一份快照：修订号不动（设置页据此跳过重写控件）
        QCOMPARE(settings.revision(), base);

        QJsonObject object;
        object[QStringLiteral("WorkDuration")] = 31;
        writeJson(settingsPathIn(*m_dir), object);
        settings.reload();
        const AppSettings &fresh = settings.current();
        QCOMPARE(fresh.workDuration, 31);
        const quint64 afterReload = settings.revision();
        QVERIFY(afterReload > base);

        QVERIFY(settings.setBreakDuration(9));
        settings.current();
        QVERIFY(settings.revision() > afterReload);
    }

    void missingFileFallsBackToDefaults()
    {
        const AppSettings &settings = Settings::instance().current();
        QCOMPARE(settings.workDuration, 25);
        QCOMPARE(settings.breakDuration, 5);
        QCOMPARE(settings.notificationSoundEnabled, true);
        QCOMPARE(settings.notificationSoundVolume, 80);
        QVERIFY(!settings.themeIsDark);
        // 应用生命周期的新字段（ADR-0142–0146）
        QCOMPARE(settings.closeBehavior, CloseBehavior::Tray);
        QCOMPARE(settings.autostartEnabled, false);
        QCOMPARE(settings.trayHintShown, false);
        QCOMPARE(settings.autoCheckUpdates, true);
        QCOMPARE(settings.lastUpdateAttemptAt, qint64(0));
        QCOMPARE(settings.lastUpdateSuccessAt, qint64(0));
        QCOMPARE(Settings::instance().skippedUpdateVersion(), QString());
        QCOMPARE(Settings::instance().asrModelId(), QString());
    }

    void oldFileWithoutLifecycleFieldsUsesDefaults()
    {
        QJsonObject object;
        object[QStringLiteral("WorkDuration")] = 30;
        writeJson(settingsPathIn(*m_dir), object);
        Settings::instance().reload();
        const AppSettings &settings = Settings::instance().current();
        QCOMPARE(settings.workDuration, 30);
        QCOMPARE(settings.closeBehavior, CloseBehavior::Tray);
        QCOMPARE(settings.autoCheckUpdates, true);
    }

    void unknownCloseBehaviorFallsBackToTray()
    {
        QJsonObject object;
        object[QStringLiteral("WorkDuration")] = 31;
        object[QStringLiteral("CloseBehavior")] = 7; // 数字：宽松反序列化应回落 Tray
        writeJson(settingsPathIn(*m_dir), object);
        Settings::instance().reload();
        const AppSettings &settings = Settings::instance().current();
        QCOMPARE(settings.workDuration, 31); // 整份设置没有回落
        QCOMPARE(settings.closeBehavior, CloseBehavior::Tray);
    }

    void lifecycleFieldsRoundTripAndDoNotOverwriteOthers()
    {
        Settings &settings = Settings::instance();
        QVERIFY(settings.setWorkDuration(50));
        QVERIFY(settings.setCloseBehavior(CloseBehavior::Exit));
        QVERIFY(settings.setAutostartEnabled(true));
        QVERIFY(settings.setTrayHintShown(true));
        QVERIFY(settings.setAutoCheckUpdates(false));
        QVERIFY(settings.setLastUpdateAttemptAt(1'700'000'000));
        QVERIFY(settings.setLastUpdateSuccessAt(-5)); // clamp 到 0
        QVERIFY(settings.setSkippedUpdateVersion(QStringLiteral("0.2.0")));
        QVERIFY(settings.setAsrModelId(QStringLiteral("qwen3-asr-0.6b-int8-2026-03-25")));

        const AppSettings &current = settings.current();
        QCOMPARE(current.closeBehavior, CloseBehavior::Exit);
        QCOMPARE(current.autostartEnabled, true);
        QCOMPARE(current.trayHintShown, true);
        QCOMPARE(current.autoCheckUpdates, false);
        QCOMPARE(current.lastUpdateAttemptAt, qint64(1'700'000'000));
        QCOMPARE(current.lastUpdateSuccessAt, qint64(0));
        QCOMPARE(settings.skippedUpdateVersion(), QStringLiteral("0.2.0"));
        QCOMPARE(settings.asrModelId(), QStringLiteral("qwen3-asr-0.6b-int8-2026-03-25"));

        const QJsonObject after = readJson(settingsPathIn(*m_dir));
        QCOMPARE(after.value(QStringLiteral("WorkDuration")).toInt(), 50);
        QCOMPARE(after.value(QStringLiteral("CloseBehavior")).toString(), QStringLiteral("Exit"));
        QCOMPARE(after.value(QStringLiteral("SkippedUpdateVersion")).toString(),
                 QStringLiteral("0.2.0"));
        QCOMPARE(after.value(QStringLiteral("AsrModelId")).toString(),
                 QStringLiteral("qwen3-asr-0.6b-int8-2026-03-25"));

        // 空串 = 清空跳过版本 / 回到模型目录默认项
        QVERIFY(settings.setSkippedUpdateVersion(QString()));
        QCOMPARE(settings.skippedUpdateVersion(), QString());
        QVERIFY(settings.setAsrModelId(QString()));
        QCOMPARE(settings.asrModelId(), QString());
    }

    void eachLifecycleSetterWritesOnce()
    {
        Settings &settings = Settings::instance();
        const qint64 before = settings.writeCount();
        QVERIFY(settings.setCloseBehavior(CloseBehavior::Exit));
        QVERIFY(settings.setAutostartEnabled(true));
        QVERIFY(settings.setTrayHintShown(true));
        QVERIFY(settings.setAutoCheckUpdates(false));
        QVERIFY(settings.setLastUpdateAttemptAt(123));
        QVERIFY(settings.setLastUpdateSuccessAt(456));
        QVERIFY(settings.setSkippedUpdateVersion(QStringLiteral("9.9.9")));
        QVERIFY(settings.setAsrModelId(QStringLiteral("qwen3-asr-0.6b-int8-2026-03-25")));
        QCOMPARE(settings.writeCount(), before + 8);
    }

    void reloadPicksUpExternalWrite()
    {
        // 外部写入者（早期实现 / 另一个实例）直接改文件，然后让读侧丢快照
        QJsonObject object;
        object[QStringLiteral("WorkDuration")] = 42;
        object[QStringLiteral("Theme")] = QStringLiteral("Dark");
        writeJson(settingsPathIn(*m_dir), object);

        Settings::instance().reload();
        const AppSettings &settings = Settings::instance().current();
        QCOMPARE(settings.workDuration, 42);
        QCOMPARE(settings.themeIsDark, true);
    }

    void snapshotIsCachedUntilReload()
    {
        // 写完不 reload：读到的仍是手上那份快照（这正是"当前调用点不再各自整读文件"的机制，
        // 也是为什么监视器是失效的唯一触发器）
        QJsonObject object;
        object[QStringLiteral("WorkDuration")] = 33;
        writeJson(settingsPathIn(*m_dir), object);

        QCOMPARE(Settings::instance().current().workDuration, 25); // 还没 reload
        Settings::instance().reload();
        QCOMPARE(Settings::instance().current().workDuration, 33);
    }

    // ---- 写：单字段合并写（不覆盖别人写的字段）----

    void singleFieldWriteKeepsOtherFields()
    {
        // 先让"别人"写一个字段
        QJsonObject object;
        object[QStringLiteral("WorkDuration")] = 50;
        object[QStringLiteral("BreakDuration")] = 7;
        writeJson(settingsPathIn(*m_dir), object);
        Settings::instance().reload();

        // 本进程只改一个字段
        QVERIFY(Settings::instance().setLongBreakDuration(30));

        const QJsonObject after = readJson(settingsPathIn(*m_dir));
        QCOMPARE(after.value(QStringLiteral("LongBreakDuration")).toInt(), 30);
        QCOMPARE(after.value(QStringLiteral("WorkDuration")).toInt(), 50);  // 没被回退
        QCOMPARE(after.value(QStringLiteral("BreakDuration")).toInt(), 7);  // 同上
        // 读侧立刻能看到新值（写成功后就地重装配）
        QCOMPARE(Settings::instance().current().longBreakDuration, 30);
    }

    void countdownDefaultsAreWrittenTogether()
    {
        QVERIFY(Settings::instance().setCountdownDefaults(1, 2, 3, 4));
        const AppSettings &settings = Settings::instance().current();
        QCOMPARE(settings.countdownDefaultDays, 1);
        QCOMPARE(settings.countdownDefaultHours, 2);
        QCOMPARE(settings.countdownDefaultMinutes, 3);
        QCOMPARE(settings.countdownDefaultSeconds, 4);

        const QJsonObject after = readJson(settingsPathIn(*m_dir));
        QCOMPARE(after.value(QStringLiteral("CountdownDefaultMinutes")).toInt(), 3);
    }

    /// 设置页的一组输入框只提交用户真正改过的那几格：另一个实例刚改过的同组字段
    /// 不能被屏幕上的旧值覆盖。一次提交仍只写一次文件（ADR-0019）。
    void durationsMaskedWritesOnlyTheDirtyFields()
    {
        QJsonObject object;
        object[QStringLiteral("WorkDuration")] = 50;
        object[QStringLiteral("BreakDuration")] = 7;
        writeJson(settingsPathIn(*m_dir), object);
        Settings::instance().reload();

        const qint64 before = Settings::instance().writeCount();
        // 只改休息（bit1）。专注保持磁盘上的 50，不写回屏幕旧值。
        QVERIFY(Settings::instance().setDurationsMasked(25, 8, 15, 4, 0x2u));
        QCOMPARE(Settings::instance().writeCount(), before + 1);

        const QJsonObject after = readJson(settingsPathIn(*m_dir));
        QCOMPARE(after.value(QStringLiteral("WorkDuration")).toInt(), 50);
        QCOMPARE(after.value(QStringLiteral("BreakDuration")).toInt(), 8);
        QCOMPARE(Settings::instance().current().workDuration, 50);
        QCOMPARE(Settings::instance().current().breakDuration, 8);
    }

    void countdownMaskedWritesOnlyTheDirtyFields()
    {
        QJsonObject object;
        object[QStringLiteral("CountdownDefaultDays")] = 2;
        object[QStringLiteral("CountdownDefaultHours")] = 3;
        writeJson(settingsPathIn(*m_dir), object);
        Settings::instance().reload();

        QVERIFY(Settings::instance().setCountdownDefaultsMasked(9, 9, 30, 0, 0x4u));
        const QJsonObject after = readJson(settingsPathIn(*m_dir));
        QCOMPARE(after.value(QStringLiteral("CountdownDefaultDays")).toInt(), 2);
        QCOMPARE(after.value(QStringLiteral("CountdownDefaultHours")).toInt(), 3);
        QCOMPARE(after.value(QStringLiteral("CountdownDefaultMinutes")).toInt(), 30);
        QCOMPARE(after.value(QStringLiteral("CountdownDefaultSeconds")).toInt(), 0);
    }

    void soundsMaskedWritesOnlyTheDirtyFields()
    {
        QVERIFY(Settings::instance().setSounds(true, 42, QStringLiteral("音效二")));
        const qint64 before = Settings::instance().writeCount();
        // 只改音量（bit1）；开关与预设名保持磁盘上的值。
        QVERIFY(Settings::instance().setSoundsMasked(false, 55, QStringLiteral("音效三"), 0x2u));
        QCOMPARE(Settings::instance().writeCount(), before + 1);
        QCOMPARE(Settings::instance().current().notificationSoundEnabled, true);
        QCOMPARE(Settings::instance().current().notificationSoundVolume, 55);
        QCOMPARE(Settings::instance().notificationSoundName(), QStringLiteral("音效二"));
    }

    void whiteNoiseMaskedWritesOnlyTheDirtyFields()
    {
        QVERIFY(Settings::instance().setWhiteNoise(true, QStringLiteral("雨声,true,70")));
        const qint64 before = Settings::instance().writeCount();
        // 只改启用（bit0）；states 文本保持磁盘上的值。
        QVERIFY(Settings::instance().setWhiteNoiseMasked(false, QStringLiteral("别的,true,10"), 0x1u));
        QCOMPARE(Settings::instance().writeCount(), before + 1);
        QCOMPARE(Settings::instance().current().whiteNoiseEnabled, false);
        QCOMPARE(Settings::instance().whiteNoiseStatesText(), QStringLiteral("雨声,true,70"));
    }

    void widgetMaskedWritesOnlyTheDirtyFields()
    {
        QVERIFY(Settings::instance().setWidget(true, true, false));
        const qint64 before = Settings::instance().writeCount();
        // 只改置顶（bit2）；启用与最小化自动显示保持原值。
        QVERIFY(Settings::instance().setWidgetMasked(false, false, true, 0x4u));
        QCOMPARE(Settings::instance().writeCount(), before + 1);
        const AppSettings &settings = Settings::instance().current();
        QCOMPARE(settings.widgetWindowEnabled, true);
        QCOMPARE(settings.autoShowWidgetOnMinimize, true);
        QCOMPARE(settings.widgetWindowTopmost, true);
    }

    void writtenSettingsSurviveReopen()
    {
        QVERIFY(Settings::instance().setWorkDuration(45));
        QVERIFY(Settings::instance().setWidget(false, false, true));

        // 模拟"另一个进程重新打开"：丢句柄与快照
        Settings::instance().reload();
        const AppSettings &settings = Settings::instance().current();
        QCOMPARE(settings.workDuration, 45);
        QCOMPARE(settings.widgetWindowEnabled, false);
        QCOMPARE(settings.autoShowWidgetOnMinimize, false);
        QCOMPARE(settings.widgetWindowTopmost, true);
    }

    // ---- 写：预览 / 提交（一次拖动只落盘一次，ADR-0085）----

    /// 拖一次音量滑杆 = 最多约 100 个 `valueChanged`。它们只该产生**一次** settings.json
    /// 写入，且最后一格的值才是落盘值。改前每格一次 `setSounds`（读盘 + 解析 + 写整份 +
    /// reload + 通知），这里用 `writeCount()` 把次数变成可断言的数字。
    void draggingTheVolumeSliderWritesOnce()
    {
        Settings &settings = Settings::instance();
        const qint64 before = settings.writeCount();

        for (int volume = 1; volume <= 100; ++volume) {
            settings.previewSounds(true, volume, QStringLiteral("音效一"));
        }
        QCOMPARE(settings.writeCount(), before); // 拖动中一个字节都不写
        QVERIFY2(!QFile::exists(settingsPathIn(*m_dir)), "预览不该创建/改写 settings.json");

        QVERIFY(settings.commitSounds()); // 停手那一刻：整串改动合并成一次写
        QCOMPARE(settings.writeCount(), before + 1);
        QCOMPARE(settings.current().notificationSoundVolume, 100);

        // 没有新的挂起值 → 再提交也不写（不是"每拍都写一次空文件"）
        QVERIFY(settings.commitSounds());
        QCOMPARE(settings.writeCount(), before + 1);
    }

    /// 白噪音同理：10 个滑杆各动几格只提交一次，落盘的是**整份** states 文本。
    void draggingAWhiteNoiseSliderWritesOnce()
    {
        Settings &settings = Settings::instance();
        const qint64 before = settings.writeCount();

        for (int step = 0; step < 100; ++step) {
            const int index = step % 10;
            QStringList lines;
            for (int i = 0; i < 10; ++i) {
                lines << QStringLiteral("噪声%1,true,%2")
                             .arg(i)
                             .arg(i == index ? step : 50);
            }
            settings.previewWhiteNoise(true, lines.join(QLatin1Char('\n')));
        }
        QCOMPARE(settings.writeCount(), before);

        QVERIFY(settings.commitWhiteNoise());
        QCOMPARE(settings.writeCount(), before + 1);
        settings.reload();
        const QString persisted = settings.whiteNoiseStatesText();
        QVERIFY2(persisted.contains(QStringLiteral("噪声0,true,50")), qPrintable(persisted));
        QVERIFY2(persisted.contains(QStringLiteral("噪声9,true,99")), qPrintable(persisted));
    }

    /// 两类挂起值各算一次写（一次拖动只碰其中一类；`commitPendingWrites` 是退出前的兜底）。
    void committingBothKindsWritesOneFilePerKind()
    {
        Settings &settings = Settings::instance();
        const qint64 before = settings.writeCount();
        settings.previewSounds(true, 40, QStringLiteral("音效二"));
        settings.previewWhiteNoise(true, QStringLiteral("雨声,true,60"));
        QVERIFY(settings.commitPendingWrites());
        QCOMPARE(settings.writeCount(), before + 2);
    }

    void writeResultIsReportedByReturnValue()
    {
        // 写入成功时返回 true（调用点据此决定要不要提示用户）。
        //
        // **反例（写失败）故意没有断言在这层**：造一次可靠的写失败需要不可写目录/被占用的文件，
        // 而"路径不存在"在核心那里会自动建目录（实测：写 `no-such-dir/settings.json` 仍然返回成功），
        // 环境相关的伪造会变成一个不稳定的测试。失败路径由"返回值是可判定的"这一契约 +
        // `reportSaveResult`（设置页）与 `reportMutation`（目标页）的调用点保证。
        QVERIFY(Settings::instance().setWorkDuration(11));
        QCOMPARE(Settings::instance().current().workDuration, 11);

        // 写完立刻重开也读得到（落盘了，不是只改了内存）
        Settings::instance().reload();
        QCOMPARE(Settings::instance().current().workDuration, 11);
    }

    // ---- 两个文本字段的编解码（此前在两个模块里各写一份）----

    void whiteNoiseStatesRoundTrip()
    {
        const QStringList lines = {QStringLiteral("雨声,true,70"),
                                   QStringLiteral("篝火,false,30"),
                                   QStringLiteral("风,true,0")};
        const QVector<WhiteNoiseState> states =
            parseWhiteNoiseStates(lines.join(QLatin1Char('\n')));
        QCOMPARE(states.size(), 3);
        QCOMPARE(states.at(0).name, QStringLiteral("雨声"));
        QCOMPARE(states.at(0).enabled, true);
        QCOMPARE(states.at(0).volume, 70);
        QCOMPARE(states.at(1).enabled, false);

        // 拼回去应当逐字等值（顺序与内容都不变）
        QCOMPARE(whiteNoiseStatesToText(states), lines.join(QLatin1Char('\n')));
    }

    void whiteNoiseStatesTolerance()
    {
        // 段数不足的行忽略；启用的字面量只认 true；音量解析失败当 0；空行忽略
        const QVector<WhiteNoiseState> states = parseWhiteNoiseStates(
            QStringLiteral("只有名字\n雨声,TRUE,70\n\n篝火,true,abc"));
        QCOMPARE(states.size(), 2);
        QCOMPARE(states.at(0).name, QStringLiteral("雨声"));
        QCOMPARE(states.at(0).enabled, false); // "TRUE" 不是字面量 true（与旧实现一致）
        QCOMPARE(states.at(1).volume, 0);      // "abc" 解析失败当 0（与旧实现一致）

        // 查不到的名字给默认音量；拼接时夹到 0..100
        QCOMPARE(whiteNoiseStateFor(states, QStringLiteral("没有这个")).volume, 50);
        QCOMPARE(whiteNoiseStatesToText({WhiteNoiseState{QStringLiteral("x"), true, 500}}),
                 QStringLiteral("x,true,100"));
        // 名字为空的项不落盘
        QCOMPARE(whiteNoiseStatesToText({WhiteNoiseState{QString(), true, 10}}), QString());
    }

    void notificationSoundNamesHaveAFallback()
    {
        const QStringList names = notificationSoundNames();
        // **只有三条**（ADR-0019）：`音效四` 降级成完成槽的内置默认音，不再是可选项，
        // 界面上也没有这个按钮（ADR-0021）。
        // 它仍在 `factorySoundFile()` 那张表里（原来住在 AudioService，ADR-0024 把它搬进了纯层）
        // ——"删一个预设"不等于"删一个音"。
        QCOMPARE(names.size(), 3);
        QCOMPARE(defaultNotificationSoundName(), names.first());
        QVERIFY(!names.contains(QStringLiteral("音效四")));
        QCOMPARE(builtInSoundName(SoundSlot::Complete), QStringLiteral("音效四"));
    }

    // ---- 提示音状态槽（ADR-0019 / ADR-0021）----

    void soundsAreWrittenTogetherAndReadBack()
    {
        // 一次写全：开关 + 音量 + 计时槽预设名（ADR-0019）
        QVERIFY(Settings::instance().setSounds(false, 42, QStringLiteral("音效二")));
        const AppSettings snapshot = Settings::instance().current(); // 拷贝：快照可能被后续调用重装
        QCOMPARE(snapshot.notificationSoundEnabled, false);
        QCOMPARE(snapshot.notificationSoundVolume, 42);
        QCOMPARE(Settings::instance().notificationSoundName(), QStringLiteral("音效二"));

        // 文件里真的落了盘（重开句柄仍读得到）
        Settings::instance().reload();
        QCOMPARE(Settings::instance().notificationSoundName(), QStringLiteral("音效二"));
    }

    /// `SoundSources` 是**用户手写、程序只读**的字段（ADR-0021 / ADR-0022）：写提示音设置
    /// （开关/音量/预设名）一个字节都不该碰它。这条曾经是真缺陷的来源——界面持有工作副本并
    /// 整份回写，手写的内容会被一次无关的保存抹掉。
    void savingSoundsNeverTouchesHandWrittenSoundSources()
    {
        // 数组形状（ADR-0022）：完成静音、失败用自己拷进去的文件
        const QJsonArray handWritten = {QStringLiteral("complete,none"),
                                        QStringLiteral("fail,my-bell.mp3")};
        QJsonObject object = readJson(settingsPathIn(*m_dir));
        object.insert(QStringLiteral("SoundSources"), handWritten);
        writeJson(settingsPathIn(*m_dir), object);
        Settings::instance().reload();
        // FFI 那一侧交过来的是 '\n' 连接的文本形状
        QCOMPARE(Settings::instance().soundSourcesText(),
                 QStringLiteral("complete,none\nfail,my-bell.mp3"));

        // 改音量与预设名（最近一次改动就是它）
        QVERIFY(Settings::instance().setSounds(true, 66, QStringLiteral("音效三")));

        Settings::instance().reload();
        QCOMPARE(Settings::instance().soundSourcesText(),
                 QStringLiteral("complete,none\nfail,my-bell.mp3"));
        // 磁盘上也原样（不是只在读句柄的内存里保住了）
        QCOMPARE(readJson(settingsPathIn(*m_dir)).value(QStringLiteral("SoundSources")).toArray(),
                 handWritten);
    }

    /// 初始状态（Rust 那边 `AppSettings::default()`）经 C++ 解析后，必须与"全用内置默认音"
    /// **完全一样**：生成出来的默认值只是把默认写出来，不能改变行为——否则"代码里的默认"与
    /// "文件里的默认"就有了两个答案。
    ///
    /// 这里**比的是实际会响的文件**，不是"响不响"：先前只比 `isSilent()`，于是把种子里的
    /// `complete,achievement.aac` 改成 `complete,achievement_s.aac`（错的音）也照样绿——
    /// 一条看起来在防守、实际防不住的测试（架构复盘候选 4）。
    void seededDefaultsSoundLikeTheBuiltInDefaults()
    {
        QTemporaryDir fresh; // 没有 settings.json → 读到的是 AppSettings::default()
        QVERIFY(fresh.isValid());
        Settings::setFilePathProvider([&fresh]() { return settingsPathIn(fresh); });
        const QString seeded = Settings::instance().soundSourcesText();
        Settings::setFilePathProvider([this]() { return settingsPathIn(*m_dir); }); // 立刻换回来

        QVERIFY2(!seeded.isEmpty(), "初始状态应当已展开，不再是空的");
        // 两个"文件都在"的世界里逐槽比对最终文件名：种子必须与"全用内置默认音"逐字相同
        for (SoundSlot slot : allSoundSlots()) {
            QCOMPARE(SoundSources::fromText(seeded, QStringLiteral("音效一"), everythingExists)
                         .target(slot)
                         .fileName,
                     SoundSources::fromText(QString(), QStringLiteral("音效一"), everythingExists)
                         .target(slot)
                         .fileName);
        }
        // 完成槽那一条明确写出来（它是唯一有声的状态槽：内置默认音＝音效四）
        QCOMPARE(SoundSources::fromText(seeded, QStringLiteral("音效一"), everythingExists)
                     .target(SoundSlot::Complete)
                     .fileName,
                 QStringLiteral("achievement.aac"));
        QVERIFY(SoundSources::fromText(seeded, QStringLiteral("音效一"), everythingExists)
                    .target(SoundSlot::Fail)
                    .isSilent());
        // 计时槽：种子把三个预设都指到了各自的出厂文件，所以解析结果必须与出厂文件一致
        for (const QString &preset : notificationSoundNames()) {
            QCOMPARE(SoundSources::fromText(seeded, preset, everythingExists)
                         .target(SoundSlot::Timer)
                         .fileName,
                     factorySoundFile(preset));
        }
    }

    /// **首次运行**：没有 settings.json 时，`normalize()` 把默认值写出来——"第一次打开程序、
    /// 什么都不改"之后文件里就有一份完整默认值，后续启动只是加载它（ADR-0027）。
    void normalizeWritesTheDefaultsWhenTheFileIsMissing()
    {
        QTemporaryDir fresh;
        QVERIFY(fresh.isValid());
        const QString path = settingsPathIn(fresh);
        QVERIFY2(!QFile::exists(path), "前提：文件不存在");

        Settings::setFilePathProvider([&fresh]() { return settingsPathIn(fresh); });
        const bool ok = Settings::instance().normalize();
        Settings::setFilePathProvider([this]() { return settingsPathIn(*m_dir); }); // 立刻换回来

        QVERIFY(ok);
        QVERIFY2(QFile::exists(path), "首次运行应当把默认值写出来");
        const QJsonObject written = readJson(path);
        QVERIFY(written.contains(QStringLiteral("Theme")));
        QCOMPARE(written.value(QStringLiteral("WorkDuration")).toInt(), 25);
        QCOMPARE(written.value(QStringLiteral("CloseBehavior")).toString(), QStringLiteral("Tray"));
        QCOMPARE(written.value(QStringLiteral("AutostartEnabled")).toBool(), false);
        QCOMPARE(written.value(QStringLiteral("TrayHintShown")).toBool(), false);
        QCOMPARE(written.value(QStringLiteral("AutoCheckUpdates")).toBool(), true);
        QCOMPARE(written.value(QStringLiteral("LastUpdateAttemptAt")).toDouble(), 0.0);
        QCOMPARE(written.value(QStringLiteral("LastUpdateSuccessAt")).toDouble(), 0.0);
        QCOMPARE(written.value(QStringLiteral("SkippedUpdateVersion")).toString(), QString());
        QCOMPARE(written.value(QStringLiteral("SoundSources")).toArray(),
                 QJsonArray({QStringLiteral("音效一,intro-01.aac"),
                             QStringLiteral("音效二,old-church-bell.aac"),
                             QStringLiteral("音效三,achievement_s.aac"),
                             QStringLiteral("complete,achievement.aac"), QStringLiteral("fail,none"),
                             QStringLiteral("pending,none"), QStringLiteral("reactivate,none")}));
    }

    void soundSlotKeysAreStableAndUnknownOnesAreIgnored()
    {
        // 磁盘契约：这四个字符串改了就等于丢用户的设置
        QCOMPARE(soundSlotKey(SoundSlot::Complete), QStringLiteral("complete"));
        QCOMPARE(soundSlotKey(SoundSlot::Fail), QStringLiteral("fail"));
        QCOMPARE(soundSlotKey(SoundSlot::Pending), QStringLiteral("pending"));
        QCOMPARE(soundSlotKey(SoundSlot::Reactivate), QStringLiteral("reactivate"));
        // 计时槽**没有**名字：它不参与 SoundSources（ADR-0021 第 3 节）
        QCOMPARE(soundSlotKey(SoundSlot::Timer), QString());

        SoundSlot slot = SoundSlot::Complete;
        QVERIFY(soundSlotFromKey(QStringLiteral("pending"), slot));
        QCOMPARE(slot, SoundSlot::Pending);
        QVERIFY(!soundSlotFromKey(QStringLiteral("不存在"), slot));
        QVERIFY(!soundSlotFromKey(QStringLiteral("timer"), slot)); // 前几版写过它，这一版不认
        QVERIFY(!soundSlotFromKey(QString(), slot));
    }

    void writtenSourcesFollowTheThreeVocabularies()
    {
        const SoundSources sounds =
            soundsWith(QStringLiteral("complete,none\nfail,my-bell.mp3\npending,default"));

        QCOMPARE(sounds.written(SoundSlot::Complete).kind, SoundSource::Kind::None);
        // 值是**裸文件名**（不用前缀，见 ADR-0022），它就在 exe 旁的 Resources/audio 下
        QCOMPARE(sounds.written(SoundSlot::Fail).kind, SoundSource::Kind::File);
        QCOMPARE(sounds.written(SoundSlot::Fail).fileName, QStringLiteral("my-bell.mp3"));
        // `default` 与缺项是同一种状态
        QCOMPARE(sounds.written(SoundSlot::Pending).kind, SoundSource::Kind::Default);
        QCOMPARE(sounds.written(SoundSlot::Reactivate).kind, SoundSource::Kind::Default);
    }

    /// "不响"与"能播的文件名"这两条判据（ADR-0022 的边界全在这儿）。
    void writtenSourcesTolerance()
    {
        // 不认识的槽位（含**不参与本字段**的 timer）、只写了槽位名没写值的项 —— 一律忽略
        const SoundSources sounds = soundsWith(
            QStringLiteral("unknown,my.mp3\ntimer,none\ncomplete\n(file)\nfail,my-bell.mp3"));
        QCOMPARE(sounds.written(SoundSlot::Fail).kind, SoundSource::Kind::File);
        QCOMPARE(sounds.written(SoundSlot::Timer).kind, SoundSource::Kind::Default); // timer 项被丢掉
        QCOMPARE(sounds.written(SoundSlot::Complete).kind, SoundSource::Kind::Default);

        // "不响"只有一个规范词：none（同义词是刻意的**不做**——见 ADR-0022"不留兼容"）
        QCOMPARE(soundsWith(QStringLiteral("complete,none")).written(SoundSlot::Complete).kind,
                 SoundSource::Kind::None);
        // 顺手写出来的别的词都不是合法文件名 → 回落内置默认音（不是"不响"）
        for (const QString &other :
             {QStringLiteral("null"), QStringLiteral("-"), QStringLiteral("无"), QString()}) {
            QCOMPARE(soundsWith(QStringLiteral("complete,%1").arg(other))
                         .written(SoundSlot::Complete)
                         .kind,
                     SoundSource::Kind::Default);
        }

        // 只允许**裸文件名**：带任何路径都当没写过（回落默认音）
        for (const QString &path : {QStringLiteral("mine/my.mp3"), QStringLiteral("mine\\my.mp3"),
                                    QStringLiteral("C:/x/my.mp3"),
                                    QStringLiteral("../my.mp3")}) {
            QCOMPARE(soundsWith(QStringLiteral("complete,%1").arg(path))
                         .written(SoundSlot::Complete)
                         .kind,
                     SoundSource::Kind::Default);
        }

        // 扩展名白名单之外的当没写过（不是丢给播放器再静默失败）
        for (const QString &bad : {QStringLiteral("my.txt"), QStringLiteral("my"),
                                   QStringLiteral("my."), QStringLiteral("my.mp3.exe")}) {
            QCOMPARE(soundsWith(QStringLiteral("complete,%1").arg(bad))
                         .written(SoundSlot::Complete)
                         .kind,
                     SoundSource::Kind::Default);
        }
        // 大写扩展名照认；出厂那几个 .aac 也是合法值（等于"用音效X"，所以 preset: 可以不要）
        QCOMPARE(soundsWith(QStringLiteral("complete,MY-BELL.MP3"))
                     .written(SoundSlot::Complete)
                     .fileName,
                 QStringLiteral("MY-BELL.MP3"));
        QCOMPARE(soundsWith(QStringLiteral("complete,old-church-bell.aac"))
                     .written(SoundSlot::Complete)
                     .fileName,
                 QStringLiteral("old-church-bell.aac"));

        // 前几版的词汇（`file:` / `preset:`）现在是死值：含 ':' → 不是合法文件名 → 回落默认音
        QCOMPARE(soundsWith(QStringLiteral("complete,file:my.mp3")).written(SoundSlot::Complete).kind,
                 SoundSource::Kind::Default);
        QCOMPARE(soundsWith(QStringLiteral("complete,preset:音效四"))
                     .written(SoundSlot::Complete)
                     .kind,
                 SoundSource::Kind::Default);

        // 同一槽写两项：后一项说了算；值前后的空格不算数
        QCOMPARE(soundsWith(QStringLiteral("fail,none\nfail, my-bell.mp3"))
                     .written(SoundSlot::Fail)
                     .fileName,
                 QStringLiteral("my-bell.mp3"));
    }

    /// 每个槽位的"**身份 + 覆盖**"以及由此得出的目标（ADR-0024）：身份决定没覆盖时播什么、
    /// 覆盖不在时回落什么。
    void identitiesAndTargetsFollowTheRules()
    {
        // 缺项 = 身份是内置默认音：计时 = 音效一，完成 = 音效四（改动前那处硬编码），其余 = 无
        const SoundSources empty = soundsWith(QString());
        QCOMPARE(empty.target(SoundSlot::Timer).presetName, QStringLiteral("音效一"));
        QCOMPARE(empty.target(SoundSlot::Timer).fileName, QStringLiteral("intro-01.aac"));
        QCOMPARE(empty.target(SoundSlot::Complete).presetName, QStringLiteral("音效四"));
        QCOMPARE(empty.target(SoundSlot::Complete).fileName, QStringLiteral("achievement.aac"));
        QVERIFY(empty.target(SoundSlot::Fail).isSilent());
        QVERIFY(empty.target(SoundSlot::Reactivate).isSilent());

        // 明确"无" → 不响（完成槽可以被手写成静音）
        QVERIFY(soundsWith(QStringLiteral("complete,none")).target(SoundSlot::Complete).isSilent());

        // 手写的裸文件名：覆盖它；身份是**该槽的内置默认音**（失败槽 = 无，因为它的默认就是"无"）
        const SoundSources failFile = soundsWith(QStringLiteral("fail,my-bell.mp3"));
        QCOMPARE(failFile.target(SoundSlot::Fail).fileName, QStringLiteral("my-bell.mp3"));
        QVERIFY(failFile.target(SoundSlot::Fail).presetName.isEmpty());

        // 计时槽**不看**槽位项：手写的 `timer,…` 不算数（它属于"预设映射"那一类，见下一条用例）
        QCOMPARE(soundsWith(QStringLiteral("timer,x.mp3"), QStringLiteral("音效二"))
                     .target(SoundSlot::Timer)
                     .presetName,
                 QStringLiteral("音效二"));

        // 老数据的"音效四"当计时槽预设时回落"音效一"（读侧回落，不回写文件）
        QCOMPARE(normalizedSoundPresetName(QStringLiteral("音效四")), QStringLiteral("音效一"));
        QCOMPARE(normalizedSoundPresetName(QStringLiteral("音效二")), QStringLiteral("音效二"));
        QCOMPARE(normalizedSoundPresetName(QString()), QStringLiteral("音效一"));
    }

    /// 三个预设各指向哪个文件（ADR-0023）：`音效一,my-bell.aac` 这种项决定那个预设响哪个音。
    void presetFileMapping()
    {
        // 只认界面那三个按钮上的名字 + 合法裸文件名；其余一律当没配过
        const SoundSources sounds = soundsWith(
            QStringLiteral("音效一,my-bell.aac\n音效二,mine/my.mp3\n音效三,note.txt\n"
                           "音效四,four.aac\ntimer,x.mp3\ncomplete,aaa.mp3\n"
                           "音效二,real.mp3"),
            QStringLiteral("音效二"));
        QCOMPARE(sounds.mappedFile(QStringLiteral("音效一")), QStringLiteral("my-bell.aac"));
        // 同一个预设写两次：后一项说了算
        QCOMPARE(sounds.mappedFile(QStringLiteral("音效二")), QStringLiteral("real.mp3"));
        QVERIFY(sounds.mappedFile(QStringLiteral("音效三")).isEmpty()); // 扩展名不在白名单
        QVERIFY(sounds.mappedFile(QStringLiteral("音效四")).isEmpty()); // 它不是可选项

        // 映射生效：计时槽选"音效二"，而音效二被指到 my-bell.aac → 覆盖 = 那个文件，
        // **身份仍是音效二**（ADR-0024：身份不能丢，否则回落时不知道该退到哪个出厂文件）
        const SoundTarget mapped = sounds.target(SoundSlot::Timer);
        QCOMPARE(mapped.fileName, QStringLiteral("real.mp3"));
        QCOMPARE(mapped.presetName, QStringLiteral("音效二"));
        // 换成别的预设（没配映射）→ 没有覆盖，目标是那个预设的出厂文件
        const SoundTarget other =
            soundsWith(QStringLiteral("音效二,my-bell.aac"), QStringLiteral("音效三"))
                .target(SoundSlot::Timer);
        QCOMPARE(other.presetName, QStringLiteral("音效三"));
        QCOMPARE(other.fileName, QStringLiteral("achievement_s.aac"));
    }

    /// 闹钟按**预设名**响：与计时槽共用同一套映射 + 存在性回落（06）。
    void presetTargetUsesTheSameMappingAndFallback()
    {
        const QString text = QStringLiteral("音效二,mine.mp3");
        const SoundSources sounds = soundsWith(text);
        QCOMPARE(sounds.targetForPreset(QStringLiteral("音效二")).fileName,
                 QStringLiteral("mine.mp3"));
        QCOMPARE(sounds.targetForPreset(QStringLiteral("音效二")).presetName,
                 QStringLiteral("音效二"));
        QCOMPARE(sounds.targetForPreset(QStringLiteral("音效三")).fileName,
                 QStringLiteral("achievement_s.aac"));
        // 文件不在 → 回落该预设的出厂文件，不另拼一套。
        QCOMPARE(SoundSources::fromText(text, QString(), nothingExists)
                     .targetForPreset(QStringLiteral("音效二"))
                     .fileName,
                 QStringLiteral("old-church-bell.aac"));
        // 不认识的预设名 → 音效一（与 factory 表同一兜底）。
        QCOMPARE(sounds.targetForPreset(QStringLiteral("不存在")).fileName,
                 QStringLiteral("intro-01.aac"));
    }

    /// 出厂文件名表（ADR-0024：从 `AudioService` 搬进纯层，因此可测）。
    void factorySoundFilesAreReachableFromThePureLayer()
    {
        QCOMPARE(factorySoundFile(QStringLiteral("音效一")), QStringLiteral("intro-01.aac"));
        QCOMPARE(factorySoundFile(QStringLiteral("音效二")), QStringLiteral("old-church-bell.aac"));
        QCOMPARE(factorySoundFile(QStringLiteral("音效三")), QStringLiteral("achievement_s.aac"));
        // 音效四不是可选项，但它是真实身份（完成槽的内置默认音），所以也在表里
        QCOMPARE(factorySoundFile(QStringLiteral("音效四")), QStringLiteral("achievement.aac"));
        // 不认识的名字 → 音效一（唯一的"宁可响也别哑"兜底；实际到不了这里）
        QCOMPARE(factorySoundFile(QStringLiteral("不存在")), QStringLiteral("intro-01.aac"));
        QCOMPARE(factorySoundFile(QString()), QStringLiteral("intro-01.aac"));
    }

    /// **架构复盘修掉的那个缺陷**（ADR-0024）：覆盖的文件不在时，回落的目标是
    /// **身份那个预设的出厂文件**，而不是"槽位的内置默认音"。
    /// 之前选中「音效二」而它的文件不在 → 响的是「音效一」（intro-01.aac）。
    void missingOverrideFallsBackToThatPresetsFactoryFile()
    {
        // 选中音效二，它被指到一个不存在的文件
        const QString text = QStringLiteral("音效二,oops.mp3");
        const SoundTarget missing = SoundSources::fromText(text, QStringLiteral("音效二"),
                                                           nothingExists)
                                        .target(SoundSlot::Timer);
        QCOMPARE(missing.fileName, QStringLiteral("old-church-bell.aac")); // ← 不是 intro-01.aac
        QCOMPARE(missing.presetName, QStringLiteral("音效二"));

        // 文件在 → 用它
        QCOMPARE(SoundSources::fromText(text, QStringLiteral("音效二"), everythingExists)
                     .target(SoundSlot::Timer)
                     .fileName,
                 QStringLiteral("oops.mp3"));

        // 状态槽同理：身份是"该槽的内置默认音"
        QCOMPARE(SoundSources::fromText(QStringLiteral("complete,gone.mp3"), QString(),
                                        nothingExists)
                     .target(SoundSlot::Complete)
                     .fileName,
                 QStringLiteral("achievement.aac")); // 完成槽的内置默认音 = 音效四
        // 失败槽的内置默认音就是"无"，所以写错名字的结果是静音（而不是响别的音）
        QVERIFY(SoundSources::fromText(QStringLiteral("fail,gone.mp3"), QString(), nothingExists)
                    .target(SoundSlot::Fail)
                    .isSilent());
        // 显式 none 与缺项：不响 / 用身份
        QVERIFY(SoundSources::fromText(QStringLiteral("complete,none"), QString(), everythingExists)
                    .target(SoundSlot::Complete)
                    .isSilent());
        QCOMPARE(SoundSources::fromText(QString(), QString(), everythingExists)
                     .target(SoundSlot::Complete)
                     .fileName,
                 QStringLiteral("achievement.aac"));
        // 计时槽缺项 → 选中的预设（默认音效一）的出厂文件
        QCOMPARE(SoundSources::fromText(QString(), QString(), everythingExists)
                     .target(SoundSlot::Timer)
                     .fileName,
                 QStringLiteral("intro-01.aac"));
    }

    /// 动作号（目标怎么变）→ 提示音槽位（响哪个声音）：两个枚举刻意分开，这里是**唯一**的映射。
    /// 动作号本身是具名的（`GoalStatusAction`），值由 `GoalStatusSlotsTest` 钉住。
    void statusActionsMapToSlots()
    {
        SoundSlot slot = SoundSlot::Timer;
        QVERIFY(soundSlotForStatusAction(GoalStatusAction::Complete, slot));
        QCOMPARE(slot, SoundSlot::Complete);
        QVERIFY(soundSlotForStatusAction(GoalStatusAction::Fail, slot));
        QCOMPARE(slot, SoundSlot::Fail);
        QVERIFY(soundSlotForStatusAction(GoalStatusAction::Pending, slot));
        QCOMPARE(slot, SoundSlot::Pending);
        QVERIFY(soundSlotForStatusAction(GoalStatusAction::Reactivate, slot));
        QCOMPARE(slot, SoundSlot::Reactivate);
    }

    // ---- 换数据目录：先验证、后提交（ADR-0165） ----

    /// 守卫说“不”时整次切换不发生：路径 / watcher / 指纹 / 设置文件一个都不动。
    void dataPathSwitchRejectedByGuardLeavesEverythingUntouched()
    {
        QTemporaryDir firstDir;
        QTemporaryDir secondDir;
        QVERIFY(firstDir.isValid());
        QVERIFY(secondDir.isValid());

        AppContext context;
        context.watcher = new Watcher;
        context.setDataPath(firstDir.path());
        const QString goalsPath = context.goalsPath;
        const QString sessionsPath = context.sessionsPath;
        const QString alarmsPath = context.alarmsPath;

        int guardCalls = 0;
        int beforeSwitchCalls = 0;
        context.beforeDataPathSwitch = [&beforeSwitchCalls]() { ++beforeSwitchCalls; };
        const int token = context.addDataPathGuard([&guardCalls]() {
            ++guardCalls;
            return false;
        });

        QCOMPARE(context.applyDataPath(secondDir.path()),
                 AppContext::DataPathSwitchResult::RejectedByGuard);
        QCOMPARE(guardCalls, 1);
        QCOMPARE(beforeSwitchCalls, 0); // 没提交，就不该停闹钟
        QCOMPARE(context.dataPath, firstDir.path());
        QCOMPARE(context.goalsPath, goalsPath);
        QCOMPARE(context.sessionsPath, sessionsPath);
        QCOMPARE(context.alarmsPath, alarmsPath);
        // 设置文件也不该出现新路径（init() 刚删过它）。
        QVERIFY(!QFile::exists(settingsPathIn(*m_dir)));
        QVERIFY(Settings::instance().dataStoragePath() != secondDir.path());

        context.removeDataPathGuard(token);
    }

    /// 守卫通过后才写设置、提交路径；失败后改好再切**同一目标**必须真的切过去。
    void dataPathSwitchPersistsOnlyAfterGuardsAndRetriesSameTarget()
    {
        QTemporaryDir firstDir;
        QTemporaryDir secondDir;
        QVERIFY(firstDir.isValid());
        QVERIFY(secondDir.isValid());

        AppContext context;
        context.watcher = new Watcher;
        context.setDataPath(firstDir.path());

        bool allowSwitch = false;
        int beforeSwitchCalls = 0;
        context.beforeDataPathSwitch = [&beforeSwitchCalls]() { ++beforeSwitchCalls; };
        context.addDataPathGuard([&allowSwitch]() { return allowSwitch; });

        // 第一次：被拒。dataPath 仍是旧目录，所以下一次切同一目标不是 no-op。
        QCOMPARE(context.applyDataPath(secondDir.path()),
                 AppContext::DataPathSwitchResult::RejectedByGuard);
        QCOMPARE(context.dataPath, firstDir.path());
        QVERIFY(!QFile::exists(settingsPathIn(*m_dir)));

        // 修好之后重试同一目标：设置与上下文一起提交。
        allowSwitch = true;
        QCOMPARE(context.applyDataPath(secondDir.path()),
                 AppContext::DataPathSwitchResult::Switched);
        QCOMPARE(context.dataPath, secondDir.path());
        QCOMPARE(context.goalsPath, secondDir.path() + QStringLiteral("/goals.json"));
        QCOMPARE(context.sessionsPath, secondDir.path() + QStringLiteral("/sessions.json"));
        QCOMPARE(context.alarmsPath, secondDir.path() + QStringLiteral("/alarms.json"));
        QCOMPARE(beforeSwitchCalls, 1);
        QCOMPARE(Settings::instance().dataStoragePath(), secondDir.path());
        QVERIFY(QFile::exists(settingsPathIn(*m_dir)));

        // 已经在新目录：同一路径是 no-op，不再触发“先停闹钟”。
        QCOMPARE(context.applyDataPath(secondDir.path()),
                 AppContext::DataPathSwitchResult::Unchanged);
        QCOMPARE(beforeSwitchCalls, 1);
    }

    /// 注销之后守卫不再参与；`ContextOnly`（探针）保持“不写设置”的历史行为。
    void dataPathSwitchGuardRemovalAndContextOnlyMode()
    {
        QTemporaryDir firstDir;
        QTemporaryDir secondDir;
        QTemporaryDir thirdDir;
        QVERIFY(firstDir.isValid());
        QVERIFY(secondDir.isValid());
        QVERIFY(thirdDir.isValid());

        AppContext context;
        context.watcher = new Watcher;
        context.setDataPath(firstDir.path());

        const int token = context.addDataPathGuard([]() { return false; });
        context.removeDataPathGuard(token);
        QCOMPARE(context.applyDataPath(secondDir.path(), AppContext::DataPathPersistence::ContextOnly),
                 AppContext::DataPathSwitchResult::Switched);
        QCOMPARE(context.dataPath, secondDir.path());
        // 探针只切上下文：settings.json 没有被写过。
        QVERIFY(!QFile::exists(settingsPathIn(*m_dir)));
        QVERIFY(Settings::instance().dataStoragePath() != secondDir.path());

        // 守卫仍在表里时，ContextOnly 同样被拦住。
        context.addDataPathGuard([]() { return false; });
        QCOMPARE(context.applyDataPath(thirdDir.path(), AppContext::DataPathPersistence::ContextOnly),
                 AppContext::DataPathSwitchResult::RejectedByGuard);
        QCOMPARE(context.dataPath, secondDir.path());
    }

private:
    QTemporaryDir *m_dir = nullptr;
};

QTEST_MAIN(SettingsTest)
#include "SettingsTest.moc"
