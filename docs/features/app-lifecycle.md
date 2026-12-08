# 应用生命周期：关闭窗口、开机自启、单实例

> 决定见 [ADR-0144](../adr/0144-关闭两档与托盘生命周期.md)、
> [ADR-0145](../adr/0145-开机自启只写HKCU-Run并只读StartupApproved.md)、
> [ADR-0146](../adr/0146-单实例按settings路径一把锁.md)；
> 验收命令见 [docs/verification/app-lifecycle.md](../verification/app-lifecycle.md)。

## 关闭窗口两档

「设置 → 通用 → 窗口与启动 → 关闭窗口时」：

- **收进托盘（默认）**：点标题栏 ✕ 后主窗消失、任务栏按钮消失，进程、托盘与其它顶层窗继续。
  左键托盘切换主窗，右键菜单是「显示小组件 / 显示主窗口 / 退出」。
  第一次这样关闭时会提示一次「积微仍在后台运行，右键托盘图标可以退出。」（之后不再提示）。
- **完全退出**：点 ✕ 直接结束进程；**运行期间不建托盘**，也没有托盘菜单。不弹确认框；
  未保存的计时会丢。

最小化两档完全一致：留在任务栏；若启用小组件且开了「最小化时自动显示小组件」，显示小组件。
运行中改档立即生效。自启会话例外：无论关闭档都建托盘，完全退出档的托盘只活到本次进程结束。

## 开机自启

只写当前用户 `HKCU\Software\Microsoft\Windows\CurrentVersion\Run`，值名 `积微`，数据
`"<exe 绝对路径>" --autostart`。登录后静默到托盘，不弹主窗；托盘创建失败时回退显示主窗。

- 设置关但值还在：启动时删除，以设置为准。
- 设置开但值不在：显示「未生效」+「重新启用」，不悄悄重写。
- 值存在但路径是旧的：启动时自动重写为当前路径。
- Windows「启动应用」禁用：只读 `StartupApproved` 显示「已被 Windows 禁用」+「打开系统设置」，
  不自动改回、不写 `StartupApproved`。
- 正常态（开 / 关）**不显示状态行**，也不显示开发构建提示；只有异常态才出现一行警告 + 动作。
- 只影响当前用户，不需要管理员。

## 单实例

同一个 `settings.json` 路径只允许一个进程。第二次启动把参数交给已有实例、唤出主窗后退出 0：

- 无参数：唤出当前页；`--page settings/stats/goals`：唤出并导航；
- `--timer` / `--alarm`：切首页模式；`--autostart`：静默退出 0；
- 探针 / 截图 / 诊断一律绕过单实例；不同 `APPDATA` 的副本可以并存。

锁用 Windows 命名互斥量；`QLocalServer` 只负责传消息（实测两个进程都能 listen 成功）。
崩溃 / 强杀后互斥量随进程消失，下一次启动能重新拿到锁。

## 命令

```powershell
build\win-release\app\Release\jiwei.exe --debug-close-policy build\close.txt
build\win-release\app\Release\jiwei.exe --debug-autostart build\autostart.txt
build\win-release\app\Release\jiwei.exe --autostart --debug-autostart-session build\session.txt
build\win-release\app\Release\jiwei.exe --page settings --debug-settings-nav build\nav.txt
```
