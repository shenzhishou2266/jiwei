# 积微 (jiwei)

积微是一款本地优先的专注计时与目标管理桌面应用。它把番茄钟、目标树、时间线、分析板、
提醒与统计放在同一个原生 Windows 程序里，数据保存在本机，不依赖云服务。

## 应用截图

点击图片可以查看原图。

<table>
  <tr>
    <td align="center"><a href="screenshot/番茄钟.png"><img src="screenshot/番茄钟.png" width="430" alt="番茄钟"></a></td>
    <td align="center"><a href="screenshot/计时器.png"><img src="screenshot/计时器.png" width="430" alt="计时器"></a></td>
  </tr>
  <tr>
    <td align="center"><a href="screenshot/目标管理页面.png"><img src="screenshot/目标管理页面.png" width="430" alt="目标管理页面"></a></td>
    <td align="center"><a href="screenshot/时间线页面.png"><img src="screenshot/时间线页面.png" width="430" alt="时间线页面"></a></td>
  </tr>
  <tr>
    <td align="center"><a href="screenshot/分析板窗口.png"><img src="screenshot/分析板窗口.png" width="430" alt="分析板窗口"></a></td>
    <td align="center"><a href="screenshot/快速记录窗口.png"><img src="screenshot/快速记录窗口.png" width="430" alt="快速记录窗口"></a></td>
  </tr>
  <tr>
    <td align="center"><a href="screenshot/统计页面1.png"><img src="screenshot/统计页面1.png" width="430" alt="统计页面"></a></td>
    <td align="center"><a href="screenshot/统计页面2.png"><img src="screenshot/统计页面2.png" width="430" alt="活动日历"></a></td>
  </tr>
  <tr>
    <td align="center"><a href="screenshot/桌面小组件.png"><img src="screenshot/桌面小组件.png" width="430" alt="桌面小组件"></a></td>
    <td align="center"><a href="screenshot/小组件2.png"><img src="screenshot/小组件2.png" width="430" alt="桌面小组件（深色）"></a></td>
  </tr>
</table>

## 功能

### 专注计时

- 番茄钟、秒表、倒计时三种模式。
- 桌面小组件显示当前计时，可从托盘快速恢复主窗口。
- 完成的计时会自动写入目标时间线。

### 目标与时间线

- 树形目标管理，支持进行中、完成、失败、搁置等状态。
- 目标详情记录描述、过程分析与结果反馈，并累计专注时长。
- 时间线支持记录、思考、决策、系统四类条目。
- 条目可以挂图片、视频、语音和其它文件；图片与录音保存在数据目录，其它文件只记录原路径。
- 快速记录窗适合随手记一条内容或一段语音。

### 分析板

- 以目标为单位组织卡片、区域与连线，梳理问题、假设、结论和行动。
- 可以把结论写回目标，把行动写成子目标。
- 支持撤销、缩放、框选与只读浏览。

### 提醒与统计

- 多页闹钟，支持页总开关、单条启用、补响和托盘气泡。
- 今日、昨日、本周等统计，热力图与按日期区间的报表。
- 浅色 / 暗色主题，提示音与白噪音。

### 桌面集成

- 关闭到托盘、开机自启、单实例。
- 检查更新并在浏览器中打开发布页面，不自动替换程序。
- 离线语音听写：首次下载模型后，在本机把语音转成输入框文字。

## 下载与安装

从 [Releases](https://github.com/shenzhishou2266/jiwei/releases) 下载 `jiwei-<version>-win64.zip`，解压后运行 `积微.exe`。

发布包自带 Qt 与 VC 运行库，目标机器无需预装开发环境。语音听写模型不随包发布，首次使用时
在「设置 → 语音听写」里下载一次，之后可以离线使用。

## 使用

1. 在目标页建立目标，或直接在计时页开始一段专注。
2. 计时结束后，记录会进入目标时间线；也可以在时间线里补充文字、图片、视频、语音或文件。
3. 需要整理思路时，打开目标的分析板，把材料钉成卡片并用连线组织关系。
4. 在统计页查看今日、昨日、本周与自定义区间的专注情况。

## 数据与隐私

- 数据默认保存在 `%APPDATA%\积微\`，包括目标、时间线、会话、闹钟与设置。
- 应用不依赖云服务，不会自动上传内容。
- 更换机器或重装前，备份这个目录即可带走全部数据。
- 听写模型默认放在程序旁的 `models\`；目录不可写时放到 `%LOCALAPPDATA%\jiwei\models`。

## 系统要求

- Windows 10 / 11 x64。
- 发布包解压即用，不需要单独安装 Qt 或 Visual C++ 运行库。
- 语音听写需要麦克风；模型下载需要网络，识别本身离线完成。

## 从源码构建

需要 Visual Studio 2022（含 MSVC 与 Windows SDK）、CMake ≥ 3.24、Rust（MSVC 目标）与
Qt 6（MSVC x64）。

```powershell
cmake --preset win-release
cmake --build --preset win-release
```

产物在 `build/win-release/app/Release/jiwei.exe`。完整要求、Qt 路径指定、测试与打包说明见
[docs/verification/build-and-test.md](docs/verification/build-and-test.md)；其余开发文档在 `docs/` 下。

## 反馈

如果遇到问题或有功能建议，请在仓库的 Issues 中反馈，并尽量附上：

- 使用的版本号（「设置 → 关于」里可以看到）；
- Windows 版本；
- 复现步骤与预期结果；
- 相关截图或日志。
