# 0143 版本号以 CMake `project(VERSION)` 为唯一真源

> **状态：有效**

## 决定

`CMakeLists.txt` 的 `project(jiwei VERSION x.y.z)` 是**唯一**版本来源。构建期生成两处派生物：

1. `AppVersion.h`（`JIWEI_APP_VERSION` + 三个数字分量）→ `main.cpp` 设置
   `QApplication::setApplicationVersion()`，「关于」页只读 `QCoreApplication::applicationVersion()`。
2. `app.rc`（由 `app.rc.in` 配置）→ exe 资源的 FileVersion / ProductVersion（三段 + 固定第四段 0）。

`scripts/package.ps1` 删掉 `-Version` 参数，使用说明里的版本从已构建 exe 的
`VersionInfo.ProductVersion` 读回；读不到或格式不对直接失败。

## 格式与比较

- 严格 `MAJOR.MINOR.PATCH`，每段非负整数；不接受 `-beta` / `-rc`；前导零不是合法段。
- 只比数字段；远端 > 本地才提示更新；相等或更低 = 已最新。
- 本地开发构建照常参与比较，不加 `-dev` 后缀。
- Rust `jiwei_version()` 报的是 crate 版本，不是产品版本；两者不需要相等。

## 验证

- `AppVersionTest`：编译期版本三段、等于 `applicationVersion()`。
- `scripts/e2e/version-contract.py`：CMake / 生成头 / exe 资源 / `--diagnose appVersion` 四方一致；
  `package.ps1` 不再有 `-Version` 参数。
