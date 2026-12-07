# Honguo 推进路线

目标是在 HarmonyOS ARM64 普通应用环境中运行 macOS ARM64 应用。首个产品验收选择
一个原版 AppKit 应用，在 Pad 上完成一项可重复的日常操作。

## 已验收的基线

| 能力 | 证据与覆盖范围 |
| --- | --- |
| ARM64 Mach-O 执行 | `7cbea1f` 的 Pad 回归覆盖代码和数据段、动态绑定、CLI、固定端口 Mach 消息和 Canvas 重绘。 [运行路径验收](compatibility-validation.md) |
| 首个 macOS 窗口 | `1731e93` 上，上游 Minimal App 的 ARM64 Mach-O 在 Pad 打开 HarmonyOS 子窗口，关闭事件进入客体回调，随后可重新打开。 [复验说明](../README.md#macos-窗口样例) |
| 协作式跨进程拷贝 | `e5d95e8` 的签名 HAP 在 API 26 Pad 连续通过两轮双进程探针，覆盖路径回填、Mach 消息结构往返、跨页读写、坏地址、部分写入和目标退出。 |
| Darling 启动路径回复 | `e5d95e8` 的 `vchroot_path_inline` 补丁通过 Linux RPC 专项测试，覆盖五种路径与进程状态，原有 RPC 编号保持兼容。 [移植记录与复验](../ports/darling/README.md) |
| 完整 Darling 命令行启动 | `a671e25` 收录的配套运行时在 API 26 Pad 三次以全新前缀冷启动 `boot-main`，均进入 `main`，收到预期参数，返回 `23` 并干净关闭。 [制品与真机验收](compatibility-validation.md#darling-命令行启动) |
| 独立客体 Mach IPC 往返 | API 26 Pad 两轮通过服务注册、`mach_msg` 请求回包、移除后查找失败和服务重启。 [真机验收](compatibility-validation.md#独立客体-mach-ipc) |

已完成的 Darling 命令行启动提供阶段 B 的真机基线。阶段 C 已验收独立客体的正常往返与
服务重启。内置样例继续提供装载、进程通信和显示三条回归路径。

## 运行时选择

- 初始基线使用 Darling 上游，固定 `mldr`、`dyld`、`libSystem`、`darlingserver`
  和 Cocotron 的配套版本。从标准 ARM64 Linux 到 Pad 复用同一运行时制品和验收输入。
  VibeDarling 用同一探针复测已经定位的缺口。
- Sandbox 承载 ARM64 Linux 用户态、进程和文件环境。显示先接 Sandbox 的 Weston，
  让复用的 AppKit 处理控件和事件，鸿蒙侧处理上屏与输入传递。
- 跨进程内存适配保留 `Process::readMemory/writeMemory`。启动期的数据随 RPC 请求或
  回复传输。libSystem 阶段由已登记的目标客体执行本地拷贝，沿用 Sandbox 的
  `guest_memory_read/write`。线程取消标志等高频状态单独核对持锁与唤醒顺序，
  确有需求时使用显式共享内存。
- Mine 提供 AppKit 行为用例和实现参考。xnulinux 用于核对 Darwin 行为与内核契约。

## 阶段与验收

| 阶段 | 工作 | 通过条件 |
| --- | --- | --- |
| A · ARM64 Linux 基线 | 用原生 ARM64 Linux 或 ARM64 系统虚拟机构建 Darling 上游，先复跑原始版本，再应用成对的路径回复补丁。把运行时装入独立前缀。 | 用 `DARLING_NONROOT` 启动一个常规工具链构建的动态 ARM64 Mach-O。记录 `mldr → dyld → libSystem → main` 的到达顺序、参数、stdout 和退出码。记录可复用的产物及测试输入哈希。 |
| B · Sandbox 启动 | 在 Pad 的 Honguo 调试 HAP 内，用嵌入的 Sandbox 引擎运行配套 Darling。检查启动期缓冲区访问、进程生命周期和页权限。 | 同一动态 Mach-O 至少两次冷启动均到达 `main`，参数、stdout 和退出码与 Linux 对照对齐。每次退出后核对服务进程和 socket 回收。 |
| C · 真实 Mach IPC | 在复用的运行时中启动两个 Mach-O 进程，由 `darlingserver` 管理实际 Mach 端口。接入启动后确实用到的协作式拷贝。 | 真实 Mach API 完成申请端口、请求、回包和关闭。覆盖坏缓冲区、部分写入和目标退出，记录返回值与生命周期；重启后再次成功。 |
| D · AppKit 交互 | 用标准 AppKit 编译一个含 `NSButton` 和 `NSTextField` 的 ARM64 程序，通过 Cocotron 和 Weston 渲染并传递触控。 | Pad 连续点击后，屏幕文字从 `0` 变为 `1`、`2`，客体日志记录对应的 target/action 回调，关闭后能够重新打开。 |
| E · 日常应用 | 选择一个原版 ARM64 AppKit 小应用，优先选择可打开和保存本地文本的应用。按实际调用定位共用运行时和框架缺口。 | 在 Pad 完成打开文件、修改、保存、退出后重开的完整流程。记录应用版本、二进制哈希和已验证操作。 |

## 当前优先事项

1. 用 [Darling 构建与真机复验](../ports/darling/README.md) 维护阶段 B，调试 HAP 和 rootfs
   成对回归。阶段 A 的 Linux 对照可用于区分上游与 Sandbox 的行为差异。
2. 在已通过正常往返和服务重启的 `darling-ipc` 探针上，阶段 C 继续核对坏缓冲区、
   部分写入和请求进行中服务端退出时的错误码与端口回收。
3. 继续使用 Darling 上游。若阶段 C 实测需要大范围改动进程或信号语义，用 VibeDarling
   跑同一输入并比较补丁范围。两套都需要大范围改造时，再评估组件级复用。

阶段 D 通过后，根据目标应用实际依赖决定 Swift、WebKit、Metal 或鸿蒙逐应用原生窗口
的优先级。

## 记录与清理

验收记录包含 Honguo 与各上游完整提交号、构建参数、设备系统版本、产物 SHA-256、
可重放命令和测试输出。Linux 基线与 Pad 结果各自标明。构建产物和原始日志放在
`honguo` 下的 `.local/`，必要的临时工作树放在 `.worktrees/`。用完后先核对提交与
本地文件，再移除临时工作树并清理 Git 登记。 [仓库管理规范](../../docs/git-workflow.md)
