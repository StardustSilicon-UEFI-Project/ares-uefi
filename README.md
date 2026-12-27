# StardustSilicon² UEFI for ares

让 Redmi K40 Gaming（`ares`，联发科天玑 1200 / MT6893）运行 UEFI 和 Windows on Arm 的实验固件，基于 EDK II `edk2-stable202411`。

An experimental EDK II port that boots ARM64 WinPE on the Redmi K40 Gaming (MediaTek Dimensity 1200).

> **有风险。** 仅适用于已解锁的 `ares`。刷写前请备份 `boot_a`、`boot_b` 和 `cust`，并保留一个能启动的 Android 槽位。其他机型不要刷。

## 现状

| 功能 | 状态 |
|---|---|
| UEFI Shell、音量键操作 | 真机可用 |
| 屏幕（1200×500 横屏画面，像素放大两倍） | 真机可用，由一个 A55 核心持续送帧和喂狗 |
| UFS | 真机可用，只读 |
| ARM64 WinPE | 真机可进命令行 |
| 触摸（FocalTech FT3658U） | 真机可用，最多三指 |
| Windows 多核 | 未实现，目前只有一个核心 |
| USB、GPU 加速、音频、网络 | 未实现 |
| Windows 原版桌面 | 开发中，未跑通 |

## 目录

- `diag/`：启动入口、显示、内存布局，以及测试脚本
- `diag/shell/`：DXE 驱动（屏幕、UFS、触摸、ACPI、GIC、A55 送帧）
- `entry-probe/`：FD 入口探针和启动交接测试
- `win/`：Windows 触摸驱动和触摸测试程序
- `pe-shell/`：自制的轻量 PE 桌面
- `tools/`：WinPE 离线修正工具
- `docs/`：调试记录，部分内容是当时的判断，可能已过时

## 编译固件

需要 Ubuntu 22.04、`aarch64-linux-gnu-` GCC，以及已编译 BaseTools 的 EDK II `edk2-stable202411`。

```bash
EDK2_SOURCE=/path/to/edk2 ARES_WORKSPACE=/path/to/new-workspace \
  ARES_DISPLAY_TIMING=shell bash diag/build.sh
```

`shell-sim` 只能用于 QEMU，**不要刷进手机**。

打包时先编译探针，再注入 FD，最后套用你自己手机的 `boot.img`（header v2）：

```bash
ARES_PROBE_CHAIN=1 bash entry-probe/build.sh /path/to/probe-out
python3 entry-probe/inject.py QEMU_EFI.fd /path/to/probe-out/probe.bin Ares.fd --base-sha256 <QEMU_EFI.fd 的 SHA-256>
python3 make_bootimg.py --baseline boot.img --fd Ares.fd --out boot-ares.img
```

## 测试

```bash
gcc -std=gnu11 -fsanitize=address,undefined diag/touch_host_test.c -o /tmp/t && /tmp/t
gcc -std=gnu11 -fno-strict-aliasing -fsanitize=address,undefined diag/ufs_host_test.c -o /tmp/u && /tmp/u
gcc -std=c11 -fsanitize=address,undefined win/AresTouchHid/test.c -o /tmp/h && /tmp/h
```

其余 Python 测试需要从自己手机提取的设备树、boot 镜像或早期构建产物，这些文件没有公开，所以不能直接运行。

## Windows 触摸

`win/AresTouchHid` 是未签名的 ARM64 KMDF/VHF 驱动，需要自行测试签名，并在 PE 的 BCD 中打开 `testsigning`。WinPE 还要用 `tools/fix_vhf_hive.py` 补上 VHF 的服务绑定，否则 Windows 看不到触摸屏。

## 许可证

BSD-2-Clause-Patent，见 [LICENSE](LICENSE)。第三方来源见 [THIRD-PARTY.md](THIRD-PARTY.md)。
