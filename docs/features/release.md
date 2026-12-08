# 发布打包（M9）

> 从 [README](../../README.md) 拆出；为什么这样定见文中的 ADR 链接。

```powershell
powershell -File scripts/package.ps1
```

版本号唯一真源是 `CMakeLists.txt` 的 `project(VERSION)`（[ADR-0143](../adr/0143-版本号以CMake为唯一真源.md)）；
脚本从已构建 exe 的 `VersionInfo.ProductVersion` 读回，读不到或格式不对直接失败。`app.rc` 由
`app.rc.in` 配置注入 FileVersion / ProductVersion（三段 + 固定第四段 0）。

脚本流程：发布构建 → 干净暂存目录（windeployqt 现场部署 Qt 运行时，不复用 build 输出，
避免旧 DLL 混入）→ 拷入音频资源、听写运行时 DLL（`sherpa-onnx-c-api` / `onnxruntime` /
`onnxruntime_providers_shared`）与 VC 运行库 → 写「使用说明.txt」→ 压缩。
产物：`build/dist/积微/`（约 93MB）、`build/dist/积微.zip`（约 49MB）与发布用
`build/dist/jiwei-<version>-win64.zip`（同一份 zip 的 ASCII 版本化名字）。

**听写运行时必须随包，模型不随包**：`sherpa-onnx-c-api.dll` 是 exe 的静态导入项，
漏了它程序一启动就是 `0xC0000135`（缺 DLL，窗口都不出现）——windeployqt 只管 Qt，不会带它；
这三份由 CMake 的 POST_BUILD 复制进构建输出目录，脚本再从那里取。
识别模型不随包：默认 `sense-voice-int8`（约 228 MB），另可选 `qwen3-asr-0.6b-int8`
（约 941 MB，ADR-0160）。首次使用在「设置 → 语音听写」下载一次，之后离线可用；已就绪的
模型可以点「使用」切换。模型默认落在 exe 旁 `models\`，目录不可写时落到
`%LOCALAPPDATA%\jiwei\models`（`dictation/ModelStore` 的 `modelsRoot`）。

**包内用中文产品名**：主目录 `积微\`、程序 `积微.exe`。构建产物仍叫 `jiwei.exe`（CMake 目标名，
探针与 dev 工具都按它找）——脚本只是把它复制成 `积微.exe`，两个文件的字节完全相同。
版本号不进路径，只留在「使用说明.txt」里。
exe 含版本信息（FileVersion/ProductName 等，见 `app/app.rc.in`），资源按 exe 所在目录解析，
解压即用、目标机无需预装 Qt / VC 运行库。

## 发布渠道与更新清单（ADR-0142）

- 源码与发布物都在公开主仓库 `shenzhishou2266/jiwei` 的 Releases。
- 每次发布：draft → 挂 `version.json` + `jiwei-<version>-win64.zip`（zip 内仍是 `积微/` +
  `积微.exe`）→ 发布。资产名 ASCII 且带版本；同名资产不覆盖；开启 immutable releases。
- `version.json` 只有 `version` / `notes` / `published_at` / `revoked`；不放 url / sha256 / size。
- 坏版本：优先发一个更高的修复版；修复版出来前把当前 latest 的 `revoked` 置 true。
- 客户端只读 `https://github.com/shenzhishou2266/jiwei/releases/latest/download/version.json`，
  页面地址是编译期常量。清单不签名；残余风险（账号 / CI 被攻破可在合法发布页投毒）见
  [updates.md](updates.md)。
- 本轮手工发布（打 tag、挂资产、写 notes）；不要求 CI。


## 静态链接评估结论

- **Rust 核心库：已静态链接**（`staticlib` 直接进 exe，无额外 DLL），运行时依赖的
  Ws2_32/Bcrypt/Ntdll/Userenv/Synchronization 均为 Windows 系统库。
- **听写后端：动态库随包**（`sherpa-onnx-c-api.dll` + `onnxruntime.dll`，约 20MB）。
  sherpa-onnx 官方预编译包只提供共享库形态，静态化要自编译 onnxruntime；收益是省 20MB，
  代价是每次升级都要自己维护构建，所以保持官方二进制。
- **Qt：保持动态链接**（windeployqt 部署）。理由：① 静态 Qt 需从源码自编译，
  且 LGPL 下静态链接仍需向用户提供可重链接的目标文件，合规成本高；
  ② 单文件收益有限（zip 后约 40MB → 约 25MB），而多媒体插件（ffmpeg）静态导入配置复杂；
  ③ 动态部署是 Qt 官方工具链主路径，windeployqt 已自动化。
  如后续确需单文件分发，优先做自解压包或 MSIX，而不是静态 Qt。
- **已排除的部署项**（Widgets 程序不需要，省约 39MB）：`--no-opengl-sw`（软件 OpenGL）、
  `--no-system-d3d-compiler`（D3Dcompiler_47）、`--no-system-dxc-compiler`（dxcompiler/dxil）、
  `--no-translations`、`--no-compiler-runtime`（改用随包 VC 运行库 DLL）。
