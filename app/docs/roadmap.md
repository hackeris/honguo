# Honguo macOS 用户态移植路线

Honguo 将 iDroid 的 `ikernel` macOS 路径移植到 HarmonyOS ARM64。目标是从普通 HAP 启动
macOS 用户态，进入原生登录界面和 Finder，运行 macOS ARM64 应用。macOS 来宾代码由 ARM64
CPU 原生执行，Darwin 内核接口由 `ikernel` 实现，鸿蒙应用负责进程启动和宿主服务。

## 对齐基线

以本地 `.temp/iDroid` 的提交 `a749a5a11c5b209576969e65f9df2eae7563145c` 为准。
该版本将 MacBook Air (M1) 的 macOS 27.2.1 标为实验支持。以下是鸿蒙侧的验收目标。

| 能力 | 鸿蒙侧验收 |
| --- | --- |
| 安装与启动 | 选择有权使用的 macOS 运行材料，在应用私有目录准备 System、Data 和匹配的 dyld cache。冷启动进入登录界面，登录后进入 Finder，关机重开后 Data 持久化。 |
| 桌面和应用 | WindowServer 输出桌面，Finder 能启动系统应用和一个原版 ARM64 AppKit 应用。覆盖打开、编辑、保存文件，并在重启后读回。 |
| 显示与输入 | 本机显示支持缩放和分辨率变化。直触、触控板、外接键鼠和宿主键盘可用，支持 Command 等修饰键。按上游文档验收外屏及电脑端显示和输入。 |
| 文件与应用导入 | 宿主文件选择器授权后，双方可读写 Finder 的 Downloads。文字剪贴板双向传递。Finder 支持从可用 DMG 拖装应用，并提供未加密、顶层含 `.app` 的 DMG 导入。 |
| 宿主设备能力 | 在基线设备上验收 WindowServer 的 Metal 图形链路。网络和音频先记录同版本上游 macOS 行为，再验收其可用能力。上游已知 macOS 蓝牙桥接缺口单独登记。 |

上游依据见本地 `README.md`、`site/docs/macos/index.html` 和 `KNOWN-ISSUES.md`。对齐范围
按 macOS 页面和实测记录核定，iOS 的独有功能按各自产品范围处理。

## 架构

| 层 | 移植方案 |
| --- | --- |
| 运行准备 | Pad 通过文件选择器读取原始 IPSW。独立安装进程先检查 SHA-256 和空间，按 iDroid 的 `tools/fwprep/macos.go` 准备系统卷、数据卷和索引，核对构建号与缓存 UUID，再将暂存目录原子发布。图形版 HAP 包含固定版本的客体服务和驱动。 |
| Darwin 语义 | 优先复用 iDroid 的 Mach-O 引导、BSD、Mach 端口与 MIG、VM、线程、信号、workqueue、`kqueue` 和 macOS 设备模型。以同一份状态模型处理 PID、端口权利、重复等待和退出回收。源码采用钉版本与小补丁的方式维护，逐组件核对上游许可和版权声明。 |
| 鸿蒙宿主 | HAP 的 ARM64 原生服务库通过 NativeChildProcess 启动会话。兼容层与来宾代码在各客体进程内运行，共享进程和 Mach 状态。先验证 `fork`、共享映射和换像条件。由宿主适配层提供调用拦截、地址空间和 guest 内存、FD、进程线程、计时和信号，仍由 `ikernel` 决定 Darwin 返回语义。 |
| 客体到宿主 | 沿用 iDroid 的设备链接边界。NativeChildProcess 启动时传读写端点，控制、显示和输入使用应用私有通道。以会话代次验证连接和 Surface 回调，关闭时收回输入、缓冲区、FD 与客体进程。 |
| 图形与交互 | 由独立的原生 IPC 子进程提供 `reims-vgpu → metal2vulkan → Vulkan` 图形服务。客体 Metal 缓冲区可写入和回读。WindowServer 的画面通过面板协议交给 XComponent 和 OHNativeWindow，输入回送客体 HID。需继续验收颜色、行跨度、窗口尺寸变化和应用交互。 |

上游当前使用 Linux 进程内实现，许多调用直接依赖 Linux。iDroid 的
`docs/contracts/platform.md` 将宿主接口标为计划项。鸿蒙移植从实际不兼容点逐步抽取
边界。当前版本在私有代码页内将 Darwin 的 `svc #0x80` 转换为专用指令陷阱，
交由 iDroid 系统调用分派器处理。保留宿主的系统调用过滤和线程寄存器，客体通过
`x18` 取得线程数据。匿名代码页完成适配后才发布为 RX。应用使用设备硬件指针认证。
客体的签名、完整性检查和平台权限按各自机制验证。

