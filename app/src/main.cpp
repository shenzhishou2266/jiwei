#include <QApplication>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QIcon>
#include <QMessageBox>
#include <QWidget>

#include <cstdlib>
#include <memory>

#include "AppVersion.h"
#include "MainWindow.h"
#include "appicon.h"
#include "appcontext.h"
#include "controls/TooltipStyle.h" // 悬停提示不继承控件样式表（见那个文件头）
#include "lifecycle/Autostart.h"
#include "lifecycle/SingleInstance.h"
#include "lifecycle/SingleInstanceArgs.h"
#include "pages/GoalSelectionMenu.h" // kGoalsDialogsCompiledDate/Time（--diagnose 报告源文件编译时间）
#include "probes/ProbeRunner.h"
#include "theme/Theme.h"
#include "windows/MediaCaches.h" // 应用级媒体缓存：注入真视频解码器（P1-6）
#include "windows/MediaPlayback.h" // 应用级唯一播放模型（决定票 04/07）
#include "windows/MediaPlayerBackend.h" // 真后端：第一次真要播时才建（ADR-0082）
#include "windows/ShellThumbnailProvider.h" // 生产缩略图：进程外 Shell（实现票 13）

#ifndef NOMINMAX
#  define NOMINMAX
#endif
#include <windows.h>

namespace
{
/// 退出：先关掉还开着的顶层窗（板 / 时间线在 closeEvent 里落盘），再显式拆掉主窗与
/// 应用上下文，最后**不再回到 Qt 的全局收尾**。
///
/// 为什么必须跳过：`QCoreApplication` 析构会调 `QThreadPool::globalInstance()->waitForDone()`，
/// 而它在超时后还会进 `QThreadPoolPrivate::reset()`，对池里每个线程做无参 `wait()`。
/// 本进程只要通过 QtMultimedia 解码过视频，池中就可能有第三方任务/线程不响应退出
/// （实测：打开带视频附件的分析板 → 关闭分析板 → 关闭程序，主线程永久停在
/// `QThreadPoolPrivate::reset()`）；有界等待也救不了，因为它卡在 reset 里。
/// 此时所有该落盘的数据已经在上面写完，进程退出由系统收回线程与句柄，比让用户
/// 面对一个永远关不掉的窗口安全。**不要把这改成普通 return。**
[[noreturn]] void shutdownAndExit(jiwei::MainWindow *window,
                                  std::unique_ptr<jiwei::AppContext> &context, int code)
{
    // 应用退出时所有窗口的 closeEvent 都会走一遍；保存失败也不能在这里弹模态框
    // （会把退出流程卡住）。让板窗跳过“返回重试 / 仍然关闭”的确认。
    QApplication::instance()->setProperty("jiweiShuttingDown", true);
    const auto tops = QApplication::topLevelWidgets();
    for (QWidget *top : tops) {
        if (top != window && top->isVisible()) {
            top->close();
        }
    }
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    delete window;
    window = nullptr;
    if (context->watcher != nullptr) {
        context->watcher->prepareForShutdown();
    }
    context.reset();
    // `std::_Exit` 在 Windows 上会走 `ExitProcess`，它仍要逐个 DLL 做 detach；实测
    // 解码器/显卡驱动的 DLL 会在那一步再挂一次。这里所有数据已经落盘，用
    // `TerminateProcess` 直接结束（不做 DLL 清理），保证用户点关闭后进程一定消失。
    ::TerminateProcess(::GetCurrentProcess(), static_cast<UINT>(code));
    std::_Exit(code);
}
} // namespace

