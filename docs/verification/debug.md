# 调试 / 截图入口

> 从 [README](../../README.md) 拆出；为什么这样定见文中的 ADR 链接。

界面还原靠数值核对而不是目测，几个入口直接复用了真实交互路径上的同一段代码：

```powershell
# 打开目标详情对话框（省略 goalId 时取第一个非全局目标），并离屏截取该对话框
build/win-release/app/Release/jiwei.exe --show detail goal-qt --grab-page build/shots/detail.png

# 把详情对话框关键控件的几何（相对对话框、逻辑像素）写进文本：核对间距/高度用
build/win-release/app/Release/jiwei.exe --show detail goal-qt --debug-dump-detail build/shots/geom.txt

# 走一次"保存"（含类型标签切换）后退出：端到端验证保存链路与字段落盘
build/win-release/app/Release/jiwei.exe --show detail goal-qt --debug-detail-save "（已保存）" 2

# 核对"非模态 + 多行输入框随内容长高"：报告打字前后输入卡高度、是否长高、外层滚动量
build/win-release/app/Release/jiwei.exe --show detail goal-qt --debug-modeless build/shots/modeless.txt

# 暗色主题下窗口上屏是否"闪"：从"开详情之前"起 5ms 连拍合成屏幕，逐帧记录标题栏/客户区
# 亮度与中心像素（前几帧另存 PNG）。连拍必须先于窗口上屏启动，晚一拍就抓不到第一帧了
build/win-release/app/Release/jiwei.exe --show detail goal-qt --debug-flash build/shots/flash.txt

# 同上，但先复现"目标页右键卡片 → 菜单点详情"这条真实流程再连拍
build/win-release/app/Release/jiwei.exe --dark --page goals --show detail goal-qt `
    --debug-flash build/shots/flash.txt --flash-via-menu

# 主窗口自己的"上屏第一帧"（进程刚起来，没有详情窗）：核对启动/托盘恢复是否白闪
build/win-release/app/Release/jiwei.exe --dark --debug-flash-startup build/shots/flash-startup.txt

# 详情页性能量化：分别灌 50/500/2000 行后量打字、滚动一步、整帧重绘各要多久，写进文本
build/win-release/app/Release/jiwei.exe --show detail goal-qt --debug-detail-perf build/shots/perf.txt

# 详情窗累计时长的刷新判据：两拍报告"加载了几次 goals.json + 标签文案"；
# 脚本在中间从外部写数据文件（空闲 0 次、写一次 goals 加载一次、写 sessions 不加载）
python build\tools\test-detail-duration.py

# 报告当前 exe 的构建时间戳（排查"跑的是旧 exe / 旧打包目录"）
build/win-release/app/Release/jiwei.exe --diagnose build/shots/diag.txt

# 时间线窗：离屏整窗截图 + 关键控件几何文本（数值核对版式用）
build/win-release/app/Release/jiwei.exe --show timeline --grab-page build/shots/timeline.png
build/win-release/app/Release/jiwei.exe --show timeline --debug-dump-timeline build/shots/timeline.txt

