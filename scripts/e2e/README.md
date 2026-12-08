# 进程级 e2e

这些脚本会起真实进程、写唯一测试注册表值、开本地 HTTP；**不进 ctest**。
每个脚本自己隔离 `APPDATA`、用随机端口 / 唯一值名，并在结束时清理。

```powershell
python scripts/e2e/update-check.py
python scripts/e2e/close-behavior.py
python scripts/e2e/autostart.py
python scripts/e2e/single-instance.py
python scripts/e2e/settings-screens.py
python scripts/e2e/page-scroll-surface.py
python scripts/e2e/version-contract.py
```

前置：先 `cmake --preset win-release` 与 `cmake --build --preset win-release`。
判据与不验项见 [docs/verification/updates.md](../../docs/verification/updates.md) 与
[docs/verification/app-lifecycle.md](../../docs/verification/app-lifecycle.md)。
