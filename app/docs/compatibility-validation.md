# HarmonyOS ARM64 运行路径验收

## Pad 原始镜像与 macOS 命令

2026-12-29 在 SLG-W10、HarmonyOS API 26 验收。使用独立 Git 工作树构建
`app.hackeris.honguo` 0.1.0（1）ARM64 调试签名 HAP。SDK 验签、权限签名校验、
`hdc install -r` 及包名和版本复查均成功。使用方法见 [应用工程](../README.md)。

| 项目 | 实测结果 |
| --- | --- |
| 安装输入 | 原始 `UniversalMac_27.2.1_26B131_Restore.ipsw` 共 25,595,954,706 字节。Pad 端 SHA-256 与 [基线](../ports/idroid/macos.json) 一致。 |
| 设备安装 | `55f26ba` 的安装器在 Pad 上校验、展开、准备系统卷、数据卷和 dyld 索引。约 395 秒后退出码 0，`installed=true`，安装进程 `VmHWM` 为 737,568 KiB。 |
| 动态命令 | `macos-echo` 输出 `Honguo ikernel`，退出码 0。与退出码 42 的内置 `ikernel-cli` 分开验收。 |
| 进程创建与换像 | `macos-shell` 执行系统 `/bin/sh`，依次得到 `Darwin 27.2.0 arm64`、`27.2.1`、`Honguo macOS shell`，退出码 0。 |
| 显卡 | Maleoon 920，Vulkan 1.3.309。驱动报告支持缓冲设备地址，未报告 `shaderInt64`。原生 IPC 子进程运行图形服务，`ikernel-gpu` 通过 Wire 3 握手。 |
| 客体 Metal | `b26cc1c` 及后续版本的 `macos-metal` 输出 `device queue submitted readback OK`，退出码 0。客体驱动写入 64 KiB 缓冲区内的 65,024 字节，检查两端未写区域。当前通过中间缓冲区传输。 |

## 桌面内存与显示

早期版本启动了 `launchd`、WindowServer 和 `loginwindow`。图形服务收到 Metal 命令，
应用收到首帧，但画面全黑。Pad 内核记录了 `launchd` 创建进程时的分配失败，以及
WindowServer 被 OOM 回收。此时 `MemAvailable` 仍有数 GiB。尚未证实存在某个固定的应用内存限额。

| 测量 | 数据与边界 |
| --- | --- |
| 整个应用 | 一次 `hidumper --mem` 采样匹配到 36 个应用进程，合计 1,490,276 KiB，含 13,773 KiB SwapPss。采样时进程集合在变化，不能据此确定峰值或触发线。 |
| 数据页 | 缓存模板仅在本次会话内存在。分块转移并跳过全零页后，系统 `Shmem` 在该阶段的增量从约 568 MiB 降至约 439 MiB。`d6c9891` 引入按需重定位后，约 30 个客体进程时增量约 71 MiB，约 45 个时为 100 MiB 左右。 |
| 页表 | 同一版本镜像，比较 `host-loader ready` 的 `launchd` 指标。原始头扫描为 5,320 KiB，完整索引优先为 1,228 KiB，`9d1f170` 用临时映射校验后为 640 KiB，按需加载后一次测到 556 KiB。服务运行后会继续分配页表。 |

调试日志中的 `peakRssKiB` 取自单个等待结果。不能将所有进程的 RSS 直接相加，
否则共享缓存会重复计算。汇总应用内存时记录采样进程数、PSS 和 SwapPss，
另列系统页表与 GPU 统计。图形内存可能与进程统计重叠。启动时同步记录
`host-memory`、`host-text`、`host-loader`、`host-data` 和 `host-limits`。
`host-memory` 的 `stopped=1` 和 `reason` 字段记录监督进程主动停止的依据。
`host-session-end` 记录监督进程通过 `wait4` 收到的桌面主进程 PID、退出码、
信号、监督错误和阶段。先排查用户停止、图形服务退出和内存保护，再核对系统日志。
例如 Pad 上一次双终端会话在 `stopped=0`、`supervisorError=0` 时记录到
`signal=9`。它只确认了 SIGKILL，单凭这条记录无法确定发送方或判定 OOM。
新版增加 `cleanup` 字段。值为 `after-exit` 时监督进程先观察到主进程退出，然后清理会话组。
值为 `requested` 时监督进程因为出错或取消而发出清理信号，仍可能与其他退出事件同时发生。
图形子进程只在正常启动后保留私有报告通道。若随后主动回报停止，宿主读取并验证最终报告，
记录 `gpu-return`。通道直接断开时记录 `gpu-exit`。此前遗漏最终报告可能使轮询永远看不到 EOF。
两种情况下宿主都会清理会话，不能将随后的 `signal=9` 单独计为一次系统回收。

