# Qt 前端（jiwei app）
set(CMAKE_AUTOMOC ON)

set(JIWEI_FFI_INCLUDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../rust/crates/jiwei-ffi-c/include)

# exe 资源：版本号由根 CMakeLists 的 project(VERSION) 注入（ADR-0143）。
configure_file("${CMAKE_CURRENT_SOURCE_DIR}/app.rc.in"
               "${CMAKE_CURRENT_BINARY_DIR}/app.rc" @ONLY)

# 链接 Rust 静态库所需的 MSVC 系统库
set(JIWEI_RUST_SYSTEM_LIBS Ws2_32 Bcrypt Ntdll Userenv Synchronization)

# 主程序
add_executable(jiwei WIN32
    src/main.cpp
    src/appicon.h
    src/appicon.cpp
    src/probes/ProbeRunner.h
    src/probes/ProbeRunner.cpp
    # 媒体 / 缩略图 / 缓存预算这一组：一行一个 flag 的表（从 runProbes 分出来的第一块）。
    src/probes/ProbeMedia.h
    src/probes/ProbeMedia.cpp
    # 启动 / 计时 / 听写 / 设置这一组（从 runProbes 分出来的第二块）。
    src/probes/ProbeDiagnostics.h
    src/probes/ProbeDiagnostics.cpp
    # 报表窗 / 设置页这一轮（候选 15）的只读测量面。
    src/probes/PagePerfProbes.h
    src/probes/PagePerfProbes.cpp
    # 设置页与应用生命周期（ADR-0142–0146）：更新 / 关闭 / 自启 / 单实例。
    src/probes/ProbeLifecycle.h
    src/probes/ProbeLifecycle.cpp
    # 闹钟这一册（--probe-alarms / --debug-alarm-*）；同一分发入口。
    src/probes/AlarmProbes.h
    src/probes/AlarmProbes.cpp
    # 组之间共享的运行上下文：window / context / args / probeArgs。
    src/probes/RunContext.h
    # 窗口与截图组（从 runProbes 分出来的第三块）：--show / --grab-page / --debug-dump-*。
    # 主入口只有分发；每个窗口一个 .cpp，共用 ShowState 与那一大套探针依赖。
    src/probes/ProbeShow.h
    src/probes/ProbeShow.cpp
    src/probes/ProbeShowWindows.h
    src/probes/ProbeShowCommon.h
    src/probes/ProbeShowDetail.cpp
    src/probes/ProbeShowAddGoal.cpp
    src/probes/ProbeShowTimeline.cpp
    src/probes/ProbeShowBoard.cpp
    src/probes/ProbeShowQuick.cpp
    src/probes/ProbeShowVideo.cpp
    src/probes/ProbeShowReport.cpp
    src/probes/ProbeShowViewer.cpp
    src/probes/ProbeShowWidget.cpp
    # 对话框与主题组（从 ProbeRunner 分出来的第四块）。
    src/probes/ProbeUi.h
    src/probes/ProbeUi.cpp
    # 分析板调试组（第五块）。
    src/probes/ProbeBoardDebug.h
    src/probes/ProbeBoardDebug.cpp
    # 目标页 / 小组件 / 页面计时组（第六块）。
    src/probes/ProbeGoalsWidget.h
    src/probes/ProbeGoalsWidget.cpp
    # 窗口组与剩余诊断共用的屏幕辅助：重复文件名 / 上屏连拍。
    src/probes/ProbeScreen.h
    src/probes/ProbeScreen.cpp
    # 探针报告那两段共用写法（`writeProbeReport` / `describeFileRowLine`，票 12 提到共用：
    # 两个窗口的报告必须逐字段同形）。头文件即模块，只服务 `--debug-*`。
    src/probes/ProbeReport.h
    # 探针用的进程内存快照（--debug-timeline-mem）：WS 与 private 分开报。
    src/probes/ProcessMemory.h
    src/probes/ProcessMemory.cpp
    # 时间线窗的探针面（架构深化第八轮 / ADR-0038）：约 2600 行 `--debug-*` 流程 + 探针持有的
    # 仪表（friend 接缝）。窗口里只留一条 friend 声明与几行 `if (m_probes)` 挂载点，
    # 见 `probes/TimelineProbes.h` 的文件头。
    src/probes/TimelineProbes.h
    src/probes/TimelineProbes.cpp
    # 目标页的探针面（ADR-0038 的同一形状）：`--debug-goals-tab` 流程 + 探针持有的仪表。
    # 页面里只留一条 friend 声明、一个 `m_probes` 与几行 `if (m_probes)` 挂载点。
    src/probes/GoalsProbes.h
    src/probes/GoalsProbes.cpp
    src/MainWindow.h
    src/MainWindow.cpp
    src/appcontext.h
    # data/ 下的 DataChange 与 Settings 走 jiwei_data 那个静态库，GoalRepository 走
    # jiwei_goal_repository：**不要再列在这里**（app 与测试链接同一份源文件，列在这里
    # 会与库里的定义重复——Settings 带 Q_OBJECT，重复的 moc 会直接 LNK2005）。
    # durationtext 同理走 jiwei_data（它现在带 .cpp，测试要能链接到）。
    # 会话编排本体（控制器 / 注册表 / 接缝）走 jiwei_session 静态库；这里只放
    # 生产适配器——它是唯一同时认识 AppContext、GoalRepository 与 AudioService 的一层。
    src/session/SessionAdapters.h
    src/session/SessionAdapters.cpp
    src/audio/AudioService.h
    src/audio/AudioService.cpp
    # 应用内录音（票 09）：真的开麦克风、写 m4a、收尾与丢弃。只能真机验（规格明写"录音的失败
    # 路径第一版不写单测"），所以判定与文案全部留在 windows/VoiceRecording.h（纯口径、有单测），
    # 这一层只剩"把 Qt 的报错号端过去"。
    src/audio/VoiceRecorder.h
    src/audio/VoiceRecorder.cpp
    src/theme/Theme.h
    src/theme/Theme.cpp
    src/tray/TrayIcon.h
    src/tray/TrayIcon.cpp
    src/controls/HoverEffects.h
    src/controls/HoverEffects.cpp
    # 分析板两侧栏的展开/收起钮（2026-11）：面板标题旁的小柄 + 收起后画布边缘的圆钮。
    src/controls/PanelHandle.h
    # 悬停提示的样式继承（QToolTip 会继承被悬停控件的样式表，见文件头）：应用级事件过滤器。
    src/controls/TooltipStyle.h
    # 首帧之后的一次性 emoji 字形预热（彩色字体回退约 250–285ms，见文件头）。
    src/controls/GlyphWarmup.h
    src/controls/ImageStrip.h
    # 待存附件的排布（票 12）：缩略图排 + 语音播放条 + 其它文件行，**时间线"添加"面板与
    # 快速记录窗共用同一个控件**（"排布一致"因此靠的是只有一份实现）。带 Q_OBJECT（探针要按
    # 类型找它），所以必须列在这里让 AUTOMOC 处理它。
    src/controls/AttachmentPreviewArea.h
    # 录音条（票 09）：[录音 / 停止] [已录时长] [取消]。两个入口共用同一个控件——
    # 它只负责画与报事件，"要做什么"由窗口定（与 ImageStrip / AttachmentFileRow 同一条做法）。
    src/controls/VoiceRecordBar.h
    src/controls/CalendarDatePicker.h
    src/controls/CalendarDatePicker.cpp
    # 附件那两件"给用户一个交代"的事（票 12 提到共用）：被拒那些文件的那句话 + 延一拍再弹。
    # 两个窗口共用同一句、同一个时机——各写一份必然分家（一处延一拍、一处当场弹）。
    src/controls/AttachmentFeedback.h
    # 保存失败那一句（ADR-0039）：时间线两窗与设置页共用一份写法，正文只有这一处。
    src/controls/SaveFailureText.h
    # 保存期间的圆环进度（替代等待光标；按已处理图片数推进，不是无限转圈）。
    src/controls/SaveProgressOverlay.h
    src/controls/SaveProgressOverlay.cpp
    # 附件行的右键菜单：动作表 → 菜单控件那一小段（票 12 收成一处，附件行与语音播放条共用）。
    src/controls/AttachmentActionsMenu.h
    # 附件行的**行底盘**（架构审查候选 4）：两类附件行（其它文件行 / 语音内联播放条）共用的
    # 几何（36 + 8）、悬停底、右键菜单开合与两件共同动作（复制路径 / 打开所在目录）。
    src/controls/AttachmentRowChassis.h
    src/controls/ConfirmDialog.h
    src/controls/TextInputDialog.h
    src/controls/CustomComboBox.h
    src/controls/MenuPanel.h
    src/controls/NumberScroll.h
    src/controls/NumberScroll.cpp
    src/controls/ScrollSurface.h
    src/controls/VectorIcon.h
    src/controls/VectorIcon.cpp
    src/pages/goalrow.h
    src/pages/goals_dialogs.h
    src/pages/GoalDialogs.cpp
    # 目标选择菜单（从 goals_dialogs.h 分出来）：主窗口与小组件只连这一份；Q_OBJECT 要列在这里。
    src/pages/GoalSelectionMenu.h
    # 两扇目标对话框共用的表单控件与配色（无 Q_OBJECT，随对话框一起编）。
    src/pages/GoalFormWidgets.h
    src/pages/GoalCard.h
    src/pages/GoalCard.cpp
    src/pages/GoalsPage.h
    src/pages/GoalsPage.cpp
    # 目标页写流程：八入口 → 一次写、失败可见、写后后果、刷新一次（纯值 + 端口）。
    src/pages/GoalMutationFlow.h
    # 生产 adapter：请求 → GoalRepository::edit()；只有这一层认识写会话与 MutationResult。
    src/pages/GoalWriteAdapter.h
    src/pages/GoalWriteAdapter.cpp
    src/pages/HomePage.h
    src/pages/HomePage.cpp
    # 首页三态与三点式控件（01）：模式状态是纯口径（HomeMode.h，进 jiwei_app_common），
    # 控件只在 app 里（Q_OBJECT，AUTOMOC 要列头文件）。
    src/pages/HomeMode.h
    src/controls/HomeModeControl.h
    src/controls/HomeModeControl.cpp
    # 闹钟页（01 壳 / 02 读路径 / 03 增删改）：页签行 + 本页开关 + 列表 + 两扇对话框。
    src/controls/MiniSwitch.h
    # 编辑闹钟的时 / 分两列滚轮（只露三档，中间一条选中带）。
    src/controls/TimeWheelPicker.h
    src/pages/AlarmPage.h
    src/pages/AlarmPage.cpp
    # 页面派生值（ADR-0137）：纯头，页面只把 Tabs / Content / Rows / Ring 绑到控件。
    src/pages/AlarmPageView.h
    # 写流程（ADR-0139）：对话框 draft + 仓库写命令两个 adapter，重试 / 回滚政策在 module 里。
    src/pages/AlarmEditFlow.h
    # 响铃卡（ADR-0140）：自己持显示状态 / 逐条 label / 3px 进度 / 100ms 表。
    src/pages/AlarmLabel.h
    src/pages/AlarmRingCard.h
    src/pages/AlarmRingCard.cpp
    src/pages/AlarmDialogs.h
    src/pages/AlarmDialogs.cpp
    src/pages/PomodoroPage.h
    src/pages/PomodoroPage.cpp
    src/pages/SettingsPage.h
    src/pages/SettingsPage.cpp
    src/pages/StatsPage.h
    src/pages/StatsPage.cpp
    src/pages/TimerPage.h
    src/pages/TimerPage.cpp
    # 生产缩略图：Windows Shell 的进程外解码（实现票 13）。解码在 dllhost.exe 里，
    # 本进程只做一次 IShellItemImageFactory 调用；不在 app_common，因为探针/装配都在 app。
    src/windows/ShellThumbnailProvider.h
    src/windows/ShellThumbnailProvider.cpp
    # 遗留的进程内 Qt 解码器（只服务 --probe-video-thumb 与单测，生产卡片不再调用）。
    src/windows/video_thumbs.h
    src/windows/video_thumbs.cpp
    # 视频抽帧的会话内备忘（票 12 从时间线窗口提到共用：快速记录窗也要同一份）。
    src/windows/VideoThumbnailMemo.h
    # 图片缩略图的会话内备忘 + **尺寸来源**（架构审查候选 1）：卡片是同步构建的，要用尺寸当场
    # 定下几何；尺寸只读文件头，于是"摆"不再需要像素——收起时藏起来的图片因此一次都不解码。
    # 它**不吃 QtMultimedia**（图片解码在 QtGui 里），所以它的单测可以直接连 jiwei_app_common。
    src/windows/ImageThumbnailMemo.h
    # 媒体缓存的总预算 / 总账（架构审查候选 6 / ADR-0087）：图片、视频、容器头事实共用一本账。
    # 头文件即模块（纯 QtCore），三份备忘各自包含它。
    src/windows/MediaBudget.h
    # 窗口级录音会话（票 12）：录音器 + "谁在录" + 已录时长 + 失败反馈 + "点了保存但还在录"的
    # 补跑。时间线窗与快速记录窗各持有一个（同一个类，行为因此不会分家）。
    src/windows/VoiceRecordSession.h
    src/windows/quick_record.h
    # 其它文件那一行（票 06）。带 Q_OBJECT（探针要按类型找它），所以**必须**列在这里让
    # AUTOMOC 处理它——与 controls/ImageStrip.h 同一条理由。
    src/windows/AttachmentFileRow.h
    # 语音附件的内联播放条（票 10）。同样带 Q_OBJECT（探针按类型找它）。
    # 它**不持有播放状态**：状态在应用级 `jiwei_voice_playback`（见那个模块的文件头）。
    src/windows/VoicePlayerRow.h
    src/windows/ImageViewerWindow.h
    src/windows/ImageViewerWindow.cpp
    # 图片查看窗的显示预算（架构审查候选 6 / ADR-0069）：长边 2560 的纯口径，
    # "先问文件头再按预算解码"也收在这里；单测直接连 jiwei_app_common（解码在 QtGui）。
    src/windows/ImageViewerSizing.h
    src/windows/VideoPlayerWindow.h
    src/windows/VideoPlayerWindow.cpp
    src/windows/window_frame.h
    src/windows/window_frame.cpp
    # "打开所在目录"的判定（图片查看窗、视频播放窗、附件行三处共用一份）。**实现**
    # （file_reveal.cpp）在 jiwei_app_common：单测要链接它，而 app 目标不进测试。
    src/windows/file_reveal.h
    src/windows/QuickTimelineInputWindow.h
    src/windows/QuickTimelineInputWindow.cpp
    # 待存图片的后台小图解码 + 保存前的后台解原图 / 写 PNG（批量图片不占 UI 线程）。
    # 只服务 app，纯口径的解码/落盘仍在 app_common 的 AttachmentStore / AttachmentPipeline。
    src/windows/AttachmentImageLoader.h
    src/windows/AttachmentImageLoader.cpp
    src/windows/AttachmentSaveJob.h
    src/windows/AttachmentSaveJob.cpp
    src/windows/ReportWindow.h
    src/windows/ReportWindow.cpp
    src/windows/TimelineWindow.h
    src/windows/TimelineWindow.cpp
    # 分析板（Phase 2）：C 布局壳 + QGraphicsView 画布。卡片自绘；只有正在编辑的
    # 那一张临时挂 QGraphicsProxyWidget。
    src/windows/BoardTypography.h
    src/windows/BoardWindow.h
    src/windows/BoardWindow.cpp
    # 探针面（候选 05 第一批）：--debug-analysis-board 的流程；窗口只留一行转发。
    src/probes/BoardProbes.h
    src/probes/BoardProbes.cpp
    # 右栏（候选 03）：选中项工具 + 分组列表；窗口只收意图信号。
    src/windows/BoardInspector.h
    src/windows/BoardInspector.cpp
    # 写回端口的生产 adapter（落点 → GoalRepository::Edit）；准入与凭据在 BoardWriteBack。
    src/windows/GoalRepositoryWriteSink.h
    src/windows/GoalRepositoryWriteSink.cpp
    src/windows/BoardView.h
    src/windows/BoardView.cpp
    # 板内视频浮层（票 05）：原生 QVideoWidget 宿主 + 真 QWidget 控制条；可见性五条在
    # `BoardMediaVisibility.h`（纯口径、有单测），这一层只负责几何与控件。
    src/windows/BoardVideoOverlay.h
    src/windows/BoardVideoOverlay.cpp
    src/windows/BoardScene.h
    src/windows/BoardScene.cpp
    src/windows/BoardCardItem.h
    src/windows/BoardCardItem.cpp
    src/windows/BoardFrameItem.h
    src/windows/BoardFrameItem.cpp
    # 连线（Phase 4）：支持 / 反驳 / 导致 / 相关，锚点复用 BoardGeometry。
    src/windows/BoardLinkItem.h
    src/windows/BoardLinkItem.cpp
    # 来源栏（Phase 3）：时间线 / 附件 / 子目标三 tab + 搜索 + 拖放。
    src/windows/BoardSourceRail.h
    src/windows/BoardSourceRail.cpp
    # 听写：应用级引擎服务（真后端条件链接；见下方 JIWEI_HAVE_SHERPA）
    src/dictation/Service.h
    src/dictation/Service.cpp
    src/windows/WidgetWindow.h
    src/windows/WidgetWindow.cpp
    # 应用级更新检查（ADR-0142）：不归设置页；设置页只是观察者。
    src/update/UpdateService.h
    src/update/UpdateService.cpp
    ${CMAKE_CURRENT_BINARY_DIR}/app.rc
)
qt_add_resources(jiwei "app_resources"
    FILES resources/icon/jiwei.ico resources/icon/jiwei.png
)
target_include_directories(jiwei PRIVATE ${JIWEI_FFI_INCLUDE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/src)
# 预编译头：`jiwei` 是全仓最大的一个目标（250+ 源文件），每个 TU 都要重新解析同一组
# Qt Widgets 头。只放**跨模块稳定**的几个头；不要放项目自己的头，免得一处改动就让
# 整个 PCH 失效（那会把增量构建变慢）。
target_precompile_headers(jiwei PRIVATE
    <QApplication>
    <QString>
    <QVector>
    <QWidget>
)
target_link_libraries(jiwei PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Multimedia Qt6::MultimediaWidgets Qt6::Svg
    # 图片查看窗的解码 / 缩放（候选 08）：工作线程只产出 QImage，回 UI 线程装 QPixmap。
    Qt6::Concurrent
    jiwei_app_common
    jiwei_voice_playback
    jiwei_voice_player_backend
    jiwei_probe_catalog
    jiwei_lifecycle
    jiwei_data
    jiwei_goal_repository
    jiwei_session
    jiwei_alarms
    ${JIWEI_RUST_LIB}
    ${JIWEI_RUST_SYSTEM_LIBS}
    Shell32 User32 Gdi32 Dwmapi
)
add_dependencies(jiwei jiwei_rust_ffi)

# 音频资源随 exe 部署（QMediaPlayer 从磁盘读取）
add_custom_command(TARGET jiwei POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/resources/audio" "$<TARGET_FILE_DIR:jiwei>/Resources/audio"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/resources/audioCover" "$<TARGET_FILE_DIR:jiwei>/Resources/audioCover"
    COMMENT "copy audio resources"
    VERBATIM
)

# 可测的纯口径：app 与测试目标共用同一份源文件。
# 不复制到测试里各自编译一份——那样就成了"同一口径两份实现"，正是这套提取要消灭的东西。
# 新提一个纯口径模块时，把它的 .cpp 加到这里，然后在 tests/ 下加对应的 *Test.cpp。
#
# 这里的口径可以**问核心**（TimelineRows.cpp 的 `attachmentSourceOf` 就是问
# `jiwei_attachment_is_self_produced`）：本库经 jiwei_duration_text 已经带着 FFI 头路径与 Rust
# 静态库，所以"判据只有核心那一份实现"比"本库一个 FFI 都不碰"更重要。
add_library(jiwei_app_common STATIC
    # AppContext 的构造/析构/load 在这里：媒体缓存要完整类型，数据层不能拖进 QtGui。
    src/appcontext.cpp
    # load 单独一格：它引用 Watcher/Settings/StatsRepository，只链 goal_repository 的测试
    # 不该因为用一下析构就拖进整条启动装配。
    src/appcontext_load.cpp
    src/windows/TimelineRows.h
    src/windows/TimelineRows.cpp
    # 行内编辑会话（架构审查候选 01）：对象 / 存储态身份 / 留下的已存附件 / 待存项 / 编辑器
    # 守卫收成一个值对象；四种结束理由（写成 / 取消 / 记录没了 / 没写成）只有一处收尾。
    src/windows/EditSession.h
    src/windows/EditSession.cpp
    # 报表目标行（候选 15）：显示文案 / 搜索键 / 排序键在取数时算一次，
    # 搜索与换排序只产出下标；纯口径，单测不必建报表窗。
    src/windows/ReportRows.h
    src/windows/ReportRows.cpp
    # 报表渲染身份（ADR-0010 后续）：同一 query + generation 不重绘、失败保留旧画面。
    # 纯口径（只读快照类型），报表窗与单测共用这一份判定。
    src/windows/ReportRender.h
    # 分析板（Phase 1b）：板自己的数据/存储/几何/模板/写回载荷。
    # 都是纯口径：窗口只调用它们，测试不建板窗也能钉住行为。
    # 换目录的“先验证、后提交”状态（ADR-0165）：绑定 / 守卫已存过 / 提交一次。
    src/windows/BoardDataPath.h
    src/data/BoardModel.h
    src/data/BoardModel.cpp
    # 连线文本 / 颜色 / 粗细 / 形状预设（应用级小 JSON；四个默认文本 + 用户自定义）。
    src/data/BoardLinkPreset.h
    src/data/BoardLinkPreset.cpp
    src/data/BoardStore.h
    src/data/BoardStore.cpp
    src/windows/BoardGeometry.h
    src/windows/BoardLinkGraph.h
    src/windows/BoardDocumentPatch.h
    src/windows/BoardDocumentPatch.cpp
    src/windows/BoardDocumentSync.h
    # 补丁 → 场景增量（候选 05 / ADR-0105）：撤销/重做只动变了的项。
    src/windows/BoardSceneUpdate.h
    # 编辑意图（候选 01）：连带删除 / 区域归属 / 连线去重只在这里；补丁交给场景。
    src/windows/BoardEdit.h
    src/windows/BoardEdit.cpp
    # 板内播放（候选 02）：媒体角色 / 能不能播 / 点了做什么 / 卡面状态 / 键盘归属。
    src/windows/BoardPlayback.h
    src/windows/BoardPlayback.cpp
    # 板内媒体运行时（候选 05）：播放模型订阅 + 浮层 + 卡面 + 几何，窗口只转发。
    src/windows/BoardMediaRuntime.h
    src/windows/BoardMediaRuntime.cpp
    # 探针夹具（候选 05）：压力板的纯生成，不碰控件、不写报告。
    src/probes/BoardProbeFixtures.h
    src/probes/BoardProbeFixtures.cpp
    src/windows/BoardHistory.h
    src/windows/BoardHistory.cpp
    src/windows/BoardTemplates.h
    src/windows/BoardWriteBack.h
    src/windows/BoardWriteBack.cpp
    # Phase 3：来源 → 引用卡的纯映射（稳定 id / 去重 / 快照 / 墓碑 / 附件丢失）。
    src/windows/BoardSource.h
    src/windows/BoardSource.cpp
    # 右栏 feed（ADR-0120）：筛选/可见计数/五组内容只算一次，增量只算变了的卡。
    src/windows/BoardInspectorFeed.h
    src/windows/BoardInspectorFeed.cpp
    # 来源栏（候选 02 / ADR-0103）：模型只回答“第 i 行是什么”，行几何是纯口径。
    src/windows/BoardSourceModel.h
    src/windows/BoardSourceModel.cpp
    src/windows/BoardSourceRows.h
    # 板内视频浮层的可见性五条（票 05）：纯函数，单测不必建板窗/解码器。
    src/windows/BoardMediaVisibility.h
    # **附件区**的组装（纯的一半，候选 5 / ADR-0042）：出处 / 存在事实 / 分组 / 顺序，
    # 三个渲染点（卡片、编辑卡、待存预览）都读它。装配（建控件）在 app 侧：
    # `controls/AttachmentAreaView.h`。
    src/windows/AttachmentArea.h
    # 附件里**哪些成为行**的唯一结果（架构审查候选 03）：计划阶段按类别占位，可见行按本轮
    # 文件事实解析；估高、卡片组装与 `AttachmentArea` 都读这一份。纯口径、有单测。
    src/windows/AttachmentRows.h
    # "打开所在目录"的实际动作（图片查看窗、视频播放窗、附件行共用一份）：走 Shell 的
    # `SHOpenFolderAndSelectItems`，不拼 explorer 的命令行（引号会把它打回"文档"，见文件头）。
    # 放在这个库是因为 `FileRevealTest` 要链接它，而 app 目标不进测试。
    src/windows/file_reveal.h
    src/windows/file_reveal.cpp
    # **一条时间线条目行有多高**（架构审查候选 2 第 1 步）：纯口径、有测试——真正的虚拟化
    # 要靠它算窗口外那些行的位置与滚动范围（今天行高是"把控件建出来才有的涌现结果"）。
    # 它不碰控件也不碰磁盘，所以进这个库、不进 app。
    src/windows/RowHeight.h
    src/windows/RowHeight.cpp
    # **窗口计算**（同一件事的另一半）：视口滚到某处时该建哪几行、上下各留多高的空档。
    # 纯口径、有测试——它的唯一职责是"总高逐像素不变"，所以测试就那么断言。
    src/windows/RowWindow.h
    src/windows/RowWindow.cpp
    # 流式布局（从 timeline_images.h 分出来）：几何独立于缩略图控件与输入框。
    src/controls/FlowLayout.h
    src/controls/FlowLayout.cpp
    # 带听写 / 拖放 / 长高的多行输入框（从 timeline_images.h 分出来）。
    src/controls/TimelineTextEdit.h
    src/controls/TimelineTextEdit.cpp
    # 缩略图呈现控件（从 timeline_images.h 分出来）：图片可点/可删、视频帧或兜底。
    src/windows/ThumbnailWidgets.h
    src/windows/ThumbnailWidgets.cpp
    # 附件的字节与位置（落盘 / 路径解析 / MIME 捕获）：实现搬进 .cpp，接口只有六个函数。
    # 它从 `timeline_images.h` 里分出来，是为了让"只想知道附件在哪"的模块（分析板、探针、
    # 图片查看窗、附件管道）不必再包含整套缩略图控件与 Theme。
    src/windows/AttachmentStore.h
    src/windows/AttachmentStore.cpp
    # 附件的纯口径：扩展名 → 类别 / 图标（票 05 立、票 06 加图标表）。
    # 头文件即模块（全是 inline 纯函数），列进来是为了 IDE 与"它属于哪个库"一眼可见。
    src/windows/AttachmentKinds.h
    # 附件那一行的呈现口径：大小文案 + 点开之后的反馈判定（票 06）。
    src/windows/AttachmentDisplay.h
    # 附件的文件事实（exists + size，架构审查候选 05）：一次量盘、值传下去；
    # 行控件只呈现它，不再自己 `QFileInfo`。
    src/windows/AttachmentFileFacts.h
    # 附件的拖放口径：拖/挑进来的文件挂不挂得上、挂不上时说什么（票 07）。
    src/windows/AttachmentDrop.h
    # 附件待存管道（票 12）：一批文件 → 待存项（归类 + 拦截）、待存项 → 可落盘的那份附件列表、
    # "什么算有内容"、移除一项待存项。时间线"添加"面板与快速记录窗**共用这一份**。
    src/windows/AttachmentPipeline.h
    # 视频抽帧的**异步那一半**（架构审查候选 3 / ADR-0084）：一条抽帧线程 + 请求合并 + 取消。
    # 与 `VideoThumbnailMemo.h` 一起进来：备忘的同步 `get()` 仍给编辑卡/预览，卡片的懒抽帧
    # 走 `request()`（真解码器由 app 注入，所以这一层不链 QtMultimedia）。
    src/windows/VideoThumbnailMemo.cpp
    # 图片缩略图的**异步那一半**（架构审查候选 09）：一条图片解码线程 + 请求合并 + 取消。
    # 头仍然住在 app 侧（QtGui 的 `QImageReader`）；.cpp 放进这个库是为了板卡的测试支持
    # 也能链接到 `request()`——与 `VideoThumbnailMemo.cpp` 同一条位置。
    src/windows/ImageThumbnailMemo.cpp
    # 抽帧的安全阀（纯口径）：超大/超高分辨率视频不抽帧，回落成图标 + 时长。
    # 4K 录屏会让 Qt Multimedia 后端长时间占住解码器，板窗在后台再回来时曾连带 GUI 线程卡死。
    src/windows/VideoThumbnailPolicy.h
    # 视频缩略图的视觉原语（票 06 / 实现票 01）：兜底图标、时长角标、16:9 兜底盒与
    # "有帧时按比例放进框"的尺寸规则。时间线控件与分析板卡共用这一份，肉眼才对得上。
    src/windows/video_thumb_paint.h
    # 丢失附件的呈现口径：哪些丢了、丢了的画成什么、右键给哪些动作（票 08）。
    src/windows/MissingAttachment.h
    # 活实例表（架构审查候选 6）：一个类型此刻活着的实例有哪些——播放模型与录音会话共用
    # 这一份机制（`live_instances::add / remove / all / others`）；策略不在这里。
    src/windows/LiveInstances.h
    # 录音的纯口径：落在哪、叫什么格式、录音中界面上该出现什么、录不成时说哪句话（票 09）。
    src/windows/VoiceRecording.h
    src/pages/GoalStatusSlots.h
    src/pages/GoalStatusSlots.cpp
    # 目标页的查询树与卡片池（ADR-0038 后续）：DFS 父链校验 / 子索引 / 顶层索引，
    # 以及 id → 卡、挂载、展开态、退役规则。纯数据 + 注入建卡，单测不建 GoalsPage。
    src/pages/GoalQueryTree.h
    src/pages/GoalQueryTree.cpp
    src/pages/GoalCardPool.h
    # 详情窗的编辑会话（ADR-0164）：字段位 / 打开时基线 / 只交脏字段的掩码。
    # 纯值对象，不碰控件与 FFI，单测直接打在它上面。
    src/data/GoalFields.h
    src/pages/GoalDetailForm.h
    src/pages/GoalDetailForm.cpp
    # 首页三态（01）：模式状态与两条切换口径是纯口径，HomeModeTest 直接测它。
    src/pages/HomeMode.h
    # 音频优先级（07）：响铃期间自动提示音让路 / 试听与白噪音不受影响；纯判据，无 QtMultimedia。
    src/audio/AudioPriority.h
    src/data/StatsDelta.h
    src/data/StatsDelta.cpp
    src/controls/SessionIcons.h
    # 可定位进度条（点击跳转 + 悬停读数 + 松手才定位）：视频播放窗与语音内联播放条共用这一颗。
    # 判定（鼠标 x → 取值）是纯函数，与控件一起被单测钉住。
    src/controls/SeekSlider.h
    src/controls/SeekSlider.cpp
    # 卡片正文（换行按"任意位置可断"、最多 N 行 + 省略号 + 展开）：判定是纯函数（有单测），
    # 控件自己画（`QLabel` 的换行只断词、而且会把整列撑宽，见那个文件头）。
    src/controls/CardText.h
    src/controls/CardText.cpp
    # "最多 N 行、超出的在它自己那块里滚"的容器（预览区 / 编辑卡 / 卡片三处共用这一份）。
    src/controls/CappedScrollArea.h
    # 「展开/收起这类改变高度的一下」要的两件事：冻住重绘 + 当场把布局算完（目标卡片与
    # 时间线卡片共用这一份，见那个文件头）。
    src/controls/LayoutSettle.h
    # 卡片上那一行「展开更多 / 收起」（附件区末尾那颗）：与正文那一行共用同一份观感
    # （`card_text::paintLinkRow`），整行都是落点。
    src/controls/LinkRow.h
    # 整张输入卡都能接住拖进来的文件（票 07 的接收面扩张）：头文件即模块（一个事件过滤器），
    # 时间线两张卡与快速记录窗共用这一份判定。
    src/controls/AttachmentDropTarget.h
    src/controls/WhiteNoiseButton.h
    src/controls/WhiteNoiseButton.cpp
    # 隐藏页刷新闸门（架构审查候选 2 / ADR-0065）：纯口径，统计页与目标页共用
    # "可见就刷、不可见只记脏、显示时补一次"。头文件即模块（全 inline）。
    src/controls/RefreshGate.h
    # 搜索框单次去抖（架构审查候选 3 / ADR-0066）：与时间线搜索同一口径的
    # 200ms 单次表；只回答"什么时候刷一次"，不碰查询语义（头文件即模块，全 inline）。
    src/controls/SearchDebounce.h
    # 启动预热的"一步一让"队列（架构审查候选 2 / ADR-0072）：一步一拍，
    # 主窗把统计/目标/设置的预热排进去，用户一点侧栏就让余下的停掉。
    src/controls/IdleWarmup.h
    src/controls/RowHost.h
    src/controls/RowHost.cpp
    # Theme 也进来：白噪音的呈现口径要解析 ThemeColor 角色（决策本身仍是纯函数）
    src/theme/Theme.h
    src/theme/Theme.cpp
)
target_include_directories(jiwei_app_common PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
# 需要 Widgets：applyDeltaToLabel 落在 QLabel 上（Qt6::Widgets 会带上 Core/Gui）。
# 需要 Dwmapi：Theme.cpp 里 setWindowDarkMode 用 DwmSetWindowAttribute（标题栏暗色跟随）。
target_link_libraries(jiwei_app_common PUBLIC Qt6::Widgets Dwmapi jiwei_duration_text Shell32 Ole32
    jiwei_voice_playback)

# 语音附件的内联播放模型（票 10）：**"当前在响的是谁"唯一那一处**。
#
# 为什么单独一个库（而不是塞进 jiwei_app_common）：它的后端是 QtMultimedia
# （`windows/MediaPlayerBackend.cpp`，在 app 那边），而 `jiwei_app_common` 被 18 个测试目标
# 链接——塞进去等于让每个测试都去链 QtMultimedia 的解码器。所以这一层只有**模型与接口**
# （纯的、有单测），真后端单独一个静态库，只给 app 与那一条真后端测试。
add_library(jiwei_voice_playback STATIC
    src/windows/MediaPlayback.h
    # 唯一解码名额（决定票 07）：视频播放占着，抽帧线程在它上面等。
    src/windows/MediaDecodeGate.h
    # 一段音频有多长——**不装载解码器**，直接读容器头（WAV / MP4 家族）。
    # 放在这里而不是真后端里：播放条上每一行都要写时长，而播放器同一时刻只装着一条；
    # 判定是纯的（喂字节进去、时长出来），所以它与模型一起被单测钉住。
    src/windows/MediaFacts.h
    src/windows/MediaFacts.cpp
    # 媒体事实（容器头）的**会话内备忘**（架构审查候选 4）：语音那一行建出来时要时长、
    # 播放模型换到一条时又要一次——两处都问它，同一段音频因此只读一次容器头。它只碰 QFile
    # （不吃 QtMultimedia/QtGui），所以跟着 MediaFacts 住这一层，`MediaPlayback` 才拿得到它。
    src/windows/MediaFactsMemo.h
)
target_include_directories(jiwei_voice_playback PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
# 只要 Core（QObject/QString/QFile）与 durationtext（时长文案那一份口径）。
target_link_libraries(jiwei_voice_playback PUBLIC Qt6::Core jiwei_duration_text)

# 真后端（QtMultimedia：QMediaPlayer + QAudioOutput 装一条语音、报状态/位置/时长/错误）。
# 与模型分开成一个库的理由见上：单元测试不必链解码器，而真后端那条测试**显式**链它。
add_library(jiwei_voice_player_backend STATIC
    src/windows/MediaPlayerBackend.h
    src/windows/MediaPlayerBackend.cpp
)
target_include_directories(jiwei_voice_player_backend PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(jiwei_voice_player_backend PUBLIC
    jiwei_voice_playback Qt6::Multimedia Qt6::MultimediaWidgets)

# 应用生命周期与更新口径（ADR-0142–0146）：纯判据 + 网络检查器 + 注册表 / 命名管道。
#
# 只链 QtCore / QtNetwork / Advapi32：设置页、探针与 e2e 共用同一份实现；测试目标
# 不必把 Widgets / Theme / Rust 数据层拖进来。
add_library(jiwei_lifecycle STATIC
    src/update/Version.h
    src/update/Version.cpp
    src/update/Manifest.h
    src/update/Manifest.cpp
    src/update/UpdatePolicy.h
    src/update/UpdatePolicy.cpp
    src/update/UpdateChecker.h
    src/update/UpdateChecker.cpp
    src/update/UpdateSources.h
    src/lifecycle/CloseBehavior.h
    src/lifecycle/ClosePolicy.h
    src/lifecycle/ClosePolicy.cpp
    src/lifecycle/AutostartContract.h
    src/lifecycle/AutostartContract.cpp
    src/lifecycle/SingleInstanceArgs.h
    src/lifecycle/SingleInstanceArgs.cpp
    src/lifecycle/SingleInstance.h
    src/lifecycle/SingleInstance.cpp
    src/lifecycle/Autostart.h
    src/lifecycle/Autostart.cpp
)
target_include_directories(jiwei_lifecycle PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(jiwei_lifecycle PUBLIC Qt6::Core Qt6::Network Advapi32)

# 探针目录：一个 flag 一行（`--probe-list` 打印它，ProbeCatalogTest 盯着它）。
#
# 单独一个库是因为它**只依赖 Qt6::Core**（纯字符串表），而测试要能链接它；塞进
# jiwei_app_common 会把 Widgets 与 Theme 一起拖进测试目标。
add_library(jiwei_probe_catalog STATIC
    src/probes/ProbeArgs.h
    src/probes/ProbeArgs.cpp
    src/probes/ProbeCatalog.h
    src/probes/ProbeCatalog.cpp
)
target_include_directories(jiwei_probe_catalog PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(jiwei_probe_catalog PUBLIC Qt6::Core)

# 语音听写的模型存放与校验（票 02）：纯口径（QtCore），下载器、引擎、探针共用。
# 单独一个库的理由与 probe_catalog 同：测试只该链 QtCore，不必把 Widgets/Theme 拖进来。
add_library(jiwei_dictation_core STATIC
    src/dictation/ModelStore.h
    src/dictation/ModelStore.cpp
    src/dictation/ModelCatalog.h
    src/dictation/ModelCatalog.cpp
    src/dictation/ModelVerify.h
    src/dictation/ModelVerify.cpp
    src/dictation/ModelDownloader.h
    src/dictation/ModelDownloader.cpp
    src/dictation/Engine.h
    src/dictation/Engine.cpp
    src/dictation/FakeRecognizer.h
    src/dictation/Microphone.h
    src/dictation/MicrophoneRegistry.h
    src/dictation/MicrophoneRegistry.cpp
    src/dictation/Resampler.h
    src/dictation/Resampler.cpp
    src/dictation/TextRules.h
    src/dictation/TextRules.cpp
    src/dictation/Segmenter.h
    src/dictation/Segmenter.cpp
    src/dictation/Capture.h
    src/dictation/FakeCapture.h
    src/dictation/Session.h
    src/dictation/Session.cpp
)
target_include_directories(jiwei_dictation_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
# Concurrent：模型校验在工作线程（C2），与 data/DataChange 的异步指纹同一套做法。
target_link_libraries(jiwei_dictation_core PUBLIC Qt6::Core Qt6::Network Qt6::Concurrent)

# 听写采集（票 04）：QAudioSource。单独一个库，理由与 voice_player_backend 同——
# 纯口径测试不该为了跑一次单元测试去链 QtMultimedia。
add_library(jiwei_dictation_audio STATIC
    src/dictation/DictationCapture.h
    src/dictation/DictationCapture.cpp
)
target_include_directories(jiwei_dictation_audio PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(jiwei_dictation_audio PUBLIC jiwei_dictation_core Qt6::Multimedia)

# 听写编排（C4）：窗口级 UI module（采集 + 会话 + 目标/锚点/插入 + 提示回调 + 按钮状态）。
# 两个窗口共用；它是 UI，所以放 Widgets 这一档，不被纯口径测试拖进来（只有它的测试链它）。
add_library(jiwei_dictation_ui STATIC
    src/windows/DictationController.h
    src/windows/DictationController.cpp
)
target_include_directories(jiwei_dictation_ui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(jiwei_dictation_ui PUBLIC
    jiwei_app_common jiwei_dictation_core jiwei_dictation_audio Qt6::Widgets)

# 真识别后端（票 06）：sherpa-onnx 预编译库（Windows x64 / MD / Release）。
# 找不到就跳过——纯口径测试与界面仍能构建；有库时 SherpaRecognizer 与它的真机测试才出现。
set(JIWEI_SHERPA_ONNX_ROOT "${CMAKE_SOURCE_DIR}/build/deps/sherpa-onnx" CACHE PATH
    "sherpa-onnx prebuilt root (include/ + lib/)")
if(EXISTS "${JIWEI_SHERPA_ONNX_ROOT}/include/sherpa-onnx/c-api/c-api.h"
   AND EXISTS "${JIWEI_SHERPA_ONNX_ROOT}/lib/sherpa-onnx-c-api.lib")
    add_library(jiwei_sherpa_c_api SHARED IMPORTED)
    set_target_properties(jiwei_sherpa_c_api PROPERTIES
        IMPORTED_IMPLIB "${JIWEI_SHERPA_ONNX_ROOT}/lib/sherpa-onnx-c-api.lib"
        IMPORTED_LOCATION "${JIWEI_SHERPA_ONNX_ROOT}/lib/sherpa-onnx-c-api.dll"
        INTERFACE_INCLUDE_DIRECTORIES "${JIWEI_SHERPA_ONNX_ROOT}/include")
    add_library(jiwei_onnxruntime SHARED IMPORTED)
    set_target_properties(jiwei_onnxruntime PROPERTIES
        IMPORTED_IMPLIB "${JIWEI_SHERPA_ONNX_ROOT}/lib/onnxruntime.lib"
        IMPORTED_LOCATION "${JIWEI_SHERPA_ONNX_ROOT}/lib/onnxruntime.dll")

    add_library(jiwei_dictation_sherpa STATIC
        src/dictation/SherpaRecognizer.h
        src/dictation/SherpaRecognizer.cpp
    )
    target_include_directories(jiwei_dictation_sherpa PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(jiwei_dictation_sherpa PUBLIC
        jiwei_dictation_core jiwei_sherpa_c_api jiwei_onnxruntime)
    set(JIWEI_HAVE_SHERPA TRUE)
else()
    set(JIWEI_HAVE_SHERPA FALSE)
endif()

# 听写：app 目标链听写核心与采集；有预编译库时再链真后端，并把 DLL 放到 exe 旁。
target_link_libraries(jiwei PRIVATE jiwei_dictation_core jiwei_dictation_audio jiwei_dictation_ui)
if(JIWEI_HAVE_SHERPA)
    target_link_libraries(jiwei PRIVATE jiwei_dictation_sherpa)
    target_compile_definitions(jiwei PRIVATE JIWEI_HAVE_SHERPA=1)
    add_custom_command(TARGET jiwei POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${JIWEI_SHERPA_ONNX_ROOT}/lib/sherpa-onnx-c-api.dll"
                "${JIWEI_SHERPA_ONNX_ROOT}/lib/onnxruntime.dll"
                "${JIWEI_SHERPA_ONNX_ROOT}/lib/onnxruntime_providers_shared.dll"
                "$<TARGET_FILE_DIR:jiwei>"
        COMMENT "copy sherpa-onnx runtime -> jiwei")
endif()

# 目标数据门面：批次扁平行装配（GoalRepository）与它依赖的 FFI 静态库。
# 单独一个库是为了让 GoalRowsBatchTest 能直接测它——app 与测试仍旧链接同一份源文件。
add_library(jiwei_goal_repository STATIC
    src/data/GoalRepository.h
    src/data/GoalRepository.cpp
    # 时间线附件的形状与编码（ADR-0039）：写会话的两个时间线入口在这里收发它们。
    src/data/TimelineAttachments.h
)
target_include_directories(jiwei_goal_repository PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src ${JIWEI_FFI_INCLUDE_DIR})
target_link_libraries(jiwei_goal_repository PUBLIC
    jiwei_core_guard jiwei_datachange Qt6::Core ${JIWEI_RUST_LIB} ${JIWEI_RUST_SYSTEM_LIBS})
add_dependencies(jiwei_goal_repository jiwei_rust_ffi)

# 时长文案：核心给的复合时长（经 FFI）与小时口径（本仓库）。
#
# 为什么单独一个库：它同时被 jiwei_app_common（StatsDelta 要用小时换算）与 jiwei_data
# 依赖，塞进任何一个都会形成环（jiwei_data 没有 FFI 头路径，jiwei_app_common 的源码本不该
# 自己拉 FFI——但这条已经被"口径只有核心一份实现"盖过，见上面 jiwei_app_common 那段）。
# 单独一个库也让 DurationTextTest 能直接测它，不牵出整棵依赖树。
add_library(jiwei_duration_text STATIC
    src/durationtext.h
    src/durationtext.cpp
)
target_include_directories(jiwei_duration_text PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src ${JIWEI_FFI_INCLUDE_DIR})
target_link_libraries(jiwei_duration_text PUBLIC
    jiwei_core_guard Qt6::Core ${JIWEI_RUST_LIB} ${JIWEI_RUST_SYSTEM_LIBS})
add_dependencies(jiwei_duration_text jiwei_rust_ffi)

# 数据文件变更令牌（DataChange）：**只依赖 Qt Core / Concurrent**，单独一个库是因为
# `GoalRepository::edit()` 要在写会话结束时对齐 `Watcher` 的基线与指纹（ADR-0151）。
# 把它塞进 jiwei_data 会让 `jiwei_goal_repository` 反向依赖 Settings/Stats/Alarms 一整层，
# 而 GoalRowsBatchTest 只想要目标门面 + 一个令牌。
add_library(jiwei_datachange STATIC
    src/data/DataChange.h
    src/data/DataChange.cpp
)
target_include_directories(jiwei_datachange PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src ${JIWEI_FFI_INCLUDE_DIR})
target_link_libraries(jiwei_datachange PUBLIC Qt6::Core Qt6::Concurrent)

# 数据文件变更令牌（DataChange）与设置读侧（Settings）——两件互相咬合的事：
# 令牌发现 settings.json 变了 → Settings::reload() 丢快照。令牌本身拆在 jiwei_datachange
# （见上），这里仍然持有设置/统计/闹钟门面；DataChangeTest 直接链这一层即可。
add_library(jiwei_data STATIC
    src/data/Settings.h
    src/data/Settings.cpp
    src/data/SettingsForm.h
    src/data/SettingsForm.cpp
    src/data/SettingsText.h
    src/data/SettingsText.cpp
    src/data/SoundSources.h
    src/data/SoundSources.cpp
    # 报表查询的值对象（区间 + 加载日）：真实相等/哈希，替代旧的 qint64 位拼接键。
    src/data/ReportQuery.h
    # 报表窗的窄读接缝（ADR-0010 后续）：只暴露 load(query) + changed()，
    # 生产 adapter 包 StatsRepository；报表窗因此不再依赖 AppContext。
    src/data/ReportReader.h
    src/data/ReportReader.cpp
    src/data/StatsRepository.h
    src/data/StatsRepository.cpp
    src/data/Alarms.h
    # 闹钟写失败的类别（ADR-0138）：核心原文 → 类别只在这里适配一次。
    src/data/AlarmErrors.h
    src/data/AlarmRepository.h
    src/data/AlarmRepository.cpp
)
target_include_directories(jiwei_data PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src ${JIWEI_FFI_INCLUDE_DIR})
target_link_libraries(jiwei_data PUBLIC
    jiwei_core_guard jiwei_datachange jiwei_duration_text Qt6::Widgets Qt6::Concurrent
    ${JIWEI_RUST_LIB} ${JIWEI_RUST_SYSTEM_LIBS})
add_dependencies(jiwei_data jiwei_rust_ffi)

# 会话编排的接缝（架构审查 06）：控制器与注册表只认四个动作 + 计时句柄，
# 不认 AppContext / AudioService。测试用四个假实现，不链 QtMultimedia。
# `TimerHandles` 仍要 Settings（按当前设置建句柄），所以依赖 jiwei_data；
# 但不再需要 GoalRepository、AppContext 或音频后端。
# 闹钟到点判定与调度（05）：纯判定 + QTimer 外壳，只读注入的快照，不碰音频 / UI / 文件。
# 单独一个库只链 Qt6::Core（`data/Alarms.h` 是纯值类型），测试不必拖进整棵数据层。
add_library(jiwei_alarms STATIC
    src/alarms/alarm_decision.h
    src/alarms/alarm_decision.cpp
    # 响铃纯值（ADR-0137）：controller 与页面派生 module 共用，不碰 QObject。
    src/alarms/AlarmRing.h
    # 托盘气泡文案（ADR-0154）：只读响铃值，Win32 只负责拷贝。
    src/alarms/AlarmBalloon.h
    src/alarms/AlarmBalloon.cpp
    src/alarms/AlarmScheduler.h
    src/alarms/AlarmScheduler.cpp
    src/alarms/AlarmRingController.h
    src/alarms/AlarmRingController.cpp
)
target_include_directories(jiwei_alarms PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(jiwei_alarms PUBLIC Qt6::Core)

add_library(jiwei_session STATIC
    src/session/SessionPorts.h
    src/session/TimerHandles.h
    src/session/SessionConflict.h
    src/session/SessionConflict.cpp
    src/session/SessionController.h
    src/session/SessionController.cpp
    src/session/SessionRegistry.h
    src/session/SessionRegistry.cpp
    src/session/TimerKind.h
)
target_include_directories(jiwei_session PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src ${JIWEI_FFI_INCLUDE_DIR})
target_link_libraries(jiwei_session PUBLIC Qt6::Core jiwei_data)
add_dependencies(jiwei_session jiwei_rust_ffi)

# core/：跨数据模块共用的 FFI 基本面（错误文本 + 两个守卫）。
#
# 单独一个库是必须的，不是洁癖：`jiwei_goal_repository` 与 `jiwei_data` 都要用它，
# 把它各自编进两者会变成"同一口径两份实现"（这个仓库反复踩过的坑），而让
# `jiwei_app_common` 去链 Rust 又会把 Rust 静态库拖成所有测试目标的依赖。
# 不链 Qt 的 Widgets/Gui，只要 Core（QString）。
add_library(jiwei_core_guard STATIC
    src/core/Guard.h
    src/core/CoreError.h
    src/core/CoreError.cpp
)
target_include_directories(jiwei_core_guard PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src ${JIWEI_FFI_INCLUDE_DIR})
target_link_libraries(jiwei_core_guard PUBLIC
    Qt6::Core ${JIWEI_RUST_LIB} ${JIWEI_RUST_SYSTEM_LIBS})
add_dependencies(jiwei_core_guard jiwei_rust_ffi)

# 控制台自检程序：验证 C++ → Rust FFI 链路（链接同一静态库）
add_executable(jiwei-ffi-check src/ffi_check.cpp)
target_include_directories(jiwei-ffi-check PRIVATE ${JIWEI_FFI_INCLUDE_DIR})
target_link_libraries(jiwei-ffi-check PRIVATE
    ${JIWEI_RUST_LIB}
    ${JIWEI_RUST_SYSTEM_LIBS}
)
add_dependencies(jiwei-ffi-check jiwei_rust_ffi)

# C++ 单元测试：app/tests/ 下每个 *Test.cpp 一个可执行目标，注册进 CTest。
# 跑法：ctest --preset win-release
# 目标名 → 额外链接库（默认只连 jiwei_app_common）；纯口径模块不需要额外依赖。
set(JIWEI_EXTRA_TEST_LIBS_GoalRowsBatchTest jiwei_goal_repository)
set(JIWEI_EXTRA_TEST_LIBS_GoalsEditTest jiwei_goal_repository jiwei_data)
# 详情窗的值对象（GoalDetails）：一次窄查询取齐四个字段 + 类型/时间/时长。
set(JIWEI_EXTRA_TEST_LIBS_GoalDetailsTest jiwei_goal_repository jiwei_data)
set(JIWEI_EXTRA_TEST_LIBS_DataChangeTest jiwei_data)
set(JIWEI_EXTRA_TEST_LIBS_SettingsTest jiwei_data)
set(JIWEI_EXTRA_TEST_LIBS_SettingsFormTest jiwei_data)
# `MediaCacheStoreTest` 直接摸一次容器头事实（验证三份备忘共用同一本账）→ 需要 MediaFacts.cpp。
set(JIWEI_EXTRA_TEST_LIBS_MediaCacheStoreTest jiwei_voice_playback)
set(JIWEI_EXTRA_TEST_LIBS_DurationTextTest jiwei_duration_text)
set(JIWEI_EXTRA_TEST_LIBS_StatsRepositoryTest jiwei_data jiwei_goal_repository)
# 报表读接缝：adapter 直接包 `StatsRepository`，所以要链数据层（Rust FFI 跟着来）。
set(JIWEI_EXTRA_TEST_LIBS_ReportReaderTest jiwei_data)
set(JIWEI_EXTRA_TEST_LIBS_AlarmRepositoryTest jiwei_data)
# 闹钟判定 / 调度（05）：只链判定与调度那一层，不链数据门面。
set(JIWEI_EXTRA_TEST_LIBS_AlarmDecisionTest jiwei_alarms)
set(JIWEI_EXTRA_TEST_LIBS_AlarmSchedulerTest jiwei_alarms)
# 响铃状态机（06）：假时钟 + 假音频 + 假仓库 / 调度器端口，不碰真实播放器。
set(JIWEI_EXTRA_TEST_LIBS_AlarmRingTest jiwei_alarms)
# 托盘气泡文案（ADR-0154）：纯派生，只链闹钟值那一层。
set(JIWEI_EXTRA_TEST_LIBS_AlarmBalloonTest jiwei_alarms)
set(JIWEI_EXTRA_TEST_LIBS_ProbeCatalogTest jiwei_probe_catalog)
set(JIWEI_EXTRA_TEST_LIBS_ProbeArgsTest jiwei_probe_catalog)
# 版本 / 更新 / 关闭 / 自启 / 单实例：纯口径 + 网络 + 注册表，只链 jiwei_lifecycle。
set(JIWEI_EXTRA_TEST_LIBS_VersionTest jiwei_lifecycle)
set(JIWEI_EXTRA_TEST_LIBS_UpdateManifestTest jiwei_lifecycle)
set(JIWEI_EXTRA_TEST_LIBS_UpdatePolicyTest jiwei_lifecycle)
set(JIWEI_EXTRA_TEST_LIBS_UpdateCheckerTest jiwei_lifecycle)
set(JIWEI_EXTRA_TEST_LIBS_ClosePolicyTest jiwei_lifecycle)
set(JIWEI_EXTRA_TEST_LIBS_AutostartContractTest jiwei_lifecycle)
set(JIWEI_EXTRA_TEST_LIBS_AutostartRegistryTest jiwei_lifecycle)
set(JIWEI_EXTRA_TEST_LIBS_SingleInstanceArgsTest jiwei_lifecycle)
set(JIWEI_EXTRA_TEST_LIBS_AppVersionTest jiwei_lifecycle)
# 互斥口径的纯函数现在住 jiwei_session（与控制器同一份实现）。
set(JIWEI_EXTRA_TEST_LIBS_SessionConflictTest jiwei_session)
# 控制器的四个接缝测试：只需要 jiwei_session + 四个假实现，不链音频后端。
set(JIWEI_EXTRA_TEST_LIBS_SessionControllerTest jiwei_session)
# 丢失附件那一票要测"取数这一层不会把丢了的附件摘掉"：走真实路径（写 goals.json →
# 时间线句柄 → 编码文本），所以连目标数据门面（它带着 FFI 头与 Rust 静态库）。
set(JIWEI_EXTRA_TEST_LIBS_MissingAttachmentTest jiwei_goal_repository)
# 模型存放与校验（票 02）：纯 QtCore，不碰 Widgets。
set(JIWEI_EXTRA_TEST_LIBS_ModelStoreTest jiwei_dictation_core)
# 模型目录（C1）：默认 ASR、按 id 查、文件 role、大小合计。
set(JIWEI_EXTRA_TEST_LIBS_ModelCatalogTest jiwei_dictation_core)
# 听写编排（C4）：真 QTextEdit + 假引擎；插入/空/失败/状态/保存补跑。
set(JIWEI_EXTRA_TEST_LIBS_DictationControllerTest jiwei_dictation_ui)
# 模型校验（C2）：一遍流式、逐文件结果、可取消；几 KB 夹具就能钉住。
set(JIWEI_EXTRA_TEST_LIBS_ModelVerifyTest jiwei_dictation_core)
# 下载器（票 02）：本地 HTTP 服务器 + 真 tar，验续传、404、坏包与安装。
set(JIWEI_EXTRA_TEST_LIBS_ModelDownloaderTest jiwei_dictation_core)
# 引擎接缝（票 06）：假后端 + 真 worker 线程，不装模型。
set(JIWEI_EXTRA_TEST_LIBS_DictationEngineTest jiwei_dictation_core)
# 麦克风登记处与重采样（票 04）：纯口径。
set(JIWEI_EXTRA_TEST_LIBS_MicrophoneRegistryTest jiwei_dictation_core)
set(JIWEI_EXTRA_TEST_LIBS_ResamplerTest jiwei_dictation_core)
# 采集的失败档（票 04）：空设备，不碰真麦克风。
set(JIWEI_EXTRA_TEST_LIBS_DictationCaptureTest jiwei_dictation_audio Qt6::Multimedia)
# 文本规则（票 05）：纯函数，不碰引擎。
set(JIWEI_EXTRA_TEST_LIBS_TextRulesTest jiwei_dictation_core)
# 切段（票 03）：纯口径，15/30 秒边界不必真等半分钟。
set(JIWEI_EXTRA_TEST_LIBS_SegmenterTest jiwei_dictation_core)
# 会话（票 03）：假采集 + 假后端，不开麦克风、不装模型。
set(JIWEI_EXTRA_TEST_LIBS_DictationSessionTest jiwei_dictation_core)
# 分析板叠放（2026-11）：要真的建 QGraphicsScene/卡项，而场景与卡项只在 app 目标里编译。
# 测试单独把这几份编进一个小库（不进 app 的其它代码），既不动 app 目标，也不把
# QGraphicsView 这一层塞进被几十个测试共用的 jiwei_app_common。
add_library(jiwei_board_scene_test_support STATIC EXCLUDE_FROM_ALL
    src/windows/BoardScene.cpp
    src/windows/BoardView.cpp
    src/windows/BoardCardItem.cpp
    src/windows/BoardFrameItem.cpp
    src/windows/BoardLinkItem.cpp
    src/windows/VideoThumbnailMemo.cpp
    # 板内视频出口的 hide→show 回归（2026-11 黑屏）：运行时 / 原生浮层 / 播放判据都在
    # app 目标里，这里把同一份源文件编进测试支持库，不复制实现。
    src/windows/BoardVideoOverlay.cpp
    src/windows/BoardPlayback.cpp
    src/windows/BoardSource.cpp
    # 浮层右键菜单（MenuPanel 带 Q_OBJECT）与听写/静音按钮的图标实现。
    src/controls/MenuPanel.h
    src/controls/VectorIcon.cpp
    # 卡片的就地编辑器用了全应用同一根 ThinScrollBar。
    src/controls/HoverEffects.cpp
)
target_link_libraries(jiwei_board_scene_test_support PUBLIC jiwei_app_common
    jiwei_goal_repository Qt6::Multimedia Qt6::MultimediaWidgets Qt6::Svg)
set(JIWEI_EXTRA_TEST_LIBS_BoardSceneZOrderTest jiwei_board_scene_test_support)
set(JIWEI_EXTRA_TEST_LIBS_BoardSceneContentBoundsTest jiwei_board_scene_test_support)
set(JIWEI_EXTRA_TEST_LIBS_BoardCardDragTest jiwei_board_scene_test_support)
set(JIWEI_EXTRA_TEST_LIBS_BoardCardLayoutTest jiwei_board_scene_test_support)
set(JIWEI_EXTRA_TEST_LIBS_BoardCardPosterTest jiwei_board_scene_test_support)
# 板内视频出口的 hide→show 回归：要真的建 BoardScene/BoardView 与 QVideoWidget，
# 但播放由假后端接管，不开解码器。
set(JIWEI_EXTRA_TEST_LIBS_BoardVideoHostReattachTest jiwei_board_scene_test_support)

foreach(_test_source IN ITEMS
        tests/TimelineRowsTest.cpp
        # 行内编辑会话（架构审查候选 01）：reload 后下标移位仍绑对行 / 保存失败保留草稿 /
        # A→B 不带文字 / 空条目被拒。
        tests/EditSessionTest.cpp
        # 报表目标行（候选 15）：五格文案 / 小写搜索键 / 六档稳定排序 / 只返回下标。
        tests/ReportRowsTest.cpp
        # 分析板（Phase 1b）：模型 JSON / 独立存储 / 纯几何 / 模板 / 写回载荷。
        tests/BoardModelTest.cpp
        # 连线文本 / 颜色 / 粗细 / 线型预设：默认四项、往返、缺项补齐、坏输入回退。
        tests/BoardLinkPresetTest.cpp
        tests/BoardStoreTest.cpp
        tests/BoardGeometryTest.cpp
        # 分析板拖动（候选 01 / ADR-0102）：只返回与这些卡相连的连线
        tests/BoardLinkGraphTest.cpp
        # 分析板来源栏（候选 02 / ADR-0103）：模型 + 行布局都是纯口径
        tests/BoardSourceModelTest.cpp
        tests/BoardSourceRowsTest.cpp
        # 分析板撤销（候选 03 / ADR-0104）：只存变了的卡/线/区域
        tests/BoardDocumentPatchTest.cpp
        tests/BoardDocumentSyncTest.cpp
        # 编辑意图（候选 01）：连带删除 / 区域归属 / 连线去重 / 一次选中删除一份补丁。
        tests/BoardEditTest.cpp
        # 板内播放（候选 02）：角色 / 起播计划 / 卡面 / 键盘归属。
        tests/BoardPlaybackTest.cpp
        # 探针夹具（候选 05）：压力板自洽（id 唯一、端点存在、无重复关系）。
        tests/BoardProbeFixturesTest.cpp
        # 分析板场景增量（候选 05 / ADR-0105）：补丁只翻成变了的卡/线/区域
        tests/BoardSceneUpdateTest.cpp
        # 分析板叠放：区域 < 连线 < 卡片，卡片同层；焦点卡抬到最上，更新不回落。
        tests/BoardSceneZOrderTest.cpp
        # “适应”的目标范围：只框可见区域/卡片；可平移范围仍含被筛选隐藏的卡。
        tests/BoardSceneContentBoundsTest.cpp
        # 低缩放拖动：点击抖动不挪卡，真拖过屏幕阈值才移动。
        tests/BoardCardDragTest.cpp
        # 卡面排版（候选 9）：setCard 无变化不重排；展开态一次 move 只量一遍。
        tests/BoardCardLayoutTest.cpp
        # 停播/切走的视频卡面停在最后一帧，不回落成抽帧缩略图。
        tests/BoardCardPosterTest.cpp
        # 板内视频出口：搜索筛掉再恢复后宿主仍附着（黑屏回归）。
        tests/BoardVideoHostReattachTest.cpp
        # 板内视频浮层的五条可见性（票 05）：纯口径，逐条钉住"什么时候可以显示画面"。
        tests/BoardMediaVisibilityTest.cpp
        tests/BoardHistoryTest.cpp
        tests/BoardTemplateTest.cpp
        tests/BoardWriteBackTest.cpp
        tests/BoardSourceTest.cpp
        # 右栏 feed（ADR-0120）：整份一次、增量只扫变了的卡、角色换组与筛选全量。
        tests/BoardInspectorFeedTest.cpp
        # 视频抽帧的安全阀（纯函数）：超大/超高分辨率视频不抽帧，回落图标 + 时长。
        tests/VideoThumbnailPolicyTest.cpp
        # 视频缩略图的视觉原语（票 01）：兜底盒 / 按帧定尺寸 / 图标 / 时长角标——时间线与
        # 分析板卡共用同一份，尺寸与估高不许分家。
        tests/VideoThumbPaintTest.cpp
        tests/AttachmentAreaTest.cpp
        tests/AttachmentGeometryTest.cpp
        tests/RowHeightTest.cpp
        tests/RowWindowTest.cpp
        tests/ImageThumbnailMemoTest.cpp
        # 图片查看窗的显示预算（架构审查候选 6 / ADR-0069）：长边缩到 2560、只缩不放、
        # 无效尺寸/坏图说得出没有；纯口径，不建窗口也能钉住。
        tests/ImageViewerSizingTest.cpp
        tests/MediaCacheStoreTest.cpp
        # 视频抽帧备忘（架构审查候选 1 的第二半）：抽帧那一步**注入**（假解码器），于是
        # "存的是缩略图不是整帧 / 按字节封顶 / 抽不出帧也记着"三条不必链 QtMultimedia 就能测。
        tests/VideoThumbnailMemoTest.cpp
        # 视频抽帧的**异步那一半**（架构审查候选 3 / ADR-0084）：第一次绘制只发请求、不等
        # 解码器，帧回来才画；控件销毁会取消那一笔。假来源同样注入。
        tests/VideoThumbnailAsyncTest.cpp
        tests/AttachmentKindsTest.cpp
        tests/AttachmentDisplayTest.cpp
        # 附件存取（2026-11 架构审查）：路径形状 / 落盘位置 / MIME 捕获——三个静默错误各一条断言。
        tests/AttachmentStoreTest.cpp
        # 一轮事实表（ADR-0052 / 07）：同路径一轮只量一次、出轮即清、轮外仍能量。
        tests/AttachmentFileFactsTest.cpp
        # "打开所在目录"的判定（windows/file_reveal.h）：文件与目录都不在那一档不碰桌面，钉得
        # 住；"选中文件"走 Shell API（不再拼 explorer 命令行，带空格的路径曾经退到"文档"）。
        tests/FileRevealTest.cpp
        # 悬停提示不继承被悬停控件的样式表（controls/TooltipStyle.h）：带 transparent 样式表
        # 的子标签上悬停时，提示泡背景曾经变成透明（桌面上的"黑条"）。提示泡会真的弹一下。
        tests/TooltipStyleTest.cpp
        tests/AttachmentDropTest.cpp
        tests/AttachmentPipelineTest.cpp
        tests/MissingAttachmentTest.cpp
        tests/LiveInstancesTest.cpp
        tests/VoiceRecordingTest.cpp
        tests/SeekSliderTest.cpp
        tests/CardTextTest.cpp
        tests/StatsDeltaTest.cpp
        # 隐藏页刷新闸门（架构审查候选 2 / ADR-0065）：纯口径，把"可见就刷、
        # 不可见只记脏、显示时补一次"的三条分支直接钉住。
        tests/RefreshGateTest.cpp
        # 搜索框去抖（架构审查候选 3 / ADR-0066）：连续击键只刷一次、同词不重刷、
        # 立即刷新停掉挂起表（真 QTimer + QTest::qWait）。
        tests/SearchDebounceTest.cpp
        # 启动预热队列（架构审查候选 2 / ADR-0072）：一步一拍、false 停队、cancel 停余下。
        tests/IdleWarmupTest.cpp
        tests/GoalRowsBatchTest.cpp
        tests/WhiteNoiseButtonTest.cpp
        # 换主题的统一重绘（Theme::apply）：自绘/不透明控件（ScrollSurface 这类）不重建、
        # 只重画——这一条钉住"真的画了一帧"，否则时间线内容区会停在旧底色。
        tests/ThemeRepaintTest.cpp
        # 主题登记表（架构审查候选 04）：owner 销毁即出表、换主题只调存活回调，
        # 以及回调里再登记/销毁自己时遍历仍然稳。
        tests/ThemeRefresherRegistryTest.cpp
        tests/DataChangeTest.cpp
        tests/GoalsEditTest.cpp
        # 目标页写流程（本轮）：假 writer 钉住"句柄没拿到不刷新 / 成功后果各一次 / 刷新只有一次"。
        tests/GoalMutationFlowTest.cpp
        # 详情窗值对象：四个文本字段 + 类型/时间/时长一趟取齐，目标不存在回空。
        tests/GoalDetailsTest.cpp
        # 详情编辑会话（ADR-0164）：打开时基线 / 只置位改过的字段 / 空标题允许。
        tests/GoalDetailFormTest.cpp
        tests/StatsRepositoryTest.cpp
        # 报表查询值对象（ADR-0010 后续）：相等/哈希、三个字段都参与身份、非法区间。
        tests/ReportQueryTest.cpp
        # 报表读接缝（ADR-0010 后续）：fake reader 的同代不重绘 / 新代重绘 /
        # 失败保留旧画面，以及生产 adapter 的 changed 转发与销毁后不回调。
        tests/ReportReaderTest.cpp
        # 闹钟读路径（02）：真实 Rust FFI + 临时文件；坏文件 / 选中页回落 / 只对 alarmsPath 反应。
        tests/AlarmRepositoryTest.cpp
        # 闹钟默认值与占位（04）：新页「新页 N」、当前 + 1 分钟、空文本「未命名闹钟」。
        tests/AlarmModelTest.cpp
        # 写失败类别（ADR-0138）：核心中文原文 → Validation / Capacity / NotFound / SaveFailed。
        tests/AlarmErrorsTest.cpp
        # 写流程（ADR-0139）：假 draft + 假 write，钉住校验回填 / 失败回滚 / 取消 / 无改动。
        tests/AlarmEditFlowTest.cpp
        # 闹钟到点判定（05）：纯函数，覆盖宽限边界 / 跨日 / 合并 / 三层开关 / LastFired。
        tests/AlarmDecisionTest.cpp
        # 闹钟调度（05）：假时钟 + 假快照，钉住两只表、pending / resolve 与 catchUpFrom。
        tests/AlarmSchedulerTest.cpp
        # 闹钟响铃（06）：10 秒 / 手动关 / 合并不延时 / 跨分钟逐条 LastFired / 全失败不写。
        tests/AlarmRingTest.cpp
        # 托盘气泡文案（ADR-0154）：单条 / 多条 / 未命名 / 静音 / 截断。
        tests/AlarmBalloonTest.cpp
        tests/RowHostTest.cpp
        tests/SettingsTest.cpp
        # 设置页表单模型（纯值对象）：脏字段 / 只交脏字段 / 修订覆盖干净字段 / 失败回退。
        tests/SettingsFormTest.cpp
        # 版本 / 更新 / 生命周期（ADR-0142–0146）：纯口径、本地 HTTP、真注册表（唯一值名）。
        tests/VersionTest.cpp
        tests/UpdateManifestTest.cpp
        tests/UpdatePolicyTest.cpp
        tests/UpdateCheckerTest.cpp
        tests/ClosePolicyTest.cpp
        tests/AutostartContractTest.cpp
        tests/AutostartRegistryTest.cpp
        tests/SingleInstanceArgsTest.cpp
        tests/AppVersionTest.cpp
        tests/GoalStatusSlotsTest.cpp
        # 目标卡片换主题的墨色（2026-11）：固定彩底的卡字不跟主题、主题底卡的字要跟；
        # 选中页签的白字不能写成 #ffffff（会与浅色卡片底/暗色主文字撞值）。
        tests/GoalCardThemeTest.cpp
        # 目标页查询树（ADR-0038 后续）：DFS 父链校验 / 空与重复 id / 折叠子树 / 顶层索引。
        tests/GoalQueryTreeTest.cpp
        # 目标页卡片池（ADR-0038 后续）：按需建子卡 / 收起退役整棵子树 / 父卡退役带走
        # 子卡池键 / 按 aliveIds 剪枝。假卡片，不依赖 GoalsPage。
        tests/GoalCardPoolTest.cpp
        tests/DurationTextTest.cpp
        tests/SessionConflictTest.cpp
        # 控制器只认四个接缝（06）：目标 / 会话 / 提示音 / 时钟各一个假实现。
        tests/SessionControllerTest.cpp
        # 首页三态（01）：setMode / switchTimerMode / 小组件打开时的显式落点。
        tests/HomeModeTest.cpp
        tests/ProbeCatalogTest.cpp
        # 探针参数一次解析（05 的第一步）：首个位置 / 值判据 / 重复 flag 与 QStringList 同语义。
        tests/ProbeArgsTest.cpp
        # 模型存放与校验（票 02）：根目录回落、目录形状、manifest 往返、
        # 缺文件/大小/哈希/id/缺项六档状态。
        tests/ModelStoreTest.cpp
        # 模型目录（C1）：默认 ASR、按 id 查、文件 role、大小合计。
        tests/ModelCatalogTest.cpp
        # 听写编排（C4）：插入/空/失败/状态/保存补跑；真 QTextEdit + 假引擎。
        tests/DictationControllerTest.cpp
        # 模型校验（C2）：一遍流式、逐文件结果、取消不是坏文件。
        tests/ModelVerifyTest.cpp
        # 模型下载器（票 02）：本地 HTTP 服务器上走一遍下载→解压→安装；
        # 另验断点续传、404 清理、坏包清理。
        tests/ModelDownloaderTest.cpp
        # 引擎接缝（票 06）：懒加载、按序回、装载/推理失败、队列上限、空闲卸载、
        # 调用方不被阻塞（假后端 + 真 worker 线程）。
        tests/DictationEngineTest.cpp
        # 采集与互斥（票 04）：16k/单声道重采样、一个麦克风登记处、空设备失败档。
        tests/ResamplerTest.cpp
        tests/MicrophoneRegistryTest.cpp
        tests/DictationCaptureTest.cpp
        # 文本规则（票 05）：连接、标点折叠、空白、插入点、不改字。
        tests/TextRulesTest.cpp
        # 切段（票 03）：15 秒软切、30 秒硬切、静音丢弃。
        tests/SegmenterTest.cpp
        # 会话（票 03）：抢/放麦克风、空结果、取消、采集中断、前半段保留、保存补跑。
        tests/DictationSessionTest.cpp
)
    get_filename_component(_test_name ${_test_source} NAME_WE)
    add_executable(${_test_name} ${_test_source})
    # tests/ 上包含路径：测试文件末尾 #include "<名字>.moc"，AUTOMOC 生成的文件要能被找到
    target_include_directories(${_test_name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
    # 探针目录那条测试自己找仓库根（从 cwd 与 exe 目录往上找含 app/ 与 rust/ 的那层）
    target_link_libraries(${_test_name} PRIVATE
        Qt6::Test jiwei_app_common ${JIWEI_EXTRA_TEST_LIBS_${_test_name}})
    # 把 Qt 运行库复制到测试 exe 旁：测试目标不走 windeployqt（那是给 jiwei 的），
    # 而 Visual Studio 生成器下 exe 目录不是 PATH 的一部分，直接跑会 0xC0000135（找不到 DLL）。
    add_custom_command(TARGET ${_test_name} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy -t "$<TARGET_FILE_DIR:${_test_name}>"
                "$<TARGET_RUNTIME_DLLS:${_test_name}>"
        COMMAND_EXPAND_LISTS
        COMMENT "copy Qt runtime -> ${_test_name}"
    )
    add_test(NAME ${_test_name} COMMAND ${_test_name})
    # 两条真的碰桌面/悬停提示的测试不能和别的 GUI 测试并行：TooltipStyleTest 要鼠标悬停
    # 才会弹提示，ThemeWindowsTest 要 DWM 标题栏；并行时互相抢焦点/前台窗口，会随机失败。
    # RUN_SERIAL 让它们独占跑，其余 102 条仍按 8 路并行。
    if(_test_name STREQUAL "TooltipStyleTest" OR _test_name STREQUAL "ThemeWindowsTest")
        set_tests_properties(${_test_name} PROPERTIES RUN_SERIAL TRUE)
    endif()
endforeach()

# 行内编辑会话的测试真的建一支 `TimelineTextEdit`（草稿守卫要真控件才走 `QPointer` 那条路）。
# 它随 `jiwei_app_common` 编进来，而那个框里的听写按钮要用 `VectorIcon` 的 `setThemedIcon`；
# 那份实现只在 app 目标里（与 ThemeWindowsTest / PaintProbeTest 同一条做法：补同一份源文件，
# 不复制实现），所以这里显式补上它并链 Svg。
target_sources(EditSessionTest PRIVATE src/controls/VectorIcon.cpp)
target_link_libraries(EditSessionTest PRIVATE Qt6::Svg)

# 目标卡片换主题：卡片本体（`GoalCard.cpp`）与卡片自绘/HoverEffects、右键菜单面板都只在
# app 目标里编译，测试按 `EditSessionTest` / `jiwei_board_scene_test_support` 的同一条做法
# 把同一份源文件补进来（不复制实现）。GoalStatusSlots 已在 jiwei_app_common 里。
target_sources(GoalCardThemeTest PRIVATE
    src/pages/GoalCard.cpp
    src/controls/HoverEffects.h
    src/controls/HoverEffects.cpp
    src/controls/MenuPanel.h
    src/pages/GoalSelectionMenu.h
)

# 闹钟页派生值（ADR-0137）：纯头文件，只链闹钟值 / 判定那一层；不拉 QWidget / 数据门面。
add_executable(AlarmPageViewTest
    tests/AlarmPageViewTest.cpp
)
target_include_directories(AlarmPageViewTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
target_link_libraries(AlarmPageViewTest PRIVATE Qt6::Test jiwei_alarms)
add_custom_command(TARGET AlarmPageViewTest POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy -t "$<TARGET_FILE_DIR:AlarmPageViewTest>"
            "$<TARGET_RUNTIME_DLLS:AlarmPageViewTest>"
    COMMAND_EXPAND_LISTS
    COMMENT "copy Qt runtime -> AlarmPageViewTest"
)
add_test(NAME AlarmPageViewTest COMMAND AlarmPageViewTest)

# ADR 索引与结构（架构审查 03）：索引由 scripts/adr-index.py 生成，这里只跑 --check。
# Python 不是构建依赖；找不到解释器就不注册这条（本仓的验证脚本本来就要求 Python）。
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    add_test(NAME AdrIndexTest
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/../scripts/adr-index.py --check)
    # 入口页不再手写测试目标数 / 探针数 / 源码体积：这些数字只有 docs/status.md 一处。
    add_test(NAME RepoStatsTest
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/../scripts/repo-stats.py --check)
endif()

# 计时时钟的启停（架构审查候选 01 / ADR-0077）**不进上面那个 foreach**：
# 控制器与注册表已经住进 jiwei_session；这里只链那个库 + 四个假实现，
# 不再重编 AudioService / SessionController，也不链 QtMultimedia（架构审查 06）。
add_executable(SessionRegistryClockTest
    tests/SessionRegistryClockTest.cpp
)
target_include_directories(SessionRegistryClockTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
target_link_libraries(SessionRegistryClockTest PRIVATE
    Qt6::Test jiwei_session)
add_custom_command(TARGET SessionRegistryClockTest POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy -t "$<TARGET_FILE_DIR:SessionRegistryClockTest>"
            "$<TARGET_RUNTIME_DLLS:SessionRegistryClockTest>"
    COMMAND_EXPAND_LISTS
    COMMENT "copy Qt runtime -> SessionRegistryClockTest"
)
add_test(NAME SessionRegistryClockTest COMMAND SessionRegistryClockTest)

# 真识别后端（票 06）：只在 sherpa-onnx 预编译库在时构建；模型不在则测试自己 SKIP。
if(JIWEI_HAVE_SHERPA)
    add_executable(SherpaRecognizerTest tests/SherpaRecognizerTest.cpp)
    target_include_directories(SherpaRecognizerTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
    target_link_libraries(SherpaRecognizerTest PRIVATE
        Qt6::Test jiwei_app_common jiwei_dictation_sherpa)
    add_custom_command(TARGET SherpaRecognizerTest POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy -t "$<TARGET_FILE_DIR:SherpaRecognizerTest>"
                "$<TARGET_RUNTIME_DLLS:SherpaRecognizerTest>"
        COMMAND_EXPAND_LISTS
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${JIWEI_SHERPA_ONNX_ROOT}/lib/sherpa-onnx-c-api.dll"
                "${JIWEI_SHERPA_ONNX_ROOT}/lib/onnxruntime.dll"
                "${JIWEI_SHERPA_ONNX_ROOT}/lib/onnxruntime_providers_shared.dll"
                "$<TARGET_FILE_DIR:SherpaRecognizerTest>"
        COMMENT "copy sherpa-onnx runtime -> SherpaRecognizerTest")
    add_test(NAME SherpaRecognizerTest COMMAND SherpaRecognizerTest)
endif()

# 详情窗时长刷新（架构审查候选 02）：真造一个 Watcher + GoalRepository + GoalDetailDialog，
# 钉住"空闲 0 次加载、外部写一次 goals.json 恰好加载一次、只写 sessions.json 不加载"。
# 不进上面那个 foreach：对话框的实现（`GoalDialogs.cpp`）与滚条/输入卡（`HoverEffects.cpp`）
# 只在 app 侧；这里把同一份源文件再编进测试目标，不复制实现。
add_executable(GoalDetailDurationTest
    tests/GoalDetailDurationTest.cpp
    src/pages/goals_dialogs.h
    src/pages/GoalDialogs.cpp
    src/pages/GoalFormWidgets.h
    src/controls/ConfirmDialog.h
    src/controls/HoverEffects.cpp
    src/controls/HoverEffects.h
    src/controls/MenuPanel.h
)
target_include_directories(GoalDetailDurationTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
target_link_libraries(GoalDetailDurationTest PRIVATE
    Qt6::Test Qt6::Multimedia Qt6::MultimediaWidgets Qt6::Svg
    jiwei_app_common jiwei_goal_repository jiwei_data)
add_custom_command(TARGET GoalDetailDurationTest POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy -t "$<TARGET_FILE_DIR:GoalDetailDurationTest>"
            "$<TARGET_RUNTIME_DLLS:GoalDetailDurationTest>"
    COMMAND_EXPAND_LISTS
    COMMENT "copy Qt runtime -> GoalDetailDurationTest"
)
add_test(NAME GoalDetailDurationTest COMMAND GoalDetailDurationTest)

# 需要 `jiwei_voice_playback` 的那一条测试（票 10 的播放模型）**不进上面那个 foreach**：
# `foreach` 里每个目标都连 jiwei_app_common，而这一条只要能跑的模型层就够了（于是它不必链
# Widgets 与 Theme）。上面那张 `JIWEI_EXTRA_TEST_LIBS_*` 表仍是"默认只连 jiwei_app_common"，
# 这里显式写清它连什么，免得读的人以为它跟着那张表走。
set(_voice_playback_tests VoicePlaybackTest MediaFactsTest MediaFactsMemoTest)
foreach(_voice_test IN LISTS _voice_playback_tests)
    add_executable(${_voice_test} tests/${_voice_test}.cpp)
    target_include_directories(${_voice_test} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
    target_link_libraries(${_voice_test} PRIVATE Qt6::Test jiwei_voice_playback)
    add_custom_command(TARGET ${_voice_test} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy -t "$<TARGET_FILE_DIR:${_voice_test}>"
                "$<TARGET_RUNTIME_DLLS:${_voice_test}>"
        COMMAND_EXPAND_LISTS
        COMMENT "copy Qt runtime -> ${_voice_test}"
    )
    add_test(NAME ${_voice_test} COMMAND ${_voice_test})
endforeach()

# 两扇"从时间线点开的小窗"的主题跟随（图片查看 / 视频播放）。不进上面那个 foreach：
# 它要**真的把这两扇窗建出来**，而这两个 .cpp 只在 app 目标里（一个带 QtMultimedia、
# 一个带 app 侧的自绘控件）。这里把**同一份源文件**再编进这个测试目标，不复制实现。
#
# 这条钉住两件实测缺陷：带 owner 的窗口在重染样式表时被走到两遍（工具条/控件条变成浅灰），
# 以及图片区留白用的那支刷子不跟着换（见 tests/ThemeWindowsTest.cpp 的文件头）。同一目标
# 还钉住播放窗全屏的版式与控件条自动收起（浮层、无操作 2.8 秒/离开控件条收起）。
add_executable(ThemeWindowsTest
    tests/ThemeWindowsTest.cpp
    src/windows/ImageViewerWindow.cpp
    src/windows/ImageViewerWindow.h
    src/windows/VideoPlayerWindow.cpp
    src/windows/VideoPlayerWindow.h
    src/windows/window_frame.cpp
    src/controls/VectorIcon.cpp
    src/controls/HoverEffects.cpp
    src/controls/HoverEffects.h
    src/controls/ConfirmDialog.h
)
target_include_directories(ThemeWindowsTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
target_link_libraries(ThemeWindowsTest PRIVATE
    Qt6::Test Qt6::Multimedia Qt6::MultimediaWidgets Qt6::Svg Qt6::Concurrent jiwei_app_common)
add_custom_command(TARGET ThemeWindowsTest POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy -t "$<TARGET_FILE_DIR:ThemeWindowsTest>"
            "$<TARGET_RUNTIME_DLLS:ThemeWindowsTest>"
    COMMAND_EXPAND_LISTS
    COMMENT "copy Qt runtime -> ThemeWindowsTest"
)
add_test(NAME ThemeWindowsTest COMMAND ThemeWindowsTest)

# 探针仪表接缝（架构审查候选 06）：`jiweiFileRowPaints` / `jiweiVideoThumbPaints` 只由探针装。
# 生产里 `paintEvent` 不创建、也不写这两个属性；探针第一次读到时才打标记并逼一次真实绘制。
# 这里用 `grab()` 真的画一遍来钉住两条路径（见 tests/PaintProbeTest.cpp 的文件头）。
add_executable(PaintProbeTest
    tests/PaintProbeTest.cpp
    src/windows/AttachmentFileRow.h
    src/windows/ThumbnailWidgets.h
    src/controls/ConfirmDialog.h
    src/controls/MenuPanel.h
    src/controls/HoverEffects.cpp
    src/controls/HoverEffects.h
)
target_include_directories(PaintProbeTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
target_link_libraries(PaintProbeTest PRIVATE
    Qt6::Test Qt6::Multimedia Qt6::MultimediaWidgets Qt6::Svg jiwei_app_common)
add_custom_command(TARGET PaintProbeTest POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy -t "$<TARGET_FILE_DIR:PaintProbeTest>"
            "$<TARGET_RUNTIME_DLLS:PaintProbeTest>"
    COMMAND_EXPAND_LISTS
    COMMENT "copy Qt runtime -> PaintProbeTest"
)
add_test(NAME PaintProbeTest COMMAND PaintProbeTest)


# 真后端那条测试（票 10）：**显式**链 QtMultimedia（真想开一次解码器，验"时长量得出来、
# 拖进度真的跳、暂停/播放真的生效"——模型那一层用的是假后端，验不到这些）。
#
# 它链接的是上面那个 `jiwei_voice_player_backend` 库，**不把 .cpp 再编一份**：本仓的规矩是
# "app 与测试链接同一份源文件，不各编一份"（README 的"新增一个可测口径"那一节）。
set(_voice_backend_test VoicePlayerBackendTest)
add_executable(${_voice_backend_test} tests/VoicePlayerBackendTest.cpp)
target_include_directories(${_voice_backend_test} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
target_link_libraries(${_voice_backend_test} PRIVATE
    Qt6::Test jiwei_voice_player_backend)
add_custom_command(TARGET ${_voice_backend_test} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy -t "$<TARGET_FILE_DIR:${_voice_backend_test}>"
            "$<TARGET_RUNTIME_DLLS:${_voice_backend_test}>"
    COMMAND_EXPAND_LISTS
    COMMENT "copy Qt runtime -> ${_voice_backend_test}"
)
add_test(NAME ${_voice_backend_test} COMMAND ${_voice_backend_test})

# 录音后端的"按使用装载"（ADR-0082）：构造时间线 / 快速记录窗时不该开音频栈。
#
# 它要真的建一次 `QMediaCaptureSession` + `QAudioInput`（那正是被推迟的那一步），所以显式链
# QtMultimedia；与 ThemeWindowsTest 对两个窗口同一条做法——**同一份源文件**再编进测试目标，
# 不复制实现。
add_executable(VoiceRecorderTest
    tests/VoiceRecorderTest.cpp
    src/audio/VoiceRecorder.cpp
    src/audio/VoiceRecorder.h
)
target_include_directories(VoiceRecorderTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/tests)
target_link_libraries(VoiceRecorderTest PRIVATE
    Qt6::Test Qt6::Multimedia jiwei_duration_text)
add_custom_command(TARGET VoiceRecorderTest POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy -t "$<TARGET_FILE_DIR:VoiceRecorderTest>"
            "$<TARGET_RUNTIME_DLLS:VoiceRecorderTest>"
    COMMAND_EXPAND_LISTS
    COMMENT "copy Qt runtime -> VoiceRecorderTest"
)
add_test(NAME VoiceRecorderTest COMMAND VoiceRecorderTest)

# windeployqt：把 Qt 运行时复制到 exe 旁（发布/直接运行都需要）。
# --no-opengl-sw / --no-system-d3d-compiler / --no-system-dxc-compiler：Widgets 程序无需
# 软件 OpenGL 与 D3D/DXC 编译器（省约 39MB；后两者是否被搜到取决于 PATH，显式关闭保证结果稳定）。
find_program(WINDEPLOYQT_EXECUTABLE windeployqt HINTS "${JIWEI_QT_PATH}/bin" REQUIRED)
add_custom_command(TARGET jiwei POST_BUILD
    COMMAND "${WINDEPLOYQT_EXECUTABLE}" --no-compiler-runtime --no-translations
            --no-opengl-sw --no-system-d3d-compiler --no-system-dxc-compiler "$<TARGET_FILE:jiwei>"
    COMMENT "windeployqt -> $<TARGET_FILE_NAME:jiwei>"
    VERBATIM
)