int main(int argc, char *argv[])
{
    // 启动耗时探针（--debug-page-timing）的计时原点：越早越好，这里在 QApplication
    // 构造之前取一次。只存一个 qint64 到应用属性，正常运行时也只是一次取时钟。
    const qint64 processStartMs = QDateTime::currentMSecsSinceEpoch();
    QApplication app(argc, argv);
    // 关窗≠退出：主窗标题栏的 ✕ 只是收进托盘，时间线/板窗/图片查看器等也都可能
    // 独立开关。若沿用 Qt 的"最后一个窗口关闭就退出"，关掉最后一扇小窗会把整个进程
    // （连同托盘）一起带走。退出只认托盘「退出」与探针/收尾里的显式 quit()。
    QApplication::setQuitOnLastWindowClosed(false);
    app.setProperty("jiweiProcessStartMs", processStartMs);
    // 命名口径：用户读得到的用「积微」，工具/构建系统解析的用 jiwei（见 app.rc 与 README「名字」一节）。
    // applicationName 用户可见（Qt 的关于框等），且本仓没有任何按它拼路径的地方
    // （QStandardPaths 只用到 TempLocation，不含应用名），故取中文。
    QApplication::setApplicationName(QStringLiteral("积微"));
    // 版本号唯一真源是 CMakeLists 的 project(VERSION)（ADR-0143）。关于页只读这个值。
    QApplication::setApplicationVersion(QStringLiteral(JIWEI_APP_VERSION));

    // --diagnose <file>：报告"当前这个 exe 到底是什么时候构建的"，用来排查"跑的是旧 exe /
    // 旧的打包目录"这类问题（先于任何窗口创建执行）。
    // 时间戳取编译器内建宏 __DATE__/__TIME__（编译期常量，任何构建方式都会带进去），
    // 与 exe 文件时间对比即可判断手里跑的是不是最新构建。
    const int diagnoseArg = int(QApplication::arguments().indexOf(QStringLiteral("--diagnose")));
    if (diagnoseArg >= 0 && diagnoseArg + 1 < QApplication::arguments().size()) {
        const QString reportPath = QApplication::arguments().at(diagnoseArg + 1);
        auto sourceStamp = [](const char *date, const char *time) {
            const QString raw = QStringLiteral("%1 %2")
                                    .arg(QString::fromLatin1(date), QString::fromLatin1(time));
            const QDateTime parsed =
                QDateTime::fromString(raw.simplified(), QStringLiteral("MMM d yyyy HH:mm:ss"));
            return parsed.isValid() ? parsed.toString(Qt::ISODate) : raw.simplified();
        };
        QStringList lines;
        lines << QStringLiteral("exe=%1").arg(QCoreApplication::applicationFilePath());
        lines << QStringLiteral("exeLastModified=%1")
                     .arg(QFileInfo(QCoreApplication::applicationFilePath())
                              .lastModified()
                              .toString(Qt::ISODate));
        lines << QStringLiteral("mainCppCompiledAt=%1").arg(sourceStamp(__DATE__, __TIME__));
        lines << QStringLiteral("goalsDialogsCompiledAt=%1")
                     .arg(sourceStamp(jiwei::kGoalsDialogsCompiledDate,
                                      jiwei::kGoalsDialogsCompiledTime));
        lines << QStringLiteral("qt=%1").arg(QString::fromLatin1(qVersion()));
        lines << QStringLiteral("appVersion=%1").arg(QCoreApplication::applicationVersion());
        // 图标与字体的事实核对：窗口图标必须与 exe 图标同源（同一张画的各档位），
        // 命令行不方便挨个开窗口看时看这两行就够。
        const QIcon probeIcon = jiwei::appWindowIcon();
        QStringList iconSizes;
        for (const QSize &s : probeIcon.availableSizes()) {
            iconSizes << QStringLiteral("%1x%2").arg(s.width()).arg(s.height());
        }
        lines << QStringLiteral("windowIconSizes=%1").arg(iconSizes.join(QLatin1Char(',')));
        lines << QStringLiteral("windowIconIsExeIcon=1");
        const QFont probeFont = QApplication::font();
        lines << QStringLiteral("appFont=%1 pixelSize=%2 hinting=%3")
                     .arg(probeFont.family())
                     .arg(probeFont.pixelSize())
                     .arg(int(probeFont.hintingPreference()));
        QFile out(reportPath);
        if (out.open(QIODevice::WriteOnly | QIODevice::Text)) {
            out.write(lines.join(QLatin1Char('\n')).toUtf8());
            out.write("\n");
        }
        return 0;
    }

    // 全像素对齐的字体提示：Qt 在 Windows 上默认用轻度提示，中文小字号的横竖笔画
    // 会粗细不一、发虚（"虚线"感）；全提示下笔画扎实，观感。
    // 与 GoalSelectionMenu 的 PreferFullHinting 同源，这里提升为全局默认。
    QFont appFont = app.font();
    appFont.setHintingPreference(QFont::PreferFullHinting);
    app.setFont(appFont);

    // 单实例（ADR-0146）：必须在任何写盘（AppContext::load / normalize / 启动维护）之前。
    // 探针 / 截图 / 诊断一律绕过；同一个 settings.json 路径只允许一个进程。
    const QStringList startupArgs = QApplication::arguments();
    const bool probeInvocation = jiwei::lifecycle::isProbeInvocation(startupArgs);
    const bool singleInstanceHostProbe =
        startupArgs.contains(QStringLiteral("--debug-single-instance-host"));
    const bool autostartSession = startupArgs.contains(QStringLiteral("--autostart"));
    std::unique_ptr<jiwei::lifecycle::SingleInstance> singleInstance;
    if (!probeInvocation || singleInstanceHostProbe) {
        const QString lockName =
            jiwei::lifecycle::singleInstanceLockName(jiwei::Settings::filePath());
        singleInstance = std::make_unique<jiwei::lifecycle::SingleInstance>(lockName);
        const auto acquired = singleInstance->acquire();
        if (acquired == jiwei::lifecycle::SingleInstance::AcquireResult::Secondary) {
            if (autostartSession) {
                return 0; // 自启重复启动：静默交棒 / 退出
            }
            const QByteArray payload = jiwei::lifecycle::encodeActivation(
                jiwei::lifecycle::activationFromArgs(startupArgs));
            if (!singleInstance->sendActivation(payload)) {
                QMessageBox box;
                box.setWindowTitle(QStringLiteral("积微已在运行"));
                box.setText(QStringLiteral("积微已在运行，但无法唤出。"));
                box.setIcon(QMessageBox::Warning);
                box.addButton(QStringLiteral("知道了"), QMessageBox::AcceptRole);
                box.exec();
                return 2;
            }
            return 0;
        }
        if (acquired == jiwei::lifecycle::SingleInstance::AcquireResult::Failed) {
            if (!autostartSession) {
                QMessageBox box;
                box.setWindowTitle(QStringLiteral("积微已在运行"));
                box.setText(QStringLiteral("积微已在运行，但无法唤出。"));
                box.setIcon(QMessageBox::Warning);
                box.addButton(QStringLiteral("知道了"), QMessageBox::AcceptRole);
                box.exec();
            }
            return 2;
        }
        jiwei::lifecycle::SingleInstance::setCurrent(singleInstance.get());
    }

    // 设置与数据路径来自早期实现同一套 JSON（M3 数据层）
    std::unique_ptr<jiwei::AppContext> context = jiwei::AppContext::load();
    // 应用级媒体缓存（P1-6）：真视频抽帧器只在 app 目标里，在任何窗口 acquire 之前注入；
    // 数据层/测试因此不必链多媒体后端。
    //
    // **生产缩略图走进程外 Shell**（实现票 13 / 研究票 12）：卡片 / 编辑卡 / 待存预览 /
    // 添加面板全部共用这一个入口。解码在系统的 `dllhost.exe` 里，本进程只收一张 360px
    // 位图；失败（含纯色）回落“图标 + 时长”，**不退回** `grabVideoThumbnail`——那条
    // 进程内 Qt 解码只留给 `--probe-video-thumb` 与单测（票 10 的 +90~+190 MB 成本）。
    //
    // 第二个参数 = 不占 `MediaDecodeGate`：Shell 不在本进程解码，播放期间也可以出图；
    // 名额只留给遗留的进程内解码（08 修订的 `playGate` 断言据此变成 `gateWaits=0`）。
    context->mediaCaches->setDecoder(&jiwei::shell_thumbs::grabShellThumbnail, false);
    // 应用级唯一播放模型（决定票 07）：真后端只在第一次真的要播某一条时才建（ADR-0082），
    // 所以只有文字/图片的时间线完全不装载 QtMultimedia。语音与视频共用同一个后端。
    if (context->playback != nullptr) {
        context->playback->setBackendFactory([]() {
            return std::unique_ptr<jiwei::media_playback::MediaBackend>(
                new jiwei::media_playback::MediaPlayerBackend);
        });
    }

    // 主题：settings.json 的 Theme 字段；--dark 可强制覆盖（调试/截图用）
    bool dark = jiwei::Settings::instance().current().themeIsDark;
    if (QApplication::arguments().contains(QStringLiteral("--dark"))) {
        dark = true;
    }
    jiwei::Theme::apply(dark);
    // 悬停提示与应用级事件过滤器要在窗口建出来之前装好（见 controls/TooltipStyle.h）。
    jiwei::tooltip_style::install();
    // 所有窗口的标题栏/任务栏图标都取 exe 图标（= 桌面快捷方式那张）里的帧。
    // 早期这里用的是另一张素材（照搬窗口图标 = 番茄.png），于是标题栏
    // 是红番茄、桌面与任务栏是时钟，同一个应用两套图案。
    QApplication::setWindowIcon(jiwei::appWindowIcon());

    // 设置的初始化（ADR-0027）：**文件不存在就先把默认设置写出来**（首次运行、不修改任何设置也会
    // 有这一份文件；之后每次启动只是加载它）。放在这里、而不是读取路径上：与下面 ADR-0018 的迁移
    // 同一条口径——**写会话挂在启动**，读路径（目标页/统计页/探针）不该写盘。
    // 幂等：文件在时一个字节都不写，所以它不是"打开应用就写一遍设置"（那曾是缺陷）。
    jiwei::Settings::instance().normalize();

    // 开机自启启动自愈（ADR-0145）：设置关但我们的 Run 值还在 → 删；设置开但路径是旧的 → 重写。
    // 设置开但值不在 **不** 悄悄重写（界面显示「未生效」+「重新启用」）。探针不碰真实注册表。
    if (!probeInvocation) {
        jiwei::lifecycle::Autostart autostart;
        QString autostartError;
        autostart.reconcileAtStartup(jiwei::Settings::instance().current().autostartEnabled,
                                     jiwei::lifecycle::Autostart::currentExePath(),
                                     &autostartError);
        if (!autostartError.isEmpty()) {
            qWarning("开机自启自愈失败：%s", qPrintable(autostartError));
        }
    }

    // 确保全局目标（global-goal）存在（加载目标；快速记录的落点）
    context->goals->edit([](jiwei::GoalRepository::Edit &edit) {
        edit.ensureGlobalGoal();
        // 修复早期实现遗留的空 ID 目标（空 ID 会让查找/删除/计时关联互相错串）
        edit.repairEmptyGoalIds();
        // 旧时间线分类一次性迁移：旧想法(1)/旧问题(2) 归入记录(1)（ADR-0018）。
        // 放在写会话里而不是 jiwei_goals_load：那条是纯读路径，读不该写盘。
        if (!jiwei::Settings::instance().current().migratedLegacyTimelineKinds) {
            const jiwei::MutationResult migrated = edit.migrateLegacyTimelineKinds();
            // **只在真的迁移了东西时才置位**。标记的含义是"这份数据里确实改写过旧分类"，
            // 而不是"我跑过一次"——空数据目录跑一次也"没东西可迁"，若那时就置位，
            // 用户之后把旧备份恢复进来，那些旧问题就永远不会被迁移了（会显示成"思考"）。
            // 没迁到东西时不置位，代价只是每次启动多扫一遍（没有 `2` 就是纯读，不写盘）。
            //
            // 置位失败只会让下次启动重扫一遍（幂等，无害）；反过来（没迁成却记成已迁）
            // 才是真危险。判据只能来自这个标记、不能从 goals.json 的形状推断：两代编号
            // 重号（旧 2=问题 / 新 2=思考），"这条 2 是旧的还是新的"数据本身答不了。
            // 曾经用"文件里出现过决策(3)"当判据，用户数据里本来就有一条决策时整个迁移
            // 被跳过（见 build/tools/test-migration-mixed.py）。
            if (migrated.success && migrated.quantity > 0) {
                jiwei::Settings::instance().setMigratedLegacyTimelineKinds(true);
            }
        }
        // 孤立会话清理：**启动维护**，不是统计页读路径的一部分。此前它住在
        // `StatsRepository::stats()` 里，每次统计刷新为了清一遍会话，要额外解析 goals.json
        // 两遍、sessions.json 一遍；现在收进这一个启动写会话，并且清会话直接用这里
        // **已经打开的目标树**（ADR-0086），启动时 goals.json 只解析这一遍
        //（没有孤儿时一个字节都不写）。
        const jiwei::MutationResult cleaned = edit.removeOrphanedSessions();
        if (!cleaned.success) {
            qWarning("启动清理孤立会话失败：%s", qPrintable(cleaned.error));
        }
        // 附件清扫（ADR-0083）：保存只写，无人引用的自产附件在启动维护里清一次。
        // 删目标之后核心会当场清一次；这里兜的是崩溃 / 旧版本留下的孤儿。
        const jiwei::MutationResult swept = edit.cleanupUnreferencedAttachments();
        if (!swept.success) {
            qWarning("启动清扫无人引用的附件失败：%s", qPrintable(swept.error));
        }
    });

    // --debug-rewrite-goals：把 goals.json 按当前格式原样重写一遍（不增删任何目标）。
    // 用途：把早期"不含 Parent 反引用"的旧文件迁移成历史 Preserve 兼容格式，
    // 让早期实现加载后也能正确还原层级。
    if (QApplication::arguments().contains(QStringLiteral("--debug-rewrite-goals"))) {
        context->goals->edit([](jiwei::GoalRepository::Edit &edit) { edit.save(); });
    }

    // 全局共享计时器句柄（主页/小组件同源，单例服务）
    jiwei::TimerHandles handles;
    handles.load();

    auto *window = new jiwei::MainWindow(*context, handles, autostartSession);

    // 第二个进程交棒：唤出已有主窗 / 导航 / 切首页模式（ADR-0146）。
    if (singleInstance != nullptr) {
        const auto applyActivation = [window](const QByteArray &payload) {
            jiwei::lifecycle::ActivationRequest request;
            if (!jiwei::lifecycle::decodeActivation(payload, request)) {
                window->activateFromSecondInstance(QString(), false, false);
                return;
            }
            if (request.autostart) {
                return; // 自启重复启动：不弹窗、不抢焦点
            }
            window->activateFromSecondInstance(request.page, request.timer, request.alarm);
        };
        QObject::connect(singleInstance.get(),
                         &jiwei::lifecycle::SingleInstance::activationReceived, window,
                         applyActivation);
    }

    // 自启会话：构造完主窗后不 show，只确保托盘存在（ADR-0145）。
    // 托盘创建失败 → 回退显示主窗，绝不变成无窗口无托盘的隐形进程。
    // 探针 / --show / --grab-page 存在时不抑制显示；`--debug-autostart-session` 是例外
    // （它专门断言「静默启动」这一条）。
    const bool autostartSessionProbe =
        startupArgs.contains(QStringLiteral("--debug-autostart-session"));
    const bool forceShow = startupArgs.contains(QStringLiteral("--show"))
                           || startupArgs.contains(QStringLiteral("--grab-page"))
                           || (probeInvocation && !autostartSessionProbe);
    if (autostartSession && !forceShow) {
        if (!window->hasTray()) {
            qWarning("自启会话未能创建托盘，回退为显示主窗");
            window->show();
        }
    } else {
        window->show();
    }


    // CLI 探针（--show/--grab-page/--debug-*）在 probes/ProbeRunner 中实现；
    // 未命中时返回 -1，正常进入事件循环。
    if (const int probeExit = jiwei::probes::runProbes(*window, context.get());
        probeExit >= 0) {
        shutdownAndExit(window, context, probeExit);
    }

    shutdownAndExit(window, context, QApplication::exec());
}
