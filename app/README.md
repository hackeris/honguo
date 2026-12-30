# 鸿果（Honguo）

工程目录为 `app/`，应用包名为 `app.hackeris.honguo`。新路线将 iDroid 的
`ikernel` macOS 路径移植到 HarmonyOS。常规桌面构建只使用 `ports/idroid/`。
`ports/sandbox/` 和 `ports/darling/` 仍供早期启动、内存和 IPC 回归脚本使用。
启用 iDroid 后，这些探针默认关闭。只有在调试构建中显式开启 `HONGUO_WITH_DARLING_PROBES`
并准备对应源码，才会把旧探针编入同一个 HAP。

[macOS 用户态移植路线](docs/roadmap.md) · [与 iDroid 的差异](docs/idroid-macos-alignment.md) · [iDroid 上游合并](ports/idroid/README.md) · [Darling 构建与真机复验](ports/darling/README.md)

## 构建带 iDroid 的 HAP

先按 [iDroid 源码与升级流程](ports/idroid/README.md) 准备锁定的源码。
图形版本还需要同一提交的客体组件和两套 Rust 依赖，详见[图形构建](ports/idroid/gpu/README.md)。
在仓库根目录执行以下命令，`GUEST_ZIP` 指向 [guest.lock](ports/idroid/guest.lock) 对应的原始制品。

```bash
port=app/ports/idroid
python3 "$port/upstream.py" prepare
python3 "$port/guest.py" --archive "$GUEST_ZIP"
python3 "$port/gpu/build.py"
python3 "$port/gpu/build.py" resolve
```

