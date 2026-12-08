# 0160 第二档 ASR：Qwen3-ASR 0.6B 与模型选择

> **状态：有效**

## 背景

听写一直只有一条模型：sherpa-onnx + SenseVoice-small int8（ADR-0094 的目录已经是“多档”形状，
但目录里只有一条，设置页也只能下载、不能切换）。当时的选型研究把 Whisper、Paraformer、Vosk
都比过，却漏了 Qwen3-ASR：它 2026-01 发布，sherpa-onnx 在 2026-03 就有了 int8 导出。

Qwen3-ASR 0.6B 与 SenseVoice 的差异是场景性的，不是全面碾压：

- 纯中文真实口述基本打平；中英混说、英文术语与专有名词更强；
- sherpa-onnx 的 Qwen3 分支支持**原生热词**（SenseVoice 只有预生成拼音 FST）；
- 代价是体积约 941 MB（SenseVoice 228 MB）、私有内存约 1.08 GB（SenseVoice 约 0.34 GB）、
  装载约 3.6 秒（SenseVoice 约 1.2 秒）；
- 它的 decoder KV 在导出时固定为 512，30 秒语音会把生成空间挤到只剩一百来个 token，
  长句尾巴可能被截断；20 秒才稳。

用户本机已经有 OpenChamber 下好的同一份模型（`sherpa-onnx-qwen3-asr-0.6B-int8-2026-03-25`），
逐文件哈希与 ModelScope 的 `zengshuishui/Qwen3-ASR-onnx` 一致，可以整目录拷进 `models/` 直接用。

## 决定

### 1. 目录里加第二条 ASR

`ModelCatalog` 加一条 `qwen3Asr()`，`isDefault` 仍是 SenseVoice；Qwen3 是可选档。

- `ModelFamily::Qwen3Asr`，`modelFamilyName()` 为 `qwen3_asr`；
- `ModelFileRole` 追加 `ConvFrontend` 与 `Tokenizer`：Qwen3 不是单文件模型，是
  conv frontend + encoder + decoder + tokenizer 目录；
- `ModelFile::sourcePath`：仓库里的相对路径与落盘名不同时用它（Qwen3 在 ModelScope 的
  `model_0.6B/…` 落到模型根目录，`tokenizer/…` 保持子目录）；
- 许可写成 Apache-2.0（权重与代码都是），不再有 FunASR 协议的署名要求。

文件大小与 SHA-256 来自 ModelScope 的逐文件清单，和本机 OpenChamber 那份逐字节一致
（`conv_frontend` / `encoder` / `decoder` / tokenizer 三件）。

### 2. 识别器按族分两支

`SherpaRecognizer::load` 保持 SenseVoice 那支逐字段不变，新增 Qwen3 一支：

- 四样文件缺一即 `LoadFailed`，错误句说清缺的是哪一组；
- tokenizer 的 C API 参数是**目录**，由第一个 `Tokenizer` 角色文件的父目录反推；
- `max_total_len = 0` 表示用 ONNX 自己导出的 KV 长度；`max_new_tokens = 512`；贪心。
- **路径缓冲区必须活到 `SherpaOnnxCreateOfflineRecognizer` 之后**：C API 只在调用那一刻
  把 C 字符串拷进 C++ 配置。第一版把 `QByteArray` 放在 `if` 分支里，Release 碰巧能读到
  已释放的堆，Debug 下路径被覆盖成乱码，Qwen3 直接 `LoadFailed`（真机复现：Debug
  `--debug-dictation-mem` 报 `conv-frontend ... does not exist`）。现在这些缓冲区放在
  函数作用域，SenseVoice 与 Qwen3 两个分支共用。
- 每个离线流设 `language = "Chinese"`：不指定时同一段普通话会在简繁之间摇摆
  （实测同一条 `zh.wav` 不给语言会出繁体，指定后出简体）；
- Qwen3 在静音上会吐 `None`，识别器把这一种结果清成空串；其余清洗仍由 `TextRules` 做。

### 3. 单段上限跟着模型走

`ModelSpec::maxSegmentMs` 默认 30000；Qwen3 写 20000。`Segmenter::setHardLimitMs()` 允许
Session 在开录前按 `DictationEngine::maxSegmentMs()` 收紧硬上限（软上限仍是 15 秒后找停顿）。
`Segmenter::kMaxSegmentBytes` 仍是 30 秒，因为那是采集背压的缓冲上界，不是模型能力。

### 4. 选择持久化在 settings.json

新增 `AsrModelId`（字符串，空 = 目录默认项）：

- Rust 侧 `AppSettings::asr_model_id`，缺字段走 `Default`（空串），老文件不用迁移；
- FFI 文本档编号追加 `JIWEI_SETTINGS_TEXT_ASR_MODEL_ID = 4` 与
  `jiwei_settings_set_asr_model_id()`；
- C++ `Settings::asrModelId()` / `setAsrModelId()`；
- `Service::spec()` 先按 id 查目录，查不到（旧 id / 模型被删）退回 `defaultAsrModel()`。

### 5. 设置页可以切

