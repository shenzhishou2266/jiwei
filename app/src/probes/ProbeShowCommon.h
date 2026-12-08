// ProbeShow* 的共用依赖（各窗口分支文件只包含这一份，避免十份各写一遍）。
#pragma once


#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "probes/ProbeArgs.h"       // 一次解析 argv：flag → 位置（替代 153 处线性扫描）
#include "probes/ProbeDiagnostics.h" // 启动/计时/听写/设置组
#include "probes/ProbeMedia.h"      // 媒体组：一行一个 flag 的表（从 runProbes 分出来的第一块）
#include "probes/ProbeCatalog.h" // --probe-list 的目录（测试盯着它与代码一致）
#include "probes/ProbeReport.h"     // 探针报告的共用写法（writeProbeReport）
#include "probes/GoalsProbes.h"     // 目标页的探针面（friend；见 ADR-0038）
#include "probes/ProcessMemory.h"   // --debug-timeline-mem：进程内存（WS / private）
#include "probes/TimelineProbes.h" // 时间线窗的探针面（friend；见 ADR-0038）

#include <QApplication>
#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QDialog>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QImageReader>
#include <QMenu>
#include <QPointer>
#include <QFont>
#include <QIcon>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QTemporaryDir>
#include <QTextEdit>
#include <QTimer>
#include "MainWindow.h"
#include "appcontext.h"
#include "audio/AudioService.h" // --probe-sound-slots：预设名 → 实际文件路径
#include "data/Settings.h"
#include "data/SettingsText.h"
#include "data/SoundSources.h"
#include "dictation/Service.h" // --debug-dictation-mem：模型装。卸载的进程内。
#include "durationtext.h" // --probe-video-thumb：时长文案与卡片角标同一个口。
#include "pages/GoalCard.h"
#include "pages/GoalsPage.h"
#include "pages/HomePage.h" // --debug-widget-goal-sync：按页取目标名标。
#include "pages/goals_dialogs.h"
#include "pages/PomodoroPage.h"
#include "pages/SettingsPage.h"
#include "pages/StatsPage.h"
#include "pages/TimerPage.h"
#include "controls/TextInputDialog.h"
#include "theme/Theme.h"
#include "windows/QuickTimelineInputWindow.h"
#include "windows/TimelineWindow.h" // --debug-timeline-single-window：同一个目标只留一个窗。
#include "data/BoardStore.h"
#include "windows/BoardTemplates.h"
#include "windows/BoardWindow.h" // --show board：分析板（Phase 2 截图核对）
#include "windows/ImageViewerWindow.h"
#include "windows/MediaCaches.h"    // --debug-media-cache-budget：总账（ADR-0087）
#include "windows/MediaFactsMemo.h" // 探针进程才挂按路径的读次数/字节数（ADR-0087）
#include "windows/VideoPlayerWindow.h" // --show video：视频播放窗（票 05）
#include "windows/AttachmentStore.h" // --debug-board-media：附件相对/绝对路径的口径
#include "windows/ShellThumbnailProvider.h" // --probe-shell-thumb：生产缩略图源（进程外 Shell）
#include "windows/video_thumbs.h" // --probe-video-thumb：遗留的进程内抽帧（对照/单测）
#include "windows/WidgetWindow.h"
#include "tray/TrayIcon.h"
#include "windows/ReportWindow.h"
#include "windows/TimelineWindow.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QPixmap>
#include <QThread>

#include <algorithm>
#include "probes/ProbeScreen.h"
#include "probes/RunContext.h"
