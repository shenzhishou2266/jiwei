# 更新验收

> 特性叙事见 [docs/features/updates.md](../features/updates.md)；决定见
> [ADR-0142](../adr/0142-更新只做检查与打开发布页面.md)。

## 自动测试

```powershell
cargo test --manifest-path rust/Cargo.toml
ctest --preset win-release -R "VersionTest|UpdateManifestTest|UpdatePolicyTest|UpdateCheckerTest|AppVersionTest"
```

| 测试 | 判据 |
| --- | --- |
| `VersionTest` | 更高 / 更低 / 相等 / 缺段 / 非数字 / 预发布 / 前导零 |
| `UpdateManifestTest` | 有效 / 缺可选 / 坏 JSON / 非三段 / notes 超限 / revoked / 类型错 |
| `UpdatePolicyTest` | 30 秒 / 24 小时墙钟 / 休眠跨过 / 失败不重试 / 手动重置 / 8 状态 / 跳过与解除 / 更高版本 / 旧结果保留 |
| `UpdateCheckerTest` | 本地 HTTP：1 个 GET、无 `.zip`、404 = 暂无发布、坏 JSON / 非 2xx = 失败 |
| `AppVersionTest` | 编译期版本三段、等于 `applicationVersion()` |

## 进程级 e2e（不进 ctest）

```powershell
python scripts/e2e/update-check.py
python scripts/e2e/version-contract.py
```

- `update-check.py`：本地 HTTP 清单；200 / 404 / 坏 JSON / 非三段 / revoked；请求计数必须为 1，
  且路径只有 `version.json`。
- `version-contract.py`：CMake / `--diagnose appVersion` / exe `ProductVersion` 三者一致；
  `package.ps1` 不再收 `-Version`。

## 截图

```powershell
python scripts/e2e/settings-screens.py
```

产物在 `build/e2e-screens/about-*.png`：8 个关于状态各一张。

## 明确不验

真实 GitHub Releases / 限流 / 中国大陆可达性 / 代理 / TLS；SmartScreen / Smart App Control /
Defender；真实浏览器打开；真实 24 小时等待（注入时钟）。
