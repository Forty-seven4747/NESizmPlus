# 进度条实现

进度条是屏幕顶部的一条 4 像素横条（`y = 0..3`，宽 396），已完成部分填 `0x7FFA`，未完成部分填 `0x2104`，长度按整数百分比取整：`fill = 396 * percent / 100`。

## 为什么能盖在主菜单上

它不走菜单或窗口系统，直接写显示显存：

1. `GetVRAMAddress()` 取显存基址，写前 4 行。
2. `Bdisp_PutDisp_DD_stripe(0, 4)` 只把这 4 行推到 LCD，屏幕其余部分不动。
3. 第一次绘制前，把被覆盖的 4 行像素备份到 `progressSaved`；清除时（`percent < 0`）原样写回并再刷新这 4 行。

所以进度条跟当前画面无关，启动画面、主菜单、目录浏览、存档菜单、游戏帧上的加载都能直接叠在顶边，不需要界面预留位置。实机后端在 `src/scanline_dma.cpp`，Windows 模拟器后端在 `src/scanline_vram.cpp`，绘制逻辑一样。

## 计时接口

状态在 `src/nes_savestate.cpp`，声明在 `src/nes.h`：

- `beginProgress(total)`：启动。嵌套层数为 0 时重置计数、显示 0%；`total <= 0` 不激活。
- `advanceProgress(bytes)`：累加字节。整数百分比没变时不重绘，只有跨过 1% 才写一次屏。
- `endProgress()`：嵌套回 0 时恢复被备份的 4 行。
- `ProgressGuard`：构造调 `beginProgress`，析构调 `endProgress`，中途 return 也会清掉。

嵌套时内层 `beginProgress` 只把 `total` 加到外层，不重置也不重画；最后一个 `endProgress` 才清除。所以读档这种“重开 ROM + 重建块表 + 读状态”的多段流程只显示一条总进度，不会闪出好几次。百分比用 `long long` 计算，避免大文件时 `int32` 溢出。

## 哪些地方会触发

`main()` 的启动顺序是清屏、画初始化画面、`nesSettings.Load()`、`SetMainMenu()`、`Run()`。`Load()` 读设置文件时套了 `ProgressGuard(len)`，所以进入 add-in 的一瞬间顶部就会出现进度条；它画在当前画面（初始化画面）之上，读完恢复原样。

进入菜单后的加载也走同一条：浏览目录（`scanFolder`）、加载 ROM、电池 `.sav`、Trainer、读档/存档、存档槽扫描与缩略图、FAQ、启动图片、截图写入（按 216 行累计，帧末结束），各自在自己的 `total` 里推进。因为进度条只覆盖顶部 4 行，这些步骤执行时画面还停在菜单上，看起来就是“菜单上浮着一条进度条”。

## 加新的进度点

```cpp
ProgressGuard progress(totalBytes);
// 每读完一块：
advanceProgress(chunkBytes);
```

`totalBytes` 要覆盖这条路实际会 `advance` 的总量；不 `advance` 就停在 0%，`total <= 0` 则不显示。
