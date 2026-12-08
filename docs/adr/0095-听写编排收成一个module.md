# 0095 — 听写编排收成一个窗口级 module；两个窗口只留按钮与提示的摆放

> 架构审查候选 C4（2026-10-25 那一轮，用户选定）。收走的是**窗口级**那一段：
> 开始/停止、取锚点、插入、空/失败提示、按钮状态；`DictationSession` 与引擎的接缝不动。

## 背景

两个窗口各写了一份几乎相同的听写编排：

| 位置 | 重复的东西 |
| --- | --- |
| `TimelineWindow`（添加面板 + 行内编辑卡） | `startDictation` / `stopDictation` / `onDictationFinished` / `onDictationEmpty` / `onDictationFailed` / `dictationStateFor` / 锚点与插入 |
| `QuickTimelineInputWindow`（单入口） | 同一套；只是提示落点只有一处 |

差异只有“提示往哪画”（时间线有输入面板/编辑卡两个 FloatingHint）与“按钮在哪”（底排两颗
vs 一颗）。这段逻辑最怕漂移：锚点、选区替换、一次撤销、`insertionFor` 的边界，一处改了
另一处必然留着旧行为。

## 决定

1. **新增 `windows/DictationController.{h,cpp}`**（`jiwei_dictation_ui` static lib）。
   一个窗口一个，持有：
   - `DictationCapture`（按值；第一次 `start()` 才开音频栈，沿用 ADR-0082）；
   - `DictationSession`（按值；引擎是应用级的）；
   - 当前目标 `QPointer<QTextEdit>`、停止那一刻的 `QTextCursor` 锚点；
   - 提示回调 `HintSink`（窗口给；结果回来仍落到同一个输入框）；
   - 模型状态来源 `ModelStateProvider`（生产是 `Service::modelState()`，测试注入 Ready）。
2. **目标就是 `QTextEdit` + 提示回调。** 不引入 `DictationTarget` 接口：两个窗口的输入都是
   `TimelineTextEdit`（QTextEdit 子类），差异只有提示怎么画，用一个 `std::function` 就够。
3. **控制器只回答状态，不摆控件。** `stateFor(edit, reason)` 返回 `DictationButton::State`；
   按钮/FloatingHint 的摆放仍在窗口（时间线两颗、快速窗一颗），busy 提示也仍由窗口的
   `refreshDictationButtons` 调 `FloatingHint::showBusy`。
4. **攻击面收窄**：
   - `start` 检查模型就绪/会话空闲，目标为空或模型没就绪就给提示并返回 false；
   - `stop` 在目标已销毁时**取消**（不再让会话停在“录音中”）；
   - `finishThenRun` 先取锚点再委托保存（保存触发的停止与手动停止同一落点）；
   - 控制器自己订阅 `microphone::Registry::ownerChanged`，窗口只保留
     `ServiceNotifier::modelChanged` 一条（模型下载完点亮按钮）。
5. **探针走正式入口**：`startWithoutCaptureForProbe(target, hint)` / `feedForProbe(pcm)`，
   以及 `finished(text, warning)` / `empty` / `failed` 信号（都在插入/提示之后发）。
   两条 `--debug-dictation*` 不再自己连 `DictationSession`，也不再自己取锚点。
6. **窗口头文件减重**：不再包含 `dictation/DictationCapture.h`/`Session.h`；只前置声明
   `DictationController`，用 `unique_ptr` 持有。纯口径测试仍不必链 QtMultimedia。

## 不改变的东西

- `DictationSession` / `DictationEngine` 的接缝、4 段队列、背压、模型预取/卸载（C1/C3/C5）；
- `TextRules` 的连接与插入规则；整次插入一个撤销步；
- 按钮的外观、图标、红/灰、无障碍名；提示的位置与 4 秒消失；
- 麦克风仲裁、保存补跑、空结果/失败文案。

## 代价（明确接受）

- **多一个 UI lib 与一个 QObject**：`jiwei_dictation_ui` 链 app_common + dictation_core +
  dictation_audio + Widgets；只有它的测试链它，纯口径测试不受影响。
- **控制器认识 `QTextEdit`/`DictationButton::State`**：这是窗口级 module 的边界，不是
  引擎/会话的边界；它仍不认识具体窗口、按钮控件或 FloatingHint。
- **目标销毁时 stop 改为取消**：旧实现会静默留在“录音中”；新行为更干净，但严格说是一条
  行为变化（边界很罕见：编辑卡在录音中整批重建）。
- **探针多一条信号面**：`finished/empty/failed/cancelled` 只为探针与以后可能的窗口间同步；
  生产窗口只用 `stateChanged` 与提示回调。

## 判据与测试

`ctest --preset win-release` **60/60 通过**。

- `DictationControllerTest`（新，7 项，真 QTextEdit + 假引擎）：
  - 锚点插入 + 一次撤销回到原样；`finished` 带文本与空 warning；
  - 空结果：不落字、提示“没听清…”；
  - 某段失败：不落字、提示“这一段没识别上…”；
  - 模型没就绪：不开始、不碰麦克风、给“还没下载”；
  - `stateFor`：Recording / Transcribing / 另一个麦克风持有者 / 结束后 Idle；
  - `finishThenRun`：先落字再跑保存。
- 真机探针（真 228 MB 模型、`zh.wav`）：
  - `--show quick --debug-dictation` → `outcome=finished`，输入框拿到“开放时间早上9点至下午5点。”；
  - `--show timeline --debug-dictation-timeline … add` → `outcome=finished`，
    `busyHintVisible=1 busyHintText=识别中`，`sessionState=0`（Idle），文本框落字。
  - `edit` 那一档在当前空数据目录仍是 `no_target`（没有条目可进编辑态），与 C4 无关。
- 全量 60 项里与听写相邻的 `DictationSessionTest` / `DictationEngineTest` /
  `DictationCaptureTest` / `SegmenterTest` / `SherpaRecognizerTest` 全过。

## 复现

```powershell
ctest --preset win-release -R "Dictation" --output-on-failure
build\win-release\app\Release\jiwei.exe --show quick --debug-dictation build\shots\c4-quick.txt build\deps\fixtures\zh.wav
build\win-release\app\Release\jiwei.exe --show timeline --debug-dictation-timeline build\shots\c4-timeline-add.txt build\deps\fixtures\zh.wav add
```
