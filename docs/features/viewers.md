# 图片查看窗只留一份显示位图：长边 2560，复制时才重解原图（[ADR-0069](../adr/0069-图片查看窗只留一份显示位图.md)）

> 从 [README](../../README.md) 拆出；为什么这样定见文中的 ADR 链接。

查看窗过去收一张原分辨率 `QImage` 存成 `m_image`，又 `QPixmap::fromImage` 一份给场景：24MP
（6000x4000x4B）一张图长期两份约 192 MB，点"复制"时再一份，峰值接近 300 MB；多开几个查看窗
线性叠加。

现在窗口自己拥有解码与预算：路径入口先用 `QImageReader::size()` 读文件头，再按长边
`kDisplayMaxSide = 2560` `setScaledSize` 解码，直接进 `QPixmap`，**不先解全图**；内存位图入口
（待存预览 / 探针）也先缩到同一预算。`m_image` 成员删除，场景持有的是 `m_pixmap` 的隐式共享
副本，长期只有一份显示位图。6000x4000 → **2560x1707 ≈ 17 MB**。缩放上限仍是 0.2~5.0。

`AttachmentAreaView::openEntry()` 的已存图片改走路径入口，不再先
`loadAttachmentImage(..., 0)` 解全图；`hasImage()` 为假时不打开空窗。**"复制"仍是原图质量**：
已存图片在点按时按路径重解一次（瞬时约 96 MB，可接受），待存图片复制显示位图（原图仍由待存
列表持有）。判据：`--debug-dump-viewer` / `--viewer-probe` 报 `displayPixmap` 与
`displayBudget`，新增 `--viewer-image <file>` 走路径入口；`python build/tools/test-image-viewer-budget.py`
核对 24MP / 小图 / 坏图三档。`ctest --preset win-release` **36/36**。