# 周期导出几何（第 1 份写到 timeline.txt，之后每 400ms 一份共 8 份，写完才退出）：
# 核对"窗口开着时数据变了会不会自己刷新"——外部脚本在这段时间里改数据文件，
# 比较第一份与最后一份的 listContainer 高度即可（见上面 数据变更 一节）
build/win-release/app/Release/jiwei.exe --show timeline --debug-dump-timeline build/shots/timeline.txt `
    --debug-dump-repeat 8 400
# 页面级的同款入口（抓 StatsPage/SettingsPage 的整页截图，序号插在扩展名前：stats.2.png）
build/win-release/app/Release/jiwei.exe --page stats --grab-page build/shots/stats.png --grab-repeat 8 800

# 同上，但先展开"添加"面板（点 ＋ 之后的形态）
build/win-release/app/Release/jiwei.exe --show timeline --timeline-add --grab-page build/shots/timeline-add.png

# 同上，再往面板里塞一张占位图（核对与快速记录窗共用的图片预览版式）
build/win-release/app/Release/jiwei.exe --show timeline --timeline-add --timeline-image --grab-page build/shots/timeline-preview.png

# 一次塞 N 张：核对**换行**（一行放得下几个、换行之后会不会被裁）。6 张的实测是 409x324 = 3 行
# ——不是"上限两张"，而是一行三张（120x80 + 8 边距，卡内宽 409）
build/win-release/app/Release/jiwei.exe --show timeline --timeline-add --timeline-images 6 --grab-page build/shots/timeline-six.png

# 点一次"重置"并连拍 200ms：核对旧条目行有没有作为独立小窗闪一下（见下方说明）
build/win-release/app/Release/jiwei.exe --show timeline --debug-reset-probe build/shots/reset-probe.txt

# 展开日期选择器的月历：离屏截图 + 几何文本（--calendar-month yyyy-MM 可指定月份）
build/win-release/app/Release/jiwei.exe --show timeline --calendar-shot build/shots/calendar.png build/shots/calendar.txt
build/win-release/app/Release/jiwei.exe --show timeline --calendar-shot build/shots/calendar6.png build/shots/calendar6.txt --calendar-month 2026-08

# 确认框 / 提示框：截图 + 几何文本。
# 加 --dialog-click <按钮文字> 会延迟点一下该按钮并把返回码写进 <txt>.result，
# 用来核对确定/取消/ESC 三条路径是否接对（accepted / rejected）
build/win-release/app/Release/jiwei.exe --debug-dialog confirm build/shots/dialog-confirm.png build/shots/dialog-confirm.txt
build/win-release/app/Release/jiwei.exe --debug-dialog confirm build/shots/d1.png build/shots/d1.txt --dialog-click 删除
build/win-release/app/Release/jiwei.exe --debug-dialog message build/shots/dialog-message.png build/shots/dialog-message.txt --dialog-click 确定
# 几何文本同时报 title / message；新版确认框 380 宽、高度按内容收（单行消息实测 380x135）

# 图片查看窗：几何文本 + 同名的 .png 整窗截图
# （--show viewer 会造一张带四角标记的测试图；--viewer-zoom <n> 先点 n 次放大/缩小）
build/win-release/app/Release/jiwei.exe --show viewer --debug-dump-viewer build/shots/viewer.txt
build/win-release/app/Release/jiwei.exe --show viewer --viewer-zoom 40 --debug-dump-viewer build/shots/viewer-zoom.txt

# 走路径入口打开一张真图（核对显示位图是否被缩到长边预算 2560，报告里的 displayPixmap/displayBudget）
build/win-release/app/Release/jiwei.exe --show viewer --viewer-image build/tmp-viewer-budget/big-6000x4000.png --debug-dump-viewer build/shots/viewer-budget.txt

# 查看窗"是不是独立顶层窗"、以时间线窗为打开来源时会不会被当子控件（见下方说明）：
# --viewer-owner 先开时间线窗当打开来源（只用于居中，不构成所有权），--viewer-max 再走一次最大化
build/win-release/app/Release/jiwei.exe --show viewer --viewer-owner --viewer-probe build/shots/vprobe.txt
build/win-release/app/Release/jiwei.exe --show viewer --viewer-owner --viewer-max

# 桌面小组件：几何文本 + 同名 .png；--widget-collapse 再收起一次
build/win-release/app/Release/jiwei.exe --show widget --debug-dump-widget build/shots/widget.txt
build/win-release/app/Release/jiwei.exe --show widget --widget-collapse --debug-dump-widget build/shots/widget-collapsed.txt

# 读数带小时位（01:23:45，比固定 120 宽的目标按钮宽）：核对展开钮让位、窗口宽度
# 430↔444 这两条（见 docs/features/ui.md「小组件收起后的居中」）
build/win-release/app/Release/jiwei.exe --show widget --widget-hours --debug-dump-widget build/shots/widget-hours.txt
build/win-release/app/Release/jiwei.exe --show widget --widget-collapse --widget-hours --debug-dump-widget build/shots/widget-hours-collapsed.txt

# 同上，但预设起始日期（核对"选完日期后的显示"，120 宽选择器会按可用宽度自动缩小字号）
build/win-release/app/Release/jiwei.exe --show timeline --timeline-date 2026-10-05 --grab-page build/shots/timeline-date.png

# 快速记录窗：整窗截图 + 关键控件几何文本
build/win-release/app/Release/jiwei.exe --show quick --grab-page build/shots/quick.png
build/win-release/app/Release/jiwei.exe --show quick --debug-dump-quick build/shots/quick.txt

# 票 12：快速记录窗里把**四类附件**走一遍真的（拖一批文件 + 粘贴一张图 + 录音 + 点保存），
# 另走一遍"什么都不填点保存"（等同关闭、不留下空条目）。**会写盘**，配隔离的 APPDATA。
build/win-release/app/Release/jiwei.exe --show quick --debug-quick-attachments build/shots/quick-attach.txt <文件…>

# 核对"点开类型下拉"的形态：菜单 exec() 会挡住应用内的截图定时器，这条要从外部抓屏
# （build/tools/capture-quick-combo.ps1 就是干这个的：--quick-move 挪窗 + 点击 + 抓屏）
```

`--show quick` 的几何文本里 `window=500x280` 是默认尺寸（**高度会随附件长高**：最小仍是
280，语音是播放条、其它文件是行，都不能被裁掉）；各控件的落点（标题行 40 高、输入框吃掉
剩余高度、底部行 55+16、下拉 64,224 70x40、取消/保存右缘 484）都写在几何文本里，
改版式后用这份文本核对比目测可靠。
