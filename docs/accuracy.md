# 模拟精度档位

System 菜单的 Accuracy 有两档，存在 Settings 里，旧配置读出来是 Standard。两套内核共存，由这个设置决定用哪一套。

| 项目 | Standard | Full |
| --- | --- | --- |
| 内核 | 指令级 CPU + 扫描线级 PPU | 逐周期 CPU + 逐点 PPU + 帧精确 APU |
| Speed | 按 Speed 菜单 | 固定 100% |
| Fast Fwd / 临时调速 | 可用 | 忽略，不响应 |
| Frame Skip | 按设置（含 Auto） | None，不跳帧 |
| Overclock | 按设置 | Off |
| Extra FX | 按设置 | On |
| 存档 / 读档 | 可用 | 不响应 |
| 截图 | 可用 | 可用 |
| 声音 | 逐帧混音 | 通道寄存器与帧序列跟随 Full 内核，混音仍走同一路（近似） |

切到 Full 会先弹确认框提醒更慢、更耗电，按 EXE 才生效；切回 Standard 不需要确认。Full 生效时 System、Sound 和 Speed 菜单里被锁定的项显示的是锁定后的值，用户原来的选择不会丢，切回 Standard 后恢复生效。

Full 使用 `src/accurate_core.cpp` 与 `src/accurate_glue.cpp`：CPU 每个总线周期 3 个 PPU dot，总线访问发生在周期中点；PPU 逐 dot 推进移位寄存器、取数状态机、精灵求值与精灵 0；APU 帧序列、DMC 取数与 IRQ 按周期推进。AccuracyCoin.nes 的 141 个结果项在主机端 8000 帧全部通过（Power On State 的 5 项共用 `$3FF`，需要从菜单触发，不计入这 141 项）。两个内核共用 mapper、调色板、DMA 显示、输入与截图。

限制：

- Full 很慢。CG20 上一次 Full 帧可能要几秒，只能看它推进，不适合日常玩，主要用于精度验证。
- Full 固定 NTSC 时序（341 dot × 262 行），没有实现 PAL 行数。
- Full 下存档/读档不响应；退出游戏回主菜单后设置与电池存档照常。
- Full 的 mapper 走同一份 mapper 代码，扫描线回调每个可见行驱动一次；MMC3 家族的 8x16 精灵计数会用同步过去的 OAM。非 MMC3 mapper 的 IRQ 精度未逐个验证。
