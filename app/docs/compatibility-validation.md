# 鸿果兼容性验收与排查

真机基线为 SLG-W10 平板（HarmonyOS API 26、ARM64、Maleoon 920），来宾为 MacBook Air (M1)
的 macOS 27.2.1（26B131）。功能覆盖和已知差异见[与 iDroid 的对照](idroid-macos-alignment.md)。

## 安装和功能验收

按[构建与签名说明](../README.md)生成 HAP，在 Profile 覆盖的设备上实际安装并回读
`app.hackeris.honguo` 的包名和版本。首次安装时，将原始 IPSW 交给 Pad 内的安装器。
覆盖安装 HAP 后，已有系统卷和数据卷可继续使用。需要验证全新安装时使用独立测试数据。

| 验收项目 | 操作与通过条件 |
| --- | --- |
| 系统用户态 | 执行 `macos-echo`、`macos-shell`，核对系统命令、标准输出和退出码。 |
| 图形 | `ikernel-gpu` 检查宿主 Vulkan，`macos-metal` 在来宾提交 Metal 命令并核对读回。进入桌面后再确认壁纸、菜单栏、Finder 和 Dock。切到 Home 后回到鸿果，核对原图形 PID 与打开的窗口是否保留。 |
| 应用 | 打开计算器并验证按键结果。用 TextEdit 编辑并保存文稿，结束并重启桌面，从 Finder 重开文稿核对内容。独立 ARM64 AppKit 应用需另测启动、输入和退出。 |
| 系统设置 | 从 Dock 打开，依次切换「通用」「外观」「显示器」，确认各页实际显示控件。 |
| 终端 | 连续打开三个窗口，分别检查普通输出、标准错误、管道、`tty`、Ctrl+C 和关闭窗口。宿主原生派生回调可能干扰复用的描述符，单窗口通过不足以验收此路径。 |
| 输入 | 用触控板双击后按住第二下拖动窗口，再核对释放、双指右键和滚动。在 TextEdit 验证鸿蒙输入法候选、换行、退格和修饰键，用测试文字核对与 Pad 系统剪贴板的双向纯文本往返。 |
| 文件 | 从 Downloads 导出再导回同一文稿，用 Finder 重开。通过 Finder 双击挂载、弹出 HFS+ DMG，并验证顶层应用复制到 Applications 后可独立运行。 |
| 音频与网络 | 用 `afplay` 验证本地样本的退出码和播放位置。用标准服务验证系统 IPv4 解析和 HTTPS 系统证书校验。 |

