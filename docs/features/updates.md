# 软件更新：只检查，不下载

> 决定见 [ADR-0142](../adr/0142-更新只做检查与打开发布页面.md) / [ADR-0143](../adr/0143-版本号以CMake为唯一真源.md)；
> 验收命令见 [docs/verification/updates.md](../verification/updates.md)。

「关于」页会显示当前版本、自动检查开关、一个按状态变化的状态卡，以及「打开发布页面」。
**应用不下载、不校验、不替换、不重启**：点「前往下载」只是用系统浏览器打开固定的发布页，
之后的一切由用户自己在浏览器里完成。

## 检查时机

- 自动检查默认开；关掉后手动「检查更新」仍然可用。
- 启动后 **30 秒**查一次（前提：从未成功或距上次成功 ≥ 24 小时）；之后每 **24 小时**按墙钟
  查一次。休眠醒来后按墙钟判断，不靠定时器次数。
- 失败**不自动重试**；等下一个 24 小时或用户手动点。
- 静默自启到托盘也照常检查，不弹气泡、不抢焦点。
- 只持久化 `AutoCheckUpdates` / `LastUpdateAttemptAt` / `LastUpdateSuccessAt` /
  `SkippedUpdateVersion`；远端版本、notes、失败原因不落盘。

## 8 个状态

| 状态 | 关于页 | 红点 |
| --- | --- | --- |
| 未检查 | 尚未检查更新 + 检查更新 | 否 |
| 检查中 | 正在检查… + 按钮禁用 | 否 |
| 已最新 | 已是最新版本 + 再次检查 | 否 |
| 有新版 | 版本 + 日期 + 说明 + 前往下载 / 跳过此版本 | **是** |
| 已跳过 | 已跳过 x.y.z + 不再跳过 / 检查更新 | 否 |
| 已撤回 | 最新发布已撤回 + 检查更新 | 否 |
| 暂无发布 | 已是最新版本 + 再次检查 | 否 |
| 失败 | 检查失败：短原因 + 重试 | 否 |

只有「有新版」亮红点（设置一级导航 + 关于 tab）；打开关于页后清除；同一版本不重复亮，
更高版本再亮。失败不清掉上一次成功的结果：之前已知有新版时继续显示并加「本次检查失败」。

关于页只保留对当前决定有用的信息：不常驻显示「上次检查」时间与未签名说明，避免把低频
状态挤进主视线；未签名 / SmartScreen 的残余风险仍写在本页与 [ADR-0142](../adr/0142-更新只做检查与打开发布页面.md)。

## 更新清单与信任

客户端只读稳定 URL：

```text
https://github.com/shenzhishou2266/jiwei/releases/latest/download/version.json
```

字段：`version`（严格三段）、`notes`（Markdown，≤16KB）、`published_at`、`revoked`。
**没有 url / sha256 / size / min_version**。发布页是编译期常量，所以清单被篡改也改不了跳转目标。
清单**不签名**；残余风险与发布运营见 [release.md](release.md)。应用本身也未签名：首次运行可能被
Windows SmartScreen / Smart App Control 拦截；这不再常驻在关于页，只在文档与发布说明里交代。

## 回退

设置文件由当前版本整包写回；较早的版本下一次写设置时会丢掉它不认识的新字段
（[ADR-0020](../adr/0020-settings-json-未知字段会被整包写回抹掉.md)）。从发布页手动回退前，
**先备份 `%APPDATA%\积微\settings.json`**。

## 命令

```powershell
# 本地清单检查（不联网、不写 settings）
build\win-release\app\Release\jiwei.exe --debug-update-check build\update.txt build\version.json

# 只读 dump 当前持久化字段与 UI 状态
build\win-release\app\Release\jiwei.exe --debug-update-state build\update-state.txt

# 关于页 8 状态截图
build\win-release\app\Release\jiwei.exe --page settings --settings-tab 3 `
  --debug-about-state available --grab-page build\about-available.png
```
