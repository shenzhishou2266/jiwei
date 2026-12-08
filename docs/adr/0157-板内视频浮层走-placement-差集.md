# 0157 板内视频浮层走 placement 差集：位置 tick 不碰原生窗口

> **状态：有效**
>
> 架构复审候选 04（Strong，2026-11-05 的在途原生宿主改动）。播放模型每来一拍
> 位置，`applyModelState()` 末尾都无条件进 `updateGeometry()`；即使媒体矩形
> 完全没动，也会 `show()/raise()` 顶层四角遮罩窗与原生控制条。板窗移动/缩放时
> 每个 `Move/Resize` 事件还会重建 `QRegion` 并 `setMask()`。
>
> 本条把浮层收成一个 **placement 差集**：一次算出 host / 遮罩 / 控制条的几何与
> 可见性，只执行与上一份不同的原生动作。稳态 1 秒的 `nativeOps=0`（改前是
> 每拍至少两次顶层 `raise()`）；播放/停播的 `hostVisible`、`hostRect` 与
> 关板内存都不变。

## 背景

`BoardVideoOverlay::applyModelState()` 由 `MediaPlayback::changed` 每拍调用
（位置在走时约 110ms 一次）。改前的末尾：

```cpp
controls->setControlsVisible(!m_controlsHidden);
updateGeometry();   // 每拍无条件
```

`updateGeometry()` 里，即使 `mediaRect` 没变，也会：

```cpp
m_frame->show();
m_frame->raise();
...
m_frame->raise();
m_controls->show();
m_controls->raise();
```

而 `BoardVideoFrameWidget` 是 `Qt::Tool` 顶层窗，`raise()` 是原生 z 序调用。
板窗被拖动/缩放时，每个 `Move/Resize` 事件又会对 `QVideoWidget` 重建
`QRegion` + `setMask()`（原生子窗最贵的一档）。另外 `WindowDeactivate` 只
hide 遮罩，下一拍 `applyModelState()` 又把它 show 回来——窗口失活时工具窗
会继续浮在别的程序上。

## 决定

1. **一个 `Placement` 值**：`{ hostVisible, hostRect, radius, frameVisible,
   frameRect, controlsVisible, controlsRect, controlsFit }`。`computePlacement()`
   只读状态（播放模型、视图变换、窗口可见/激活、手势让位、最上层），不碰控件。
2. **`applyPlacement()` 只执行差集**：几何只在矩形/半径变化时 `setGeometry` /
   `setMask` / `clearMask`；`show/raise/hide` 只在可见性翻转时做。位置 tick 的
   常态是三项都不变，因而零原生调用。
3. **可见性只有一个出口**：hover 进入/离开、静置收起、调试悬停、`applyModelState`
   都只改 `m_controlsHidden` 等意图，再调 `updateGeometry()`；不再直接
   `setVisible()`，避免“先按旧几何 show，下一拍再摆”的闪动。
4. **窗口激活显式入判据**：`m_windowActive` 在 `WindowActivate` /
   `WindowDeactivate` / `Show` / `Hide` / `WindowStateChange` 维护；失活只收
   顶层遮罩，host（板窗子控件）留在窗里。下一拍不会再把它 show 回来。
5. **手势暂停仍是一等状态**：`setPictureSuspended(true)` 直接落一份空
   placement；停手后 `applyModelState()` 重新计算并差集贴回。声音与播放模型
   都不动。

## 实测

夹具：`build/tmp-board-media/appdata`，20 张视频卡，release。

| 量 | 改前 | 改后 |
| --- | --- | --- |
| `phase=steady` 1 秒 `nativeOps` | 每拍 ≥2 次顶层 raise + 控制条 show/raise | **0** |
| `phase=play` `hostVisible / hostRect` | 1 / 354,331 173x98 | 1 / 354,331 173x98 |
| `phase=afterStop` `hostVisible / sourceCleared` | 0 / 1 | 0 / 1 |
| 关板后 private / WS | 约 325 / 245 MB | 316 / 238 MB（噪声内） |

`--debug-board-media` 新增 `phase=steady`，报告 `nativeOps=`（只统计真正落到
原生窗口的 `setGeometry` / `setMask` / `show` / `hide` / `raise`）。这条探针
保留在验收装置里；如果以后哪个 tick 又去碰原生窗口，`nativeOps` 会立刻不为 0。

## 边界

- **不重开 ADR-0114**：画面仍是原生 `QVideoWidget` 宿主，四角仍由顶层遮罩窗
  盖；本条只去掉重复的原生调用。
- **不把差集做成独立 module**：`Placement` 只在 `BoardVideoOverlay` 的
  implementation 里用，接口仍是 `setCardGeometry / applyModelState /
  setPictureSuspended`；没有第二个适配器，不为它立 seam。
- 窗口失活时只收遮罩，host 留在窗里；板窗被别的程序盖住时 host 由父窗裁剪，
  不会像顶层工具窗那样浮出去。
- 真实播放的首帧仍要等解码器；本条不碰首帧延迟。

## 验证

- `--debug-board-media`：`phase=steady nativeOps=0`；
  `phase=play hostVisible=1`；`phase=afterStop hostVisible=0 sourceCleared=1`。
- 截图 `build/shots/board-media-final.png` 与改前逐项一致（画面、四角、控制条）。
- `ctest --preset win-release` **111/111**。

## 涉及文件

```text
app/src/windows/BoardVideoOverlay.h/.cpp  Placement + compute/apply 差集、active 闸门
app/src/probes/BoardProbes.cpp            --debug-board-media 的 steady 相位
```