模型行在“已下载”且不是当前模型时多一颗「使用」；当前那条显示「使用中」。点「使用」写
`AsrModelId`、`Service::reloadModel()`，worker 发现 id 变了就卸旧 recognizer，下一次听写
按新模型懒加载。下载完成**不自动切换**——941 MB 的模型该由用户明确选，而不是悄悄换掉默认。

### 6. 下载器支持子目录

`ModelFile.name` 现在可以带 `/`（`tokenizer/merges.txt`）。下载临时目录与安装目标都要
`mkpath` 父目录；`inspect` / manifest / 大小校验本来就用 `paths.file(name)`，不用改。

## 考虑过的替代

- **继续只有 SenseVoice**：最省事，但中英混说与专有名词的短板没有出口，热词也只能靠
  预生成 FST。
- **把 Qwen3 设成新的 `isDefault`**：没下载 Qwen3 的用户会连 SenseVoice 一起用不了；
  默认项应当是最稳、体积最小的那条。
- **“谁 Ready 就用谁”的隐式选择**：不用新 settings 字段，但用户看不出当前用的是哪条，
  也没法在两条都就绪时切回去；设置页的「使用中」需要显式状态。
- **下载完自动切过去**：一次 941 MB 的下载顺手改变默认听写行为，失败/回退面更大。
- **给 Qwen3 也做 ITN**：sherpa-onnx 的 Qwen3 分支没有 `use_itn`；它会把“九点”写成
  “九点”而不是“9 点”。这一轮不在识别后做中文数字转换——日期、成语、编号的歧义比收益大。

## 后果

- 用户多一个可选档：约 941 MB 下载、约 3.6 秒首次装载、约 1.08 GB 私有内存
  （SenseVoice 约 0.34 GB），换中英混说与热词。
- Qwen3 的段更短（20 秒）：连续说话时切段次数会变多，但不会静默丢尾巴。
- 老 `settings.json` 不用迁移；不选 Qwen3 的行为与改前完全相同。
- ModelScope 这份镜像不是 k2-fsa 官方发布页；大小与哈希已核对，但镜像若消失需要换源。
- 模型不随包；打包脚本的“首次使用下载 228 MB”文案需要按当前选中的模型说话
  （见 `scripts/package.ps1` 与发布说明）。

## 验证

- `ModelCatalogTest`：两条模型、默认仍是 SenseVoice、Qwen3 四个角色、`sourcePath`、20 秒上限、
  大小合计。
- `ModelStoreTest`：Qwen3 的下载地址带 `model_0.6B/`，落盘路径仍是根目录 + `tokenizer/`。
- `ModelDownloaderTest`：带 `tokenizer/…` 子目录的模型能下载、装进子目录并通过校验。
- `SegmenterTest`：硬上限可设 20 秒并夹在 15–30 秒之间。
- `DictationSessionTest::modelSegmentCapShortensTheHardCut`：同一段 25 秒连续语音，
  20 秒上限提交两段（30 秒口径只提交一段）。
- `SettingsTest` / Rust `jiwei-ffi-c`：`AsrModelId` 默认空、缺失字段兼容、写入/清空/落盘。
- `SherpaRecognizerTest`（真机，模型在时）：Qwen3 装载并转出同一段 `zh.wav`，断言含“点”。
  本机实测：识别器装载约 2.5 秒，一段约 5 秒音频推理约 0.7 秒。
- `--debug-dictation-mem`（同一台机器）：
  Release：SenseVoice 装载 1.24 s / 私有 339 MB / 峰值 417 MB；
  Qwen3 装载 2.8–3.6 s / 私有 1.08 GB / 峰值 1.26 GB；卸载 77–99 ms。
  Debug（CLion 构建，同一份模型）：Qwen3 装载 2.9 s、私有 1.08 GB——缓冲区生命周期
  修掉后 Debug 也能正常装载。
- `--show quick --debug-dictation <wav>`：Release 与 Debug 都 `outcome=finished`，
  文本为“开放时间：早上九点至下午五点。”。
- `cmake --build --preset win-release` 与 `ctest --preset win-release` 通过。

## 涉及文件

```text
app/src/dictation/ModelStore.h/.cpp         Qwen3 spec、角色、sourcePath、maxSegmentMs
app/src/dictation/ModelCatalog.cpp          目录第二条
app/src/dictation/ModelDownloader.cpp       子目录 mkpath
app/src/dictation/SherpaRecognizer.h/.cpp   Qwen3 一支、language、None 清洗
app/src/dictation/Segmenter.h/.cpp          可配置硬上限
app/src/dictation/Engine.h                  maxSegmentMs 出口
app/src/dictation/Session.cpp               开录前按模型收紧切段
app/src/dictation/Service.cpp               按 AsrModelId 选 spec
app/src/pages/SettingsPage.h/.cpp           「使用 / 使用中」
app/src/data/Settings.h/.cpp                asrModelId 读写
rust/crates/jiwei-core/src/model.rs         AsrModelId 字段与默认
rust/crates/jiwei-ffi-c/src/lib.rs          文本档 4 与 setter
rust/crates/jiwei-ffi-c/include/jiwei_ffi.h
app/tests/{ModelCatalog,ModelStore,Segmenter,Settings,SherpaRecognizer}Test.cpp
```
