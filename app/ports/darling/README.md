# Darling 启动适配

## 2a · ARM64 启动复验

探针使用上游 CI 的 ARM64 `darling-core`、`darling-system`、`darling-cli`，
以及 Debian 13 客体缺少的 `libxml2.so.16`。CI 制品来自提交
`816cea6490d93886e2d4eb54b8c026c48e58bab5`，用来复跑原始启动链。
下文两份 RPC 补丁则以 `559cc9ce` 为基准，需另行构建验证。
[Darling CI 制品](https://github.com/darlinghq/darling/actions/runs/44890770706/artifacts/14702695239)

在 `honguo/` 下载 CI ZIP 和 Ubuntu 的 ARM64 `libxml2-16` 包，构建脚本会校验两者的
SHA-256。需要 Clang 18、LLD 18、AArch64 GNU C 编译器、`dpkg-deb` 和 `unzip`。
[libxml2-16 软件包](https://ports.ubuntu.com/ubuntu-ports/pool/main/libx/libxml2/libxml2-16_2.15.2+dfsg-0.1_arm64.deb)

```sh
work=.local/darling-2a
mkdir -p "$work/downloads"
gh api repos/darlinghq/darling/actions/artifacts/14702695239/zip \
    > "$work/downloads/debs-arm64.zip"
xml=libxml2-16_2.15.2+dfsg-0.1_arm64.deb
curl -fL "https://ports.ubuntu.com/ubuntu-ports/pool/main/libx/libxml2/$xml" \
    -o "$work/downloads/$xml"
app/ports/darling/prepare-arm64-ci.sh "$work/downloads/debs-arm64.zip" \
    "$work/downloads/$xml" "$work/bundle"
```

将生成的 `darling-arm64-boot.tar.gz` 解包到 ARM64 Linux 或 Pad 的 Sandbox Debian 客体。
在 Pad 上，给下面的命令指定已连接的设备地址，再在 Sandbox 终端点「启动」。

```sh
hdc -t "$target" file send -b app.hackeris.sandbox "$work/bundle/darling-arm64-boot.tar.gz" \
    /data/storage/el2/base/haps/entry/files/rootfs/tmp/darling-arm64-boot.tar.gz
hdc -t "$target" shell 'aa start -a EntryAbility -b app.hackeris.sandbox --ps terminal 1'
```

在 ARM64 Linux 或 Sandbox 客体里以普通用户执行。每轮传入一个新目录，避免共享
Darling 前缀和 socket。

```sh
mkdir -p /tmp/honguo-darling-ci
tar -xzf /tmp/darling-arm64-boot.tar.gz -C /tmp/honguo-darling-ci
sh /tmp/honguo-darling-ci/run-arm64-boot.sh /tmp/honguo-darling-first
sh /tmp/honguo-darling-ci/run-arm64-boot.sh /tmp/honguo-darling-second
```

`darlingserver` 需要能从客体动态链接器的默认搜索路径加载 `libxml2.so.16`。在 ARM64
Debian 13 对照虚拟机中，将包内 `host-libs/libxml2.so.16` 放进虚拟机的
`/usr/lib/aarch64-linux-gnu/`。Darling launcher 启动服务时会过滤 `LD_LIBRARY_PATH`。
[CI 对应的环境处理源码](https://github.com/darlinghq/darling/blob/816cea6490d93886e2d4eb54b8c026c48e58bab5/src/startup/launcher-env.c)

每轮记录运行时和样例的哈希、`mldr` 的两个上游入口用例、launcher 所需的 procfs 操作、
启动与关闭的退出码及输出。样例是动态 ARM64 Mach-O，链接 Darling 的
`/usr/lib/libSystem.B.dylib`。进入 `main` 后打印两个参数并返回 `23`。

在 HarmonyOS `7.0.0.111`（API 26）的 Sandbox `1.0.19` 上，两次独立前缀复跑
都执行了 GNU/Linux ELF 的 `darling` 和 `mldr`。完整命令在
`launcherFindPrefixServer` 的第一个 namespace `stat` 失败，`darlingserver` 尚未启动。
后续目录探针也复现了 `dup` 丢失合成目录流。原始结果保存在
`.local/darling-2a/device/final/`。 [CI 对应的 launcher 源码](https://github.com/darlinghq/darling/blob/816cea6490d93886e2d4eb54b8c026c48e58bab5/src/startup/launcher-server.c)

| 客体操作 | Pad Sandbox | ARM64 Debian 13 虚拟机 |
| --- | --- | --- |
| `stat` 已解包的 `darlingserver` | 成功 | 成功 |
| `stat` `/proc/self/ns/user` 和 `/proc/self/ns/mnt` | `ENOENT` | 成功 |
| `open` `/proc`，再 `dup` 和 `fdopendir` | 成功 | 成功 |
| 用 `readdir` 读取复制出的 `/proc` fd | `ENOTDIR` | 成功 |
| 直接 `opendir` 和 `readdir` 读取 `/proc` | 成功 | 成功 |

Linux 对照在 QEMU 的 ARM64 Debian 13 系统虚拟机中运行，内核为 `6.12.118`。
两边运行时组件与 Mach-O 的 SHA-256 一致。Linux 第一轮进入 `main`，回传预期参数和
退出码 `23`。`shutdown` 返回 `0`，前缀仍残留 `.init.pid` 和 `.darlingserver.sock`。
第二轮使用新前缀，启动 45 秒超时，前缀留下 socket 文件。虚拟机关机时，systemd 还
报告在等两个 `mldr` 进程结束。稳定性和退出清理仍需验证。
结果保存在 `.local/darling-2a/vm/runtime-result.log`，关机日志在同目录的
`serial-runtime.log`。

[Sandbox 适配补丁](../sandbox/README.md) 在 ARM64 Linux 上通过了合成 namespace 身份、
目录流共享偏移和关闭顺序测试。Pad 上现有 Sandbox 的后续探针发现，launcher 用于
核对已有服务的 `/proc/<pid>/exe` 和完整参数还有缺口。保留 launcher 对已有服务实例
的身份判定和 Sandbox 的进程过滤。

Linux 后续两轮跟踪中，`darlingserver` 在 launcher 等待期间已经退出，多个由 `mldr`
装载的服务被 PID 1 收养。另一次冷启动到达 `main` 并返回 `23`，`shutdown` 后仍留有
socket 和 PID 文件。进程跟踪保存在 `.local/darling-2a/vm/trace/result.log`。

### 在 Honguo 中运行

在 `honguo/` 运行 `app/tools/prepare-sandbox-engine.sh`，然后按现有方式构建并安装
`app.hackeris.honguo` 的调试 HAP。源码准备脚本检出固定的 Sandbox 引擎源码、应用
现有适配补丁，并复用该版本的 CMake 源清单、导出表和 `guest_external_entry`。
调试 HAP 的 `status` 会显示 `darling=true`。

用 ARM64 Debian 13 的已解包目录与上面准备的 CI `payload/` 生成设备载荷。下列命令
在 `honguo/` 运行，`debian_root` 指向解包后的 Debian 目录，`target` 是已连接的 Pad。

```sh
app/tools/prepare-darling-rootfs.sh "$debian_root" "$work/bundle/payload" "$work/honguo-fixture"
hdc -t "$target" file send -z -b app.hackeris.honguo "$work/honguo-fixture/darling-rootfs-v1.tar" \
    /data/storage/el2/base/haps/entry/files/darling-rootfs-v1.tar
app/tools/run-debug-command.sh "$target" darling --cold
```

首次请求由 Sandbox 的 `rootfs_untar_path` 解包，之后复用应用私有的 `darling-rootfs-v1`。
每轮用新的 `/tmp/<请求 ID>` 结果目录和 Darling 前缀。`HonguoDebug` 汇总两条 mldr
预检、`/proc` 兼容检查、Darling 启动与关闭结果、客体退出信号和引擎清理结果。
客体详细日志位于 `darling-rootfs-v1/tmp/<请求 ID>/`。

需要 Sandbox 分发记录时，给调试命令附加 `--trace`。HAP 将记录写到应用的
`files/darling-trace-<请求 ID>.log`，单次最多 8 MiB。将 `request` 设为输出中的请求 ID。

```sh
app/tools/run-debug-command.sh "$target" darling --cold --trace
hdc -t "$target" file recv -b app.hackeris.honguo \
    "/data/storage/el2/base/haps/entry/files/darling-trace-$request.log" "$work/"
```

Pad 上两轮 Honguo 冷启动都通过了 `launcher-proc`。每轮写入 `.init.pid` 并创建
`.darlingserver.sock`，随后观察到 `launch=124` 和 `shutdown=1`。补充探针在启动
等待期间看到 `darlingserver` 和 `mldr` 同时存活，当时目录里只有 server socket。
客体读取 `/proc/<server-pid>/task/<server-pid>/children` 得到 `ENOENT`，与 launcher
的 `Failed to shutdown Darling container` 路径吻合。两次标准验收的引擎清理均返回
`0`，各终止一个残留客体进程。补充采样轮的清理返回 `EBUSY`，该轮单独留档。
原始日志保存在 `.local/darling-2a/honguo/`。

后续真机跟踪发现宿主内核缺少 `task/<tid>/children`。补齐客体主线程的
`children` 后，Pad 上 `shutdown` 返回 `0`，引擎报告 `cleanup=0 killed=0`。
当时仍有 `.init.pid` 和 socket 文件留在前缀。记录在
`.local/darling-2a/next/pad-fallback/`。

启动跟踪复现了 `mldr` 首次 `sendmsg` 返回 `ENAMETOOLONG`。把诊断轮的前缀缩短
后，`checkin`、`cs_register_image` 和 `set_dyld_info` 返回 `0`。`cs_get_state`
写回 704 字节、`set_executable_path` 读取 67 字节时，客体的
`process_vm_writev` 和 `process_vm_readv` 返回 `ENOSYS`。
`mldr` 随后退出，`shellspawn` 未就绪，原有 Mach-O 未到达 `main`。
诊断记录在 `.local/darling-2a/next/pad-rpc/` 和
`.local/darling-2a/next/pad-short-prefix/`。

加入 [Sandbox 长地址适配](../sandbox/README.md) 后，用原有前缀布局、同一镜像和
同一 Mach-O 再跑一次。服务端日志确认 `checkin=0` 和 `set_dyld_info=0`，
两处跨进程内存操作仍返回 `ENOSYS`。本轮 `launch=124`、`shutdown=0`，
引擎清理结果为 `cleanup=0 killed=0`。恢复标准脚本复跑，退出与清理结果一致。
签过名的调试 HAP SHA-256 为
`533ea01284a094df9d7d4277f201189219cd760e5547d75d565b73d6950eadcf`。
日志在 `.local/darling-2a/next/pad-socket-final/`。

## 2a · mldr 内联启动 RPC

[mldr 补丁](mldr-bootstrap-inline.patch)和 [darlingserver 补丁](darlingserver-bootstrap-inline.patch)
以 CI 使用的 Darling `816cea6490d93886e2d4eb54b8c026c48e58bab5` 为基线，构建时成套应用。启动 RPC 直接在报文中携带代码
签名状态、可执行文件路径及 UUID、系统配置和 vchroot 路径。服务端沿用原有进程访问
判定和配置来源。执行文件路径最多 4095 字节，完整请求为 4120 字节，服务端从生成的
协议结构取得接收容量。对比生成头文件验证了原有 114 个编号和 359 个消息结构。

使用支持 ARM64 Linux 的 Clang CMake 工具链，准备目标的 C++ 标准库及 OpenSSL 3、
libxml2 开发头文件和库，并在构建机安装 Ninja、Bison 和 Flex。在 `honguo/` 执行以下命令。
脚本在输出目录检出固定版本和所需子模块，并构建 Linux 侧的 launcher、mldr 和服务端。

```sh
app/ports/darling/build-arm64-bootstrap.sh "$arm64_toolchain" .local/darling-2a/bootstrap-build
```

产物为输出目录的 `bin/darling`、`bin/mldr` 和 `bin/darlingserver`。生成客体载荷时成套替换
CI 载荷中的 `runtime/usr/bin/darling`、`runtime/usr/bin/darlingserver`，以及 `runtime/usr/libexec/darling/`
下的 `bin/mldr`、`usr/libexec/darling/mldr`，再运行 `app/tools/prepare-darling-rootfs.sh`。
Pad 复验使用相同的 `boot-main`、dyld 和 libSystem，
通过 `darling --cold --trace` 采集分发记录。

ARM64 Debian 13 虚拟机第一轮进入 `main`，正确打印两项参数并返回 `23`。关闭返回
`0`，前缀保留 PID 与 socket 文件。第二轮独立前缀启动超时，关闭返回 `1`。
服务端日志确认五种内联 RPC 都有成功调用。Pad 上代码签名状态、执行路径、UUID
和系统配置的内联 RPC 均返回 `0`。`shellspawn` 未就绪，最终
`launch=124`、`shutdown=0`、`cleanup=0 killed=0`。记录在
`.local/darling-2a/bootstrap-rpc/vm-final/serial.log` 和 `.local/darling-2a/bootstrap-rpc/pad-final/`。

早期 Pad 诊断在 `dyld` 入口之后记录了 `sendmsg` 的 `ENOENT`，相关调用没有进入
Sandbox 分发器。集成 [Sandbox Mach-O 扫描补丁](../sandbox/darling-macho-compat.patch)
后，Pad 上的 `task_self_trap` 和 `mach_reply_port` 均返回成功并分配端口。随后
原有的 `get_system_config` 和 `vchroot_path` 仍会触发 Sandbox 对客体
`process_vm_readv/writev` 的 `ENOSYS`。`dyld` 路径初始化在 `vchroot_path` 失败后
主动触发 `SIGABRT`，服务端处理信号时再遇到一次线程状态读取失败。
记录在 `.local/darling-2a/bootstrap-rpc/pad-rpc-detail.EYU5fH/`。

[Darling XNU 客户端补丁](xnu-bootstrap-inline.patch)固定在 `a793f09b860b1d44f192a3783393a2f906d303e4`。
它将 `dyld` 和 `libsystem_kernel.dylib` 共享的路径、系统配置和代码签名状态查询切换到已有内联 RPC。
在完整的 Darling `816cea6490d93886e2d4eb54b8c026c48e58bab5` 源码树中，将该补丁应用到
`src/external/xnu`，并在 `src/external/darlingserver` 应用配套的服务端补丁。用
`COMPONENTS=core` 配置 ARM64 Mach-O 构建，构建 `system_loader` 和 `system_kernel` 两个 CMake
目标。两个产物需与内联 RPC 版 `darlingserver` 配套使用。ELF 构建脚本负责
`darling`、`mldr` 和 `darlingserver`，Mach-O 目标由 Darling 自身的构建系统生成。

两个 Mach-O 均已完成 ARM64 链接。路径初始化额外验证了空路径、4095 字节上限、无终止符、
长度不符和 RPC 错误。Pad 已确认 `dyld` 中的路径与系统配置内联 RPC 成功，并继续验证依赖库。
随后也验证了 `cs_get_state_inline`。下一处故障位于 `dyld` 的 `vchroot_fdpath`，它写入的
主线程栈地址超出了初始映射。构建脚本会应用 [mldr 主栈补丁](mldr-main-stack.patch)，
让 ARM64 沿用 Darling 的完整主栈映射和低端保护页。Pad 复验已进入 `libpthread` 初始化。
`host_info(HOST_PRIORITY_INFO)` 首次发送 Mach 消息时，服务端读取 28 字节请求仍遇到
`ENOSYS`。`libpthread` 在收到 `MACH_SEND_INVALID_DATA` 后执行 `brk #1`，探针暂未进入
`main`。服务端日志、动态库地址和 ARM64 故障地址在
`.local/darling-2a/bootstrap-rpc/pad-dyld-inline.TXRAZq/`。

## 2a · 通过回调传输 Mach 消息数据

`dyld` 和 `libsystem_kernel.dylib` 在运行时探测 Sandbox 的受检内存拷贝入口。
协商成功后，客户端通过 `mldr` 提供的 `elf_calls` 共享会话令牌。服务端在活动 RPC 的客体
进程上收到 `process_vm_readv/writev` 的 `ENOSYS` 时，使用 Darling 已有的 S2C 回调。
客户端验证令牌后在自己的进程中拷贝，单条内联报文最多携带 4096 字节。大块数据通过现有
Unix socket 传递临时内存文件的描述符，单次最多 1 MiB，客体仍以 4096 字节为单位做受检拷贝。
Mach 消息解析、端口处理及原生 Linux 上的内存访问仍由 Darling 执行。 [Sandbox 拷贝补丁](../sandbox/sandbox-s2c-memory.patch)

ELF 构建脚本应用 [mldr 会话补丁](mldr-s2c-memory.patch)、[服务端内存回调补丁](darlingserver-s2c-memory.patch)
和 [服务端微线程迁移修复](darlingserver-microthread-migration.patch)。构建 ARM64 Mach-O 时，在
`src/external/darlingserver` 应用相同的服务端补丁，并在 `src/external/xnu` 的内联启动补丁后应用
[XNU 客体回调补丁](xnu-s2c-memory.patch)。在 `src/external/libkqueue` 的固定版本
`e70b0caea9c981cef52eb20fc3b76ea787011483` 应用 [监听 socket 适配](libkqueue-acceptconn.patch)，
由 `system_kernel` 编入运行时。用同一套产物替换 `mldr`、`darlingserver`、`dyld`
和 `libsystem_kernel.dylib`。同时换上 [launcher socket 补丁](launcher-shellspawn-socket.patch)
构建的 `darling`。在 `/proc/self/fd` 别名不可用时，launcher 可用客体前缀路径连接 `shellspawn`。
微线程修复取自上游 `ef2f054` 的运行时改动。
[DarlingServer 上游提交](https://github.com/darlinghq/darlingserver/commit/ef2f05495fd986b760970ef6f32f34788eaf3b80)

Pad 已完成 `mach_msg_overwrite`，四笔 20 MiB 传输从约 40 秒缩到约 1.1 秒。跟踪启动也能并发
执行 `launchd` 的时钟等待。HarmonyOS 对 `getsockopt(SO_ACCEPTCONN)` 返回 `ENOPROTOOPT` 时，
libkqueue 使用 Darling 的监听状态记录，`launchd` 随后启动 `shellspawn`。

`boot-main` 在多个全新前缀中进入 `main`，每轮打印 `argc=3`、`arg1=<honguo>`、`arg2=<two words>`，
客体退出码为 `23`。三轮最终验收的调试结果均为 `status=0`，关闭和 Sandbox 清理均返回 `0`。
探针只在本次新建的前缀中，确认服务端已退出后清理 PID 文件和 socket。记录位于
`.local/darling-2a/bootstrap-rpc/pad-dyld-inline.9xzwFl/`、`.local/darling-2a/bootstrap-rpc/pad-dyld-inline.cxCBdb/`
和 `.local/darling-2a/bootstrap-rpc/arm64-main/pad-installed.sC8mi2/`。已部署的调试 HAP、rootfs 归档
和 SHA-256 清单位于 `.local/darling-2a/bootstrap-rpc/arm64-main/`。

## 早期 vchroot 与协作式内存探针

使用 `DARLING_NONROOT` 启动时，`mldr` 向 `darlingserver` 查询 vchroot 路径。
这发生在 macOS 程序和 libSystem 接管之前。此时 mldr 的 RPC 接收钩子遇到
S2C 会中止，路径因此通过普通 RPC 回复携带。

- [darlingserver-vchroot-path-inline.patch](darlingserver-vchroot-path-inline.patch) 在现有
  编号末尾增加 `vchroot_path_inline`，把路径放入有界回复。服务端按调用线程关联的
  Process 查找前缀，路径上限为 4095 字节，回复中的路径以 NUL 结尾。
- [mldr-vchroot-path-inline.patch](mldr-vchroot-path-inline.patch) 让 mldr 读取这条回复，
  检查长度和 NUL 后继续装载。两份补丁应应用到同一构建。

这份早期补丁的基线版本见下方上游来源。上面的 2a 补丁使用 CI 对应版本，并覆盖后续
启动 RPC。

## 复验

在 `app/` 执行以下命令。首个探针用系统编译器和两个独立进程运行，第二个探针
用原版 mldr RPC 客户端钩子、生成的 C 包装器及补丁中的服务端处理函数运行。
它们分别验证合作式拷贝和启动路径回复，完整 Darling 启动需要单独验收。

```sh
tools/prepare-memory-probe.sh
work=.local/darling-memory-probe
native=entry/src/main/cpp
cc -O2 -Wall -Wextra -Werror -I"$native" -I"$work/sandbox" \
    tools/darling-memory-probe/linux_main.c "$native/fixtures/memory_probe.c" \
    "$work/sandbox/guest_memory.c" -o "$work/probe-linux"
"$work/probe-linux"
tools/darling-memory-probe/check-darling-bootstrap.sh
```

启动路径测试覆盖普通路径、空路径、4095 字节上限、超长路径和客体进程不存在，
同时对比补丁前后的 RPC 编号。真机探针在目标进程内调用 Sandbox 安全拷贝原语，
使用进程私有的诊断缓冲区和固定尺寸的消息。有效跨页访问要求完整成功，
越界或不可访问页返回 `EFAULT`，失败的跨页写入验证已写前缀，连接断开映射为 `ESRCH`。

## 上游来源

- 2a 的配对构建固定 Darling `816cea6490d93886e2d4eb54b8c026c48e58bab5` 及其
  darlingserver `7b5ea10ddb86e32d1f03fad23b4ab81976349e8d` 子模块。改动涉及 `src/startup/mldr/mldr.c`、RPC 生成器和服务端
  方法及消息队列，遵循相关文件的 GPL-3.0-or-later 声明。
  [Darling 源码](https://github.com/darlinghq/darling/tree/816cea6490d93886e2d4eb54b8c026c48e58bab5)
  [darlingserver 源码](https://github.com/darlinghq/darlingserver/tree/7b5ea10ddb86e32d1f03fad23b4ab81976349e8d)

- Darling `559cc9ce01192cc1b24d37ae3cd08118fb2ea621`，涉及
  `src/startup/mldr/mldr.c` 和构建测试所用的 RPC 接收钩子。补丁遵循文件原有的
  GPL-3.0-or-later 声明。 [上游代码](https://github.com/darlinghq/darling/tree/559cc9ce01192cc1b24d37ae3cd08118fb2ea621)
- darlingserver `3604875f2d3fa46985e914650d23ce124f99ac27`，涉及
  `scripts/generate-rpc-wrappers.py` 和 `src/call.cpp`。补丁遵循文件原有的
  GPL-3.0-or-later 声明。 [上游代码](https://github.com/darlinghq/darlingserver/tree/3604875f2d3fa46985e914650d23ce124f99ac27)
- Sandbox `62bf1aec2d58622ef53a5a16853484f864fe4465`，探针准备脚本从
  `entry/src/main/cpp/sandbox/` 读取 `guest_memory.c`、`guest_memory.h` 和
  `host_syscall.h`，并将 MIT 许可证复制到相同的本地构建目录。
  [上游仓库](https://gitcode.com/realhackeris/sandbox)
