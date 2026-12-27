# ares → DXE 的内存准入门槛

**不能通过打开 ares → QEMU PrePi 分支来获得真机 DXE。** 在已有 Android 4.19 单次启动样本上反算，这会把主栈顶放进 DRAMC 已保留的窗口。以下是反事实审计，不是对真机已执行读写的描述；现有 SEC 镜像没有改动。

## 可复现的冲突

1. 样本 FDT `/memory/reg` 是单个 `[0x40000000, 0x340000000)`，其中声明了 31 个固定保留段，另有 13 个 `/reserved-memory` 子节点未给 `reg`。没有静态地址并不等于不占用内存。样本的 `mblock-2-dramc-rk1` 最后一页为 `[0x33ffff000, 0x340000000)`；同次启动的 Linux `/proc/iomem` 的最后一段 System RAM 恰在此页前结束。两份记录相关，不能算两个独立的 LK 观测。
2. 生成的 `ArmVirtPkg/PrePi/AArch64/ModuleEntryPoint.S:210–275` 在 `.LVirtContinue` 按 RAM 顶部选栈。用该 FDT 的基址和长度代入，且 `[0x40080000, 0x40380000)` 的 FD 距内存顶足够远，就会走顶部方案。实际 SEC 构建的 `ArmVirtPkg/PrePi/ArmVirtPrePiUniCoreRelocatable/DEBUG/AutoGen.h:95–106` 固定 UEFI 内存 `0x04000000`、主栈 `0x4000`。因此假设的 UEFI 内存是 `[0x33c000000, 0x340000000)`，主栈 `[0x33fffc000, 0x340000000)`；两者均覆盖 DRAMC 保留页。不是只要换一个栈顶就解决了。
3. 此外 `ArmPlatformPkg/MemoryInitPei/MemoryInitPeiLib.c:82–115,119–185` 在找不到已声明主内存时会按一个连续 PCD 范围发 System Memory Resource HOB，只另拆 FD 并发 Allocation HOB；它不是 MediaTek carveout 解析器。`ArmVirtPkg/PrePi/PrePi.c:41–98` 在进 DXE Core 之前就利用这些 HOB 开启内存管理、建栈 HOB、解压 FV。即便栈人工避开最后一页，仍不能把整个 `reg` 交给 DXE 分配器。

## 进入真机 DXE 前应有的证据

- 从实际启动入口核验目标 RAM SKU 和本次 FDT；验证全部 bank、FDT 头部 `memreserve`、`reserved-memory`、动态/私有保留与启动镜像占用。Linux 导出只用于交叉核对，未知区默认不分配。
- ares 自己选经过验证的连续早期内存区。先保留 FD、早期栈、HOB、原始/复制 DT、initrd、显示缓冲和其他仍活跃的启动内存；再发不重叠的资源/分配 HOB。GIC、计时器、MMIO 和重置服务另行验证，不复用 QEMU 板级假设。
- 在允许硬件进入 DXE 前，用合成表回归重叠、相邻区间、4 GiB 以上、无可用连续区和无法确认的 carveout，并核对实际发出的 HOB/GCD 图。现阶段**没有批准新物理地址**。

离线复验：在本目录的 Ubuntu/WSL 中运行 `python3 -B audit_qemu_dxe.py`（依赖 `fdtget`）。脚本验 FDT 快照哈希，逐项核对 31 个固定 mblock，再反算栈并交叉核对同次 Linux RAM 边界；不连接手机、不输出可分配内存表。