诊断时的进程数上限曾在约 1.25 GiB 空闲时拦截第 43 个来宾进程。改为内存压力判断后，
单项空闲内存阈值又在 `MemFree` 约 847 MiB、`MemAvailable` 约 4.5 GiB 时中止启动。
去掉单项判断后，旧的派生暂停仍在约 45 个来宾进程时拒绝了 87 次启动请求。
这些旧版本的 `memory-fork-limit`、`memory-guard`、`memory-stalled`、`denied` 和
`hold` 字段只用于复查历史记录。已删除派生限制、服务延后和启动间隔补丁。
后续对 `kernel/proc.cpp` 的会话优先级改动不阻止任何进程创建。
[调试版桌面内存参数](../README.md#调试版桌面内存参数)可按会话调整。

## Ability 启动和运行中改值

2026-12-29 调试包 SHA-256 `dc7253ced1e96e1537333a653bdbfd884e02169d2e75836d81395a3ec952f674`。
同一份签名 HAP 安装后依次实测，镜像和已装系统保留。

| 场景 | 结果 |
| --- | --- |
| 冷启动 | 测试刻意将 `honguoMinAvailableMiB` 设为 16384，四项数值回显正确，`memory-available` 在创建 launchd 前返回 -12，PID 为 -1。 |
| 异常调用 | 非法字符串返回 -22。没有桌面时修改阈值返回 -2。 |
| 热启动和会话内更新 | 同一个桌面 PID，监督进程确认的 revision 从 0 依次变为 1、2、3，单项更新保留另外三项。最后的 420、1450、408、184 MiB 成为后续默认值。 |
| 桌面 | 外部首轮 123 次采样，应用 UID 下最多 72 个有驻留内存的进程，系统 `GpuTotalUsed` 最高约 253 MiB。约 3 分钟时有首帧，仍无颜色变化。随后观察到 82 个进程，已启动 MenuBarAgent 和 PreloginSystemBannerRenderer。 |

## macOS 监听套接字交付

2026-12-29 在 Pad 对 `systemkeychain` 进行定向跟踪。改动前连续四次
`fileport_makefd` 返回 Darwin errno 78，监听描述符为 -1，随后 `trustd` 等待读取，
`tccd`、WindowServer 和 `loginwindow` 依次等待回复。同一调用在 ARM64 Linux 对照中返回 5。
Sandbox 的真机系统调用记录也将 `pidfd_getfd` 标为 ENOSYS。

强制在 OHOS 选用 iDroid 原有的 SCM_RIGHTS 中继后，Pad 调试包
`65369ffaa09edab9fc140ed97219bbcf43379a5cc9426854ee8b15c66ea552aa`
记录到 `fileport_makefd` 返回 4，至少三次 `accept` 成功。
WindowServer 主线程已进入服务循环，登录横幅进程在约 20 秒时启动。
随后 `loginwindow` 等待 LaunchServices，`lsd` 的采样栈位于 FileIDTree 请求。
内核记录到 `launchd` 派生时分配失败并触发 OOM，后台来宾服务收到 signal 9。
调试时通过热更新将可用内存下限调至 16384 MiB，收到 revision 1，监督进程以
`memory-available` 结束桌面。应分别统计内核回收和这次主动停止。

## 登录与用户会话

2026-12-29 至 30 日，登录画面已可见。Pad 的鼠标模式下点击密码框能改变光标和焦点。
将键盘事件移到面板根节点、避免工具栏抢占键盘焦点后，使用系统按键事件逐键输入
iDroid 本地测试用户的登录信息。第一次看到圆点前，SecurityAgent 主线程停在输入源
缓存初始化的文件系统请求中。六个圆点出现后按回车，未改动来宾登录或认证流程。

第一次回车后，内核回收了 `authorizationhost`，登录进程随后重启。调试包
`7e6e99147189b1fb38ecbf3f82e609ef1abcb3e136e56aab5905c829e874e845`
将该辅助进程和登录窗口置于相同的宿主前台优先级。该包另含首次派生前丢弃只读预读页的实验，
未见明显页表收益，未保留该实验。复测时 SecurityAgent 正常退出，原 WindowServer 和
`loginwindow` 仍在运行。用户会话启动了 Finder、Dock、WindowManager 和 SystemUIServer。
此时 Finder 与 Dock 等待 LaunchServices，用户的 `lsd` 在等待安全服务回复。
00:12:22 内核明确记录了 `launchd` 和图形进程的 OOM_KILLER 事件。桌面交互尚未验收。

用[整组内存采样工具](../README.md#测量整个应用的内存)复核同一轮会话，单位为 KiB。

| 时间与阶段 | 前后进程数 | PSS 样本 | 常驻 PSS | SwapPss | GL | VmPTE 样本 | 应用页表 |
| --- | --- | --- | ---: | ---: | ---: | --- | ---: |
| 00:08:06–10 登录页 | 80 / 80 | 79 | 2,115,441 | 21,566 | 239,591 | 80 | 198,852 |
| 00:11:20–24 用户会话 | 80 / 80 | 76 | 1,992,859 | 24,438 | 221,340 | 79 | 198,496 |

两轮 PSS 样本均来自前后同名的 PID。采样未覆盖的进程和采样后发生的分配没有计入。
判断输入是否完整时要分别记录宿主焦点、客体光标、密码圆点与回车后的进程变化。

## Finder 和 TextEdit

2026-12-30 在同一台 Pad 上用 `macos-desktop --services lean` 冷启动桌面，面板
1280 × 800。以显示在屏幕上的实际内容为准。下表中的时间包括设备自动化操作和截图间隔。

| 版本 | 实测 |
| --- | --- |
| `f30d3ed` 的首版精简配置 | 登录页 79 个进程，常驻 PSS 2,157,014 KiB，应用页表 200,128 KiB。Dock 可见。字体服务和窗口恢复服务反复被回收，Finder 等待同步回复。 |
| `59ce0ae`，本地标签 `pad-macos-textedit-20261230` | 登录页 68 个进程，常驻 PSS 2,164,392 KiB，应用页表 169,144 KiB。按键结束后的首张截图显示六个圆点。回车后约 15 秒观察到 Finder，随后 Dock 和菜单栏出现。从 Dock 点击 TextEdit 后约 30 秒见到文档，键入 `honguo`，拖动标题栏移动窗口，展开了 File 菜单。保存面板和文件协调进程随后因信号 9 退出。 |
| `2252df3` | 仅撤回系统卷和数据卷的按标识查路径能力声明，保留 iDroid 原有 Preboot 处理。首张截图仍有六个圆点。通过 Finder 的 Go → Home 打开主目录，双击 Desktop，新建文件夹并重命名为 `honguo`，宿主核对目录已落盘。 |

`59ce0ae` 对应 HAP 的 SHA-256 为
`846088664c386fbec9a992fb8c3d15cf3b0f8f0a5c1bcccfbcc5fc787cf6684e`。
该版 Finder 会报告主目录不可用，随后在 `TNode::GetFullPOSIXPathDetails` 访问
地址 `0x10`，因信号 11 退出并重启。`2252df3` 对应的对照包为
`2edd28b95d88f56fbecf38dee80c71fdf0928050fdbc56c6712d8f8767ce4432`。
两版沿用同一数据盘，启动缓存会影响首次输入时间。两版都有黄色背景和后台进程被系统回收的现象。

### 目录持久化与壁纸

将原生 `WallpaperImageExtension` 与 `wallpaperexportd` 的宿主优先级调整到与会话
窗口一致，同时保留原有的桌面图像。Pad 复测包
`76af6513e75cfd5740e02473c142c0449b7c36f9a08cd5ba771c16ee1e97af5c`
还含临时内存统计。切换前后均由 macOS 自行生成桌面和登录壁纸。

1. 桌面重启，Finder 恢复了之前的窗口，核对 `Desktop/honguo` 仍存在。
2. 另一次试验禁用了若干通知和同步服务，桌面和 Dock 显示，但菜单栏没有出现，
   点击菜单位置触发了显示桌面。该组额外裁剪没有合入。
3. 恢复第二版精简服务，保留壁纸改动后，山林壁纸、Finder、顶部菜单栏和 Dock
   同时可见。点击 Go 能展开菜单。登录页也已显示同一幅壁纸。

此阶段仍观察到启动其他应用时的内核回收，Dock 的 TextEdit 图标曾变为问号。
启动应用、通过面板保存并重开文档需要在同一构建中复验。

### 系统回收与登录过渡中的队列等待

2026-12-30 对上述版本的后续复查中，计算器窗口可以出现，启动缓慢。00:52:24
系统内核记录 TextEdit 被 OOM 回收，当时其宿主进程的调整值为 200。单个进程的
RSS、同 UID 合计 PSS、系统可用内存和页表是不同指标，这条记录不能推出固定的应用内存上限。
后续已把普通、非挂起的系统应用主程序纳入前台优先级，仍须复验应用启动和文档保存。

重启 Pad 后，有一次登录过渡长时间停在原画面。再次测试时已看到计算器进程恢复，
未观察到客体进程被杀，WindowServer 仍长时间停在同一类调用。依据本次构建的开源
`gpu/bundle-mac/reims-graphics.bundle` 中 ARM64e 符号，两个版本的线程栈如下。

| 样本 | WindowServer 主线程的调用顺序 |
| --- | --- |
| 重启后 | `commitAndWaitUntilSubmitted → rgfxPost → RgfxEncoder::postMessage → RgfxRingWriter::post → RgfxRingRoomEvents::waitPast` |
| 前台优先级实验 | `bufferDidModifyRange → RgfxOwedTakes::settle → rgfxWaitTaken → rgfxPostScheduledAsk → RgfxRingWriter::post → RgfxRingRoomEvents::waitPast` |

两者都在等待提交环的可用空间。完成线程同时停在 `rgfxKextWaitCompletions`，
这也可能是正常的空闲等待。两次样本缺少宿主环计数，无法据此判定驱动、通知或命令执行哪一段阻塞。
后续调试包在 [抓栈时](../README.md) 同步请求计数，至少比较两次同一队列的读写位置和完成序号。

### 队列跟踪与修复

恢复 Pad 测试后，调试包捕获到占满 32768 个位置的提交环，读写位置未再推进。
另一次在登录前已捕获损坏的控制头，`waiting=4254208873`，
`regionPosition=66`，之后文件偏移变为 132。正常图形协议经映射与定址读写访问，
不应改变该偏移。这两次 66 字节的变化能定位到共享文件，尚不能确认具体写入者。

在 `1368b99` 将经 SCM_RIGHTS 返回的图形区域文件移至高位私有描述符，
纳入派生、替换及关闭检查。之后五次精简服务登录均进入完整桌面，未再捕获
上述控制头损坏，抽样时文件偏移为零。期间分别试过预热策略和服务优先级调整，
这组结果用于检查回归，无法推断故障率。仅预热同一 2 MiB 区域内较密集页面的
实验在约 68 个进程的登录样本里只减少约 2 至 4 MiB 页表，常驻 PSS 反而
高约 50 至 60 MiB，这一改动未保留。

### 桌面、应用和保存基线

2026-12-30 在同一台 Pad 用调试包 `pad-macos-save-20261230`（`b6bae3e`，
SHA-256 `baa138bbb6bb67051920131a29d9e7a7dd9fea0462260aa8a89678c8faf7b6ee`）
覆盖安装，使用 `macos-desktop --services lean`。保留已安装的系统及用户目录。

1. 桌面自动全屏，画面等比填充 2800 × 1840 屏幕，菜单栏与 Dock 保持可见。
   右侧单个悬浮按钮可以打开工具和键盘。先前版本已验证计算器触控输入
   `2 × 7 = 14`，本次恢复显示 14。退出计算器并从 Dock 重开，约 1.2 秒
   进入主程序，约 8 秒内截图可见窗口。此前一次到主程序就等了近 22 秒。
   数据包含系统负载与恢复状态的差异，并非稳定启动耗时。
2. Finder 的应用程序目录打开 TextEdit，新建文档，输入 `honguo pad 42`，
   通过存储面板保存到文稿目录。确认 `honguopad42.rtf` 为 400 字节，
   关闭窗口，在 Finder 双击文件，重开后正文一致。退出 TextEdit 返回 0。
3. 03:19 左右一次同 UID 统计，78 个进程有内存明细，常驻 PSS 合计约
   2.80 GiB。80 个进程的 VmPTE 约 228 MiB，系统页表约 367 MiB，
   系统可用内存约 3.5 GiB。图形与交换指标另计。该轮仍有许多进程被
   信号 9 终止。仅凭这类退出记录，无法区分资源回收和来宾主动结束服务。
4. 从 Dock 打开 Terminal 显示 `forkpty: Permission denied`。随后在相同
   NativeChildProcess、启动 ikernel 之前独立调用 `posix_openpt`，
   记录到 `errno=13`，尚未运行 grantpt 或打开从端。此结果只说明这台
   Pad 的应用进程无法用该接口分配系统伪终端。

### 交互终端与重启后读回

2026-12-30 在同一 Pad 覆盖安装 `ba13581` 调试包（SHA-256
`7d4b3f9d39b8b145bf5e2d25c638c03b4c85ee2907e454d65c3248244788171a`），
选择精简后台服务。首次 Terminal 窗口中执行以下操作。

1. `print -u2 stderr; tty; stty size` 分别输出 `stderr`、`/dev/ttys000`
   和 `30 120`。之前只保留日志连接、未暂时保留空标准描述符时，
   同样的 `print -u2` 没有输出。窗口尺寸由 Terminal 设置。
2. Ctrl+C 中断 `sleep 45`，随后 `uname -mrs` 返回 `Darwin 27.2.0 arm64`，
   `echo 42 | wc -c` 返回 3。退出时 zsh 与 login 均返回 0。清理历史记录出现
   `shlock` 硬链接权限错误，尚未验收会话过期锁。
3. 退出 Terminal 后，在 Finder 的文稿目录双击前一基线保存的 `honguopad42.rtf`，
   TextEdit 显示 `honguo pad 42`。随后退出 TextEdit，返回 0。
4. 这版不满足连续开窗的验收条件。从 Dock 重开 Terminal，约 1 秒后采到
   主程序已执行，但随后 zsh 在登录脚本中退出。用 ⌘N 再开一个窗口仍复现。
   两次来宾错误均为 signal 11，PC 在 zsh 基址加 `0x342a0`。不能只检查
   Terminal 进程是否存活或以窗口标题判定交互成功。

另两次排查期间图形子进程提前退出。最后的内存样本 `stopped=0`，未见
应用内存保护触发。内核日志的末尾时间早于事件，不能用缺失的记录判定原因。

### 三窗口终端和计算器

2026-12-30 同一台 Pad 以第三版精简配置启动，调试 HAP 的 SHA-256 为
`ddefe92a0c8ea86f7d2b04ba8a96c23470cf810f547837af31da24940f6cfac4`。
本地 Git 标签 `pad-macos-terminal-20261230` 保留本次代码。测试不包含 IPSW 重装。

1. 在 Terminal 首个窗口执行 `echo 42 | wc -c`，输出 3。用 Cmd+N 打开第二个窗口，
   `tty; print -u2 ok` 输出 `/dev/ttys001` 和 `ok`。在第三个窗口重复第一条命令，
   结果仍为 3。后两个窗口执行 `exit` 后均出现历史清理的硬链接错误和完成提示。
   逐个用 Cmd+W 关闭，回到第一个窗口，Ctrl+C 中断 `sleep 60` 并恢复提示符。
2. 在原桌面点击计算器。约 1 秒后轮询到 `host-exec`，约 9 秒后的首张截图显示窗口。
   这是两个时间上界。点按 `12 + 34 =` 显示 46。Cmd+Q 后焦点回到 Terminal。
3. 通过 `host-exec` 观察换程序后的页表。先前的三个 `login` 样本为 3,936 至
   3,944 KiB，本次分别为 2,140、2,208、2,252 KiB。运行中会继续增长，双窗口
   采样的两个 `login` 为 3,200 和 3,260 KiB，两个 zsh 为 2,496 和 2,564 KiB。
   79 个应用进程合计 227,596 KiB，整机 367,552 KiB。
4. 这轮 `host-runtime reserved=0`。另有回调位图为 `48` 的会话恢复三个提示符。
   两者都需要回归。记录到应用启动约 7 分钟后仍有大量后台进程收到信号 9。
   命令的加载耗时也会受重建映射影响。此基线仅代表上述交互通过。

### 工作队列启动前的页表回收

2026-12-30，同一台 Pad 覆盖安装 SHA-256 为
`2371a73e02f939ff77820a1f722f8896e3bbf4ecece771f86d061c3a82798ab6` 的调试包。
沿用已安装的系统和数据盘。标准和第三版精简配置都测到 `host-runtime reserved=48`。

| 场景 | 实测结果 |
| --- | --- |
| 标准 | 安装器恢复标准服务，确认 coreaudiod 启动。登录页 101 个进程合计 VmPTE 220,616 KiB。进入 Finder 后有壁纸、菜单栏和 Dock。恢复的 TextEdit、Terminal 随后都收到信号 9，最终 launchd 也收到信号 9。最后一条采样为整机 PageTables 370,808 KiB、MemAvailable 3,996,672 KiB、`stopped=0`，缺少能对应到本轮 PID 的内核回收日志。 |
| 精简 | 登录页 68 个进程合计 VmPTE 143,200 KiB。与启用该优化前的一轮精简登录页按进程名匹配，两次均唯一的 60 项合计从 151,524 降到 128,352 KiB。首轮终端命令前后取样的 154 次 `host-refresh startup=1` 中，单次耗时中位数 5.82 ms，瞬时回收中位数 626 KiB。桌面打开 TextEdit 后 94 个进程合计 226,988 KiB，后台仍有信号 9。 |

1. Terminal 中 `tty` 和标准错误均正常。zsh 执行 `repeat 5 echo 42 |wc -c`，
   连续五次输出 3。五次 `wc` 的 `host-exec loadUs` 中位数为 5,777，
   上一节两次样本的中位数为 18,319。这只覆盖镜像加载，未计入登录、绘制和管道调度。
2. 退出 Terminal，双击 Finder 中的 `honguopad42.rtf`。约 3 秒后轮询到 TextEdit
   的 `host-exec`，约 6 秒的截图只有应用菜单，约 11 秒已看到文稿和测试文字。
   启动样本和截图时间仅供定位延迟，无法从一次观测得出长期稳定性。
3. 在回收策略调试期间另一次 `reserved=48` 的桌面上重复三窗口测试，
   管道、第二个窗口的 `tty` 和标准错误全部通过。随后图形会话退出。

### macOS 输入服务、菜单和纯文本剪贴板

2026-12-30，在同一台 Pad 使用第三版精简服务，启动参数增加
`--trace-guest idroid-mac-input`。本地测试分支 `qa/pad-clipboard-roundtrip`
使用应用内固定样本取代系统剪贴板，保留安全粘贴按钮、PasteData 对象、原生通道、
真实 macOS 服务和 TextEdit。该测试 HAP 的 SHA-256 为
`6ae76836b9a231c2b2235b46af06a2747079cae54289813d1045d67226179a28`。

1. 原归档的输入服务在接收首个连接时遇到 SIGILL。`733a790` 处理回调后能接收，
   但 `LOCAL_PEERPID` 返回 ENOTCONN，立即关闭套接字。`09154d2` 使控制通道对应的宿主
   返回 ESRCH，随后可读到命令。调用 PasteboardCreate 时的第二次 SIGILL 指向
   `__cfstring`。让来宾框架创建字符串后，Pad 上的工具 SHA-256 为
   `f9b7b04e43e84d1c64749b4a7317bca9a55f9147f01ba529c4eb7e23d1fc9778`。
2. 恢复 TextEdit 后约 31 秒才看到输入服务的 `host-exec`。在「共享剪贴板」
   点「粘贴」，P 请求传入 20 字节「果子电脑 🍊 42」，服务回两字节确认。
   G 请求读回两个长度字节和原文。TextEdit 空白文稿按 ⌘V 显示正确，
   再按 ⌘A、⌘C，从测试板发起第二次 G，逐字比对和 LOCALDEVICE 属性检查通过。
   测试没有读写 Pad 原有剪贴板。正式包调用 HarmonyOS 剪贴板的往返需另测。
3. 轻点顶边触发 M。首次回包时客户端已关闭，符合 250 毫秒超时回退的表现。
   随后收到两字节高度回包，Finder 的「文件」菜单展开。不同负载下首次点击还需复测。

主分支对应的常规调试包 `a104939a38a22febe938351b77d8e33a03e2cde80bee45a871069f7a27ab7f24`
通过签名检查并覆盖安装在 Pad，含同一份输入服务。构建器提示 `getData` 需读取权限。
该调用只从系统 PasteButton 单次授权成功的回调发起，未在清单中申请全局剪贴板读取。

### TextEdit 的 PrintCore 等待

同一 Pad、第三版精简配置、同一份手工保存的 RTF。下面两包包含当时开发中的本机输入法，
对照操作使用内置屏幕键盘。只打开预览并取消，没有选择打印机。

* 调整前的调试包 SHA-256 为 `aa2dcec08a121b8a52732e77b10b14e478b17ab6bddce6b51d02aadb099eeec5`。
  一次在新文稿编辑后失去响应，Finder 仍可点按。相隔 38 秒的两次
  `macos-stacks` 显示 TextEdit 主线程在同一个 `psynch_cvwait` 等待，
  另一个线程经 AppKit、PrintCore 和 libxpc 等待回复。
  不开详细跟踪再次启动，在预览操作期间主线程直接等在
  `PrintCore+0x1c34`。日志中 `printtool` 换像 8 次，8 次收到信号 9。
  预览期间相邻三次启动的间隔约 10.4、10.9 秒，约 30 秒的截图已看到预览。
* 调整后调试包 SHA-256 为 `9ef365bc3a59dc9ccca407abfb771b7a4c8e6a92adccd6887c06bb8f1dcce5be`。
  只把未挂起的系统路径 `printtool` 加入桌面优先级名单。真机读取
  `oom_score_adj=0`，同一进程在至少 252 秒的观察窗口中持续存活。
  本轮约 12 秒的截图已有预览，取消后能继续输入和保存。仍观察到
  `cupsd`、`revisiond` 和 `ScopedBookmarkAgent` 被信号 9 终止。

截图时间是观测上界。现场不同，未据此估算长期加速比。
macOS 关闭文档时仍提示卷不支持永久保存版本。需要单独验证历史版本。

### 鸿蒙输入法、屏幕键盘和文稿保存

2026-12-30 在同一 Pad 上覆盖安装，均使用第三版精简服务。

1. 上节调整过 `printtool` 优先级的包中，打开测试文稿 `padeng82.rtf`，
   使用「文」唤起本机拼音，选词后关闭，第二次唤起后换行和选词，
   再用屏幕键盘键入数字。保存并关闭所有测试窗口，从 Finder 双击重开，
   TextEdit 可见三行 `abc42`、`果子电脑`、`测试 42`。
2. 加入失焦时按实际发包状态松键和取消触点的调试包 SHA-256 为
   `6d90eb51bb02d5df008b92dc08451d2747a618fae1197f23a480f56246c7bbca`。
   登录时应用 68 个进程，VmPTE 合计 142,560 KiB。
   TextEdit 中先选词输入「果子电脑」，收起输入法，切到屏幕键盘追加空格和 42。
   第二次打开鸿蒙拼音，退格三次，换行，输入「测试」。切回屏幕键盘
   用 Cmd+S 和 Option+Cmd+L 选择下载目录。真机 `Downloads/ime42.rtf`
   的 RTF 编码与这两行汉字一致。
3. 单元测试覆盖完整输入的校验、预编辑和确认、快捷键映射、分组调度、
   待发送时失焦、挂接中断、过期回调、布局断线与按键释放。真机未接入实体键盘，
   未测试所有第三方输入法。上述键入过程未使用设备剪贴板。

### 共享链接信息和启动后的页表

第三版精简服务，和上一节末尾使用相同的安装与数据。对照包
`6d90eb51bb02d5df008b92dc08451d2747a618fae1197f23a480f56246c7bbca` 与
`3b57d726c3953b4410a76ff44594f74c8620d1a667a0e2fb72bfe5873db65e3e`。
第二个包在初始化结束时额外重建一次未改动的只读 LINKEDIT 映射。

* 同一台 Pad 的登录页上均有 68 个应用进程。VmPTE 合计由 142,560 降到
  139,740 KiB，62 个名称唯一且两边都有的进程由 130,888 降到 128,404 KiB。
* 在 TextEdit 桌面复查，66 个同名唯一进程合计 173,348 和 169,496 KiB。
  第二个包中 239 次 `host-refresh startup=1` 的额外回收中位数为 44 KiB，
  整个回收过程的中位耗时为 6.19 ms。对照包的 556 次中位耗时为 5.72 ms。
  桌面采样的时长、任务数量和系统缓存不同。仍存在后台进程收到信号 9 的情况。

### 运行中复用只读源

2026-12-30，同一台 Pad。调试 HAP 通过签名检查并覆盖安装。初始化前固定只读描述符，
利用已有的来宾调用，在首次工作队列打开约 3 秒与 18 秒后至多各回收一次。普通派生
不继承回收请求。下表只比较两次均存在且名称唯一的进程，单位为 KiB。

| 采样 | 同名数 | 对照 VmPTE | 新包 VmPTE |
| --- | ---: | ---: | ---: |
| 第三版精简服务，登录页 | 62 | 128,404 | 115,060 |
| 第三版精简服务，TextEdit 有文稿窗口 | 69 | 175,248 | 151,384 |
| 标准服务，登录页 | 74 | 165,696 | 145,620 |

* 精简服务对照为上一节的第二个包。本次实验包 SHA-256 为
  `576d79d00d76cd382395da52f3441eb9815d2495ce268211965238008ddb7c3e`。
  登录页 68 个应用进程合计 125,616 KiB，未观察到信号 9。仅恢复 Finder，首次看到
  桌面时菜单栏可见。双击 Downloads 中的 `ime42.rtf`，约 3 秒观察到 TextEdit
  的 `host-exec`，约 10 秒的截图已看到两行中文。输入服务启动后首分钟估计有
  92 次宿主信号 9。较早的实验包恢复了 TextEdit，菜单栏一度空白，切到 Finder 后可见。
* 标准服务对照为上面的 `2371a73e`。本次包 SHA-256 为
  `caff2a7c74439dfef4e3fe105a449ac07eacadda17dc3c5e030a16272c76a635`。
  此版取消运行中的临时采样描述符，沿用回收逻辑。登录页 103 个应用进程合计
  198,668 KiB，确认 coreaudiod 启动。桌面只恢复 Finder，菜单栏仍有空白。
  双击同一文稿，约 5 秒观察到进程，约 44 秒时可见文字。输入服务启动后首分钟
  估计有 292 次宿主信号 9。两种配置均有后台服务反复重启。
* 退出行没有自身时间戳，按前一条 `host-memory` 或 `host-exec` 的单调时间估算。
  同名进程也可能处于不同阶段。启动顺序、恢复的窗口、文件缓存和截图耗时不同，
  无法由此证明总体耗时或宿主回收频率降低。

### 菜单栏与 ActivityKit

标准服务，`c6f7815`。登录后只恢复 Finder，双击 `ime42.rtf`，等到文字出现。
两次请求 MenuBarAgent 主线程回溯，间隔约 16 秒，前 11 帧相同，经过
`ActivityKit+0x13120`、BoardServices 和 libxpc。到第二次采样时已经记录
11 次 liveactivitiesd 被信号 9 终止。随后切回 Finder，菜单栏左侧过一段时间才出现。
TextEdit 可以通过 ⌘Q 正常退出，`host-exit status=0`。

本地实验分支 `qa/pad-menu-activity`（`79d8bfa`）试过仅提高 liveactivitiesd 的
优先级。两次均看到它存活，MenuBarAgent 主线程在 AppKit 的事件循环。首轮打开
TextEdit 后菜单栏和时钟可见。但两轮均先后丢失 Finder 与 launchd，末次内存采样分别为
`tables=367872 available=3769344` 和 `tables=369868 available=4168704` KiB，
均为 `stopped=0`。尚不能确认退出原因，未将该优先级改动纳入常规构建。
第二轮恢复文稿还会等待 FileProvider。两轮捕获的 TextEdit 主线程在同一段
libxpc 调用中，栈中含 FileProvider 与 CoreServicesInternal。

### 文稿恢复与 FileProvider

2026-12-30，本地实验分支 `qa/pad-fileprovider`（`7e262d4`）将 fileproviderd
归入交互服务。HAP 的 SHA-256 为
`cbb627a863161f1d9685e8a61fd52f2317133cfc638a5e4cef3890623278d711`。
两次精简启动和一次标准启动均未观察到该服务被终止。

1. 第三版精简服务。首次恢复只看到空白文稿。退出 TextEdit 后双击 `ime42.rtf`，
   在约 8 秒的截图中看到先前保存的中文。新建文稿输入 `padcheck52`，⌘S 保存为
   `Downloads/padcheck52.rtf`。⌘Q 退出，确认进程状态 0。Finder 中双击新文稿，
   约 3 秒观察到进程，约 9 秒看到正文。文件 SHA-256 在重开及重启桌面后均为
   `80f3188a902a158a3e9fd78d2c6362b38c28730ea8655f720ea90aa9cd6d46e8`。
2. 重启精简桌面后，TextEdit 自动恢复 `padcheck52.rtf`。窗口被 Finder 遮挡，
   顶部菜单栏空白。依次点 Finder 和 TextEdit 后菜单与正文可见，退出 TextEdit。
   Terminal 中 `tty` 返回终端路径，`which afplay` 返回 `/usr/bin/afplay`，
   `echo 42 | wc -c` 输出 3。
3. 标准服务可恢复 Terminal 会话。退出 Terminal 后双击同一份 `padcheck52.rtf`，
   约 11.5 秒观察到进程，约 40 秒的截图有正文。中途主线程的一次样本含
   HIServices、HIToolbox 与 libxpc。之后 Finder 和 launchd 先后收到信号 9，
   末次采样 `tables=366996 available=3960832 stopped=0`。该实验仍不能保证
   稳定交互。为避免扩大高优先级范围，暂不合入。

### 设备本地音频播放

2026-12-30，SLG-W10，macOS 27.2.1。使用 `ports/idroid/tests/speaker_sample.py`
生成 48 kHz、16 位双声道、时长半秒的低电平随机样本。放入来宾主目录，
在 Terminal 执行 `afplay ht42.wav`。调试计数仅记录接收与设备回调中至少有一个
字节非零的完整帧数，未记录样本内容。渲染器的写入和播放位置为设备累计值，
包含补入的静音。不能据此判定实听音质。

| 调试 HAP SHA-256 前 12 位 | 服务 | afplay 从 exec 到退出 | 非零帧，收到 / 输出 | 队列跳帧 |
| --- | --- | ---: | ---: | ---: |
| `ba489507442a` | 精简 4 | 2.865 秒 | 23,979 / 23,979 | 0 |
| 同一会话 | 精简 4 | 2.294 秒 | 23,979 / 23,979 | 0 |
| 同一会话 | 精简 4 | 2.895 秒 | 23,979 / 23,979 | 0 |
| `3a0a680a21e2` | 标准 | 10.602 秒 | 23,667 / 23,667 | 0 |
| `1fb5e9983411` | 精简 4，前台恢复后 | 3.010 秒 | 23,979 / 23,979 | 3,856 |
| 同一会话 | 精简 4 | 2.365 秒 | 23,979 / 23,979 | 0 |

* 六次都收到 IDAU 对应的 48 kHz、双声道、16 位数据，`afplay` 退出码为 0。
  标准服务只记录了一次，进入宿主队列的非零帧较少，差异来源待查。首次连接成功
  只能证明建立了通道，还需检查回调、播放位置和退出状态。
* 在较早的包中，驱动进程重启后曾看到 `AudioQueueStart` 失败。只调整驱动进程时，
  第二次播放耗时 45.648 秒，AudioComponentRegistrar 被信号 9 终止 5 次。
  同期抓到 afplay 主线程在 AudioToolboxCore、Foundation 与 libxpc 等待。
  将这两个系统路径加入当前会话优先级后，上表三次精简播放复用了相同的注册进程，
  未再观察到这两个服务中途退出。没有改变全局服务优先级。
* 标准配置在前台播放结束约 17 秒后记录 `gpu-exit`，随后是
  `supervisorError=125 cleanup=requested`。精简配置在三次播放完成后从桌面切回
  主屏幕也观察到图形通道断开。两轮均不能从监督进程的清理信号反推出最初退出原因。
* 最后一个包的完整 SHA-256 为
  `1fb5e99834110ebd286d9416479c580134dbae20cd34329b17e2032b3a033134`。
  只用 Ability 生命周期时，在登录页回到主屏幕约 7 秒，主应用 oom_score_adj 由 0
  到 280 再恢复至 0，连接没有变化。增加主窗口可见性监听后重复，原连接在隐藏时关闭，
  驱动监听套接字仍在。返回前台约 53 毫秒后建立新的 IDAU 连接，登录后执行最后两次测试。
  第一次有跳帧，非零帧计数相等不代表逐字节相同。

## 预热共享代码的页表开销

2026-12-30 在同一 Pad 覆盖安装调试包。原版为 `ed9683e`（签名 HAP SHA-256 前 12 位
`1fb5e9983411`），集中预热测试包为 `82b1093388a8`。均恢复 Finder 的 Downloads
和 Terminal 窗口，保持相同内存阈值。用 `measure_macos.py` 采样登录页，桌面按同一
进程换像后的时间取应用 UID 的 `VmPTE` 快照。对照列只计两次各出现一次的同名进程，
以宿主报告的进程名为准。名称可截短，不能保证程序内容、后台工作或页驻留状态相同。

| 采样位置 | 原版与新版有页表读数的进程 | 可配对数量 | 配对进程页表 KiB | 应用合计页表 KiB |
| --- | --- | --- | --- | --- |
| 标准，登录页 | 102 → 102 | 74 | 145536 → 139248 | 193356 → 183764 |
| 标准，Finder 后约 63 秒 | 101 → 110 | 64 | 147192 → 139856 | 215376 → 216324 |
| 精简，登录页 | 75 → 75 | 65 | 121688 → 116556 | 139532 → 132752 |
| 精简，idroid-mac-input 后约 63 秒 | 105 → 112 | 79 | 170172 → 159556 | 218016 → 215704 |

同名进程页表下降约 4% 至 6%。标准登录页合计常驻 PSS 为 2558168 → 2601496 KiB，
精简登录页为 2099866 → 2097097 KiB。桌面进程数和换出量有变化，不能推断常驻内存总量下降。
按日志中相邻的 `host-memory` 和 `host-exec` 时间近似分组，标准模式 Finder 后首分钟
`host signal 9` 为 257 → 249 次，按 idroid-mac-input 后首分钟为 254 → 258 次。
精简模式同样两组分别为 67 → 55 和 59 → 50。重复启动的服务会重复计数。
这几次运行无法证明退出频率稳定下降或确定每次退出原因。

两次标准模式的 idroid-mac-input 分别在 Finder 后约 34、45 秒执行。
Finder 后约 63 秒可见 Dock、Finder 与 Terminal，菜单栏随后出现。
两版均在 Terminal 运行 `tty` 取得设备名。不能用 `host-exec` 时间代替首帧或输入就绪时间。

集中预热的标准模式继续测试。终端 `afplay` 退出 0，输入与输出均有 23979 个非零帧。
点计算器后约 1 秒观察到换像，约 5 秒尚未看到窗口，约 12 秒时可见，触控 `8 × 7 = 56`。
点击 Dock 中 TextEdit 后图标变为问号，约 29 秒未见换像。Finder 双击 `ime42.rtf`
后 4 秒内观察到换像，约 22 秒可见已保存的中文。此时默认 TextEdit 项的 URL 已为
`file:///`，应用目录仍在。继续保持桌面打开，图形连接断开，UI 报告 `phase=gpu-exit errno=32`，
监管进程清理 launchd。最后一次采样为整机页表 364296 KiB、可用 3652608 KiB、
`stopped=0`。尚无证据确认图形服务退出原因。

## 从 Dock 再次启动 TextEdit

2026-12-30 在同一台 Pad 覆盖安装签名 HAP（SHA-256 前 12 位 `8aadbebe8b53`）。
保留虚拟机卷中原有的损坏记录。启动精简桌面后，实测 Dock 的 1003 项从 `file:///`
恢复为 `file:///System/Applications/TextEdit.app`。计算器的 URL、书签长度和修改日期不变。

1. 自动恢复 TextEdit、Calculator、Finder 与 Terminal。点 Dock 把 TextEdit 带到前台，
   用 ⌘Q 关闭，来宾 PID 194 以 0 退出。
2. 点 Dock 的 TextEdit。约 1.3 秒观察到新进程 333，约 10 秒已见空白文稿。
   Dock 为正确的包地址重新生成了 612 字节的书签。⌘Q 退出 0。
3. 在同一会话用新书签再次启动，约 1.3 秒观察到进程 400，约 10 秒已见空白文稿，
   ⌘Q 退出 0。调试栈中先后观察到 SkyLight、WindowManagement 与 HIServices。
   这些是包含调试采样开销的观测时间，不能视作精确的响应时延。

适配只处理确认错误的默认项，无法修复任意用户书签。还需验证全新安装和不同固件的默认项。

## 应用换像后的 Mach 调用计时

2026-12-30 在 Pad 上覆盖安装签名 HAP（SHA-256 前 12 位 `1a3acad9887b`）。
精简桌面使用 `--time-guest Calculator,TextEdit,Terminal,Finder,MenuBarAgent`，
无逐系统调用追踪。重启后 TextEdit 的 Dock 项仍保留正确 URL 和 612 字节书签。
点击约 1 秒观察到换像，约 5.8 秒已见空白文稿。保留文稿窗口，从 Dock 连续四次
打开计算器。每次 ⌘Q 后确认原进程退出 0。

| 轮次 | 换像后前 5 秒主线程完成的慢发送调用 | 含同次接收的总耗时 | 单独接收 HIServices 的消息 | 从点击到看到计算器 |
| --- | --- | --- | --- | --- |
| 1 | 11 | 608 ms | 564 ms，新进程 | 约 5.8 秒可见 |
| 2 | 13 | 627 ms | 未记录到超过阈值的调用 | 5.75 秒未见，7.00 秒可见 |
| 3 | 11 | 560 ms | 519 ms，新进程 | 5.83 秒未见，6.90 秒可见 |
| 4 | 8 | 323 ms | 20 ms，与第三次相同的服务进程 | 4.46 秒未见，5.52 秒可见 |

计时只记录至少 20 ms 的调用。截图、轮询和系统负载都影响观测，不能把日志总时长视作
完整的启动时间。第三次观察到窗口时，主线程 CPU 累计约 2.99 秒，其中内核态约 1.61 秒。
`com.apple.hiservices-xpcservice` 曾被回收，多次启动确实可能增加等待。没有据此更改队列
或服务优先级。原始记录只保留在本地。复测步骤见[应用说明](../README.md#定位进程启动中的等待)。

## Pad 上的下载文件夹互传

签名 HAP `027d3524dd19` 在启动页新建目录并重命名，把之前由来宾 TextEdit 保存的
中文 RTF 的独立副本通过系统选择器存入平板本机下载目录，再从「最近」导回原目录。
原件、本机文件和带 ` (2)` 后缀的副本均为 445 字节，SHA-256 均为
`a6a4ea1cbf273bcc97ccdb9991b22ad9167295f749400144c136aa18edbaacac`。

第四版精简服务桌面上，悬浮工具可列出同一目录，中文和表情文件名可重命名和删除。
Finder 双击导回副本，TextEdit 的标题包含编号，正文可见“果子电脑”和“测试”两行。
桌面中取消系统文件选择器后，目录仍只有两份文稿，悬浮键盘 ⌘W 成功关闭文稿。
已通过应用确认删除测试目录，并核对摘要后清理本机副本。仅验证本地普通文件，
不据此推断云端文件、任意文件提供器或大文件中断恢复可用。

清除上次导出成功提示的版本 `39c7ab8f37a2` 已覆盖安装，启动页重新列出原有两份文稿。
`tests/downloads.cpp` 在宿主 ASan 和 UBSan 下另测跨块传输、读取中断清理、
失效选择、链接和嵌套目录。

## Pad 提取 DMG 的顶层应用

签名 HAP `dfb4cc014410` 覆盖安装。用上游 `appFixture` 生成单文件 HFS+ 镜像。
在启动页提取 `Example.DMG` 后生成 `示例.app`，包内普通程序权限为 0755，空文件
为 0644。重复提取、仅含文稿和链接越出应用包，界面分别报告同名冲突、未找到应用、
无法提取。失败后无目标目录和 `mac-apps.new` 残留，原有文件摘要未变。

精简服务桌面中通过悬浮工具提取 `Relative.DMG`。两种镜像分别使用
`MacOS/Test` 和 `../Contents/MacOS/Test` 作为 `Contents/Alias` 的目标。
Pad 上两份目标文件的 SHA-256 均为
`abde0771d7bb73d6fa64fedc668623ba9793c106c63ee084dd53cf8dc60282da`。
在同一个 macOS 终端用 `wc -c` 读取两条链接，依次得到 5400、5400，总计 10800。
样本没有真实可执行程序。这个版本的 `hdiutil attach` 另行报告找不到外部 fwprep。

## 一次停在登录过渡页的现场

2026-12-30，精简服务，签名 HAP `6e405aafa519`。进入桌面前，
已启动的 Finder、Terminal 和 Dock 尚未在屏幕上出现。画面停留在登录过渡页超过
两分钟，仍有换帧，内存监控保持 `stopped=0`。期间 `notifyd` 收到断点信号 5 后重启，
`audiomxd` 后来记录 CoreMedia XPC 超时，两者的先后关系不足以判定根因。

间隔约 30 秒的两份来宾线程栈中，WindowServer 主线程和另五个线程都在系统调用
515，等待地址和参数相同，调用链包含 `libsystem_trace`。同进程另一个线程在
`libsystem_trace` → `libdispatch` → Mach 消息中。登录窗口反复采到 QuartzCore，
Finder 采到 SkyLight，Terminal 和 logd 的线程采到 `libsystem_notify`。
这些栈快照不能确定持锁线程或某条 Mach 消息的对端。

从日志中 Finder 第一次进入主程序到后续满 60 秒的首条内存采样，统计
`ended without notice: host signal 9`。卡住的一次有 15 次，未出现桌面输入助手。
同机另三次分别有 58、62、77 次，输入助手在 Finder 后 18.9、20.4、14.9 秒启动。
这三次没有出现 `notifyd` 断点。样本使用不同调试包，其中一次打开消息计时。
这组记录仅用于区分现象，仍需在同一配置下重复性能测试。

## Pad 系统剪贴板与 TextEdit

2026-12-30，SLG-W10，签名 HAP `b6abcbbfc4ab`，第四版精简服务，
`--min-free-mib 0`。只使用获准的测试文字。TextEdit 打开先前保存的
`ime42.rtf`，全选并复制，点悬浮工具的「复制」，确认提示已写入本机。
在新文稿输入 `hg42`，全选复制，在来宾中粘贴并确认只得到 `hg42`。
这一步排除来宾仍在使用原内容。再点悬浮工具的「粘贴」，经鸿蒙安全控件
把纯文本送回 macOS。按 ⌘V 后文稿出现「果子电脑」和「测试」，换行保留。
关闭并丢弃临时文稿，原文稿保留。没有查询 Pad 先前的剪贴板内容。

前一次用签名 HAP `990801086751` 点「复制」时，桌面因
`memory-free-growth` 退出。退出采样的 MemFree 为 413640 KiB，
MemAvailable 为 3606528 KiB，全机 PageTables 从 165664 KiB 增至
357052 KiB。日志显示应用监控发起清理，未证实由剪贴板引起，也未证实为系统 OOM。

## 在 Pad 的 macOS 中挂载和弹出 HFS+ 镜像

2026-12-30，SLG-W10，精简服务。测试数据来自安装器测试生成的合成镜像，
文件只包含测试字节，不启动其中的 Sample.app。

- 签名 HAP `990801086751`。在 Terminal 运行 `hdiutil attach` 打开
  `HG261230-Example.DMG`，返回 `/dev/disk4s1 Apple_HFS /Volumes/Untitled`。
  卷内读取 Test 得到 5400 字节，`touch` 返回只读文件系统。用
  `hdiutil detach disk4` 弹出后，目录消失，卷清单降至 0 行。
- 签名 HAP `b6abcbbfc4ab`。Finder 双击 `HG261230-Finder.DMG` 产生
  `/Volumes/HGVolume`，接替挂载程序的 bash 在通知前收到宿主信号 9。
  下次进入桌面时，旧卷及清单已经自动清理。
- 签名 HAP `55ac082845fc`。限定前台优先级的继承范围后，再次双击同一文件，
  日志依次出现 DiskImageMounter、sh、bash、notifyutil、sleep、open。
  侧栏和桌面出现 HGVolume，并自动打开含 Applications 与 Sample 的新窗口。
  通过来宾 `wc -c /Volumes/HGVolume/Sample.app/Contents/Alias` 读到 5400 字节。
  在桌面选中卷按 ⌘E，窗口关闭，卷图标和挂载目录消失，卷清单降至 0 行。
  后两次会话使用 `--min-free-mib 0`，其他阈值保持默认值。

## 鸿果在 Pad 的自动和原生分辨率

2026-12-30，同一台 SLG-W10，API 26，第四版精简服务。覆盖安装签名 HAP
`0bff8f9e0a32` 后，启动页读取的应用名为「鸿果」。自动模式写入
`2560x1682@273`，触控计算 `9 × 8 = 72`。这次 WallpaperImageExtension
两次以宿主信号 9 退出，背景为黄色。此前 1280 模式也见过同样现象。

启动页选择「原生」，覆盖安装 `9e1656a827c9` 后仍为「原生」。点击启动桌面，
`mac-panel` 写入 `2800x1840@273`，调试 `status` 显示 `panel=2800x1840`、
`displayError=0`。登录后可见壁纸、菜单栏、Finder、Dock，触控计算
`6 × 7 = 42`。从发送点击命令到第一次采到计算器窗口为 7.49 秒，
6.41 秒时尚未出现。含设备命令和截图开销。应用组采到 105 个进程的驻留
PSS 合计 3170370 KiB，当前组的 VmPTE 合计 210620 KiB。
随后桌面因 `memory-free-growth` 保护退出。仅凭这次测试不能断言长期稳定。

同包用 `macos-desktop --resolution auto --services lean --min-free-mib 0`
启动，调试 `status` 显示 `panel=2560x1682`、`displayError=0`。
切换时使用同一数据盘，没有重新展开 IPSW。

## 复查桌面退出阈值

2026-12-30，SLG-W10。原生模式退出前一次采样的 MemFree 为 523764 KiB，
153 毫秒后为 428068 KiB。当时 MemAvailable 仍有 3447808 KiB，
全机 PageTables 从 167412 KiB 增至 358936 KiB。日志依次记录
`stopped=1 reason=memory-free-growth` 和
`supervisorError=12 phase=memory-free-growth cleanup=requested`。由鸿果结束会话。

签名 HAP `852a706456e9` 在 Pad 覆盖安装成功。未传内存选项，第四版精简服务，
自动分辨率。启动报告中的 minFreeMiB、minAvailableMiB、maxPageTablesMiB、
maxPageTableGrowthMiB 依次为 0、1450、408、184。进入桌面后通过
`macos-limits` 将 minFreeMiB 由 0 改为 1 再改回 0。同一进程依次确认
`revision=1` 和 `revision=2`，其余值保持不变。

主机压力测试重放本次与剪贴板测试时的两组退出采样，默认继续运行。
手动启用 420 MiB 阈值会重现旧判定。低可用内存和两项页表保护仍能独立触发。

## 同一桌面的服务裁剪对照

2026-12-30，SLG-W10，26B131，自动分辨率 2560 × 1682，恢复 Finder 和计算器窗口。
按 A、B、B、A 顺序启动。A 为第四版精简配置，签名 HAP `852a706456e9`。B 是只在
本轮试验的签名 HAP `5505e1b77db4`，额外去掉 nearbyd、triald.system、milod、triald、
inputanalyticsd 和 BTServer.cloudpairing。在这版系统上，最后一项来自
`com.apple.cloudpaird.plist`，执行文件是 audioaccessoryd。恢复 A 后已核实六个配置文件都在。

从 `idroid-mac-input` 启动算起。启动数和未预告的 signal 9 取前 60 秒，使用
[服务对照工具](../tools/measure_macos_services.py)。常驻 PSS 按应用 UID 统计，单位 KiB。
进程交替发生在采集过程中，最后一列给出末次定时采样覆盖数与采样后存活数。

| 配置 | 启动数 | 未预告的 signal 9 | 25 秒 | 55 秒 | 85 秒 | 85 秒覆盖 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| A1 | 57 | 54 | 3193189 | 3038625 | 3004911 | 106/106 |
| B1 | 44 | 43 | 3423182 | 3348749 | 3348091 | 108/109 |
| B2 | 63 | 52 | 未采到 | 未采到 | 未采到 | — |
| A2 | 56 | 49 | 3241983 | 3169186 | 3011706 | 108/108 |

B2 稍后的独立样本为 3352554 KiB（108/108），不纳入同时间点比较。B 消除了
audioaccessoryd 的反复启动，但其他任务和缓存占用变化较大。未得到整体 PSS 或启动次数
稳定下降的证据。保留第四版配置，默认仍为标准服务。signal 9 的来源需要另查系统记录。
四次均见计算器恢复到屏幕下缘。A2 点击桌面后出现菜单栏，选中 Dock 的计算器再用
“窗口 → 居中”可操作。静止帧或启动进程数都不能单独用于判定卡死。

## 未返回的 Mach 接收

2026-12-30，SLG-W10，签名 HAP `5f3fa595ca5d`，第四版精简服务，
自动分辨率。启用 `--time-guest` 后登录，`macos-stacks` 的第一轮样本包含 16 个
进行中的纯接收，解析器正确关联到同线程的回溯。最长一项约 85 秒，未带发送请求。
点击 Dock 可显示菜单栏和计算器。

退出计算器再启动，在装载过程中取栈。主线程记录到发往 secinitd 的请求和发往
WindowServer 的 34003 号请求。后者已接收等待 191739 微秒。随后记录的
`host-msg` 显示从同一来宾 PID 收到 34103，接收共用 191764 微秒，调用成功。
取栈会打断线程，这组记录用于确认端口、消息和程序的关联，不能作为正常耗时样本。

## 计算器启动时的缓存与主线程采样

2026-12-30，SLG-W10，26B131，第四版精简服务，自动分辨率。
签名 HAP `852a706456e9`，每次先用 ⌘Q 确认上一进程正常退出，再点 Dock 启动。
三次从发出点击到最后一张未见窗口 / 第一张已见窗口的时间为
4.46 / 5.72、5.53 / 6.68、5.53 / 6.69 秒。通过计算器右侧的五个按钮识别完整窗口。
包含输入发令、截屏与采集间隔，不能精确到帧。

诊断 HAP `079f0ca71d6e` 用 `--time-guest Calculator,Finder,TextEdit,WindowServer`
启动桌面。四次启动各首次生成 2878 至 2879 次代码页，累计 211 至 377 毫秒。
预热段 1531 次，累计 79 至 87 毫秒。数据页 1620 次，累计 11 至 28 毫秒。
确认其余程序没有这组日志。取样开销及多线程计时有重叠，不用于衡量最终速度。

另在计算器主线程换像后用 Pad 上的 hiperf 采样，每次 5 秒，限制到该线程，
使用 `--no-inherit -s fp --callchain-useronly`。仅用 `sw-task-clock:u` 未得到可分辨的
模块。改用 `hw-cpu-cycles:u` 得 1520 个样本，无丢样。用同一安装的 dyld 索引核对，
SwiftUICore、libswiftCore 和 SwiftUI 合计约占采到的用户态周期的 35%。
另一轮用 `sw-page-faults:u --period 11` 得 3405 个样本，无丢样。约 30.25% 的缺页
落在 `cache_text::materialize` 准备可执行代码页的调用位置。缺页占比不能解释为时间占比。

## 代码页读取和预热范围对照

2026-12-30，SLG-W10，第四版精简服务，自动分辨率。继续用相同的 ⌘Q、点击 Dock 和
五个按钮判定方法复测。下表是观察窗口时主线程累计值。主缺页为宿主报告的
`majflt`，一个计数不等于一次物理磁盘读。两组均保留 `--time-guest`。

| 签名 HAP | 改动 | 首次观察到窗口，秒 | 主缺页 | 主线程 CPU，秒 |
| --- | --- | --- | --- | --- |
| `58bdca873aa9` | 未预热代码页优先通过固定的只读文件描述符 pread | 6.62、6.88、5.85 | 6594、6612、6502 | 2.98、3.16、3.00 |
| `58ed321071a9` | 恢复原读法，只把预热上限从 64 增到 128 MiB | 6.86、6.88、7.03 | 7159、6966、6948 | 2.82、2.69、2.68 |

原有 64 MiB 计时版 `079f0ca71d6e` 的一次对照为 5.69 秒、7590 和 2.83 秒。
调大预热上限后，第三次独立启动在 7.4 秒的累计首次生成次数减少到 645，
但仍需激活 3070 段预热代码，桌面第 85 秒的 UID 常驻 PSS 约 3.12 GiB（覆盖
105/106 个存活进程）。两组均未显示出稳定的窗口响应改善。保留原读法和 64 MiB 上限。

## Finder 拖放安装与独立 AppKit 应用

2026-12-30，SLG-W10，macOS 27.2.1。用 `b70fbd6` 中的计数器和开发环境的
Clang、LLD 生成独立的 macOS 应用，并封装为合成 HFS+ DMG。默认版本可执行文件
SHA-256 为 `e26a6cbc664570e064c3230b3d521b5113e1b0070d5a24646e2dcd171671075c`。

* 改动前一次 Finder 拖放报 `-8003`，Applications 留下空目录，同时记录到
  DesktopServicesHelper 收到宿主信号 9。单次失败无法确认信号来源。使用精简服务的
  诊断包 `6349868f535a`（只将来宾跟踪改为文件路径、帧和系统调用）能成功复制，
  观察到 `mkdir_extended`、`readlink` 和 `symlink`，助手退出码为 0。弹出后从
  Applications 打开 HGCT，计数器两次加一，点 Done 以 0 退出。
* `5bc8161`，签名 HAP `df2ac07f94c1`，标准服务。Finder 将同一卷中的 HGCT 拖入
  Applications，两次间将测试副本移入废纸篓。两次都得到与卷内一致的可执行文件，
  助手均以 0 退出，41 个 `oom_score_adj` 样本均为 0。弹出卷后启动该副本时，
  进程约 18 秒后收到信号 9，随后图形会话退出。监控没有记录内存停止条件。
* 签名 HAP `d23c04b20f9a`，标准服务、自动分辨率、无挂载卷，从 Applications 双击
  上一轮复制的 HGCT。47 个优先级调整值样本均为 200。点击两次 Add 1，画面从
  Clicks 0 变到 Clicks 2，点 Done 回到 Finder，来宾退出码为 0。
* 普通 arm64 的两个对照尚未通过。只用系统类但使用常量字符串的版本触发
  SIGILL，位置为 `libobjcMsgSend.dylib+0x818`。带自定义类和常量字符串的版本在
  `libobjc.A.dylib+0x21d10` 触发 SIGILL。默认版本使用来宾创建的 NSString，
  这个结果只验证所用 AppKit 控件、触控和应用生命周期。没有测试第三方软件兼容率。

## 标准服务下的 Mach 消息队列

同机 HAP `df2ac07f94c1` 的另一次启动中，输入助手出现约 12 秒后，作为会话首进程的
launchd 在兼容层收到宿主信号 11。比对签名包与未剥离调试库的可执行段，按调用点
还原出 `kevent::apply` → `ipc::peek` → `msg_size`。库内偏移 `0x13a95c` 在读取
队首消息的 complex 位时访问 `0x106600001026`。已观察到持锁线程死亡和锁恢复。
现有记录不能证明是哪次写入造成异常，也不能把该故障计为内存监控停止。

`3157211` 加入 `ohos-mach-queue.patch`。HAP `d23c04b20f9a` 使用相同配置，观察到桌面输入助手
启动后约 5 分钟。会话中记录了 17 次锁恢复，未记录队列截断或宿主故障。该轮成功启动
上述应用和 Terminal。桌面输入助手后首分钟有 265 次程序启动与 276 次未预告的宿主
信号 9，后者包括采样开始前已运行的进程。另一轮 `df2ac07f94c1` 为 283 和 274。
队列检查没有解决这些退出。构造断链的测试能验证保护路径。随后 Pad 实机复现了另一条相关栈，见下文。

## 标准服务下的 DNS、HTTPS 与 Mach 队列异常

Pad 的 mDNSResponder 通过本地套接字接收解析请求。鸿蒙的 AF_UNIX 套接字拒绝 `O_NOATIME`，适配层在收到 `EINVAL` 后仅对这类套接字去掉该标志并重试。上游 Android 解析器代理在 Pad 上缺失，鸿蒙改用系统 IPv4 解析器。另用内核套接字标识保存本地数据报的发送关闭状态，覆盖描述符别名和 fork。实机测试通过了流与数据报套接字的别名、fork、shutdown 及默认 SIGPIPE 行为。

标准服务下，最初四次查询均得到 IPv4 地址。首次 HTTPS 请求返回 curl 60，同一轮日志显示证书验证助手在启动约 0.6 秒后收到信号 9，随后三次请求返回 HTTP 200。在测试包中将信任助手纳入优先级保留范围后，重新拉起助手的独立 HTTPS 请求均通过系统证书验证。此前也对系统容器管理服务做了相同范围的优先级调整，下一轮会话中观察到该服务保持运行。标准服务整体仍有每分钟数百次未预告的信号 9 退出，系统发出这些信号的具体原因仍在排查。

另一轮标准服务会话运行约 6 分钟后，日志记录端口 17 的消息队列修复。随后 `audioaccessoryd` 和 `launchd` 均因 SIGSEGV 退出。用与签名 HAP 可执行段校验一致的带符号文件定位到 `shm::alloc_impl`。故障地址 `0x100000023` 等于该端口的消息归属标记，分配器把它读作下一空闲块地址。当时宿主内存保护的停止计数为 0。这说明队列检查发现问题时，共享分配器的空闲链表也已受到影响。该故障与前述信号 9 分别跟踪。

在同一台 Pad 安装共享块归属修复包（签名 HAP SHA-256 前 12 位 `cb58216a1288`），
用标准服务进入桌面，屏幕显示 Finder、Dock 和菜单栏。Terminal 的系统解析与
HTTPS 测试返回 curl 0。一次锁恢复后，分配器记录截断 128 字节分配档的异常链，
会话继续处理消息和显示帧。此轮没有记录 `launchd` 的 SIGSEGV。约 3 分 27 秒后，
GPU 子进程的控制连接断开，应用记录 `phase=gpu-exit errno=32`，随后监督进程
清理会话组。GPU 退出原因和最先造成空闲链异常的路径仍待确认。

块归属测试核对不同端口代次、重复释放和同时入队与释放的互斥。分配器测试用 QEMU
核对分配档、精确大小的页块复用和派生并发。QEMU 接受 `MADV_REMOVE` 但样本中共享页
仍保留原数据，故该轮清零断言限于分配器显式清零的首段。Pad 的 shell 拒绝执行独立
测试程序。Pad 上的运行结果来自签名 HAP 的真实桌面进程。

同一 HAP 第二轮使用标准服务，约 4 分钟后再次出现 `gpu-exit`。在图形子进程退出前，
记录的可用内存为约 3.35 GiB，图形子进程与主应用的 `oom_score_adj` 均为 0。
宿主进程的终止来源仍未确认。采用空闲链头二次读取的后续 HAP（`76561279c3d0`）
在同一台 Pad 上连续运行约 6 分 40 秒。全程未记录队列截断、共享分配器截断或
`launchd` 的宿主故障。手动结束时，图形进程记录控制端关闭，监督进程记录会话清理。

用签名测试包 `dd1a3c9c839c` 在 Pad 的标准服务会话中主动关闭一次本应用的图形
连接。约 0.8 秒后，日志记录旧监督进程退出并开始重启桌面。新启动的 launchd、
WindowServer 和图形进程均使用新 PID。重新登录后可见 Finder、Terminal 和 Dock，
该帧呈现黑色背景和空白菜单栏区域。该用例覆盖从图形连接中断到重开桌面的流程。
三分钟内重复失败的处理在 `tests/gpu_control.cpp` 中验证。受控关闭代码只在
签名测试包中启用。交付包的签名 HAP SHA-256 前 12 位为 `f9779ab134eb`。

## iDroid 移植的调试包安装

2026-12-29 在 SLG-W10 平板（HarmonyOS 7.0.0.130，API 26）安装了含
`ikernel-host` 探针的 ARM64 调试包。SDK 验签通过，`hdc install -r` 返回
`install bundle successfully`。用 `bm dump -n app.hackeris.honguo` 回读顶层包名、
版本 `0.1.0 (1)` 和应用 ABI `arm64-v8a`。该包 SHA-256 为
`ae78c699a5451fc6d8a3ae11e5222ae47fb6c138e9a282c8569dc2c3e735446d`。
这条记录只验证安装。后续重构建的 HAP 应单独核对摘要和设备结果。

## iDroid 宿主与自有 Mach-O

2026-12-29 从 Honguo `93c7463` 建独立工作树，使用 iDroid `a749a5a` 及受控补丁，
以空缓存分别构建模板未签名 HAP 和 Honguo 调试签名 HAP。后者 SHA-256 为
`03e298e7346188ec87a8994d1bf06212ada1dee3cb143d2b88d0bc97201879dd`。
SDK 验签通过，SLG-W10（HarmonyOS 7.0.0.130，API 26）安装和包信息回读成功。

| 检查 | 实际结果 |
| --- | --- |
| `status --cold` | `memory=false darling=false ikernel=true`，本次检出没有准备旧 Sandbox 依赖。 |
| `ikernel-host` | `status=0 stage=ok checks=6`，主进程与子进程不同。 |
| `ikernel-cli --cold` 和 `ikernel-cli` | 两次均 `status=0 stage=exited exit=42 signal=0 stdout=Honguo ikernel`，执行进程不同。 |
| 早期 `cli` | `status=0 stage=ok stdout=Honguo CLI`。 |

调试样例只有自有代码与一页空缓存。实际系统的 `dyld`、共享库和桌面不在本次验收内。
在此前的真机迭代中，原始文件映射装载代码段返回错误码 22，改用应用获准的匿名页，
写完后发布为 RX。鸿蒙保留硬件指针认证状态。[构建与复验](../README.md#ikernel-命令行验收)

## 早期自有运行时

在 HarmonyOS API 26 的 ARM64 Pad 上，用同一个调试签名 HAP 验证了动态 CLI、
跨进程 Mach 消息和触摸重绘。样例均由项目源码构建为 macOS ARM64 Mach-O，并在
HarmonyOS 端装载执行。

| 阶段 | 真机验收 |
| --- | --- |
| M1 动态 CLI | 主程序通过 dylib 绑定调用源码构建的 `write` 入口。宿主传入 `argv[1]`，接收 stdout，主程序返回退出码 `0`。计算、数据段和单指针动态绑定样例一并通过。 |
| M2 跨进程 Darwin 服务 | Mach-O 调用 `mach_msg`，请求经本机 Unix socket 交给独立的 NativeChildProcess。无效目的端口先返回错误，合法请求回包 `42`，并核对不同的 PID 和服务连接关闭。连续运行两次获得两个服务进程。 |
| M3 轻量 GUI | Mach-O 调用 `CGContextFillRect`，宿主 Canvas 显示矩形。触摸坐标重新进入 Mach-O 后，矩形从 `(16,18)` 移到 `(144,88)`，大小为 `96 × 40`。触摸前后都核对了画布像素。 |

M1 采用内置 dylib、导出字典树和普通非惰性指针绑定，`write` 通过自有
Darwin ARM64 trap 入口接入宿主。M2 使用 Mach 消息头和一对样例端口名，
服务按每次调用独立启动。M3 接入单个 Core Graphics 绘制接口，并通过
ArkUI 转换坐标后上屏。通用 `dyld`、Mach port 权利管理、AppKit 窗口和第三方
应用兼容性分别需要额外验收。
[XNU Mach 消息定义](https://github.com/apple-oss-distributions/xnu/blob/main/osfmk/mach/message.h) ·
[Apple CGContextFillRect 文档](https://developer.apple.com/documentation/coregraphics/cgcontext/fill%28_%3A%29-7a0rk?language=objc)

## 复验

按 [构建说明](../README.md) 安装签名 HAP 后，运行 CLI 样例并核对输出与输入、
退出码 `0`。连续运行两次 Mach 消息样例，核对回包和不同的服务 PID。运行图形
样例后点击画布右上角，核对矩形的位置变化。日志标签为 `DarwinCore`。

## Darling 命令行启动

2026-12-05 在 HarmonyOS `7.0.0.111`（API 26）ARM64 Pad 上，用 Honguo 调试 HAP
内嵌的 Sandbox 和配套 Darling 运行时，三次以新前缀冷启动自有动态 Mach-O
`boot-main`。运行时补丁由提交 `a671e257172ea557624cafa8d8448d48700b9159` 收录。
[构建与复验命令](../ports/darling/README.md)

| 轮次 | 请求 ID | 客体退出 | 关闭与清理 |
| --- | --- | --- | --- |
| 开启 Sandbox 跟踪 | `honguo-1796403864-2101507` | `23` | 通过 |
| 普通冷启动 | `honguo-1796403903-2102228` | `23` | 通过 |
| 保留运行时部署后，走普通调试入口 | `honguo-1796405187-2107853` | `23` | 通过 |

三轮 stdout 均包含下列内容。

```text
honguo-darling-main argc=3
arg1=<honguo>
arg2=<two words>
```

每轮 `shutdown.exit=0`，前缀残留列表为空。Ability 结果均为
`status=0 stage=darling-boot exit=0 signal=0 cleanup=0 killed=0`。最后一轮复验前，
已将部署的运行时文件回读并与配套 rootfs 中的六个二进制条目及启动脚本逐字节核对。

| 制品 | SHA-256 |
| --- | --- |
| `honguo-debug-signed.hap` | `54248d692c407c3b661a5cde56855d6a4014019023f28030be231799eabff696` |
| `darling-rootfs-v1.tar` | `5a516dd32a0ade27f20ec93c2e2576bca54b9510c7c5c3f4a8e028f347483cd9` |
| `boot-main` | `495221af8200acc73978cfcba45ed3712eac5f6515b31d756f64a7b5b671b6ef` |

本地原始材料位于 `.local/darling-2a/bootstrap-rpc/`。三轮对应
`pad-dyld-inline.9xzwFl/`、`pad-dyld-inline.cxCBdb/`、
`arm64-main/pad-installed.sC8mi2/`，配套制品与校验清单位于 `arm64-main/`。

本次启动覆盖了 `libpthread` 初始化和 Darling 系统服务之间的真实 Mach IPC。

## 独立客体 Mach IPC

2026-12-07 在 HarmonyOS `7.0.0.130`（API 26）ARM64 Pad 上，使用 `darling-ipc`
连续运行两轮。每轮在新的 Darling 前缀启动客户端，由 `launchd` 启动独立的 Mach-O
服务端。客户端通过 `bootstrap_look_up` 取得端口，用 `mach_msg` 发送 `41` 并收到
`42`。移除服务后查找返回 `BOOTSTRAP_UNKNOWN_SERVICE`，重新注册后由新的服务端 PID
再次回复 `42`。 [构建与复验](../ports/darling/README.md#mach-ipc-复验)

| 请求 ID | 客户端 PID | 首次服务端 PID | 重启后服务端 PID |
| --- | ---: | ---: | ---: |
| `honguo-1796654909-3756470` | 20507 | 20513 | 20520 |
| `honguo-1796654934-3757492` | 20904 | 20914 | 20921 |

两轮 `ipc.exit=0`、`shutdown.exit=0`，前缀残留列表为空，Ability 报告
`status=0 stage=darling-ipc exit=0 signal=0 cleanup=0 killed=0`。既有 `darling` 调试
命令在同一设备上也回归通过，`boot-main` 返回 `23`。本次使用已启动的 Ability
接收调试命令。该系统版本上，冷启动 Ability 时的 `status` 请求未产生调试结果。

Debian 13 ARM64 系统虚拟机使用相同的 Mach-O 和 Darling 运行时完成了对照。客户端 PID
为 755，两次服务端 PID 分别为 763 和 773。首次回包、端口注销、重新回包及关机清理均通过。

| 制品 | SHA-256 |
| --- | --- |
| `honguo-ipc-debug.hap` | `7148732404f4ad1d4e20dcb82c99ff7243af94179d04b2109dc26263df3eee16` |
| `darling-rootfs-v1.tar` | `cd402dbd171610eeb243e4a3f9587534b497fb155b28034b70efe7e52d9242f1` |

本地原始材料位于 `.local/darling-ipc/`。Ability 日志为 `pad-final-one.log` 和
`pad-final-two.log`，客体结果在 `pad-final-evidence-one/` 和
`pad-final-evidence-two/`，Linux 对照在 `vm-accepted/serial.log`，rootfs 在 `fixture3/`。
