# 应用生命周期验收

> 特性叙事见 [docs/features/app-lifecycle.md](../features/app-lifecycle.md)；决定见
> [ADR-0144](../adr/0144-关闭两档与托盘生命周期.md)、
> [ADR-0145](../adr/0145-开机自启只写HKCU-Run并只读StartupApproved.md)、
> [ADR-0146](../adr/0146-单实例按settings路径一把锁.md)。

## 自动测试

```powershell
ctest --preset win-release -R "ClosePolicyTest|AutostartContractTest|AutostartRegistryTest|SingleInstanceArgsTest|SettingsTest"
```

| 测试 | 判据 |
| --- | --- |
| `ClosePolicyTest` | `shouldCreateTray` 两条件；两档 ✕ 动作；首次提示只一次 |
| `AutostartContractTest` | 引号（空格 / 中文）、路径比较、StartupApproved 首字节、reconcile 表 |
| `AutostartRegistryTest` | 唯一值名写 / 读 / 删；设置关时删；旧路径重写；缺失不悄悄重写 |
| `SingleInstanceArgsTest` | 探针绕过分类、激活消息编解码、锁名大小写 / 分隔符稳定 |
| `SettingsTest` | 新字段默认 / 旧文件默认（autoCheck=true）/ 宽松 CloseBehavior / 时间戳 clamp / skipped 清空 / 每 setter 一次写 |

## 探针

```powershell
build\win-release\app\Release\jiwei.exe --debug-close-policy build\close.txt
build\win-release\app\Release\jiwei.exe --debug-close-now tray build\close-tray.txt
build\win-release\app\Release\jiwei.exe --debug-close-now exit build\close-exit.txt
build\win-release\app\Release\jiwei.exe --debug-autostart build\autostart.txt
build\win-release\app\Release\jiwei.exe --debug-autostart-write on jiwei-test <report>
build\win-release\app\Release\jiwei.exe --autostart --debug-autostart-session build\session.txt
build\win-release\app\Release\jiwei.exe --debug-single-instance-host build\host.txt
build\win-release\app\Release\jiwei.exe --debug-single-instance-send "--page settings"
build\win-release\app\Release\jiwei.exe --page settings --debug-settings-nav build\nav.txt
```

## 进程级 e2e（不进 ctest）

```powershell
python scripts/e2e/close-behavior.py
python scripts/e2e/autostart.py
python scripts/e2e/single-instance.py
```

- `close-behavior.py`：收托盘 = 进程存活 / 主窗隐藏 / 托盘存在；完全退出 = 进程退出 0。
- `autostart.py`：唯一值名；引号；开→关；旧路径；`StartupApproved=0x03` 只读显示；清理。
- `single-instance.py`：第二进程退出 0、主实例记录激活、探针绕过、主实例被杀后重拿锁。

## 明确不验

真实重启 / 登录自启；多用户 / 快速用户切换；真实 SmartScreen / 杀软；Explorer 重启后的托盘
重新添加（现有 `TaskbarCreated` 逻辑，本轮只回归不新增）。
