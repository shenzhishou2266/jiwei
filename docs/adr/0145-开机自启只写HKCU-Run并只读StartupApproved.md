# 0145 开机自启只写 HKCU Run，并只读 StartupApproved

> **状态：有效**

## 决定

- 只写当前用户 `HKCU\Software\Microsoft\Windows\CurrentVersion\Run`；值名 `积微`；`REG_SZ`；
  数据 `"<exe 绝对路径>" --autostart`（反斜杠、必须带引号）。不需要管理员。
- 登录后静默到托盘：构造主窗后不 `show()`，只确保托盘存在；托盘创建失败回退显示主窗并写日志。
- 设置关但我们的值还在：启动时删除，以设置为准。
- 设置开但值不在：显示「未生效」+「重新启用」，**不悄悄重写**。
- 值存在但路径 ≠ 当前 exe：启动时自动重写为当前路径（便携目录搬家 / 改名）。
- 系统禁用：只读 `Explorer\StartupApproved\Run` 同名 12 字节值；首字节 `0x03` = 禁用，
  `0x02` / `0x06` = 启用，其他按未知（不禁用）。禁用时开关仍表达意图，旁边标注
  「已被 Windows 禁用」+「打开系统设置」；**不写、不删** `StartupApproved`，不自动改回。
- 开发构建（exe 名不是 `积微.exe` 或路径含 `\build\`）允许开启；不在卡片里提示，只在日志 /
  `--debug-autostart` 报告里标注。
- 资源按 exe 目录解析，不依赖 CWD。

## 被否掉的方案

- **计划任务 / Windows 服务**：需要额外权限、用户不可见地常驻，超出「登录时启动一次」。
- **启动文件夹快捷方式**：路径搬家后同样失效，且更难点开/关闭。
- **自动改回 `StartupApproved`**：会和 Windows「启动应用」的用户选择打架。

## 验证

- `AutostartContractTest`：引号（空格 / 中文）、路径比较、`StartupApproved` 首字节、reconcile 表。
- `AutostartRegistryTest`：唯一值名写 / 读 / 删、启动自愈（设置关时删、旧路径重写）。
- `scripts/e2e/autostart.py`：引号、开→关、旧路径、0x03 只读显示、清理。
- 不验真实重启 / 登录、多用户、漫游配置。
