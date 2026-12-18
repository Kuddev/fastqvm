<img src="ui/icons/fastqvm.svg" width="80" height="80" alt="FastQVM">

# FastQVM

FastQVM 基于 QEMU，作为 Sinapis 的独立 iOS 虚拟机引擎，面向 Linux x64 和原生 Windows x64。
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

## x64 向量窄化

启动进程前设置 `SINAPIS_TCG_NEON=narrow`，可在支持 AVX2 的 x64 宿主上复用
`pixels` 的像素读写优化，并把 A64 整数向量的 16 位转 8 位、32 位转 16 位操作
翻译成成组移位和打包。该路径处理截断、舍入、有符号和无符号饱和，保留 FPSR.QC
累积状态。64 位转 32 位、标量及浮点转换沿用既有实现。

对照时将变量设为 `pixels` 并重新启动引擎。Sinapis 的 `tcg-compare.py neon-narrow`
用相同 A64 程序核对两种模式的计算结果。真实应用耗时单独使用 SinapisBench 采集。

## Windows 多线程 TCG 采样

给专用测试机的 daemon 设置 `FASTQVM_CPU_PROFILE=1`，再启动 FastQVM。
每个正在执行的 vCPU 间隔约 23 ms 请求退出当前翻译块链，在安全点取一次客体 PC。
空闲核不会为采样而被唤醒。关闭采样时不会创建定时器或输出采样行。

采样通过标准错误写入 `engine.log`，每行以 `fqcpu` 开头。其后依次是宿主 Unix
微秒时间戳、进程号、vCPU 编号、十六进制客体 PC、线程累计 CPU 微秒、
该线程已返回的翻译调用次数、翻译累计墙钟纳秒、对应宿主代码字节数、
全局 TB 清空次数、全局 TB 失效次数、并发重复插入次数、局部失效后重建次数、
一次性翻译次数。翻译耗时包含等锁和被系统调度出去的时间，
多个线程的时间可以重叠。因异常跳出且未返回的调用不计入累计量。

开启采样时，独立的诊断表按引擎原有缓存键记录失效历史。键包含物理页和执行上下文，
只在两次全量清空之间有效。重复插入优先计为并发竞争。扣除末三类后剩余的是当前
缓存代内的新键，可能含有上一次全量清空前执行过的代码。诊断表不参与选择执行目标。

PC 采样包含客体所有进程和内核，偏向能响应退出请求的指令边界。
相同虚拟地址可以由多个进程使用。诊断日志包含客体地址，请保留在本机。
采样会引入额外退出和日志写入。要比较实际运行速度，请在两轮中都关闭此开关。

## Windows 日用设备

配套启动器读取引擎清单的 `capabilities`。`input_keyboard` 对应 `vresearch101` 的 USB 键盘。RTC 使用宿主 UTC，客体代理单独同步时区。客体自身保存的系统时间偏移仍可能造成实际时间差。

`virtio_sound` 表示引擎可提供 VirtIO 音频设备。Windows 播放使用 DirectSound 和一个输出流。需要匹配的客体 HAL 组件，设备枚举本身不足以确认声音可用。在隔离测试中设置 `FASTQVM_AUDIO_CHECK=1` 可统计 SinapisBench 参考音的缓冲连续性。日志仅保留数字，未实现对扬声器实体输出的验证。

## Windows 同机性能对照（对比 QEMU / `qemu-vphone`）

在 Windows 11 x64 测试机（AMD Ryzen 9 8940HX，16 核 32 线程）上，使用 Sinapis 的
`scripts/ios-engine/tests/tcg-compare.py` 运行相同裸机 AArch64（`apple-gxf`）工作负载，
64 MiB 翻译缓存，每项交替执行 8 对并校验相同操作次数与校验和。对照对象为
`vphone-windows v0.5.43` 所附 `qemu-vphone`（上游固定提交 `43f3f0a`，采用其启动参数）
以及此前基线版 FastQVM（`12280ec`）。以下为耗时中位数（单位 ms，越低越好）：

| 测试项目 | `qemu-vphone` (`43f3f0a`) | FastQVM 基线 (`12280ec`) | FastQVM 当前 (`2ee6f5a`) | 当前较 `qemu-vphone` | 当前胜出对数 |
| --- | ---: | ---: | ---: | ---: | ---: |
| 冷翻译 (`cold`) | 97.878 | 67.852 | **59.813** (对照旧版 58.547) | **-38.89%** | 8/8 |
| 间接分支 (`branch`) | 72.385 | 56.326 | **56.237** | **-22.31%** | 8/8 |
| 直接跳转 (`direct`，默认配置) | 2.197 | 5.932 | **2.127** | **-3.23%** | 8/8 |
| 分支切换 (`switches`) | 133.162 | 90.442 | **91.756** | **-31.09%** | 8/8 |
| 2 核直接重映射 (`direct-remap`) | 126.340 | 44.063 | **45.225** | **-64.20%** | 8/8 |
| 2 核返回重映射 (`return-remap`) | 175.966 | 133.407 | **132.642** | **-24.62%** | 8/8 |

关键引擎优化与实测边界：
- **5 出口长翻译块与 192 B 紧凑布局**（`SINAPIS_TCG_LONG_TB=3`，`=0` 可关闭）：在保留 Line 0 只读热字段（0–63 B）和 32 位 `TBLink` 的前提下扩展 3 个前向条件分支侧出口并默认合并同页前向 `B`，结构体尺寸比上游非紧凑 5 出口布局（320 B）减少 40%。
- **独立 `tb_arena` 与退页联动**（`SINAPIS_TCG_TB_ARENA=1`，`=0` 可关闭）：将 `TranslationBlock` 移出代码缓冲区并联动 `SINAPIS_TCG_FLUSH_POLICY` 退页。在同机 3 GiB / 4 vCPU iOS 26.6.2 冷启实测中，`1536 MiB` 纯代码区容纳约 301–304 万个翻译块，就绪前 0 次缓存全清，flush 退页归还约 551–584 MiB 宿主机内存（耗时 111–120 ms）；三次冷启至 `health_ok` 耗时 `134.98–151.62 s`（此前同规格记录为 `185.10 s`）。
- **测试边界**：以上微基准不含 GPU 渲染与磁盘 I/O；端到端流畅度仍受宿主机内存余量、Vulkan 驱动及 iOS 后台任务影响。

## 来源与许可

基线为 [qemu-vphone](https://github.com/YahiaAngelo/qemu-vphone/tree/74a7cda52b41843da77fc1091c439c03dd56104d)
的固定提交，合入 Sinapis `13bf1d3` 的 94 个补丁、设备源码和共享帧定义，
以及 `4a203a5` 的 Linux 快照批量读取改动。
[上游说明](UPSTREAM.md) 记录了 QEMU、QEMUAppleSilicon 和 vphone-linux 的来源。
保留 [LICENSE](LICENSE)、COPYING 系列文件及每个文件的授权声明。
分发时应提供对应版本的完整源码、依赖来源与构建说明，按各部分的 GPL、AGPL 等许可执行。
设备镜像、Apple 固件及用户数据由运行环境单独提供。
