# FastQVM

Sinapis 的独立 iOS 虚拟机引擎，面向 Linux x64 和原生 Windows x64。
启动程序为 `fastqvm` 或 `fastqvm.exe`。通过 QMP 控制虚拟机，
通过共享内存传输画面。磁盘工具保留 `qemu-img`。引擎版本取自 `VERSION`，
QMP 兼容版本取自 `QEMU_VERSION`。

## 源码与构建

本仓库直接维护 CPU 翻译器、设备模型、输入、帧传输和缓存管理。
修改源码后在独立构建目录配置 `--target-list=aarch64-softmmu`，
使用 Ninja 构建 `fastqvm` 和 `qemu-img`，Windows 目标加 `.exe`。
构建前执行 `git submodule update --init --depth 1 util/mlib`。
完整图形引擎还依赖 reims-vgpu、Nettle、LZFSE、Pixman、libslirp 和 zstd。
Sinapis 的 `scripts/ios-engine` 提供配套渲染器、依赖与冒烟测试。该目录的默认构建脚本从固定的上游提交应用补丁，构建本仓库时请直接使用这里的 `configure` 和 Ninja 目标。

## 来源与许可

基线为 [qemu-vphone](https://github.com/YahiaAngelo/qemu-vphone/tree/74a7cda52b41843da77fc1091c439c03dd56104d)
的固定提交，合入 Sinapis `13bf1d3` 的 94 个补丁、设备源码和共享帧定义，
以及 `4a203a5` 的 Linux 快照批量读取改动。
[上游说明](UPSTREAM.md) 记录了 QEMU、QEMUAppleSilicon 和 vphone-linux 的来源。
保留 [LICENSE](LICENSE)、COPYING 系列文件及每个文件的授权声明。
分发时应提供对应版本的完整源码、依赖来源与构建说明，按各部分的 GPL、AGPL 等许可执行。
设备镜像、Apple 固件及用户数据由运行环境单独提供。
