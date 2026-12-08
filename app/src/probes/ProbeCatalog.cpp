#include "probes/ProbeCatalog.h"

#include <algorithm>

namespace jiwei::probes
{

QVector<ProbeEntry> probeCatalog()
{
    // 一条一行。描述写"它做什么 / 产出什么"，不写"怎么实现的"——实现看 ProbeRunner。
    // 排序：先通用（窗口与抓图），再按窗口分组，最后是测量类。
    static const QVector<ProbeEntry> kCatalog = {
        // ---- 通用：开哪个窗口、抓图、量几何 ----
        {QStringLiteral("--show"),
         QStringLiteral("打开一个子窗（timeline / quick / report / board / widget / viewer / "
                        "video / detail / addgoal）")},
        {QStringLiteral("--page"),
         QStringLiteral("直接切到某个主页（home / pomodoro / timer / goals / stats / settings；"
                        "配 --alarm 进闹钟模式）")},
        {QStringLiteral("--grab-page"),
         QStringLiteral("延时截取顶层窗到 PNG（配 --show/--page；离屏 grab，含 DPR 2 真实像素）")},
        {QStringLiteral("--grab-repeat"),
         QStringLiteral("周期抓图 n 次（`--grab-repeat <n> <间隔ms>`，序号插在扩展名之前）")},
        {QStringLiteral("--grab-delay"),
         QStringLiteral("覆盖抓图延时（默认 2500ms；下拉菜单这类慢流程要用）")},
        {QStringLiteral("--grab-delayed"),
         QStringLiteral("对话框探针专用：等到真正上屏、布局与文档重排完成再截图（3000ms）")},
        {QStringLiteral("--debug-dump-delay"),
         QStringLiteral("覆盖几何导出的抓取延时（默认 900ms，收起动画 1600ms）")},
        {QStringLiteral("--debug-dump-repeat"),
         QStringLiteral("周期导出几何/截图 n 次：核对\"窗口开着时数据或设置变了会不会自己跟上\"")},
        {QStringLiteral("--dark"), QStringLiteral("以暗色主题启动（明暗对照截图）")},
        {QStringLiteral("--switch-theme"),
         QStringLiteral("到点后在原地切换明暗主题（`<ms>[,<ms>...]`，量切换瞬间的闪白）")},
        {QStringLiteral("--diagnose"),
         QStringLiteral("报告当前 exe 的构建时间与各源文件编译时间（排查\"跑的是旧 exe\"）")},
        {QStringLiteral("--debug-page-timing"),
         QStringLiteral("量启动首帧、四页构造与四页第一次/第二次侧栏切换的耗时，"
                        "并拆成同步 showEvent / 事件循环收敛 / 强制重绘与页内取数")},
        {QStringLiteral("--debug-report-perf"),
         QStringLiteral("报表窗：合成 313 / 2000 行，量搜索一次、换排序一次、重画一帧的耗时")},
        {QStringLiteral("--debug-settings-refresh"),
         QStringLiteral("设置页留在后台时，更新检查与听写下载器信号打进来各刷了几次；"
                        "切过去再确认显示的是最新状态")},
        {QStringLiteral("--debug-watch-timing"),
         QStringLiteral("量数据变更指纹：事件闸门是否在建、空闲 N 秒真读几次、GUI 派活 vs "
                        "工作线程读+哈希（各 3 轮）")},
        {QStringLiteral("--debug-datachange-watch"),
         QStringLiteral("候选 12 夹具：6.9 MB goals + 一次 settings 写，报每份文件真读了几次；"
                        "判据是 settings 写后 goals 读 0 次、外部改 goals 仍被报出")},
        {QStringLiteral("--debug-clock-gate"),
         QStringLiteral("量计时时钟：空闲 N 秒唤醒/推进次数、开始/暂停/恢复、隐藏页补刷、"
                        "倒计时自然完成与记录")},
        {QStringLiteral("--debug-settings-drag"),
         QStringLiteral("一次音量拖动改前/改后：写了几次盘、GUI 线程耗时、自写回声重算了几份指纹"
                        "（goals.json 103 KB 与 6.9 MB 两档；会写盘，用临时设置目录）")},
        {QStringLiteral("--debug-settings-dictation"),
         QStringLiteral("设置页「通用」→「语音听写」卡片：模型状态/路径/下载按钮/进度/镜像"
                        "（只读盘；可再给一张 PNG 截整页）")},
        // ---- 设置页与应用生命周期（ADR-0142–0146）----
        {QStringLiteral("--autostart"),
         QStringLiteral("自启会话：构造后不显示主窗、只确保托盘；重复启动静默交棒")},
        {QStringLiteral("--debug-update-check"),
         QStringLiteral("用本地清单或 URL 检查一次：当前/远端版本、状态、页面 URL、notes 长度、"
                        "revoked、耗时；不下载、不写 settings")},
        {QStringLiteral("--debug-update-state"),
         QStringLiteral("只读 dump 更新状态：自动开关 / 上次尝试 / 上次成功 / 跳过版本 / UI 状态 / 红点")},
        {QStringLiteral("--debug-about-state"),
         QStringLiteral("强制关于页 8 状态之一供截图（idle/checking/latest/available/skipped/"
                        "revoked/norelease/failed）；不写 settings")},
        {QStringLiteral("--debug-close-policy"),
         QStringLiteral("dump 关闭策略：关闭档 / 托盘是否存在 / 主窗可见 / 最小化 / 自启会话 / 首次提示")},
        {QStringLiteral("--debug-close-now"),
         QStringLiteral("写报告后调用 close()：tray 档进程应存活，exit 档应退出 0")},
        {QStringLiteral("--debug-autostart"),
         QStringLiteral("dump 自启契约：设置值 / Run 实际值 / 命令行 / 状态 / StartupApproved hex / "
                        "开发构建；默认不写")},
        {QStringLiteral("--debug-autostart-write"),
         QStringLiteral("用测试值名写 / 删 Run（on|off [valueName] [report]）；e2e 专用")},
        {QStringLiteral("--debug-autostart-session"),
         QStringLiteral("配 --autostart 跑：断言主窗不可见、托盘存在；托盘失败回退可见")},
        {QStringLiteral("--debug-single-instance-host"),
         QStringLiteral("作为主实例并记录收到的激活消息（e2e 用）")},
        {QStringLiteral("--debug-single-instance-send"),
         QStringLiteral("向已有实例交棒并退出（e2e 用；参数为页面名或一行 JSON）")},
        {QStringLiteral("--debug-settings-nav"),
         QStringLiteral("dump 4 个 tab 几何、当前 tab、关于红点、自启警告是否存在、通用页卡片顺序")},
        {QStringLiteral("--debug-dictation-timeline"),
         QStringLiteral("时间线听写（添加面板 / 行内编辑卡）：--show timeline "
                        "--debug-dictation-timeline <报告> <wav|click> [add|edit]；"
                        "wav 走真模型不开麦，click 真按按钮验开始")},
        {QStringLiteral("--probe-list"), QStringLiteral("打印本目录并退出（探针的完整清单）")},
        {QStringLiteral("--probe-sound-slots"),
         QStringLiteral("只读打印五个槽位当前各会响什么（含手写的文件名在不在、不在时回落成什么）")},

        // ---- 时间线窗 ----
        // 注意：这里**没有** `--goal`。它曾经出现在 README 的示例里，但全仓没有任何解析代码
        // （`--show timeline` 打开的默认就是全局目标的时间线，所以那条示例"看起来能用"）。
        // 要开某个具体目标的详情用 `--show detail <goalId>`（目标 id 是位置参数）。
        {QStringLiteral("--debug-dump-timeline"), QStringLiteral("导出时间线关键控件几何到文本")},
        {QStringLiteral("--debug-timeline-perf"),
         QStringLiteral("把一次刷新拆成\"取数/计划/摆窗口\"三段计时，并给出计划内部的"
                        "筛排/身份键/附件/估高与 claim 里的退役/指纹/建卡/上屏分解")},
        {QStringLiteral("--debug-timeline-mem"),
         QStringLiteral("量\"构造 → 显示 → 关闭\"三拍的进程内存（WS/private）与时间线自己的"
                        "缓存/池子（图片解码/条目/字节、视频条目/字节、容器头、行数、"
                        "延迟解析/不可用的缩略图项数、媒体缓存总账字节/上界）")},
        {QStringLiteral("--debug-dictation-mem"),
         QStringLiteral("量语音模型\"装载前 → 装载后 → 卸载后\"的进程内存（WS/private）与装载/"
                        "卸载耗时；模型不在时只报状态")},
        {QStringLiteral("--debug-quick-open-timing"),
         QStringLiteral("连开 N 个快速记录窗，量构造/show+布局/首帧 grab/销毁四段耗时与 private "
                        "增减（O2：先量再决定要不要复用窗口）")},
        {QStringLiteral("--debug-media-cache-budget"),
         QStringLiteral("合成夹具顶到上限，量\"改前两份备忘各自 48MB vs 改后同一本 48MB 总账\""
                        "的 private/WS 与各份字节（配 --media-cache-mode separate|shared）")},
        {QStringLiteral("--media-cache-mode"),
         QStringLiteral("--debug-media-cache-budget 的模式：separate（各自 48MB，改动前形状）"
                        "或 shared（同一本 48MB 总账，改动后）")},
        {QStringLiteral("--debug-timeline-search"),
         QStringLiteral("快速连续改搜索框，报\"几次输入触发了几次重建\"（200ms 去抖后应为 1）；"
                        "并报这一拍的筛排/附件/摆窗口耗时")},
        {QStringLiteral("--timeline-search-text"),
         QStringLiteral("配 --debug-timeline-search：只敲这一个词（量搜索重建本身，不依赖夹具里有没有默认词）")},
        {QStringLiteral("--debug-timeline-filter"),
         QStringLiteral("多轮切类型筛选：记录重建行数、视口绘制次数、每行重绘、几何与滚动范围")},
        {QStringLiteral("--debug-timeline-kind-tabs"),
         QStringLiteral("依次点五档筛选，报告每档实际筛出的行分类（查\"分类不对\"）")},
        {QStringLiteral("--debug-timeline-order"),
         QStringLiteral("点一次排序，写\"期望顺序（纯函数）vs 控件实际顺序\"")},
        {QStringLiteral("--debug-timeline-grow"),
         QStringLiteral("展开添加面板并灌 n 行：核对输入框长高与光标跟随滚动")},
        {QStringLiteral("--debug-reset-probe"),
         QStringLiteral("点重置并连拍顶层窗：复现\"一闪而过的小窗\"（旧行残留）")},
        {QStringLiteral("--timeline-add"), QStringLiteral("打开添加面板（截图核对版式）")},
        {QStringLiteral("--timeline-image"), QStringLiteral("添加面板里带一张图（核对缩略图行）")},
        {QStringLiteral("--card-text-probe"),
         QStringLiteral("卡片正文那条规矩：任意位置换行、最多 4 行 + 省略号，点一次「展开全文」"
                        "再点一次收起（报三遍）")},
        {QStringLiteral("--card-attachments-probe"),
         QStringLiteral("附件很多的卡片：收起几项、点「展开更多」后几项、再收起（各报一遍）")},
        {QStringLiteral("--timeline-window-probe"),
         QStringLiteral("只建屏幕上的行：滚到几个位置各报一遍「计划几行 / 建了几行 / 列表多高 / "
                        "上下空档 / 延迟解析与不可用的缩略图项数」——容器高度全程应当不变")},
        {QStringLiteral("--debug-timeline-single-window"),
         QStringLiteral("同一个目标点两次只留一个时间线窗；再直接建第二个窗口作对照，"
                        "报窗口数、应用级缓存 id 与两边的图片/视频/容器头备忘（P1-6）")},
        {QStringLiteral("--card-toggle-paints"),
         QStringLiteral("点一次「展开全文」报这一下画了几帧（>1 = 中间那一帧被画出来 = 闪）")},
        {QStringLiteral("--timeline-images"),
         QStringLiteral("添加面板里一次带 n 张图（核对换行：一行放得下几张、会不会被裁）")},
        {QStringLiteral("--timeline-edit"),
         QStringLiteral("进入第一条记录的行内编辑态（核对编辑卡片真的画出来）")},
        {QStringLiteral("--timeline-filter-index"),
         QStringLiteral("把类型筛选切到第 i 档（0=全部…4=系统）后截图，逐档核对选中色")},
        {QStringLiteral("--debug-timeline-edit-probe"),
         QStringLiteral("回放\"进编辑态→点取消/保存\"并把控件树落盘（查退出编辑后的堆叠）")},        {QStringLiteral("--timeline-date"),
         QStringLiteral("预置起始日期筛选（核对筛选后的结果与几何）")},
        {QStringLiteral("--calendar-shot"),
         QStringLiteral("点开日期选择器的月历并把图与几何都落盘（可选 --calendar-month）")},
        {QStringLiteral("--calendar-month"), QStringLiteral("把月历翻到指定月份（yyyy-MM）")},

        // ---- 分析板（Phase 2）----
        {QStringLiteral("--board-add-note"),
         QStringLiteral("`--show board` 时在固定世界坐标加一张带文字的便签（截图核对版式）")},
        {QStringLiteral("--board-edit-note"),
         QStringLiteral("`--show board` 时打开第一张便签的就地编辑器（截图核对编辑态）")},
        {QStringLiteral("--board-set-note"),
         QStringLiteral("`--show board` 时把第一张便签的编辑内容提交为给定文字（核对保存）")},
        {QStringLiteral("--board-add-sources"),
         QStringLiteral("`--show board` 时把第一条时间线记录、第一个附件、第一个子目标加到板上"
                        "（截图核对来源栏与引用卡；会写盘，用隔离的 APPDATA）")},
        {QStringLiteral("--board-source-tab"),
         QStringLiteral("`--show board` 时把左来源栏切到指定 tab（`<0|1|2>`：时间线/附件/子目标）")},
        {QStringLiteral("--board-phase4"),
         QStringLiteral("`--show board` 时铺一组带角色的便签与四种连线（截图核对连线、"
                        "右栏结论/行动与低缩放标签）")},
        {QStringLiteral("--board-search"),
         QStringLiteral("`--show board` 时把板上搜索框设为给定文字（截图核对过滤）")},
        {QStringLiteral("--board-focus"),
         QStringLiteral("`--show board` 时把类型筛选预置为结论+行动（截图核对聚焦态）")},
        {QStringLiteral("--board-select-frame"),
         QStringLiteral("`--show board` 时选中第一个区域（截图核对区域属性与颜色行）")},
        {QStringLiteral("--board-expand-group"),
         QStringLiteral("`--show board` 时展开右栏指定类型分组（`<0..4>`：便签/问题/假设/结论/行动）")},
        {QStringLiteral("--board-writeback"),
         QStringLiteral("`--show board --board-phase4` 时把第一张结论写回决策、第一张行动写回子目标"
                        "（不弹确认框；会写盘，用隔离的 APPDATA）")},
        {QStringLiteral("--board-switch-data-path"),
         QStringLiteral("`--show board` 时切到给定数据目录（与设置页同一条 applyDataPath），"
                        "核对板窗按新路径重载；会写盘，用隔离的 APPDATA")},
        {QStringLiteral("--debug-board-media"),
         QStringLiteral("票 07 的验收装置：`--debug-board-media <报告> [png]`；20 张视频卡的分析板"
                        "按相位（开板/25%/100%/逐卡/播放/停播/关板）报 private/ws、"
                        "thumbsRequested/Decoded、gateWaits、hostVisible/hostRect/controlRect "
                        "与逐卡 skipReason；会写盘/截图，用隔离的 APPDATA")},
        {QStringLiteral("--board-media-case"),
         QStringLiteral("`--debug-board-media` 的场景：a（默认，20 卡全流程）/ c1（两窗，板起播）"
                        "/ c2（两窗，时间线起播）/ d（播放中切数据目录）/ e（删源与撤销）")},
        {QStringLiteral("--board-media-no-play"),
         QStringLiteral("`--debug-board-media` 不播放：只跑开板 → 25% → 100% → 逐卡 → 关板，"
                        "量纯缩略图峰值与没播放过的进程关板后增量（08 修订 / 票 13）")},
        {QStringLiteral("--board-media-other-data"),
         QStringLiteral("`--board-media-case d` 要切过去的数据目录（与设置页同一条 applyDataPath）")},
        {QStringLiteral("--board-media-goal"),
         QStringLiteral("`--debug-board-media` 要打开的目标板（默认第一个非全局目标）")},
        {QStringLiteral("--debug-analysis-board"),
         QStringLiteral("Phase 6 压力板探针：`--debug-analysis-board <报告> [png]`；"
                        "铺 500 卡 / 1000 线，报几何、缩放、选中卡、写回按钮、平移/缩放/拖动耗时、"
                        "只刷新相邻连线的接线检查与缩略图可见性；会写盘/截图，用隔离的 APPDATA")},
        {QStringLiteral("--board-collapse-panels"),
         QStringLiteral("`--debug-analysis-board` 截图前收起侧栏：`both`（默认）/ `rail` / "
                        "`inspector`，并报画布锚点位移（核对收起不让内容横跳）")},
        {QStringLiteral("--board-flash"),
         QStringLiteral("`--show board` 时连拍板窗上屏头几帧（白闪/暗色标题栏回归，"
                        "`--dark` 一起用）")},
        {QStringLiteral("--board-play-video"),
         QStringLiteral("`--show board` 时播放板上第一张视频卡（票 05 的板内浮层截图；"
                        "完整的 `--debug-board-media` 留给 07）")},
        {QStringLiteral("--board-play-voice"),
         QStringLiteral("`--show board` 时播放板上第一张语音卡（核对卡内内联播放条）")},
        {QStringLiteral("--board-hover-video"),
         QStringLiteral("`--show board --board-play-video` 时把进度条悬停读数摆到指定毫秒并亮出"
                        "控制条（`<ms>`，默认 2000；截图核对气泡不被按钮挡住）")},
        {QStringLiteral("--board-switch-video"),
         QStringLiteral("`--show board` 时播第一张视频卡 → 切到第二张 → 回到第一张截图"
                        "（`<报告>` 可选；核对切走的卡停在最后一帧、续播点没归零）")},
        {QStringLiteral("--board-zoom-100"),
         QStringLiteral("`--show board` 时把板缩到 100%（截图核对卡内 H5 控制条）")},
        {QStringLiteral("--debug-board-voice"),
         QStringLiteral("`--show board` 时播第一张语音卡、拖动内联进度条到 75%、切到别的媒体再"
                        "回头看卡面续播点并写报告（`<报告> [png]`）")},
        {QStringLiteral("--debug-board-video-clicks"),
         QStringLiteral("`--show board` 时起播第一张视频卡并在画面中心连点 n 次（`<报告> <n>`）")},
        {QStringLiteral("--debug-board-video-perf"),
         QStringLiteral("`--show board` 时先播第一张视频卡、再在**这张卡**上跑 40 步拖卡；"
                        "停播后再跑一遍作对照（`<报告>`），报 paintAvg/Max 与手势快照次数")},
        {QStringLiteral("--debug-board-reopen"),
         QStringLiteral("按用户路径开板 → 关板 → 再开同一目标（连做两轮）；"
                        "`--debug-board-reopen <报告> [goalId]`，核对关板后可再次打开")},

        // ---- 目标页 ----
        {QStringLiteral("--expand-goals"), QStringLiteral("打开目标页时全部展开（截图用）")},
        {QStringLiteral("--debug-expand-goals"),
         QStringLiteral("交互式运行时也把目标页全部展开")},
        {QStringLiteral("--debug-goals-tab"),
         QStringLiteral("多轮点状态 tab：与时间线探针同字段，用来对照\"为什么一个闪一个不闪\"")},
        {QStringLiteral("--debug-goals-add-child"),
         QStringLiteral("跳过对话框走\"添加子目标\"真实路径（`<parentId> <title>`）")},
        {QStringLiteral("--debug-add-child"), QStringLiteral("对当前显示页添加子目标（跳过对话框）")},
        {QStringLiteral("--debug-set-goal"),
         QStringLiteral("把两个计时器的当前目标都切到指定 id（不动计时状态）")},
        {QStringLiteral("--debug-rewrite-goals"),
         QStringLiteral("把 goals.json 原样写回（旧格式迁移/落盘链路自检）")},

        // ---- 统计页 / 报表窗 ----
        // （`--report-tab` 曾经写在这里，但全仓没有解析它——目录里的每条都必须真的存在，
        //   所以删了。报表窗目前只能开默认 tab。）
        {QStringLiteral("--debug-dump-deltas"),
         QStringLiteral("导出\"与昨天相比\"四张卡片的文案与颜色角色")},
        {QStringLiteral("--debug-stats-hover"),
         QStringLiteral("统计页热力图 / 周柱图：合成 100 次同格与跨 5 格 mouseMove，"
                        "报 tooltip 文案构建次数与耗时")},

        // ---- 目标详情窗 ----
        {QStringLiteral("--debug-dump-detail"), QStringLiteral("导出详情窗几何到文本")},
        {QStringLiteral("--debug-detail-save"),
         QStringLiteral("走保存路径并在 n 秒后报告\"是否真的落盘\"")},
        {QStringLiteral("--debug-modeless"), QStringLiteral("投递按键（含 Return）核对无模态对话框行为")},
        {QStringLiteral("--debug-detail-perf"),
         QStringLiteral("详情页性能：一次按键/打满一行/重绘各要多久（µs）")},
        {QStringLiteral("--debug-detail-duration"),
         QStringLiteral("两拍报告详情窗时长刷新：空闲 0 次加载、goals.json 写一次加载一次")},
        {QStringLiteral("--debug-flash"),
         QStringLiteral("连拍量\"打开详情窗时的白闪\"（配 --flash-via-menu 走菜单路径）")},
        {QStringLiteral("--debug-flash-startup"),
         QStringLiteral("量应用启动时的首帧白闪")},
        {QStringLiteral("--flash-via-menu"),
         QStringLiteral("从目标页右键菜单打开详情（另一条入口）")},

        // ---- 小组件窗 ----
        {QStringLiteral("--debug-dump-widget"), QStringLiteral("导出小组件几何（含位置/置顶/白噪音态）")},
        {QStringLiteral("--widget-collapse"), QStringLiteral("收起/展开一次（核对 430↔220 与右栏显隐）")},
        {QStringLiteral("--widget-hours"),
         QStringLiteral("把读数换成 01:23:45（核对展开钮给小时位让位）")},
        {QStringLiteral("--widget-goal-menu"), QStringLiteral("打开目标菜单（核对菜单样式与暗底可读性）")},
        {QStringLiteral("--widget-pick-goal"), QStringLiteral("直接选第一个进行中目标")},
        {QStringLiteral("--debug-widget-pick-menu"),
         QStringLiteral("合成点击一次目标菜单项（量\"选了目标却不显示\"）")},
        {QStringLiteral("--pick-no-goal"), QStringLiteral("配上面的探针点第一项\"无目标\"")},
        {QStringLiteral("--debug-widget-mode-sync"),
         QStringLiteral("来回切番茄钟/计时器模式，记录目标按钮文字")},
        {QStringLiteral("--debug-widget-open-mode"),
         QStringLiteral("主页在闹钟模式时从小组件打开主窗：报 homeModeAfter / page / "
                        "alarmPage，并核对小组件模式不被反向推动")},
        {QStringLiteral("--debug-widget-timer-seed"),
         QStringLiteral("切计时器模式并选目标，核对小组件与主页读数都按目标累计时长起步")},
        {QStringLiteral("--debug-widget-goal-sync"),
         QStringLiteral("小组件换目标后同一拍读回页面标签，核对反向同步不是等 1s tick")},
        {QStringLiteral("--widget-shot"),
         QStringLiteral("配上面的探针：把小组件顶层窗单独截图（--grab-page 抓的是主窗口）")},
        {QStringLiteral("--debug-widget-pick-twice"),
         QStringLiteral("同进程连续选两次目标（复现\"切目标不更新\"）")},
        {QStringLiteral("--debug-widget-real-pick"),
         QStringLiteral("真实点击目标按钮 + 真实点菜单第 n 项")},
        {QStringLiteral("--debug-widget-trace"),
         QStringLiteral("把目标菜单坐标与选中结果落盘（合成鼠标点击要用）")},
        {QStringLiteral("--debug-widget-sync"),
         QStringLiteral("量\"小组件显示 vs 核心状态\"的偏差（应为 0）")},
        {QStringLiteral("--debug-widget-reset-sync"),
         QStringLiteral("量两个方向：小组件重置 → 页面刷新、页面重置 → 小组件追上")},
        {QStringLiteral("--tray-menu-shot"), QStringLiteral("抓托盘右键菜单（核对它不跟随主题）")},

        // ---- 快速记录窗 ----
        {QStringLiteral("--debug-dump-quick"), QStringLiteral("导出快速记录窗几何")},
        {QStringLiteral("--quick-combo"), QStringLiteral("展开类型下拉（核对点开下拉的形态）")},
        {QStringLiteral("--quick-move"), QStringLiteral("把窗口挪到指定屏幕位置（避开遮挡）")},
        {QStringLiteral("--debug-quick-attachments"),
         QStringLiteral("快速记录窗里把四类附件走一遍真的（拖一批文件 + 粘贴一张图 + 录音 + 点保存），"
                        "并走一遍「内容与附件都为空 → 保存等同关闭」；报告待存项、被拒理由、排布几何、"
                        "窗口高度与保存后那一条记录里的附件。**会写盘**，配隔离的 APPDATA")},
        {QStringLiteral("--debug-dictation"),
         QStringLiteral("快速记录窗听写：--show quick --debug-dictation <报告> <wav>；"
                        "不开麦克风，用真模型走切段→识别→锚点插入")},

        // ---- 图片查看窗 ----
        {QStringLiteral("--debug-dump-viewer"), QStringLiteral("导出查看窗几何")},
        {QStringLiteral("--viewer-zoom"), QStringLiteral("先点 n 次放大/缩小再看几何")},
        {QStringLiteral("--viewer-owner"),
         QStringLiteral("让查看窗以时间线窗为打开来源（复现\"从时间线点图打开\"这条真实路径；"
                        "owner 只作居中参考，关时间线不关查看窗）")},
        {QStringLiteral("--viewer-max"), QStringLiteral("上屏后最大化（复现\"最大化后残留背景\"）")},
        {QStringLiteral("--viewer-resize"), QStringLiteral("上屏后改客户区尺寸（复现改变大小后的残影）")},
        {QStringLiteral("--viewer-image"),
         QStringLiteral("配 --show viewer：以路径入口打开一张真图（核对显示位图是否缩到长边预算）")},
        {QStringLiteral("--viewer-probe"),
         QStringLiteral("把查看窗上屏状态写进文本（isVisible/几何/窗口标志）")},

        // ---- 视频附件（票 05 / 实现票 13）----
        {QStringLiteral("--probe-shell-thumb"),
         QStringLiteral("只读打印**生产缩略图源**（进程外 Windows Shell）的结果："
                        "duration/frame/skipReason=ok|failed、HRESULT 与两段耗时、位图尺寸、"
                        "近黑判定；传 <png> 存下 360px 那张图")},
        {QStringLiteral("--probe-video-thumb"),
         QStringLiteral("[遗留] 进程内 QtMultimedia 抽帧的时长与结果（frame/badge/"
                        "skipReason=ok|overPixels|failed，frames= 确认暂停态定位一帧就停）；"
                        "生产卡片已改走 --probe-shell-thumb，这条只用于对照/单测")},
        {QStringLiteral("--video-file"),
         QStringLiteral("配 --show video：要播的那个视频（引用型的绝对路径）")},
        {QStringLiteral("--debug-dump-video"),
         QStringLiteral("导出播放窗六个控件的几何与时长/播放状态")},
        {QStringLiteral("--video-controls"),
         QStringLiteral("配 --show video：六个控件逐个真的点一遍（都在且工作）")},
        {QStringLiteral("--video-clicks"),
         QStringLiteral("配 --show video：先点 n 次播放/暂停（负数为点关闭）")},
        {QStringLiteral("--video-fullscreen"),
         QStringLiteral("配 --show video：点一次全屏（核对全屏版式、控件条自动收起与画面居中）")},
        {QStringLiteral("--debug-timeline-video"),
         QStringLiteral("核对卡片/预览的视频缩略图真的画出来了（几何 + 帧到了 + 真画过 + "
                        "skipReason/sync；添加那三段耗时）")},
        {QStringLiteral("--timeline-video"),
         QStringLiteral("往添加面板塞一个视频（归类/入队不抽帧；先占位，帧由异步档补上）")},

        // ---- 其它文件附件（票 06）----
        {QStringLiteral("--timeline-file"),
         QStringLiteral("往添加面板塞一个其它文件（核对预览里的\"图标 + 文件名 + 大小\"那一行）")},
        {QStringLiteral("--file-attachment"),
         QStringLiteral("配 --debug-timeline-edit-probe ...-file：要挂进编辑卡的那个其它文件")},
        {QStringLiteral("--debug-timeline-files"),
         QStringLiteral("核对卡片上其它文件那一行真的画出来了（图标/角色 + 文件名 + 大小 + 真画过）")},
        {QStringLiteral("--debug-file-actions"),
         QStringLiteral("逐个触发附件行右键那几项（打开/打开目录/复制路径/[重新定位]/从条目移除）"
                        "并报告反馈判定")},

        // ---- 丢失附件（票 08）----
        {QStringLiteral("--debug-missing-attachments"),
         QStringLiteral("核对丢失附件的呈现真的画出来了（数据里丢了几项 vs 卡片上标了几行 + "
                        "屏幕上那句话 + 真画过），可配 --switch-data-path 走一次切换数据目录、"
                        "配 --relocate-to 走一次重新定位")},
        {QStringLiteral("--relocate-to"),
         QStringLiteral("配上面那条：重新定位要指到的新路径（探针不弹文件对话框，阻塞模态点不了）")},
        {QStringLiteral("--switch-data-path"),
         QStringLiteral("配上面那条：走到一半切换数据目录（与设置页同一条调用），再采一遍报告")},

        // ---- 录音（票 09）----
        {QStringLiteral("--debug-voice-recording"),
         QStringLiteral("真机走一遍录音：按下录音（按钮变停止、时长在走、取消可用）→ 取消不留文件 "
                        "→ 停止成为待存项（真的 m4a）→ 取消这一条丢掉文件；两个入口各一遍，"
                        "另走一遍「没有麦克风」那一档。**会写盘**，配隔离的 APPDATA")},

        // ---- 语音内联播放（票 10）----
        {QStringLiteral("--debug-voice-player"),
         QStringLiteral("真机走一遍语音内联播放：卡片上就地播放/暂停、拖进度（拖到哪从哪播）、"
                        "时长（含超过一分钟的）、点另一条时前一条自动停、列表重建后不中断，"
                        "并报出「当前在响的是谁」（只有一处持有）。读 goals.json 与 recordings/，"
                        "另存一张正在响的那一屏 PNG")},

        // ---- 拖放与批量（票 07）----
        {QStringLiteral("--debug-timeline-drop"),
         QStringLiteral("把一批真实文件合成 QDropEvent 真的拖进输入框（含文件夹/空文件/无权限），"
                        "再粘贴一张图：报告归类、被拒理由与那句反馈（配 --timeline-edit 时会点保存）")},
        {QStringLiteral("--drop-on-card"),
         QStringLiteral("与上一条配合：落点从文本框的视口换成**整张输入卡**（预览区/按钮行/留白），"
                        "证明接收面扩张之后两条路落进同一份待存列表（放在文件后面）")},
        {QStringLiteral("--debug-pending-preview"),
         QStringLiteral("一张一张往添加面板粘贴 N 张图，报告每一拍耗时、预览重建次数、"
                        "原图缩放 / 小图复用与新建缩略图控件数，再删一项验增量删除"
                        "（候选 05 / 05b）")},

        // ---- 添加目标窗 ----
        {QStringLiteral("--debug-dump-addgoal"), QStringLiteral("导出添加目标窗几何")},
        {QStringLiteral("--debug-addgoal-grow"),
         QStringLiteral("往多行输入框灌 n 行，核对长高与滚动跟随")},

        // ---- 对话框 ----
        {QStringLiteral("--debug-dialog"),
         QStringLiteral("抓某个对话框（confirm / message / input）或板内右键菜单（menu）并落盘几何")},
        {QStringLiteral("--dialog-click"), QStringLiteral("合成点击对话框上指定文字的按钮")},

        // ---- 会话 ----
        {QStringLiteral("--debug-session-conflict"),
         QStringLiteral("端到端验证互斥：同目标被拒且状态不变、提示到位、跨目标放行")},
        {QStringLiteral("--autoplay"), QStringLiteral("启动 3 秒后自动开始秒表（量推进链路）")},
        {QStringLiteral("--timer"),
         QStringLiteral("以计时器模式启动首页（默认是番茄钟；截图与探针常要这一档）")},
        {QStringLiteral("--alarm"),
         QStringLiteral("以闹钟模式启动首页（配 --page home；截图与探针用）")},
        {QStringLiteral("--probe-alarms"),
         QStringLiteral("只读打印闹钟快照（snapshot_json / selected_page / load_error）与"
                        "读前后 alarms.json 的 SHA-256（可选报告路径）")},
        {QStringLiteral("--debug-alarm-edit"),
         QStringLiteral("走一遍页 / 闹钟增删改（真实写事务，含删选中页的相邻选择与最后一页拒绝），"
                        "再验 8 页 / 20 条上限、页名 / 文本 / 音效错误、非法 Time、坏文件 .bak、"
                        "只读目录写失败回滚，并留一页「重启页」+ 一条闹钟供重启核对；可选 PNG "
                        "目录抓新增 / 编辑闹钟、页设置、上限 tooltip、页名错误、坏文件横幅、"
                        "保存失败对话框。**会写盘**，配隔离的 APPDATA")},
        {QStringLiteral("--debug-alarm-tick"),
         QStringLiteral("假时钟序列 + 假快照跑到点判定：now / selected / catchUpFrom / dueIds / "
                        "skipped / lastFired / clockMode（启动 / 边界 / 跨日 / 合并 / 回拨 / "
                        "改时间 / 切页 / 休眠）")},
        {QStringLiteral("--debug-alarm-catchup"),
         QStringLiteral("真实仓库（临时 alarms.json）+ 假时钟，模拟启动 / 重启 / 1 小时休眠 / "
                        "跨日 / 回拨 / 改时间，打印 mode / cutoff / due / lastFired，验补响与重启去重")},
        {QStringLiteral("--debug-alarm-geometry"),
         QStringLiteral("量真实闹钟页版式：三点式 48×16、页签行 35、行 56、时间 / 文本 / 音效"
                        "字号、页总开关 34×20、响铃卡与 3px 进度、空页 / 全空文案、编辑 380 / "
                        "页设置 330、8 页横滚、20 行滚动、800×600 与 960×620 不裁切；"
                        "可选 PNG 目录按两种窗口尺寸落盘")},
        {QStringLiteral("--debug-alarm-clock-gate"),
         QStringLiteral("量闹钟两只表：无活跃 wakeups=0；有活跃粗拍 ≈ 秒/60（±1）、窗口外细拍 0、"
                        "窗口内细拍 ≈ 秒（`<报告> [秒]`，默认 65 秒）")},
        {QStringLiteral("--debug-alarm-ring"),
         QStringLiteral("假时钟 + 假音频 / 仓库注入一组 due：打印页 / 条目 / 音色 / 实际文件 / "
                        "总开关 / 剩余毫秒；验手动关、10 秒超时、合并不延时、切页 / 关页 / "
                        "删条 / 删页停、改文本换音不打断、总开关中途关、音频让路与白噪音")},
        {QStringLiteral("--debug-alarm-data-path"),
         QStringLiteral("`<报告> <第二个数据目录>`：等外部改 alarms.json 后重载，再走一次 "
                        "`applyDataPath`；打印路径 / 选中页 / LastFired 与 changed 次数（不在 "
                        "第二目录写盘）")},
        {QStringLiteral("--settings-tab"),
         QStringLiteral("设置页初始分类（0/1/2，调试与截图用）")},
    };
    return kCatalog;
}

QStringList formatProbeCatalog()
{
    const QVector<ProbeEntry> catalog = probeCatalog();
    int width = 0;
    for (const ProbeEntry &entry : catalog) {
        width = std::max(width, int(entry.flag.size()));
    }
    QStringList lines;
    lines.reserve(catalog.size());
    for (const ProbeEntry &entry : catalog) {
        lines << QStringLiteral("%1  %2").arg(entry.flag.leftJustified(width), entry.description);
    }
    return lines;
}

} // namespace jiwei::probes
