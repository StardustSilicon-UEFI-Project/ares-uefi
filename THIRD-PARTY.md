# 第三方代码与参考 / Third-party code and references

**包含或改编的代码**
- [TianoCore EDK II](https://github.com/tianocore/edk2) `edk2-stable202411`，BSD-2-Clause-Patent。`diag/AresEntry.S` 保留 ARM Limited 和 Linaro Limited 的版权声明；`diag/overlay.py` 在构建时修改 ArmVirtPkg。
- [t70-pro-multi-os/windows-t70pro](https://github.com/t70-pro-multi-os/windows-t70pro)，相关文件为 BSD-2-Clause-Patent。`win/AresTouchHid/Report.h` 的 HID 报告描述符布局改编自 `HimaxTouch/ReportDescriptor.h`，编译参数参考其构建脚本。

**只作资料参考**
- [wjjsn/mt6893_kernel_ares_mainline](https://github.com/wjjsn/mt6893_kernel_ares_mainline)：ares 显示流程
- [SergShast2010/hackios-ruby](https://github.com/SergShast2010/hackios-ruby)：复用 LK 已建立的 UFS 链路
- [Flashbang-Time/nx809j-touch-driver](https://github.com/Flashbang-Time/nx809j-touch-driver)（GPL-2.0-only）和 [jimkoutso2008/j5touch](https://github.com/jimkoutso2008/j5touch)：WinPE 触摸经验
- Redmi K40 Gaming 的 Linux 4.14 内核源码（GPL-2.0）：寄存器地址、时序和触摸协议

本仓库不包含 Windows、WinPE、小米固件或原厂 boot 镜像。
