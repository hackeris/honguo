# iDroid 移植与上游合并

Honguo 的 Git 提交同时记录 [iDroid](https://github.com/tiann/iDroid) 的完整
[提交号](upstream.lock)、[补丁顺序](patches/series)、鸿蒙实现和测试。iDroid 的
`kernel/`、`CMakeLists.txt` 和相应的移植补丁按上游 GPL-3.0-or-later 维护。
上游检出的 `LICENSE`、`CONTRIBUTING.md` 和文件头记录许可与贡献要求。
分发时随制品提供适用的许可、版权声明、对应源码和重建说明。系统文件由使用者在本地准备。

## 谁维护哪些代码

| 路径 | 变更方式 |
| --- | --- |
| `app/entry/src/main/cpp/macos/`、`app/entry/src/main/ets/` | Honguo 的子进程、会话、显示、输入和应用界面。直接改源码并提交。 |
| `app/ports/idroid/ohos/` | 与上游相接的鸿蒙宿主实现。CLI 和 HAP 使用相同头文件。 |
| [`app/ports/idroid/gpu/`](gpu/README.md) | 两个图形依赖的源码树校验、分仓重放和导出。SPIR-V 地址转换保留为独立源码和测试。 |
| [`guest.lock`](guest.lock)、[`guest.py`](guest.py) | 固定与 iDroid 主机源码匹配的 macOS 客体工具版本和校验值。驱动、音频和输入工具由构建脚本按清单选取。 |
| `app/ports/idroid/patches/` | 只保存必须改上游文件的差异。按单一目的拆分，一行一个补丁。上游接受后随下次升级删除。 |
| `app/ports/idroid/tests/`、`app/entry/src/main/cpp/fixtures/` | 升级演练、ABI 和 ARM64 端到端样例。只提交源文件。 |
| `.temp/iDroid` | 只读参考检出。构建只读已锁定的 Git 对象，忽略参考检出中的工作区改动。 |
| `.worktrees/` | 独立审查仓库。上游差异在这里分提交维护，审查后导出到 Honguo。 |
| `app/.generated/idroid/` | 自动重放得到的源码和编译结果。不能在这里维护代码。修改暂存源码、缺补丁或更改版本锁后，校验失败。 |
| `.local/`、`app/.local/` | 个人配置、缓存、固件、验收包与原始日志。没有需要提交的实现。 |

## 从源码构建

在 Honguo 根目录执行。需要 Git、Python 3.11+、CMake 3.22+、Ninja 和鸿蒙 ARM64 SDK。
用 `OHOS_SDK_NATIVE` 指向包含 `llvm` 和 `build/cmake` 的 native SDK 目录。
已有包含锁定提交的 `.temp/iDroid` 可跳过克隆。构建和升级命令支持在子命令前用
`--source PATH` 指定另一份本地 Git 检出。

```sh
git clone https://github.com/tiann/iDroid.git .temp/iDroid
python3 app/ports/idroid/upstream.py prepare
python3 app/ports/idroid/upstream.py resolve
bash app/ports/idroid/build-cli.sh
python3 -m unittest discover -s app/ports/idroid/tests
bash app/ports/idroid/tests/check-abi.sh
node app/ports/idroid/tests/check-desktop.cjs
```

`prepare` 在新目录应用完整补丁，成功后原子更新 `active`。目录名取决于版本和
有序补丁的摘要。重复执行会校验现有目录，发现手改时保留现场并报错。
`build-cli.sh` 最后一行打印静态 ARM64 程序路径。`check-abi.sh` 用
`qemu-aarch64` 检查 Darwin 的 rusage 布局、文件事件、缓存重定位、跨进程代码页复用、
换像、套接字、面板协议、内存保护、线程退出和符号链接，再运行上游链路编号测试。

面板扩展在 `ohos-panel-rows.patch` 和 `ohos/panel_{rows,scan}.h`。OHOS 发送端直接比较
转成 RGBA 后的像素。私有连接通过 `IDCU` 的第一个保留字请求 `HGR1`，只对上次
整帧以来宽度不变的小范围变化发送连续行。未声明支持的客户端仅接收原有的 `IDFB`，
首次连接、改尺寸以及变化跨越超过半屏时也传整帧。接收端用完整记录更新本地画面，
按原生缓冲区上一次写入的版本补齐变化行和光标。更新 iDroid 时复核 `IDCU` 保留字、
`Picture` 像素格式、`IDFB` 头和行距，分别运行 `panel.cpp` 和 `panel_scan.cpp`。
Ability 进入后台或窗口隐藏时，接收端按 iDroid 的 `MainActivity.onStop` 语义关闭面板连接，
并在接收线程清理 NativeWindow 缓存。回到前台时重新连接，接收整帧并更新输入连接代数。
同一可见性通知通过图形子进程的控制连接到达 `ohos-panel-pacing.patch` 中的
`DisplayGate`。隐藏时，普通屏幕交换沿用上游的 100 ms 初始等待和 500 ms 稳态等待。
恢复可见时立即唤醒等待中的交换，画面继续经软件面板传送。离屏 Metal 队列和完成信号按原路径处理。
合并时核对上游 `DisplayGate`、`kPresentHidden` 以及 `SwapEnd` 降频和恢复的条件。

macOS 27.2.1 的 Finder 已会合并 `/Applications` 与 `/System/Applications`。在 Pad
的截图中，同名系统应用和带箭头的兼容链接同时出现。鸿蒙在读取 BSD 标志时用
`ohos-application-link-flags.patch` 和 `ohos/links.cpp` 对应上游
`ensureMacApplicationsLinks` 的两种相对链接。只有同名系统应用目录存在、零长度记录
和链接目标都匹配，且没有显式文件标志时才返回 `UF_HIDDEN`。不改盘，Safari 的
Cryptex 路径和用户自建的不同名快捷方式不受影响。完全同名同目标的手工链接也会匹配。
升级镜像或上游调整链接规则时，复查 Finder 的应用程序、实用工具两个目录以及 Dock 启动。

当 Dock 已把默认应用地址写成 `file:///`，`ohos/installer/dock.go` 在 launchd 之前尝试
修复该项。只处理原始编号、名称、包标识都匹配且目标仍在的应用，按 fwprep 的 Safari
迁移方式让 Dock 自行重建书签。不添加已删除的项目，也不改变排列或自定义的 URL。
这只覆盖实测到的错误记录。卷内标识反查和书签解析仍需单独验证。合并时核对上游
`tools/fwprep/macos.go` 的 `dockApps`、编号与 `refreshMacDockDefaults`，运行
`TestRepairMacDockTiles`，再在 Pad 从 Dock 退出并重开系统应用。

Pad 的应用进程无法分配宿主伪终端。`ohos-macos-terminal.patch` 只在 macOS 会话中
启用 `ohos/terminal.cpp`，用 launchd 所在进程内的线程处理主从端数据。每次核对
上游 `bsd.cpp` 的打开、读、复制、设备枚举和终端 ioctl，`proc.cpp` 的进程组、
前台优先级与信号，以及 `fileport.cpp` 的保留描述符和派生锁顺序。主进程要在
派生之前发布所有服务端描述符，子进程关闭继承的服务端副本，避免窗口关闭时
读端收不到 EOF。调用进程表的代码不得持有终端锁。用 `tests/terminal.cpp` 验证
并发和退出，用实机的 Terminal 验证交互，尤其检查 shell 是否能执行第二条命令。

升级后还要复查 `ohos-runtime-fd.patch`。鸿蒙运行库会按编号复用自己的日志连接，
而模拟的 exec 保留了宿主进程。Pad 上实测子进程派生后，空缺的标准错误位置会被
运行库先占用，随后 Terminal 又要往这里复制从端。参照
[OpenHarmony 的 fork 生命周期](https://github.com/openharmony/third_party_musl/blob/master/src/process/_Fork.c)
和 [HiLog 适配层](https://github.com/openharmony/third_party_musl/blob/master/src/hilog/linux/hilog_adapter.c)
核对系统版本差异。`ohos/runtime_fd.h` 只在派生和换程序的过渡期间临时占用空缺的
标准描述符。文件操作前恢复空位，关闭或覆盖连接前复核对端，普通管道可以复用旧编号。
合并时检查 `fork_guest`、spawn 文件动作和 CLOEXEC、execve、BSD 入口和 fileport
的保留描述符判断。若系统改变日志连接类型或路径，需在实机重新验证。
关闭继承的描述符后，个别原生库仍会在下一次派生时操作已缓存的编号。
`ohos/runtime_probe.h` 在桌面与 shell 的首个来宾运行前，用一次性子进程和私有
套接字对检测关闭、替换和写入。探测范围为 3 到 63，受当前软限制约束。只保存
命中的编号，跳过已打开的描述符。调试日志 `host-runtime` 的 `reserved` 是位图，
不同启动可得到零或不同位图，不能写死设备测到的编号。命中的空位用无读写权限的
占位符隔离，来宾显式 `dup2` 到这些位置仍有差异，完整语义需要独立的描述符表。
运行 `tests/runtime_fd.cpp` 后，还要在 Pad 上验证 `print -u2 stderr`、管道和 Ctrl+C，
包括同一会话内第二次打开 Terminal 与恢复多个窗口。

合并 `ohos-cache-exec.patch` 时核对 `reset_and_map_shared_cache` 的缓存复用条件、
`g_exec_sources` 保留的文件标识、`vm::reset_keeping` 和原生页权限。只有在缓存干净时才允许
重建长度至少 2 MiB 的连续的未改写文件映射（`Cold` 或 `Packed`），必须复核文件身份与范围。
对已改写的代码、已撤销的页面及启用写权限的范围禁止应用该优化。
切换程序时新增翻译页不足 1 MiB 就沿用原映射。首次 `workq_open` 还可回收 dyld
初始化读取留下的页表。核对调用位置早于工作线程创建，并保留镜像所属线程检查、
`lone_guest_thread` 和缓存锁。任一前提不满足就跳过回收，照常启动来宾。
附加的 `ohos-startup-linkedit.patch` 只重建 `.dyldlinkedit` 中最初和最高权限均为只读的
大映射。任何覆盖该段的撤销、改写或保护变更都取消本次镜像的资格。合并时保留
`cache_text::forget` 的通知与 `map_shared_cache` 的重置，切勿将元数据纳入代码发布。
合并 `ohos-late-cache.patch` 时还需核对以下行为。

* 装载器在单线程下保留只读源的副本，按实际编号登记，重新映射整套缓存前清理。
  检查 `fileport::is_endpoint`、关闭、复制、派生、切换程序和异常清理路径。
  固定的描述符不足时只跳过对应映射的延后回收。单线程仍可按路径打开并验证源。
* 工作线程可能在框架加载和窗口绘制中再次读取大量只读页。在首次 `workq_open`
  后约 3 秒及 18 秒，借已有的 Mach、事件和工作队列调用最多各回收一次。
  错过第一轮时合并为一次。没有唤醒、轮询或进程准入条件。普通派生不沿用父进程的时间表。
* 运行中禁止按路径重新打开文件。持有与取指、撤销和派生共用的锁，只处理仍有资格
  且预留了源的映射。启动前 `host-refresh startup=0/1` 包含页表变化，启动后
  `startup=2` 只计耗时，避免为了采样打开临时描述符。更新后运行
  `tests/cache_text.cpp`，在 Pad 对比同阶段的 `host-exec`、稳定后的 VmPTE、
  同名进程数量、来宾退出情况及实际终端命令输出。

派生前的代码预热仍有 64 MiB 上限。对于尚无已执行代码的 2 MiB 窗口，
`ohos/cache_pack.h` 将预热后的页紧排在进程私有的匿名映射中，派生后共享。
只有取指才把命中的连续范围移到来宾地址，首次取指之前读数据仍可见原始文件内容，
与未预热的冷页一致。连续范围不能跨过撤销、重映射或另一次发布的边界。
检查预热、取指、撤销和派生仍使用同一把锁。清理时跳过所有移出后的空洞，
因为运行库可能已经复用了这些地址。
* 预热只借用 `refreshCold` 记录的固定描述符。校验文件与范围后用 `pread`，
  避免预热读取本身为每个子进程留下分散的页表。缺少来源时仍可读原映射，
  集中预热失败则沿用原有的逐段发布。取指路径不打开文件。
* 调试日志 `host-text` 的 `packed` 是集中准备的页数，`activated` 累加所有进程移入的页数。
  两者都按来宾的 16 KiB 计，同一共享页可被多个进程移入。不能把后者换算成物理内存增量。
  更新上游时运行 `tests/cache_text.cpp`，并复测同一组窗口下的启动与常驻页表、PSS 和进程退出。

重放 `ohos-mach-queue.patch`、`ohos-shm-ownership.patch` 和
`ohos-shm-head-recovery.patch` 时核对 `kernel/ipc.cpp`、
`kernel/shm.cpp`、`kernel/shm_link.h` 和 `ohos/mach_queue.h`。共享分配器的块头长
16 字节，Msg 占用 128 字节的分配档。同一个对齐字原子记录独占、入队归属或空闲状态。
消息在摘链后清除归属，空闲块先从分配链表摘除再交给调用方。端口重用或分配器改布局后，
复查入队、出队、待处理 IOKit 通知、端口销毁和释放的顺序。

正常读取和追加检查队列端点，在需要遍历或端点不一致时核对整条链。恢复只保留从队首
可达、归属正确的连续消息，分配器遇到无法确认的空闲链也会在此处截断。失去归属的消息
及失去链接的存储可能保留到会话结束。日志 `queue recovery` 的 `cut=0` 表示校正尾指针
或数量，`cut=1` 表示切断异常链接。升级后运行 `tests/mach_queue.cpp`，并在 Pad 的
标准服务下复测登录、Finder、应用启动和 Terminal。`tests/check-abi.sh` 用
`check-shm` 测试分配档、空闲块复用和派生并发。共享页回收后的完整清零需在支持
`MADV_REMOVE` 的目标环境直接运行 `check-shm` 核对。

鸿蒙通过图形子进程的私有连接接收图形退出信息。桌面运行时连接断开，先给
launchd 300 毫秒报告自身退出，随后请求监督进程停止旧会话。等监督进程清理旧
进程组并确认停止后，沿用镜像、分辨率、服务选项和内存参数重启一次。与上游
`BootWait.DisplayRecovery` 一致，再次退出发生在三分钟内时会在应用中显示错误。
合并上游时对照 `Kernel.watchDisplay` 与 `Kernel.displayEnded` 并运行
`tests/gpu_control.cpp`。在 Pad 上复测自动重启和手动停止。

重放 `ohos-mach-waits.patch` 和 `ohos-mach-pending.patch` 时，核对 `mach_msg2` 的向量拆分、
`ipc::mach_msg` 的入队与接收路径以及 `dump_guest_threads` 中当前调用的身份。
`HONGUO_DEBUG_FAULTS` 下，只有选中计时的进程才记录进行中的接收。保持线程块的
汇编偏移不变，在创建、派生、换像与返回时清除记录。回溯信号可能打断持锁线程，
处理函数只读当前线程的无锁快照，不能再获取 IPC 锁或查询端口表。端口持有者
只代表发送时的状态。升级后运行 `tests/mach_wait.cpp` 和 `tests/test_describe_stacks.py`，
再在设备上检查收发合并、分离的向量缓冲区和事件循环纯接收。

重放 `ohos-cache-profile.patch` 时，核对 `proc.cpp` 中的日志程序过滤已在进入 dyld
之前生效。换像重置调试计数，普通派生不继承计时窗口。只在 `mach_msg2` 入口取样输出，
不能在同步缺页处理中写日志。测试用 `tests/cache_profile.cpp` 复核并发、重置和到期。

鸿蒙的 macOS 路径沿用硬件的 arm64e C 函数指针认证。`macos-pthread.patch`
和 `ohos-signal-actions.patch` 对应两个转为程序计数器的位置。遵循
[XNU 的信号结构转换](https://github.com/apple-oss-distributions/xnu/blob/main/bsd/kern/kern_sig.c)
和 [ARM64 用户函数指针转换](https://github.com/apple-oss-distributions/xnu/blob/main/osfmk/arm64/status.c)，
只将 `sa_tramp` 认证为入口地址，保持 `sa_handler` 原值。检查认证、地址范围与对齐
应先于修改进程的信号设置。上游修改 `guest_sigaction` 或信号帧时，先核对是否已
处理这一转换，避免重复认证。用 `tests/signal_frame.cpp` 复查范围边界和保留值。

同一份缓存中的 CoreFoundation 对 C 回调也执行认证。锁定的上游归档里
`idroid-mac-input` 以普通 arm64 编译，在这台 Pad 上第一次处理套接字事件时
触发了 SIGILL。保留 `guest.lock` 的完整校验，随后用鸿蒙 SDK 的 Clang 和 LLD
从对应的 `guest/panel/mac-input.c` 重建这一项。补丁 `ohos-mac-input.patch`
只接入 ABI 声明和回调注册，菜单、剪贴板与输入源管理继续由上游实现。
当前 SDK 的普通 arm64 `__cfstring` 对象缺少 arm64e 的类指针修正。三个
字符串常量改由来宾 CoreFoundation 创建，保留到该服务进程退出。
`ohos/mac-input/` 仅声明此程序需要的 Darwin LP64 类型和各框架的导入符号。
合并时检查每个新增的框架回调、socket 常量、结构体布局和链接库。
按 [Clang 对 arm64e 的说明](https://clang.llvm.org/docs/PointerAuthentication.html#the-arm64e-abi)
保留函数指针认证。编译器原生支持时直接传入函数指针，避免重复签名。
当上游制品可直接在 Pad 运行时，先逐项验证 M、P、G、U，再撤下此次重建。

`ohos-panel-peer.patch` 负责上游的 `LOCAL_PEERPID` 语义。在鸿蒙上，应用主进程和
NativeChildProcess 可以共用同一份可执行文件。启动桌面前，只从应用创建的
SOCK_SEQPACKET 控制连接读取 `SO_PEERCRED`，不接受请求提供的进程号。
先查来宾进程表。查不到时，若对端 PID、UID、GID 与控制连接完全相同，就向来宾
返回 ESRCH，表示宿主没有来宾 PID。其他对端仍走上游判断。上游调整
`kernel/bsd_net.cpp`、`guest/panel/mac-input.c` 或宿主控制通道时，一起复核
`tests/panel_peer.cpp` 和真实桌面上的接收与回包。

显示参数对照 `MacDesktop.resolveLocalGeometry`、`Device.MacResolutionCap`、
`tools/fwprep/macos.go` 的 `macDisplayPanel` 和 `kernel/main.cpp` 的 `--panel`。
鸿蒙按当前屏幕方向取尺寸，另提供受帧协议约束的原生档。显示密度和尺寸同时传入
`mac-panel` 和内核，防止 CoreDisplay 按错误的像素密度选择启动模式。
改动时跑 `node tests/check-desktop.cjs`，对照启动页、`macos/mac-panel`
和调试 `status` 中的实际帧尺寸。在 Pad 核对文字大小、菜单栏点击、角落与 Dock。

本机输入法的 U 连接只负责临时切换和恢复键盘布局。合并时对照
`MacControls.java`、`MacKeyMap.java`、`PanelLink.java`、`PanelOutbox.java`
和 `guest/panel/mac-input.c`。复核整次提交的校验、CRLF、256 个待发字符上限、
组合键映射、28 / 120 毫秒的间隔和 240 毫秒的收尾时间。鸿蒙输入法的预编辑留在本机。
先跑 `tests/check-desktop.cjs`、`tests/aqua.cpp` 和 `tests/panel.cpp`，
再用真机复查换输入源、失焦、重复打开输入法以及切回快捷键。

下载文件夹由 `MacDownloads.ets` 和 `DownloadPicker.ets` 组合应用内目录与系统选择器。
合并上游时，复核 `IosFiles.java`、`IosFileTree.java`、`MacApps.java` 中的根目录、
文件命名和链接策略。鸿蒙没有注册 Android 的文档提供器。原生层在应用文件目录下逐级
打开 `macos/root/Users/darwin/Downloads`，只接受系统选择器已打开的外部描述符。
本端暂不提供其他应用直接编辑或跟随目录内链接的能力。新建和导入给重名文件编号，
重命名拒绝覆盖，删除需要单独确认。链接和多硬链接文件不参与导出。

运行 `tests/check-abi.sh` 和 `node tests/check-desktop.cjs`，再从真机启动页导出一个文稿，
在同一目录导回并比对摘要。用 Finder 打开副本，在悬浮工具中取消一次系统选择器，
检查焦点和外接输入。测试时只删除本次创建的文件。

“提取应用”使用独立的 `RunHonguoExtractor`，与桌面状态分离。
`ohos-mac-apps.patch` 在 `tools/fwprep/macapps.go` 中保留命令行的默认文件操作，
允许安装器在镜像打开后核对文件身份，使用 `os.Root` 操作单个应用中的模拟链接。
合并时核对 `MacApps.java` 中的筛选规则、错误分类，以及 `appWriter` 对顶层目录、
链接、隔离属性、容量和原子发布的处理。不要把用户 DMG 发给固件安装或解密流程。

从 app 目录运行下列测试可同时生成供设备验证的合成 HFS+ 镜像。它们复用上游
`appFixture`，可执行文件只填充重复字节。用它们检查提取和 Finder 文件访问，
不能用来验收第三方应用启动。

```sh
mkdir -p .generated/test-dmg
HONGUO_TEST_DMG_DIR="$PWD/.generated/test-dmg" bash ports/idroid/build-installer.sh \
  "$(python3 ports/idroid/upstream.py resolve)" --test
```

### AppKit 计数器

同样在 `app` 目录运行 `python3 ports/idroid/tests/appkit/build.py`，可用 DevEco SDK
的 Clang 和 LLD 生成可交互的 AppKit 计数器。它在本地声明所用的接口和链接符号，
由来宾的系统框架实现。输出位于 `.generated/idroid/build/guest-appkit/HGCT.dmg`，
不随 HAP 分发。每次构建覆盖同一份输出。脚本运行安装器测试，检查 Mach-O 的
ARM64 类型、类和常量字符串段，再核对挂载和提取两条路径中可执行文件的权限、
内容和 `Info.plist`。常规 `--test` 仍可只用多块测试数据验证同一镜像结构。

| 构建参数 | 用途 |
| --- | --- |
| 无 | 用系统类和运行时创建的 NSString 验证窗口、按钮和计数。 |
| `--literal-strings` | 使用普通 arm64 的 Objective-C 常量字符串，单独验证 `__cfstring`。 |
| `--custom-class` | 在应用中定义 NSObject 子类，用 NSWindow、NSTextField 和 NSButton 验证委托与事件。 |

两个参数可组合。测试前确认没有同名应用。用 Finder 在镜像中将 HGCT 拖到
Applications，弹出卷后从 Applications 双击。按两次 Add 1 应显示 2，默认版本
点 Done 退出。含自定义类的版本关闭窗口退出。验收时区分镜像内启动和复制后启动。

### Finder 与 hdiutil

Finder 和 `hdiutil` 有独立的磁盘映像路径。`ohos-disk-image.patch` 把原来的
`fwprep dmg` 拆出接收已打开镜像的 `unpackDisk`，保留命令行入口和返回记录格式。
只有 HAP 为 ikernel 定义 `HONGUO_DISK_WORKER`，上游宿主与 CLI 仍走原有进程启动方式。
桌面活动时应用监听私有目录的本地套接字，只接受相同 UID 的连接。应用把连接交给
一次性的 `RunHonguoDisk`，通过 SCM_RIGHTS 收到只读文件或稀疏映像目录的描述符。
子进程用对端 PID 确定暂存目录，挂断时结束。卷的登记、只读保护、弹出和中断后的清理
仍由上游内核负责。

合并时核对 `kernel/diskimage.{cpp,h}` 的暂存路径、进程号、卷名和容量协议，
以及 `tools/fwprep/hfs.go` 的命令行入口、稀疏目录与符号链接写入路径。
核对 `ohos/disk_wire.h` 和 `ohos/installer/disk.go` 中的 `.idroid-attach-` 前缀。
当上游改变 `diskimage::opening` 启动的通知脚本时，同步核对 `proc.cpp` 的 fork、
spawn 和 exec，以及 `ohos/session_ui.h` 中通知链的路径。普通 shell 不继承挂载进程的优先级。
Finder 可能将创建目标、预估大小和执行复制委托给 `DesktopServicesHelper`。该进程
运行时沿用桌面优先级。升级后若它的路径或生命周期改变，用上面的计数器检查复制、
弹出和启动，确认设备实际使用的执行路径和退出状态。
运行 `tests/check-abi.sh` 和安装器的 `--test`，用上面生成的 `Finder.DMG` 检查
Finder 以及 `hdiutil attach`，核对只读访问、弹出后挂载列表、重启后的清理。

HAP 安装器依赖上游 `tools/fwprep/go.mod` 指定的 Go 1.26、CGO 编译器和 `patch`。
先准备[客体工具](gpu/README.md)，再运行安装器测试。测试在构建目录的临时副本中
编译，保留原始模块缓存和 Go 工具链。实际安装和运行还需要在 Pad 上验收。

```sh
port=app/ports/idroid
python3 "$port/guest.py" --archive "$GUEST_ZIP"
bash "$port/build-installer.sh" "$(python3 "$port/upstream.py" resolve)" --test
python3 "$port/tests/check-spirv.py"
```

按 [应用构建说明](../../README.md) 构建 HAP。启用后应在包内检查
`libs/arm64-v8a/libhonguo_ikernel.so`。未执行 `prepare` 的全新应用检出仍可生成 HAP，状态接口报告运行时不可用。带 iDroid 的验收必须核对库、启动和输出。

使用有 virtio PCI 的 ARM64 Linux Image、`cpio`、`aarch64-linux-gnu-gcc` 和
`qemu-system-aarch64` 运行自有探针及 Mach-O。测试只依赖自有引导程序和空映射。

```sh
python3 app/ports/idroid/tests/run-vm.py --kernel "$LINUX_IMAGE" --ikernel "$IKERNEL"
```

检查 `IKERNEL_LINUX_PROBE=PASS`、`guest stdout=[Honguo ikernel]`、`guest exit=42`
和 `HONGUO_VM=PASS`。另可用 `--disk "$EXT4" --module "$VIRTIO_BLK_KO" -- --scratch /tmp /bin/echo Honguo`
测试含 `/root` 目录的系统盘，写入只发生在 QEMU 临时快照。virtio_blk 内置时省略
`--module`。Linux 结果和 Pad 结果分开记录。

### 音频接口

更新前后对照上游 `guest/audio/idroid_audio.c`、`kernel/hostlink.cpp` 与
`app/src/dev/idroid/panel` 中的 `AudioLink`、`AudioIdlePolicy` 和 `VolumeLink`。
检查驱动所属进程、IDAU 格式头、整帧边界、IDVL 与 IDVR 回放和音量默认值。
HarmonyOS 的输出位于 `entry/src/main/cpp/macos/audio_link.cpp`，使用 OHAudio 回调取样。
服务名单有调整时，同时检查标准与精简配置和旧缓存迁移。
`tests/audio_stream.cpp` 覆盖协议、音频队列、中断和空闲策略，无法验证真机渲染器。
真机验收需在两个配置下分别用终端播放低电平测试样本，核对退出状态、非零帧和设备播放位置。

### 来宾时间变化通知

鸿蒙内核中，使用 `TFD_TIMER_CANCEL_ON_SET` 监视系统时间会让来宾进程退出时卡在内核。
绝对定时器到期时间缩短到一天后仍可复现。鸿蒙运行时按秒比较实时时钟、启动时钟及
单调时钟，发现系统时间变化或从休眠恢复后，继续通过上游 Mach 通知上报。
10 毫秒以下的偏移视作采样误差，`HOST_NOTIFY_CALENDAR_SET` 沿用上游 100 毫秒阈值。
升级时对照 `kernel/calendar.cpp` 和 `kernel/ipc.cpp`，在 Pad 上重复运行 `ikernel-cli`，
核对实际退出码及宿主进程回收。

### 来宾网络与套接字

`ohos-resolve4.patch` 把 `net.idroid.resolve4` 的宿主查询交给鸿蒙 `getaddrinfo`。
保留 iDroid 的字面地址、输入长度校验、网络字节序和空结果约定。来宾仍通过
`idroid-dns` 接收 DNS-SD 查询，或由 `mDNSResponder` 查询来宾自己的
`127.0.0.1:53`。宿主没有配置额外 DNS 服务器。此接口只返回 IPv4。

`ohos-socket-flags.patch` 在转换来宾本地 UDP 端口、接受连接、读写
`SO_NOSIGPIPE` 和 `F_SETNOSIGPIPE` 时共用同一标志。优先沿用上游的
`O_NOATIME`。仅当宿主 Unix 套接字设置该位返回 `EINVAL` 时，按 `SO_COOKIE`
在本次会话的共享内存中保存该位。最后一个描述符可能还在传递途中，因此稀疏位图
持续到会话结束。缺少可靠标识时保留标志设置失败。
本地数据报写端关闭成功时，按相同标识记下关闭状态，使后续写入和发送返回
`EPIPE`，由原有信号逻辑决定是否投递 `SIGPIPE`。缺少套接字标识时只能沿用
宿主的关闭行为。更新时应核对
`kernel/bsd.cpp` 的写入、`fcntl` 和 `kernel/bsd_net.cpp` 的
`lo_convert`、`accept_socket`、`sendmsg` 及选项返回长度。

`tests/check-abi.sh` 还用 Linux 宿主的 C++20 编译器（`HOST_CXX`，默认 `c++`）
检查跨进程传递和描述符复用。部分 qemu-user 版本缺少 `SO_COOKIE`，此时模拟器只检查
拒绝路径。实机测试可从仓库根目录构建来宾程序。

```sh
bash app/ports/idroid/tests/guest-sockets/build.sh
```

将 `app/.generated/idroid/build/guest-sockets/flags` 和
`app/ports/idroid/tests/guest-network.sh` 复制到来宾的 Downloads，在来宾终端执行。

```sh
cd ~/Downloads
chmod +x flags
./flags
sh guest-network.sh
```

第一个测试只访问来宾本机。第二个需要网络，向来宾 DNS 查询 `example.com`
的 A 记录，再用系统默认解析器对同一站点发起校验证书的 HTTPS HEAD 请求。

## 更新上游

1. 在独立的版本跟踪检出中抓取目标版本，检查提交历史、许可和 macOS 支持范围。
   保留旧提交，选择新提交的完整 SHA。脚本要求从候选提交能沿历史找到旧提交。
   浅克隆可以抓取候选，缺少共同历史时深化检出。遇到上游改写历史，先审查共同基线。
2. 在独立目录重放。工具将现有队列转成一组仅供审查的 Git 提交，提交标题是补丁文件名。
   `rebase` 使用 Git 的三方合并。候选可以只存在于本地检出的 `origin/main`。冲突留在审查目录，不改当前应用依赖或版本锁。

```sh
port=app/ports/idroid
upstream=.worktrees/idroid-upstream
review=.worktrees/idroid-review
proposal=.worktrees/idroid-proposal
git clone https://github.com/tiann/iDroid.git "$upstream"
git -C "$upstream" fetch --tags origin
candidate=$(git -C "$upstream" rev-parse 'origin/HEAD^{commit}')
python3 "$port/upstream.py" --source "$upstream" rebase "$candidate" "$review"
git -C "$review" diff --stat refs/honguo/base refs/honguo/candidate -- kernel tools/fwprep gpu docs/contracts app
```

3. 冲突按功能判断。上游已覆盖的改动用 `git rebase --skip` 去掉。其余逐文件解决并在
   审查仓库执行 `git add <路径>` 和 `git rebase --continue`。放弃时在该仓库执行
   `git rebase --abort`。不要用整目录覆盖解决冲突。仅新增或调整移植补丁时，
   以 `candidate=$(cat "$port/upstream.lock")` 创建同版本审查仓库，按主题提交，
   用 `git rebase -i refs/honguo/candidate` 整理顺序和标题。
4. 对比补丁意图。重点核对 `kernel/{signals,entry,vm,loader,bsd,proc}`、`hostlink.h`、
   `docs/contracts/numbers.toml`、`gpu/sources.lock` 和 `tools/fwprep` 的系统布局。
   同步检查 [GPU 补丁与客体制品](gpu/README.md)，用候选版本的 GPU 准备脚本生成两套新的依赖基线。
   交互、设备配置与应用行为对照 `app/src/dev/idroid/panel` 和上游 macOS 文档。

```sh
git -C "$review" range-diff refs/honguo/base..refs/honguo/before refs/honguo/candidate..HEAD
python3 "$port/upstream.py" export "$review" "$proposal"
bash "$port/build-cli.sh" --port "$proposal" --source "$upstream" --store "$proposal/build"
bash "$port/tests/check-abi.sh" --port "$proposal" --store "$proposal/build"
```

5. `export` 只写新目录，并再次重放以核对整个 Git 文件树。macOS 安装基线变化时，
   核对 `macos.json`、`MacSession.ets` 的 Apple 下载地址和上游 `Device.MAC`。为候选版本单独建 Honguo
   主题分支，在同一提交里更新版本锁、补丁目录和所需配套更改。导入时只取
   `upstream.lock` 和 `patches/`，逐个删除已退役的补丁，禁止把 `build/` 带入源码。
   重跑上述构建与测试，按 [路线](../../docs/roadmap.md) 验证真实系统和 Pad。
   合并说明列出旧版、新版、退役补丁、手工冲突、回归结果和未验收项。
6. 通用修复与鸿蒙专有适配分开提交。向上游提交前按其贡献规范保留 SPDX 和作者署名，
   经授权再对外发送。共享分支需要回退时 `git revert` 整个升级提交，重新 `prepare`。
   涉及系统布局、cache 或 Data 版本变化时保留配套的旧系统与数据快照，
   先在副本上验证迁移和回退，避免旧运行时直接打开已升级的唯一数据。