[Ability 调试命令和全屏操作](../README.md#桌面操作)

## 内存与服务配置

调试版启动页默认选择精简模式，用于本地桌面测试。精简配置会关闭部分通知、日历、定位、
同步和软件更新服务，保留本地音频。完整功能验收使用标准模式，切换后会重新加载相应的启动项。

分别在登录页和桌面空闲后比较两种模式的 PSS。图形内存与存活进程随桌面负载变化。
图形传输的[备用缓冲](../ports/idroid/gpu/README.md#宿主接口)的占用只覆盖部分图形分配。

用 [`measure_macos.py`](../README.md#测量整个应用的内存) 按应用 UID 采样。比较同一
分辨率、相同的恢复窗口和固定起点。同时比较常驻 PSS、含 SwapPss 的总 PSS 和
应用页表，避免把换页当作整体占用下降。
GPU 统计可能与应用 PSS 重叠。调试版每五秒采样一次 Vulkan 分配，数据变化时在
`honguo-gpu.log` 记录 `rt gauges:`。对照 `private_allocation_bytes` 和 `private_idle_bytes`，再看
`texture_block_held_bytes` 与 `texture_block_bytes`，区分内存池、闲置块和纹理实际占用。
纹理块属于专用内存池，这些计数与同一时刻的设备 PSS 对照使用。用
[`measure_macos_services.py`](../README.md#定位桌面启动等待) 比较同一时间窗内的服务启动次数
和未预告的宿主信号 9。

活跃的 NotificationCenter 与 Dock、ControlCenter 一样使用桌面界面的宿主回收优先级。
「系统设置」的「通用」「外观」「显示器」由独立的 ExtensionKit 进程渲染，
这些进程与画面预览所需的 `VTDecoderXPCService` 都使用桌面界面的宿主优先级。
页面空白或一直显示上一页时，按扩展和解码服务的宿主 PID 核对 `KHM_KILLER` 和 OOM 记录。

当驱动无法导出可映射的 dma-buf 时，reims-vgpu 会停用来宾的共享池。部分 Metal 无拷贝缓冲
也会在宿主无法导入对应页面时使用副本，由运行时在提交和完成时同步。
`rt-imports-copied` 记录这种回退的次数，`rt-copied-live-most-kib` 记录同时存活的副本峰值。

自动分辨率在该 Pad 上为 2560 × 1682，原生为 2800 × 1840。分辨率影响图形内存，
调试参数可按会话调整。应用总内存没有经过实测确认的固定终止值，也应同时记录
系统可用内存和页表。[后续核对与调试参数](../README.md#调试版桌面内存参数)

## 会话退出与启动变慢

1. 先保存调试包应用私有目录中的 `honguo-boot.log` 和 `honguo-gpu.log`。自动重启后，
   对照 `.last-session` 中的旧会话尾段。发生日志轮转时，同一会话的另一段为 `.previous`。
2. `host-memory stopped=1` 与对应的 `reason` 表示鸿果的内存保护触发。
   `host-session-end cleanup=requested` 表示监督进程发起了清理，
   `after-exit` 表示它先观察到桌面主进程结束。对于单个来宾进程，`ended by pid` 记录了
   发送终止信号的来宾 PID，`jetsam` 记录来宾内存回收。`ended without notice: host signal 9`
   只有宿主终止状态。确认宿主 OOM 时按时间和宿主 PID 核对设备回收记录，例如
   `KERNEL_VENDOR/PROCESS_KILL` 的 `OOM_KILLER`。在 Pad 上提前用 `hilog -t kmsg` 保存实时日志，
   确认时间戳在更新。`[RSM][SIG]` 可以核对宿主信号的发送方，区分应用清理和系统终止。
3. `gpu-return` 表示图形子进程回报结束，`gpu-exit` 表示控制连接断开。Pad 切后台时，
   调试日志 `panel visibility: hidden` 表示已切到上游的后台换帧节奏。自动分辨率的已登录桌面
   仍可在数秒内触发 OOM，内核记录中的图形进程 `oom_score_adj` 为 280。
   `mmu_pt_prepare` 表示失败发生在宿主页表分配，可与数 GiB 的系统 `MemAvailable` 同时出现。
   对照同一时间段的应用 `VmPTE` 总量和系统 `PageTables`，分别观察登录页和已登录桌面。
   用 `mem_oom`、`onProcessDied` 和 `restarting desktop` 核对同一图形 PID。
   图形进程退出后，鸿果按上游规则重开桌面，会话需要重新登录。
4. `queue recovery cut=1` 表示切断了归属异常的消息链接。仅校正数量或尾指针时
   `cut=0`。同时检查共享分配器截断、宿主故障和对应进程的启动时间。
5. 应用启动慢时，分别测点击到换像、换像到窗口可见。用 `--time-guest` 与
   `macos-stacks` 对照来宾主线程和 Mach 接收。单次堆栈和一条慢调用无法代表正常延迟。
   [启动等待的采样口径](../README.md#定位桌面启动等待)
6. 使用调试版复现画面卡顿时，通过 `hilog -T HonguoPanel` 读取宿主显示采样。`decoded`
   和 `presented` 分别统计收到的帧与成功提交到 NativeWindow 的次数。`receiveUs` 和
   `presentUs` 分别累计读取解码和提交耗时，`maxFrameGapUs` 记录相邻收帧的最长间隔。
   用同样的交互比较采样窗口，静止画面的帧间隔可能自然变长。
   软件面板还会为光标变化重复提交现有画面，比较来宾内容更新时应读取 `decoded`。
   用下述真机基准同时核对内容更新、合成器帧时间和图形拷贝。

## 桌面帧率对照

从同一个调试 HAP 开始，使用相同的分辨率、服务模式和窗口布局。以
[`direct_present`](../ports/idroid/gpu/README.md#宿主接口) 选择呈现路径，每次切换后重新启动
桌面。登录后打开计算器，选取标题栏中能拖动的点及其终点。坐标使用 Pad 当前方向的物理像素。
窗口稳定后，按实际呈现路径选择 `--mode direct` 或 `--mode panel`，运行等时长的往返拖窗。

```bash
python3 app/tools/measure_macos_frames.py "$target" .local/direct-trial \
  --mode direct --from 1550 945 --to 910 945
```

输出 `report.json` 和原始记录，包含每趟合成器帧率、单秒峰值和相邻帧间隔的 P95。
`newContent` 只统计落在拖窗区间内的完整采样，`coveredMs` 表示实际覆盖时长。
软件面板的新内容来自 `decoded`，GPU 直出来自完成拷贝的帧。高刷新率导致合成器历史环形缓冲
截断时，用更短的 `--duration-ms` 重测。桌面或图形进程在采样中换 PID 时，该次测量无效。

细查卡顿时，在调试包的私有 `files` 目录中将 `gpu_frame_trace` 写为 `1`，重开桌面后给
脚本加 `--require-trace`。报告分别统计来宾入队间隔、入队到宿主接收的时间，
以及宿主发出拷贝请求到确认完成的时间。每帧记录会增加日志开销。
将该文件写为 `0` 并重开桌面，复测该路径的常规吞吐。
对比 FIFO 和 MAILBOX 时，用同一调试包调整 `direct_mailbox`，并从 `presentMode`
核对交换链实际采用的模式。

## iDroid 宿主与自有 Mach-O

调试 HAP 的 `ikernel-host` 验证原生子进程、FD 交接、共享映射和客体 trap 对照。
`ikernel-cli` 运行源码生成的测试程序，预期输出 `Honguo ikernel` 并返回 42。
建议冷启动与连续执行各跑一次。[宿主探针](../README.md#ikernel-宿主探针) ·
[命令行验收](../README.md#ikernel-命令行验收)

## Darling 命令行启动

Darling 和 Sandbox 适配提供独立诊断样例。其 HAP 与 rootfs 配套验证。Darling
命令行样例核对参数和退出码 23，Mach 测试核对服务注册、请求回包、注销和重启。
两项均需检查运行时退出状态和前缀清理。[Darling 构建与复验](../ports/darling/README.md)