然后进入 `app/` 按[构建步骤](#构建)生成 HAP。更新版本锁或补丁后重新准备对应输入。
图形版 HAP 应包含 `libhonguo_ikernel.so`、`libhonguo_installer.so`、
`libhonguo_graphics.so` 和 `libreims_vgpu.so`。安装签名包后用 `status` 核对
`ikernel=true`。只有内置样例的 HAP 无法启动真实系统。

## 内置回归样例

Native 层按 Mach-O 的虚拟地址差装载内置映像，将代码页设为 RX、可写数据页
设为 RW，然后调用 `LC_MAIN` 指向的入口。

- 「运行样例」执行 `madd` 和 `ret`，预期返回 `42`。
- 「运行数据段样例」通过 PC 相对寻址修改 `__DATA` 中的计数器。同一次装载
  预期返回 `41` 和 `42`，重新装载预期返回 `41`。
- 「运行动态库样例」分别装载主程序和内置 dylib，根据导出字典树和非惰性
  绑定记录填入 GOT，再将 GOT 页设为只读。主程序两次调用 dylib 的加法函数，
  预期返回 `42` 和 `11`。当前样例支持单个 dylib 依赖和一个普通指针绑定。
- 「运行 CLI 样例」将输入作为 Mach-O 主程序的 `argv[1]`。主程序动态调用
  自建 `libSystem.B.dylib` 的 `write` 入口，宿主接收 stdout，界面显示
  输出和退出码。默认参数是 `Honguo CLI`，预期退出码为 `0`。
- 「运行 Mach 消息样例」由 Mach-O 客户端调用动态库中的 `mach_msg`，
  通过宿主转发 32 字节请求给 NativeChildProcess 服务。样例分配一对固定端口名，
  按请求和回包的消息头校验端口与消息 ID，并检查无效目的端口和服务连接回收。
  验收值是回包 `42` 和两个不同的进程号。
- 「运行图形样例」动态调用 Core Graphics 的 `CGContextFillRect`，由 ArkUI
  Canvas 显示 guest 计算的矩形。点击画布后，点击坐标会传入 Mach-O 并触发重绘。

执行失败时，界面显示阶段和可用的 errno。

## macOS 窗口样例

在 `app/` 执行 `tools/prepare-minimal-app.sh` 后重新构建 HAP。脚本校验固定版本的
上游源码，使用 DevEco SDK 的 Clang 和 Mach-O 链接器为 macOS ARM64 交叉编译，
将产物放入本地的 rawfile 资源目录。样例是 hippietrail 的
[Minimal App](https://gist.github.com/hippietrail/2997e7e77e20368883a74a6a30e836d0/924d871f608aac745fe9ce2b947bce4c1fa95719)，
许可证为 [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/)。

在真机点「打开 macOS 应用」。Mach-O 的 `main` 注册应用和窗口委托，并调用
`NSWindow` 创建标题为 `Minimal App` 的 400×300 点内容窗口。鸿蒙将其呈现在
独立子窗口中。点击标题栏关闭按钮会调用 Mach-O 中的 `windowShouldClose:`。
当前实现面向这个固定样例的经典 dyld 重定位、Objective-C 消息与窗口生命周期。

## 跨进程内存探针

在 `app/` 运行 `tools/prepare-memory-probe.sh` 后重新构建调试 HAP，页面会显示
「运行跨进程内存探针」。服务端通过继承的 Unix socket 发送拷贝请求，目标子进程用
Sandbox 的同进程内存原语执行。探针覆盖路径回填、Mach 消息结构往返、跨页访问、
无权访问的地址、部分写入和目标连接退出。通过时 `DarwinCore` 日志记录 `checks=127`。
Darling 的启动补丁和本机复验命令见 [Darling 移植记录](ports/darling/README.md)。

## Ability 调试入口

调试 HAP 接收 `honguoCommand` 和 `honguoRequestId` 两个 Want 参数。运行
`status` 查询调试能力，`cli` 执行内置动态 CLI，`memory` 执行内存探针。
`darling` 在嵌入的 Sandbox 引擎内运行 Darling 启动探针，`darling-ipc` 在同一
Darling 前缀内验证两个 Mach-O 进程的端口查找、请求回包和服务重启。
`memory` 使用上节说明的 Sandbox 源码准备步骤。每个请求在 `HonguoDebug` 日志中
记录请求 ID、冷启动或热启动、执行阶段和结果码。

```sh
target=YOUR_HDC_TARGET
tools/run-debug-command.sh "$target" status --cold
tools/run-debug-command.sh "$target" cli
tools/run-debug-command.sh "$target" memory
tools/run-debug-command.sh "$target" darling --cold
tools/run-debug-command.sh "$target" darling-ipc
```

脚本用 `hdc shell` 启动 Ability，等待相同请求 ID 的终态并按结果退出。
直接执行时，将整条 `aa` 命令作为一个参数传给 `hdc shell`。
请求 ID 由 1 至 48 个字母、数字、下划线或短横线组成。命令由固定列表解析。
[华为 aa 工具文档](https://developer.huawei.com/consumer/cn/doc/harmonyOS-guides/aa-tool/)

`darling` 需要准备 Sandbox 引擎源码、重新构建调试 HAP，并向应用数据推入配套的
ARM64 rootfs。附加 `--trace` 可采集 Sandbox 分发日志，日志写入应用私有目录，
单次请求最多 8 MiB。 [Darling 真机复验](ports/darling/README.md#在-honguo-中运行)

`darling-ipc` 使用额外构建了 Mach IPC 样例的 rootfs。
[Mach IPC 构建与验收](ports/darling/README.md#mach-ipc-复验)

### ikernel 宿主探针

签名调试 HAP 的 `ikernel-host` 使用独立 NativeChildProcess 和通过 FD 传入的 Unix socket。
子进程执行自有 ARM64 样例，依次验证匿名映射从 RW 切换到 RX、`fork` 后共享映射读写、
`SIGSYS` 信号处理、`seccomp` 过滤器注册、客体 `x16` 入参和 `x0/NZCV.C` 回写，
以及宿主地址上的系统调用。探针无需 macOS 镜像。

```sh
tools/run-debug-command.sh "$target" ikernel-host --cold
tools/run-debug-command.sh "$target" ikernel-host
```

成功时日志包含 `status=0 stage=ok checks=6`，且 `server` 与 `target` PID 不同。
失败时 `stage` 指向首次未完成的检查，`status` 记录错误码。

### ikernel 命令行验收

```sh
tools/run-debug-command.sh "$target" ikernel-cli --cold
tools/run-debug-command.sh "$target" ikernel-cli
```

此命令启动专用 NativeChildProcess。子进程为每次执行创建独立测试目录，
用 iDroid 装载自有 Mach-O、最小引导程序和空映射，核对 `argv[1]`、Darwin
`getpid`、`close(-1)` 的进位标志和错误码、`write` 与 `exit`。
预期为 `stage=exited`、`exit=42 signal=0 stdout=Honguo ikernel`。
`macos-echo` 另用已安装的 macOS 系统执行 `/bin/echo`，没有系统时返回 `-ENOENT`。

### Pad 安装与系统命令

在 `app/` 执行。先确认 `target` 指向调试签名允许的平板。安装后在 Honguo 中从
文件选择器打开[基线配置](ports/idroid/macos.json)指定的原始 IPSW。由 Pad 校验并
安装系统。安装器要求镜像之外至少再有 35 GiB 可用空间，已安装的系统不会被覆盖。
调试命令 `macos-install` 从应用私有 `files/` 目录读取同名原始文件。

```bash
hdc -t "$target" install -r entry/build/default/outputs/default/entry-default-signed.hap
hdc -t "$target" shell bm dump -n app.hackeris.honguo
tools/run-debug-command.sh "$target" status --cold
tools/run-debug-command.sh "$target" ikernel-gpu
# 完成 Pad 端安装后
tools/run-debug-command.sh "$target" macos-echo
tools/run-debug-command.sh "$target" macos-shell
tools/run-debug-command.sh "$target" macos-metal
```

`macos-shell` 使用系统 shell 依次启动三个可执行文件。`macos-metal` 在客体内创建
Metal 设备和队列，提交缓冲区写入并检查数据与边界。通过条件见
[Pad 验收与排查](docs/compatibility-validation.md)。`macos-desktop` 启动桌面会话，
`macos-stop` 关闭本次会话。收到一帧只能证明显示链路有输出，桌面验收还需要检查画面和实际操作。

### 桌面操作

进入桌面时，主窗口自动切换到全屏。平板隐藏鸿蒙系统栏，分屏保留宿主布局。
macOS 的菜单栏和 Dock 由客体绘制。启动页可以选择桌面分辨率。应用会记住选择，
每次启动时按显示器尺寸计算。旋转或缩放窗口时等比显示收到的画面。
切换分辨率需重启桌面，已安装的系统和文稿保留。

| 分辨率 | SLG-W10 横屏 | 用途 |
| --- | --- | --- |
| 自动（默认） | 2560 × 1682 | 参考 iDroid，长边最多 2560 像素，按屏幕密度选择缩放 |
| 原生 | 2800 × 1840 | 优先清晰度。受显示协议限制，单边不超过 4096，总像素不超过 8294400 |
| 1920、1600、1440、1280 | 1920 × 1262 至 1280 × 840 | 限制长边，以单倍密度运行，可减少图形内存占用 |

调试命令可用 `--resolution auto|native|1920|1600|1440|1280` 或
`--ps honguoResolution native` 单次指定。命令行省略参数时使用自动模式，
不改变启动页的选择。用 `tools/run-debug-command.sh "$target" status`
查看实际接收尺寸 `panel`、帧计数 `frames` 和 `displayError`。

轻点右侧的半透明浮球展开工具，拖动可以移到别处。使用工具后工具条保持展开，点击右箭头收起。
退出桌面时恢复原窗口布局。

| 工具 | 操作 |
| --- | --- |
| 触屏、触控板、鼠标 | 默认发送原生多点触摸，切换后记住选择。触控板相对移动。鼠标模式轻点单击，单指拖动，双指交给客体触控板识别右键和滚动。 |
| 键盘 | 显示或关闭悬浮键盘。拖动上方短横条可移开键盘。先点修饰键再点字母，例如 ⌘ 和 S。组合键只作用于下一次按键。字符由客体键盘布局决定。 |
| 文 | macOS 登录后，点文稿中的输入位置，再打开鸿蒙输入法。选词后输入中文，收起输入法恢复来宾键盘布局。 |
| 共享剪贴板 | 登录后，点「粘贴」将本机纯文本送入 macOS，再在目标窗口按 ⌘V。反向操作时先在 macOS 复制文字，再点「复制」写入本机剪贴板。 |
| 下载文件夹 | 在 macOS 的「下载」与本机之间传输文件，也可以从启动页进入。 |
| 全屏 | 恢复进入桌面之前的窗口，或重新全屏。分屏和原本已处于沉浸式的窗口不显示这个操作。 |
| 电源 | 立即停止当前桌面会话。停止前请在 macOS 内保存工作。 |
| 向右箭头 | 收回工具条。 |

「文」使用 macOS 的 Unicode Hex Input。候选字在本机选择，只向来宾提交确认的文字。
每次和等待发送的文字合计最多 256 个基本多文种平面字符。表情等需要代理对的字符
可用共享剪贴板。登录页请用内置悬浮键盘。

每次剪贴板传输最多 65,534 个 UTF-8 字节。只取第一项中的纯文本，不跟随文件链接。
本机读取使用系统安全粘贴控件的临时授权。登录后输入服务可能晚于桌面就绪。

触屏和鼠标模式轻点顶部时，应用向当前 macOS 会话的 Aqua 助手查询菜单栏高度。
可见时在菜单标题上发鼠标点击，隐藏时点顶边仅将指针移到屏幕顶端。
助手不可用、250 毫秒内未响应、拖动或多指操作时按当前模式处理。
Android 的系统拖动阈值在 ArkUI 上没有直接对应，暂按 8 vp 区分点击和拖动。

### 下载文件夹

选择「从本机导入」，在系统文件选择器里选一个或多个本地文件。导入完成后，
在 Finder 的「下载」中进入同一目录打开文件。重名时保留原文件，给新文件加编号。
反向传输时，点文件再选「保存到本机」，在系统选择器指定新文件的位置。
应用只使用这次选择授予的文件访问权。

点文件夹进入下一级，点右侧省略号可重命名或删除。删除会立即移除目录中的全部内容，
不会放进 macOS 废纸篓。传输用于普通文件，不跟随链接。若在 Finder 中修改了目录，
请点右上角的刷新按钮。传输时请让本应用留在前台。

### 提取 DMG 里的应用

把单个未加密的 DMG 导入「下载」顶层，点文件，再点「提取应用」。支持的 HFS+ 和
APFS 镜像会把顶层可见的 `.app` 提取到相邻的同名文件夹，例如
`Demo.dmg` 对应 `Downloads/Demo`。若目标已存在，请先重命名。提取后可在 Finder 中
打开目录，自行决定是否运行或移到「应用程序」。

沿用 iDroid 的提取限制，镜像文件和提取内容各不超过 4 GiB，镜像逻辑大小不超过
16 GiB。不会打开应用或执行安装脚本。分卷、隐藏镜像和安装器包不在此操作的范围内。

### 在 macOS 里打开磁盘映像

在 Finder 里双击受支持的未加密 DMG，挂载后可从侧栏或桌面打开只读卷。
也可以在终端运行 `hdiutil attach ~/Downloads/示例.dmg`。查看结束后，在 Finder
中选中卷按 ⌘E，或用 `hdiutil detach` 加上实际的挂载点。
鸿果在 Pad 上将卷内容展开到临时目录，需要额外的可用空间。弹出后清理临时目录，
原始镜像保留。上面的「提取应用」则会把文件保存在下载目录。

### 安装测试应用

用 Finder 打开未加密的 DMG，把应用拖入「应用程序」，弹出卷后再从「应用程序」
双击。可以用[源码仓库中的 AppKit 计数器](ports/idroid/README.md#appkit-计数器)验证这条路径。
Pad 已验证使用系统类和运行时字符串的版本。普通 arm64 的常量字符串和自定义类
还有启动兼容问题。若复制中断，要先确认目标应用包是否完整。

### 桌面声音

进入桌面后，macOS 的 iDroidAudio 驱动通过应用私有套接字向 OHAudio 输出声音。
输出使用当前 Pad 的媒体设备。macOS 音量只调整鸿果的播放增益，Pad 媒体音量仍由
HarmonyOS 管理。切到后台或关闭桌面会断开音频连接，恢复前台后接收新样本。
目前只接通输出，没有启用麦克风。

### 调试版桌面服务配置

```bash
tools/run-debug-command.sh "$target" macos-desktop --services lean
tools/run-debug-command.sh "$target" macos-stop
tools/run-debug-command.sh "$target" macos-desktop --services standard
```

调试版安装 macOS 后，启动页可以打开“精简后台服务”。开关默认关闭，只影响从当前页面手动启动的桌面。
它不影响系统自检、镜像安装或调试命令。调试 Ability 接受 `--ps honguoServices lean` 或 `--ps honguoServices standard`。
未指定时使用 iDroid 标准配置。切换前先关闭桌面，等待会话结束。
服务配置在启动 `launchd` 之前生效，不能通过 `macos-limits` 在运行中改变。

精简配置用于本地文件和桌面交互测试。它关闭定位、无线硬件、系统下载、Spotlight、照片、
通知、专注模式、日历、实时活动、应用预测和部分跨设备同步服务。第四版恢复本地音频输出
及组件注册，仍关闭蓝牙和 USB 音频等服务，保留输入法菜单、辅助功能、账户、屏幕捕获
和下载调度。安装软件、测试更新、
系统设置或相关功能时请使用标准配置。精简服务能减少部分反复唤起，进程仍可能被系统终止。
两种配置共用同一数据盘。切换由 Pad 上的 fwprep 使用原始服务定义更新启动缓存和目录，
无需重新传输或解包 IPSW。名单和版本号见 [services.go](ports/idroid/ohos/installer/services.go)。

### 调试版桌面内存参数

`macos-desktop` 在 `onCreate` 和 `onNewWant` 都读取下表参数。桌面正在运行时，
用 `macos-limits` 修改一个或多个值。未传的字段沿用本次会话的值，下次新建会话用默认值。
不写配置文件，无须重新打包。仅 Debug 版本接收这些命令。

| 脚本参数 | Ability 参数名 | 默认 MiB | 含义 |
| --- | --- | ---: | --- |
| `--min-available-mib` | `honguoMinAvailableMiB` | 1450 | 系统 MemAvailable 低于该值时结束会话 |
| `--min-free-mib` | `honguoMinFreeMiB` | 0 | 默认关闭。启用后检查系统 MemFree 是否低于该值 |
| `--max-page-tables-mib` | `honguoMaxPageTablesMiB` | 408 | 系统 PageTables 达到该值 |
| `--max-page-table-growth-mib` | `honguoMaxPageTableGrowthMiB` | 184 | 系统 PageTables 相对启动时的增量达到该值 |

后三项中同时满足两项才结束会话。默认只在两个页表阈值同时达到时触发这一组保护。
修改阈值保留最初的页表基线。每项为非负整数 MiB，
0 关闭该指标。降低可用内存门槛或提高页表门槛可能导致系统回收进程。
Honguo 不拦截 `launchd` 的派生请求，也不按服务名延迟启动。

```bash
# 终端一启动桌面，脚本会等待画面
tools/run-debug-command.sh "$target" macos-desktop --min-free-mib 600 --max-page-tables-mib 350
# 终端二修改同一会话，回执包含 PID、revision 和四个生效值
tools/run-debug-command.sh "$target" macos-limits --min-available-mib 1600
# 也可直接传 Want 参数，每次用独立的 honguoRequestId 关联日志
hdc -t "$target" shell "aa start -a EntryAbility -b app.hackeris.honguo --ps honguoCommand macos-limits --ps honguoRequestId live-1 --ps honguoMinFreeMiB 620"
hdc -t "$target" shell "hilog -x -T HonguoDebug" | grep 'id=live-1 '
```

`stage=limits-applied` 由监督进程确认后返回。非法参数返回 -22，当前没有运行中的桌面时
`macos-limits` 返回 -2。需要重新冷启动时先用 `macos-stop` 结束当前桌面，再对
`macos-desktop` 加 `--cold`。脚本的画面等待超时只结束观测，不结束桌面。

### 测量整个应用的内存

在运行中的 Pad 上采样，结果只保留 Honguo 的进程汇总与系统内存计数。

```bash
python3 tools/measure_macos.py "$target"
python3 tools/measure_macos.py "$target" --details
```

脚本按包名查 UID，在 `hidumper --mem --prune` 前后各采集一次进程表。
`residentPssKiB` 累加匹配 PID 的 Total Pss 减 SwapPss，排除前后名称变化的 PID。
`totalPssKiB` 将 SwapPss 计回。常驻值下降时同时核对总值，区分占用减少与页面换出。
`stableResidentPssKiB` 和 `stableTotalPssKiB` 仅包含两次均在且同名的进程。比较 `before`、`after`、
`pssSamples`、`stableSamples`、`changed` 判断覆盖情况。图形内存可能已经记入
PSS，不能再加一次。`appPageTablesKiB` 单独汇总第二次进程表中能核对 UID 的
`VmPTE`，覆盖数为 `pteSamples`。加 `--details` 可按 PID 对照常驻 PSS 与
`pageTablesKiB`。只采到页表的进程没有 PSS 字段，只采到 PSS 的进程页表值为
`null`。同一 PID 前后名称发生变化时，页表仍计入第二次的合计，明细不做匹配。
一次采样耗时数秒，无法据此推断精确峰值。

### 定位桌面启动等待

调试包默认记录帧、内存、进程装载和正常退出事件。`host-exec` 的 `ms` 与显卡队列
快照使用同一宿主单调时钟。`host` 是宿主进程号，`guest` 是客体进程号，
`loadUs`、`holdUs`、`setupUs` 分别记录进入换像函数后的装载、等待恢复和剩余准备耗时，
单位为微秒。这些阶段在进入 dyld 之前完成，未包含点击到换像、应用自行初始化或窗口显示。
`host-exit` 只能记录经过客体退出路径的进程，判断 OOM 还需要设备内核日志。

调试包在应用私有目录保留 `honguo-boot.log` 与 `honguo-gpu.log`。每段最多
4 MiB，`.previous` 是本次会话轮转时留下的一段，`.last-session` 是上一会话
结束前的最后一段。桌面自动恢复后，可从 `.last-session` 查旧会话的退出顺序。

要比较服务启动和退出频率，分别保存两个会话的 `honguo-boot.log`，并选择同样的
桌面分辨率、恢复的应用和测量起点。例如在 `app/` 下运行

```bash
python3 tools/measure_macos_services.py "$boot_log" --after idroid-mac-input --seconds 60
```

窗口从该程序首次 `host-exec` 到满 60 秒后的第一条内存采样。脚本按宿主 PID、
来宾 PID 和程序名统计启动，排除中转的 xpcproxy。退出记录没有精确时间戳，
`unannouncedSignal9` 按日志顺序统计窗口内未预告的宿主信号 9，可能包含窗口前
已经启动的进程。缺少起点、采样不满或提前触发保护时返回错误。
系统内存字段均为全机指标。用上面的 `measure_macos.py` 单独核对应用用量。

### 定位进程启动中的等待

调试包可在启动桌面时加 `--time-guest TextEdit,Calculator`。对应 Ability 参数
`--ps honguoTimeGuest TextEdit,Calculator`，不能与 `--trace-guest` 同时使用。
它只给选中的程序开启 Mach 消息计时。正常启动不会开启计时或额外的驻留页检查。

```sh
tools/run-debug-command.sh "$target" macos-desktop --time-guest TextEdit,Calculator
# 在 Pad 上打开选定应用，等窗口出现后取回日志
mkdir -p .local
base=/data/storage/el2/base/haps/entry/files
hdc -t "$target" file recv -b app.hackeris.honguo "$base/honguo-boot.log" .local/boot.log
python3 tools/measure_macos_waits.py .local/boot.log --window-ms 5000 --receives
```

`host-msg` 只记录耗时至少 20 ms 且已返回的调用。提前失败的发送没有记录。
时间从 `host-exec` 进入 dyld 开始。工具按宿主 PID 和换像分组，默认只分析主线程
前 10 秒内完成的调用。可加 `--host` 限定宿主 PID。总计包含发送及同次调用内的接收，
不包含用 `--receives` 单列的纯接收（可能是空闲等待）。收发缓冲区分离的向量请求
在上游分两次提交。一次调用内也可能接收无关的消息。`to` 表示消息入队时持有接收权的
来宾 PID，`from` 来自取出的消息。未知为 -1。报文内容不会写入这些计时行。
日志轮转、传递端口、超时、消息过大和服务重启都可能造成信息不完整。

同一选项还会按宿主 PID 输出 `host-cache`。时间起点为进入 dyld，沿用已有的 Mach
调用取样，无定时唤醒。采样间隔至少半秒，满 8 秒后的首次取样即结束。长时间没有
Mach 调用会缺样。每行累计成功处理的次数与微秒数，包括首次生成代码页（`cold`）、
启用预热段（`packed`）、开放数据页（`data`）和整段权限变更（`protect`）。每次
处理可涉及多页。时间包含锁竞争和等待调度，线程间可重叠，不能当作 CPU 时间，
也不能与 `host-msg` 直接相加。读取计数的瞬间其他线程也可能正在更新。

下列命令只供调试包使用。`--trace-guest` 按可执行文件名开启 iDroid 的系统调用入口和返回日志，
还会启用全局装载和 IPC 细节、缺页计数、映射和驻留页检查。比较运行速度时使用默认日志。
详细日志写入应用私有目录 `files/honguo-boot.log`，达到 4 MiB 后保留一份轮转文件
`honguo-boot.log.previous`。日志可能包含客体信息，不加入 Git。

```bash
tools/run-debug-command.sh "$target" macos-desktop --trace-guest systemkeychain
# 在另一个终端，从本次 launchd 的后代进程中选取需要检查的宿主 PID
hdc -t "$target" shell "ps -e -o uid,pid,ppid,comm"
tools/run-debug-command.sh "$target" macos-stacks --guest-host-pid "$pid"
```

`macos-stacks` 请求 iDroid 内置的线程回溯。它只作用于同 UID 的本次 launchd 或其后代进程，
要求目标已经安装回溯信号处理函数。返回成功表示请求已发出。回溯时目标线程短暂停顿，
需在分析耗时时排除取样区间。调用不需要更改系统权限。

如需查看尚未返回的接收，用 `--time-guest` 指定程序启动桌面，等待出现问题后再请求
`macos-stacks`。对应线程的栈末可见 `host-receive`，其中 `waitUs` 为本次接收已用时间，
`port` 为接收端口名，`sent` 和 `to` 记录同一次陷入中的发送消息号和入队时的目标来宾 PID。
这也覆盖了同次向量陷入拆成两次调用的情况。单独接收时两项分别为 0 和 -1。
目标未知时同样记 -1。下方工具只关联同线程的相邻记录，`lastExec` 是本次日志中该 PID
最后一次换像的程序名，可能与发消息时不同。没有发送的长时间等待常见于空闲线程。

要定位来宾线程等待的框架，可以从同一台设备的同一安装取回主缓存索引与启动日志。
在 `app` 下运行，`tid` 取日志中的宿主线程编号，省略 `--tid` 可查看全部线程。

```sh
base=/data/storage/el2/base/haps/entry/files
cache=$base/macos/root/System/Volumes/Preboot/Cryptexes/OS/System/Library/dyld/dyld_shared_cache_arm64e
mkdir -p .local
hdc -t "$target" file recv -b app.hackeris.honguo "$cache" .local/mac-cache
hdc -t "$target" file recv -b app.hackeris.honguo "$base/honguo-boot.log" .local/boot.log
python3 tools/describe_macos_stacks.py .local/mac-cache .local/boot.log --tid "$tid"
```

工具针对 26B131 和当前加载器的固定地址，按 `imagesText` 的起点及长度标注模块和偏移。
主缓存索引约 736 KiB。更换系统后重新取样与取回索引。不要把不同时期的索引和日志混用。
模块之外的地址保持原值。主程序或其他单独装载的映像需要对应二进制和加载基址才能定位。
连续多次同一调用要结合服务端进程、退出记录和界面变化判断，事件循环可以正常等待。

启用图形驱动的调试包还会同时向本次图形子进程请求一次队列计数，保存在应用私有的
`honguo-gpu.log`。该请求不阻塞抓栈，繁忙时可丢弃。对照两次 `queues ms=` 中同一客户的同一队列，
`submit` 与 `reply` 是提交和完成环各自的生产、消费字节数，`size` 是提交环容量。
`waiting=1` 表示生产者正在申请空间，`done` 为已完成的命令序号，`seen` 是宿主上次处理的完成环位置。
计数按字段独立采集，单次瞬时差值不能证明死锁。采样不读取命令内容。

## 代码组织

Native 代码位于 `entry/src/main/cpp/`。

| 目录 | 职责 |
| --- | --- |
| `macos/` | 对接 iDroid 的 HAP 构建、会话控制和独立子进程。 |
| `runtime/` | 解析 Mach-O、管理映像映射与页权限、绑定动态库符号。 |
| `bridges/` | 实现样例使用的 CLI 输出、Mach 消息和 Core Graphics 绘制接口。 |
| `fixtures/` | 构建和嵌入自有 Mach-O 样例，并组合装载器与桥接来执行验收用例。 |
| `host/` | 提供 ArkTS 调用的 N-API 入口及鸿蒙子进程服务。 |

ArkTS 页面与 Ability 入口位于 `entry/src/main/ets/`。运行时通过 POSIX 内存接口访问宿主，
Ability Kit 和 N-API 的使用集中在桥接与宿主代码中。

`ports/` 维护上游移植补丁和构建说明，`tools/` 提供准备依赖、打包 rootfs 和触发调试
命令的脚本，`docs/` 记录设计、验收和路线图。

## 构建

在本目录执行以下命令。将 `DEVECO_HOME` 指向含有 `bin/hvigorw`、
`bin/ohpm` 和 `sdk` 的 Linux DevEco 命令行工具目录。

```bash
if [ ! -e build-profile.json5 ]; then
  cp build-profile.template.json5 build-profile.json5
fi
mkdir -p .local/{hvigor,ohpm,cache,tmp}
export HVIGOR_USER_HOME="$PWD/.local/hvigor"
export TMPDIR="$PWD/.local/tmp"
export XDG_CACHE_HOME="$PWD/.local/cache"
export npm_config_cache="$PWD/.local/cache/npm"
export DEVECO_SDK_HOME="$DEVECO_HOME/sdk"
"$DEVECO_HOME/bin/ohpm" install --all --cache "$PWD/.local/ohpm"
"$DEVECO_HOME/bin/hvigorw" assembleHap --mode module \
  -p module=entry@default -p product=default -p buildMode=debug --no-daemon
```

模板生成未签名 HAP，路径为
`entry/build/default/outputs/default/entry-default-unsigned.hap`。
本机配置启用调试签名后，签名 HAP 位于
`entry/build/default/outputs/default/entry-default-signed.hap`。
签名配置和提交规则见 [Git 仓库管理规范](../docs/git-workflow.md)。

## 真机验收

调试签名使用包名 `app.hackeris.honguo`，Profile 需包含
`ohos.permission.kernel.ALLOW_WRITABLE_CODE_MEMORY`。将签名 HAP 安装到
Profile 已登记的目标平板或 2-in-1 后，依次运行样例。日志标签为 `DarwinCore`。

内置样例和 Darling 启动的通过条件见 [兼容性验收与排查](docs/compatibility-validation.md)。
