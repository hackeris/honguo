# 鸿果 macOS 用户态移植路线

鸿果将 iDroid 的 macOS 路径移植到 HarmonyOS ARM64。来宾代码由设备 CPU 执行，
Darwin 内核接口通过 `ikernel` 实现，HarmonyOS 应用负责原生子进程和宿主服务。
版本以 [upstream.lock](../ports/idroid/upstream.lock) 为准。上游将 MacBook Air (M1)
的 macOS 27.2.1 列为实验支持。

## 代码边界

| 组件 | 职责与维护入口 |
| --- | --- |
| iDroid 运行时 | 装载 Mach-O 与 dyld，提供进程、虚拟内存、Mach IPC 和文件系统接口。版本与相对上游的改动进入[补丁队列](../ports/idroid/patches)。 |
| 鸿蒙适配 | [OHOS 实现](../ports/idroid/ohos)负责宿主接口的语义适配。[应用原生层](../entry/src/main/cpp/macos)负责原生子进程、私有控制连接、设备端安装、桌面呈现与输入。 |
| 图形运行时 | macOS Metal 通过 iDroid 的 reims-vgpu 和 metal2vulkan 接入设备 Vulkan。两套库各有独立的[版本锁与补丁](../ports/idroid/gpu/README.md)。 |
| 显示与数据 | WindowServer 保留客体桌面所有权，鸿蒙全屏窗口接收画面及输入。系统和数据卷由 Pad 上的安装器准备。文件与纯文本剪贴板可在来宾和宿主之间交换。 |

尽量保留 iDroid 的输入、系统调用和设备服务语义。确有平台限制时，在实现处注明与上游的
可见差异和回退条件。合并流程以[固定上游和重放补丁](../ports/idroid/README.md)为准。

## 当前验收重点

- 提高标准服务下的长时稳定性，区分内存压力、图形进程退出和来宾应用自身退出。
  内存优化从实际常驻分配、共享页和页表入手，以同一场景的设备采样比较。
- 核对更广的 ARM64 AppKit 应用，覆盖启动、窗口操作、存储和重开。已验收的操作
  作为升级回归条件。
- 比对上游的外部显示与输入、音频路由和文件系统差异。可见桌面和单项探针结果
  只覆盖对应测试场景。
- 在其他 HarmonyOS 版本与 GPU 上重新验证宿主约束。QEMU 用于可复现的 ABI 测试，
  设备驱动、输入延迟、进程回收和实际安装均使用目标设备验收。

[当前功能对照](idroid-macos-alignment.md) · [验收和排查方法](compatibility-validation.md)

## 鸿蒙参考实现

- Sandbox 的 `docs/design/compatibility.md` 和 `docs/design/gpu.md` 提供设备探针、
  原生 IPC 子进程加载 Vulkan、共享缓冲和显示接口的适配经验。
- Hondows 的原生进程通信、显示协商和输入法会话可用于核对宿主事件的分工。
- Game Punk 的原生窗口呈现、输入坐标换算及整应用内存采样可用于核对设备行为。

参考目录用于核对接口和实验结论。鸿果的适配源码、测试和补丁均在本仓库维护。
