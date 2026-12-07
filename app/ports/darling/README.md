# Darling ARM64 移植

Honguo 的调试 HAP 内嵌 Sandbox 引擎，以 ARM64 Linux 客体环境启动 Darling。
Darling 的 `mldr` 装载 macOS `dyld`，由 `libSystem` 和 `darlingserver` 完成
初始化，`launchd` 启动服务后，launcher 经 `shellspawn` 运行 `boot-main`。
[阶段验收与制品哈希](../../docs/compatibility-validation.md#darling-命令行启动)

`fixtures/` 存放本项目的 Darling 验收样例，覆盖 CLI 启动、launcher 所需的 procfs
语义和 Mach IPC。`arm64-bootstrap/` 构建 Linux 侧运行时。上游适配补丁由对应的
构建步骤应用，生成的载荷和日志存放于仓库的 `.local/`。

## 固定来源与补丁顺序

| 上游 | 固定提交 | 应用顺序 |
| --- | --- | --- |
| [Darling](https://github.com/darlinghq/darling) | `816cea6490d93886e2d4eb54b8c026c48e58bab5` | [启动 RPC](mldr-bootstrap-inline.patch)、[ARM64 主栈](mldr-main-stack.patch)、[回调会话](mldr-s2c-memory.patch)、[shellspawn 连接](launcher-shellspawn-socket.patch) |
| [darlingserver](https://github.com/darlinghq/darlingserver) | `7b5ea10ddb86e32d1f03fad23b4ab81976349e8d` | [启动 RPC](darlingserver-bootstrap-inline.patch)、[内存回调](darlingserver-s2c-memory.patch)、[微线程迁移](darlingserver-microthread-migration.patch) |
| [Darling XNU](https://github.com/darlinghq/darling-xnu) | `a793f09b860b1d44f192a3783393a2f906d303e4` | [启动 RPC 客户端](xnu-bootstrap-inline.patch)、[内存回调客户端](xnu-s2c-memory.patch) |
| [Darling libkqueue](https://github.com/darlinghq/darling-libkqueue) | `e70b0caea9c981cef52eb20fc3b76ea787011483` | [监听 socket](libkqueue-acceptconn.patch) |
| [Sandbox](../sandbox/README.md) | `62bf1aec2d58622ef53a5a16853484f864fe4465` | procfs、Unix socket、Mach-O 扫描、客体内存拷贝、时钟等待 |

Darling 与 darlingserver 的适配使用源文件的 GPL-3.0-or-later 声明。微线程迁移补丁取自
上游修复的运行时代码。XNU 和 libkqueue 保留各自上游的许可和版权声明，Sandbox 使用 MIT。
[微线程迁移上游提交](https://github.com/darlinghq/darlingserver/commit/ef2f05495fd986b760970ef6f32f34788eaf3b80) ·
[XNU 许可证](https://github.com/darlinghq/darling-xnu/blob/a793f09b860b1d44f192a3783393a2f906d303e4/APPLE_LICENSE) ·
[libkqueue 文件版权声明](https://github.com/darlinghq/darling-libkqueue/blob/e70b0caea9c981cef52eb20fc3b76ea787011483/src/linux/platform.c)

启动时，`mldr` 和 XNU 客户端把路径、系统配置和代码签名状态随 RPC 传输。进入 libSystem
后，原生 Linux 继续使用 `process_vm_readv/writev`。该调用返回 `ENOSYS` 时，活动 RPC
对应的已登记客体可通过 Darling 的 S2C 回调在自己的进程内拷贝。Sandbox 的受检拷贝每次最多
4096 字节。大块数据使用已有的 Unix socket 传递临时内存文件描述符，每条回调最多 1 MiB。
`mldr`、`darlingserver`、`dyld`、`libsystem_kernel.dylib` 与 Sandbox 应成套更新。

## 构建当前基线

命令在 `honguo/` 下执行，工作目录放在 `.local/`。将 `arm64_toolchain` 设为 ARM64 Linux
CMake 工具链文件的绝对路径，将 `debian_root` 设为解包后的 ARM64 Debian 13 根目录。
真机基线使用 Debian 13.8。
ELF 构建依赖 Clang、Ninja、Bison、Flex，以及 ARM64 Linux 的 C++ 标准库、OpenSSL 3 和
libxml2 开发文件。Darling 的 Mach-O 目标使用上游的 core 构建依赖和 Clang 18。样例构建另需
LLD 18、AArch64 GNU C 编译器、`dpkg-deb` 和 `unzip`。
[Darling 构建说明](https://github.com/darlinghq/darling/tree/816cea6490d93886e2d4eb54b8c026c48e58bab5#build-instructions)

### 准备 CI 基础载荷

脚本校验 ARM64 `darling-core`、`darling-system`、`darling-cli` 所在 CI ZIP 和补充的
`libxml2-16` 软件包，并从 [boot-main.c](fixtures/boot-main.c) 构建动态 Mach-O。
已有相同 ZIP 可直接复用，输入哈希由脚本检查。
[Darling ARM64 CI 制品](https://github.com/darlinghq/darling/actions/runs/44890770706/artifacts/14702695239) ·
[libxml2-16 软件包](https://ports.ubuntu.com/ubuntu-ports/pool/main/libx/libxml2/libxml2-16_2.15.2+dfsg-0.1_arm64.deb)

```bash
work="$PWD/.local/darling-arm64"
port="$PWD/app/ports/darling"
mkdir -p "$work/downloads"
gh api repos/darlinghq/darling/actions/artifacts/14702695239/zip \
    > "$work/downloads/debs-arm64.zip"
xml=libxml2-16_2.15.2+dfsg-0.1_arm64.deb
curl -fL "https://ports.ubuntu.com/ubuntu-ports/pool/main/libx/libxml2/$xml" \
    -o "$work/downloads/$xml"
"$port/prepare-arm64-ci.sh" "$work/downloads/debs-arm64.zip" \
    "$work/downloads/$xml" "$work/ci"
```

### 构建 ELF 与 Mach-O

ELF 脚本检出固定版本并应用上表补丁，生成 ARM64 Linux 的 `darling`、`mldr`
和 `darlingserver`。Mach-O 使用固定版本的独立 Darling 源码树。将 `darling_src` 指向一个
已按上游构建说明初始化子模块的干净副本，其中 XNU、darlingserver 和 libkqueue 应与上表一致。
复建时使用新的输出目录。`CC_FOR_BUILD` 指定用 Clang 编译宿主 MIG 工具，
`CMAKE_SYSTEM_PROCESSOR=aarch64` 让 XNU 在 ARM64 目标上排除旧版 x86 select 包装器。

```bash
"$port/build-arm64-bootstrap.sh" "$arm64_toolchain" "$work/elf"

for patch in darlingserver-bootstrap-inline darlingserver-s2c-memory darlingserver-microthread-migration; do
    git -C "$darling_src/src/external/darlingserver" apply "$port/$patch.patch"
done
for patch in xnu-bootstrap-inline xnu-s2c-memory; do
    git -C "$darling_src/src/external/xnu" apply "$port/$patch.patch"
done
git -C "$darling_src/src/external/libkqueue" apply "$port/libkqueue-acceptconn.patch"

CC_FOR_BUILD=clang-18 cmake -S "$darling_src" -B "$work/mach-build" -G Ninja \
    -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    -DCMAKE_C_COMPILER=clang-18 -DCMAKE_CXX_COMPILER=clang++-18 \
    -DCOMPONENTS=core -DDARLING_CROSS_BUILD=ON -DCMAKE_SYSTEM_PROCESSOR=aarch64 \
    -DTARGET_ARM64=ON -DTARGET_x86_64=OFF -DTARGET_i386=OFF \
    -DENABLE_METAL=OFF -DENABLE_TESTS=OFF
cmake --build "$work/mach-build" --target system_loader system_kernel
```

### 组装 HAP 与 rootfs

在 `honguo/` 准备引擎。在 `app/` 构建并签署调试 HAP，`status` 应报告
`darling=true`。 [HAP 构建说明](../../README.md#构建)

```bash
app/tools/prepare-sandbox-engine.sh
app/tools/prepare-darling-rootfs.sh "$debian_root" "$work/ci/payload" \
    "$work/device" "$work/elf/bin" "$work/mach-build"
```

打包脚本将 ELF、两个位置的 `mldr`、`dyld`、内含 libkqueue 适配的
`libsystem_kernel.dylib` 和当前启动探针装入 `$work/device/darling-rootfs-v1.tar`。
三个位置参数的用法继续生成纯 CI 对照镜像。Debian 侧的 `libxml2.so.16` 由脚本放入客体
动态链接器默认路径，Darling launcher 启动服务时会过滤 `LD_LIBRARY_PATH`。
[CI 对应的环境处理源码](https://github.com/darlinghq/darling/blob/816cea6490d93886e2d4eb54b8c026c48e58bab5/src/startup/launcher-env.c)

## 在 Honguo 中运行

安装配套调试 HAP 后，将 `target` 设为已连接的设备。首次运行时引擎从 tar 解出应用私有
`darling-rootfs-v1`。之后的请求优先复用该目录。升级已有部署时，先备份现有解包目录并从新的
配套 tar 初始化，或整组更换运行时文件并校验回读内容。

```bash
files=/data/storage/el2/base/haps/entry/files
hdc -t "$target" file send -z -b app.hackeris.honguo "$work/device/darling-rootfs-v1.tar" \
    "$files/darling-rootfs-v1.tar"
app/tools/run-debug-command.sh "$target" status --cold
app/tools/run-debug-command.sh "$target" darling --cold --trace
app/tools/run-debug-command.sh "$target" darling --cold
```

每轮使用新的 `$files/darling-rootfs-v1/tmp/<请求 ID>/` 结果目录和 Darling 前缀。
将 `request` 设为调试输出中的请求 ID，回收包含 stdout、退出码和前缀残留的目录。
跟踪模式另生成 `$files/darling-trace-$request.log`，单次最多 8 MiB。

```bash
mkdir -p "$work/results"
hdc -t "$target" file recv -b app.hackeris.honguo \
    "$files/darling-rootfs-v1/tmp/$request" "$work/results/"
```

每轮应取得 `launch.exit=23`、`shutdown.exit=0`、空的 `prefix-residuals.log`，
以及 Ability 日志中的 `status=0`、`exit=0`、`signal=0`、`cleanup=0`、`killed=0`。
`launch.stdout` 应包含 `honguo-darling-main argc=3`、`arg1=<honguo>` 和
`arg2=<two words>`。探针确认服务端已退出后，才会清理本轮新建前缀里的残留 PID 文件和 socket。

## Mach IPC 复验

构建 CI 基础载荷时，第四个参数传入固定 Darling 源码树中的
`Developer/Platforms/MacOSX.platform/Developer/SDKs/MacOSX.sdk`。该 SDK 的头文件由
Darling 源码、子模块及其 CMake 配置生成。客户端和服务端用同一个 SDK 编译，并链接到
载荷的 libSystem。 [客户端](fixtures/mach-ipc-client.c) · [服务端](fixtures/mach-ipc-server.c)

```bash
sdk="$darling_src/Developer/Platforms/MacOSX.platform/Developer/SDKs/MacOSX.sdk"
"$port/prepare-arm64-ci.sh" "$work/downloads/debs-arm64.zip" \
    "$work/downloads/$xml" "$work/ci-ipc" "$sdk"
app/tools/prepare-darling-rootfs.sh "$debian_root" "$work/ci-ipc/payload" \
    "$work/device-ipc" "$work/elf/bin" "$work/mach-build"
```

安装支持 `darling-ipc` 的调试 HAP 后，将 `device-ipc/darling-rootfs-v1.tar` 上传到
应用的 `files/`。已解包过镜像的设备按上文的升级说明更新，再打开 Honguo。
[真机部署](#在-honguo-中运行)

```bash
app/tools/run-debug-command.sh "$target" darling-ipc
```

在 ARM64 Debian 对照环境，可用 `sh run-arm64-boot.sh <新结果目录> ipc` 运行同一探针。
启动和 IPC 探针共用 Darling 前缀的关闭和残留回收。
每轮记录 `ipc.stdout`、`ipc.stderr`、`ipc.exit`、关闭结果和前缀残留。客户端查找
`launchd` 注册的服务端口并发送 `41`，接收 `42` 和实际服务 PID。移除服务请求由
`launchd` 异步完成，客户端等待端口解除注册后应报告
`BOOTSTRAP_UNKNOWN_SERVICE`。重新加载后应由不同的服务 PID 再次回复 `42`。整轮
通过时脚本输出 `darling-arm64-ipc=pass`。

## 本地对照与早期探针

从 CI 准备脚本输出的 `darling-arm64-boot.tar.gz` 可在 ARM64 Linux 上复跑。
先将 `host-libs/libxml2.so.16` 放进对照环境的系统库搜索路径；每轮传入新的结果目录。
原版 CI 在 Pad 的独立 Sandbox 应用上暴露了 namespace `stat` 和 procfs `dup` 缺口。
Linux 对照早期也曾出现独立前缀第二轮超时。应用微线程迁移修复后，Linux 对照的三轮
均进入 `main`；对照使用早于 Pad 最终验收的大块回调版本。
原始记录在 `.local/darling-2a/{device/final,vm,bootstrap-rpc/stability}`。

```bash
sh /path/to/payload/run-arm64-boot.sh /path/to/new-results
```

以下两个探针在 `app/` 执行，分别测试合作式拷贝与早期 vchroot 路径回复。

```bash
tools/prepare-memory-probe.sh
work=.local/darling-memory-probe
native=entry/src/main/cpp
cc -O2 -Wall -Wextra -Werror -I"$native" -I"$work/sandbox" \
    tools/darling-memory-probe/linux_main.c "$native/fixtures/memory_probe.c" \
    "$work/sandbox/guest_memory.c" -o "$work/probe-linux"
"$work/probe-linux"
tools/darling-memory-probe/check-darling-bootstrap.sh
```

早期探针使用 [mldr 路径回复](mldr-vchroot-path-inline.patch) 和
[darlingserver 路径回复](darlingserver-vchroot-path-inline.patch)，基于 Darling
`559cc9ce01192cc1b24d37ae3cd08118fb2ea621` 和 darlingserver
`3604875f2d3fa46985e914650d23ce124f99ac27`。路径测试覆盖空路径、4095 字节上限、
超长路径、进程不存在，并核对已有 RPC 编号。内存探针覆盖有效跨页、不可访问页、
部分写入和目标退出。
[早期 Darling 源码](https://github.com/darlinghq/darling/tree/559cc9ce01192cc1b24d37ae3cd08118fb2ea621) ·
[早期 darlingserver 源码](https://github.com/darlinghq/darlingserver/tree/3604875f2d3fa46985e914650d23ce124f99ac27)