## 实施顺序

| 阶段 | 工作与通过条件 |
| --- | --- |
| H0 宿主能力 | 先用自有探针验证签名调试 HAP 中 NativeChildProcess 传 FD、共享映射、页权限、按地址捕获 `svc`、`x16` 入参和 `x0/NZCV` 回写。随后核对 `fork`、信号栈和多线程，以及客体地址预留。设备记录包括系统版本、构建摘要和每条实测结果。 |
| H1 ikernel 进入客体 | 固定 iDroid 版本，整理 ARM64 鸿蒙构建配置与最小入口。先在 ARM64 Linux 跑同一自有测试，再通过签名 HAP 执行自有 Mach-O。核对输出、退出码、参数，以及调用失败时的寄存器与 errno。 |
| H2 macOS 动态用户态 | 使用匹配系统的 dyld 与 cache 执行动态 CLI，核对 `libSystem`、commpage、TLS、线程和 `kqueue`。随后启动两个独立客体，验证进程创建、服务注册、Mach 请求回包和异常退出。参考 `tests/abi`，在真实 macOS 上记录同一程序的行为作为对照。 |
| H3 系统会话与桌面 | 用同一 macOS 版本启动 `launchd`、`loginwindow`、WindowServer 和 Finder。验收冷启动、会话关闭、文件持久化，记录首个卡点及缺失的系统服务。 |
| H4 macOS 功能对齐 | 逐项执行上表，分别记录桌面、AppKit、外屏、输入、文件和图形的结果。每个特性记录系统版本、设备和可复现操作。 |

H0 的 `ikernel-host` 调试命令覆盖 NativeChildProcess、FD、匿名页、进程共享页、
按地址捕获的 `SIGSYS` 和 Darwin 风格返回状态。[复验入口](../README.md#ikernel-宿主探针)

H1 使用同一组补丁构建静态 ARM64 CLI 和 HAP 原生服务库。
[上游版本、构建、合并与回退](../ports/idroid/README.md)

H2、H3 的[Pad 验收记录](compatibility-validation.md)包括设备端安装原始 IPSW、
动态 shell、Metal 写回、登录输入和用户会话。Pad 上通过 Finder 新建并重命名目录，
从 Dock 打开 TextEdit，编辑并保存文稿。在后续构建覆盖安装后，重启桌面并从 Finder
重开同一文稿，确认正文。长期运行和多次打开窗口还需要回归验证。
按[设备差异与功能对照](idroid-macos-alignment.md)追踪 H4。

## 构建机验证

2026-12-29 使用 DevEco SDK 构建了完整 `ikernel`。ARM64 Debian 13 虚拟机中六项
宿主检查通过，静态 CLI 运行自有 Mach-O，输出 `Honguo ikernel` 并退出 `42`。
独立 Git 检出的调试签名包在 HarmonyOS 平板通过同一测试。
[真机记录与范围](compatibility-validation.md#idroid-宿主与自有-mach-o)

## 鸿蒙代码参考

这些项目提供设备行为、接口边界和可复现实验的参考。Honguo 的鸿蒙实现和测试
在本仓库独立维护，iDroid 本体与图形依赖按各自的版本锁和补丁队列更新。

| 项目 | 可复用的适配经验和代码入口 |
| --- | --- |
| Sandbox `05ce01ecd` | 用 `docs/design/compatibility.md` 的设备实测选取探针，对照 `entry/src/main/cpp/sandbox/elf_load.c` 的加载与指令缓存同步、`guest_memory.c` 的同进程读写与部分失败语义。 |
| Hondows `a7711ff` | 对照 `native/host/application.cpp` 的 NativeChildProcess 启动、FD 传递与退出通知，`native/host/display.cpp` 的帧缓冲与显示大小协商，以及 `entry/src/main/ets/desktop/DesktopIme.ets` 的输入会话。 |
| Game Punk `dbef3c8` | 对照 `entry/src/main/cpp/ohos/surface.c` 的帧提交与队列尺寸检查，`entry/src/main/ets/session/SessionDisplay.ts` 的画面坐标换算，及 `docs/design/product-architecture.md` 的输入归属与会话收尾。 |
| Game Punk `9287270` | 从 `docs/design/game-mode.md` 和 `docs/validation/steam-client-pad.md` 核对相同代码页跨进程复用的条件和内存采样口径。 |
| Sandbox `0562b0c` | 从 `docs/design/gpu.md` 核对原生 IPC 子进程访问 Vulkan 的条件。与上面的独立检出分开记录。 |

早期 Mach-O、Cocoa 及 Darling 样例继续提供设备和诊断对照。早期验收条件和制品记录见
[兼容性验证记录](compatibility-validation.md)。
