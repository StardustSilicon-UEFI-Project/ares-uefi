# ares SEC 显示交接：下一步取证顺序

适用已交付的 SEC 计时实验；这里只记录证据和判定条件，不更改任何固件或刷写步骤。公开 Linux 驱动接手的是同型号的 LK 管线，但后续会配置硬件，因此不能把 Linux 跑通当作当前 SEC 的寄存器现场。

## 两条可交叉核对的命令模式依赖

- **新 TE 信号**：本地 MT6885/MT6893 vendor 源 `ddp_reg_dsi.h:44–96,134–148` 分开定义 `DSI_INTEN.TE_RDY`（bit 2）、`DSI_INTEN.TE_RDY_EVENT_EN`（bit 18）和 `DSI_TXRX_CTRL.EXT_TE_EN`（bit 9）；`ddp_dsi.c:1114–1125,4103–4117` 的命令模式分别设置外部 TE 和 TE IRQ。[同机型 Linux 实现](https://github.com/wjjsn/mt6893_kernel_ares_mainline/blob/ares-v7.4-rc6-v0.1.0/drivers/gpu/drm/mediatek/mtk_ares.c) 启用 `DSI_INTEN.TE_READY`，并在 `DSI_TXRX_CTRL` 配置 `0x0001023c`，其中 bit 9 为 1。两条源码说明这是不同的控制点，**不能证明 `INTEN` 关掉时硬件是否仍锁存 `INTSTA.TE_READY`**。当前 SEC 只清/轮询原始状态，不设置这两处。
- **送帧完成**：vendor `ddp_reg_dsi.h:77–96` 与同机型驱动一致：TE bit 2、帧完成 bit 4、欠载 bit 12、忙 bit 31。同机型 Linux 不只写帧缓冲，它还在接手时配置 DSC 和 MMSYS 路由，逐帧在 TE 后设置 MUTEX、触发 MMSYS 并提交 `0x002c3909`。当前 SEC 借用 LK 保留的整条管线，只实现后半段；控制器 `FRAME_DONE` 不是面板出光的证据。

## 收到一次真机时间后的单一排查方向

| 参考时间 | 先核对 | 暂不做 |
| --- | --- | --- |
| 1:22 | 区分实际交接 DT 的视频 tag、`initrd` 边界、面板节点和保留区。当前 Linux 导出的运行时 DT 不能替代本次 LK 原样交接。 | 不放开 VRAM 检查，不碰 MMIO。 |
| 1:34 | 从第一个失败的电源、门控、MUTEX、DSI 或 OVL 检查着手，先记录只读原因。 | 不批量放宽检查，不强开时钟/电源。 |
| 1:42 | 先核对 `DSI_INTEN`、`DSI_TXRX_CTRL` 及原始 TE 状态；必要时把测试限制在一个已证实的控制点。 | 不把 CLK、PHY、IRQ 向量或 TE 路由一次全改。 |
| 1:50 | 先区分启动前状态异常、启动后超时、欠载三类。 | 不关掉欠载检测，不重试整条管线。 |
| 1:58 仍黑 | 只读核对实际 OVL 地址/格式、DSC 和路由，区分控制器送帧与面板可见。 | 不据此宣布点亮，也不假定首次更新漏发 Display On：参考驱动默认 `panel_blanked = false`，首个 `panel_blank(false)` 可直接返回。 |

若时间仍邻近 `1:16` 或落在两档之间，先视为没有解码，不能据此选择寄存器修改。没有新增手机操作。

## 面板唤醒与亮度（仅当 display-retry 约 2:46 仍黑屏时使用）

来源：本地 4.14 内核 `drivers/gpu/drm/panel/panel-k10-42-02-0a-dsc-cmd.c`，未在 SEC 里实现或真机验证。

- 初始化表末尾（`:898-901`）为 `0x11` 退出睡眠 → 等 80 ms → `0x29` 开显示；`:844` 用 `0x35` 打开 TE。
- 表内的亮度设置 `0x51` 被注释掉（`:840`），亮度由背光路径另发：`lcm_setbacklight_control`（`:1675`）使用 `{0x51, 高字节, 低字节}`。因此面板退出睡眠且开显示后，仍可能因亮度为 0 而全黑。
- `lcm_disable`（`:1015`）发 `0x28` → 10 ms → `0x10` → 120 ms。只有这种情况，或亮度为 0，才可能用短 DCS 序列救回。
- 若面板被硬件复位（`lcm_panel_init`，`:1000`），DSC 参数 `0x90/0x91` 等整张表都会丢失，仅发 `0x11/0x29/0x51` 不够。
- 候选最小实验：`0x11` → 等 120 ms → `0x35` → `0x29` → `0x51` 中等亮度 → 重送帧。先不碰 reset GPIO 和供电。
