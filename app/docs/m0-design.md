# Honguo M0 最小 Mach-O 装载设计

本文记录 2026-11-26 的原始 M0 设计。当前实现路线与验收关口见 [Honguo 推进路线](roadmap.md)。

上游结论：三仓库可行性调研（sandbox / darling / xnulinux）判定路线③「原生 Darwin 用户态层」为产品路线；本文档是该路线第一个里程碑 M0 的实现设计。

---

## 1. M0 的定位

M0 用最小代码量验证路线③的四个基础假设。验证结果为后续的 HarmonyOS 应用和 Mach-O 装载器提供实现依据。

| # | 假设 | 验证手段 | 买断程度 |
|---|---|---|---|
| R1 | Mach-O 镜像可装进匿名 RWX 并原生执行 | 装载器 + 静态 hello（T1） | 完全 |
| R2 | 宽判据打桩命中 `svc #0x80`（x16 传号）站点并正确分发 | 带原生 svc 的 hello（T2） | 完全 |
| R3 | Darwin 号编码映射到宿主 syscall | T2 的 shim 接号 | **部分**：M0 生成器与 shim 自洽即绿，证明的是 x16 分发机制；真实 XNU 号表与错误返回约定在 M2 接真实 libSystem 时才兑现 |
| R4 | LC_UNIXTHREAD + 初始栈能干净交权进 guest 入口 | 全部用例 | 完全 |

任何一项失败，M1/M2 计划需要重估。

## 2. 证据锚点（已核实的源码依据）

| 结论 | 出处 |
|---|---|
| `is_svc_wide` 掩码 `0xFFE0001F` 忽略 imm16，`svc #0x80`（编码 `0xD4001001`）掩码后为 `0xD4000001`，命中 | sandbox `entry/src/main/cpp/sandbox/patch_code.h:36-37` |
| 设计文档已预见 Apple 平台 `svc #0x80`，「imm≠0 真 svc 在别的 ABI 是现实」，档 A 严判据对 Darwin 全漏报 | sandbox `docs/svc-thin-container-design.md` §4.2 |
| 桩模板按 x8 存号（`cmp x8,#93`、`str x8,[sp,#48]`），Darwin 需重排 | sandbox `entry/src/main/cpp/sandbox/svc_patch.c:85-135` |
| 保真壳 x16 是声明偏差寄存器；AAPCS64 中 x16/x17 为平台寄存器，Apple 代码不允许跨调用依赖，契约原样适用 | sandbox `entry/src/main/cpp/sandbox/dispatcher_entry.S:89` |
| darling mldr 在 aarch64 上完成 Mach-O 解析、16K ABI 页适配（`max(宿主页, ABI 页)`）、LC_UNIXTHREAD 切栈跳转 | darling `src/startup/mldr/loader.c:42-88, 1119-1127` |
| darling 只扫 `S_ATTR_PURE_INSTRUCTIONS` 节做指令改写——Mach-O 节信息可靠，扫描策略比 ELF 数据节补集更简单 | darling `src/startup/mldr/loader.c:127-209`、`tsd_rewrite.h` |
| 匿名 RWX 在目标设备可用（内核级权限、无门、fork 继承）；文件映射 exec 与 execve 全拒，装载必须进程内 | sandbox `docs/svc-thin-container-design.md:992-995`、`docs/design/compatibility.md:392,446` |
| elf_load.c 的装载序（RW 匿名占位 → 写入 → RWX → 收窄 → i-cache）在设备验证过 | sandbox `entry/src/main/cpp/sandbox/elf_load.c:1224-1349` |

## 3. Darwin arm64 ABI 要点（实现依据，对表状态标注）

### 3.1 系统调用约定

- trap 指令：`svc #0x80`，号寄存器 **x16**，参数 x0-x7，返回 x0。
- 号编码公式（XNU `osfmk/mach/syscall_sw.h`）：类左移 24 位。类值：MACH=1、MACHDEP=2、UNIX=3。
  - BSD syscall n → `0x03000000 | n`（write=4 → `0x03000004`，exit=1 → `0x03000001`）
  - Mach trap n → `0x01000000 | n`
  - Machdep n → `0x02000000 | n`（`thread_set_tsd_base` = machdep 3）
- BSD 基号表：darling `src/xtrace/bsd_trace.cpp`（[1]=exit、[4]=write、[6]=close…）。
- **对表状态**：类编码公式与错误返回约定（x0 如何标记错误）待 task#1 克隆 darling-xnu 后按源码钉死。M0 不受影响（生成器与 shim 自洽），生成器内常量一律附公式出处注释，钉死后在 `macho_ref.md` 落「对表验证」记录。

### 3.2 Mach-O 装载要素（M0 范围）

- header64：magic `0xFEEDFACF`，cputype `0x0100000C`（ARM64），filetype `MH_EXECUTE`(2)。
- load commands（M0 手工二进制只需 3 类）：`LC_SEGMENT_64`(0x19) × __PAGEZERO/__TEXT/__DATA、`LC_UNIXTHREAD`(0x5)。
- AArch64 thread state：33 个 uint64（x0-x28、fp、lr、sp、pc、cpsr），flavor `ARM_THREAD_STATE64`(6)，count 33。sp 与 pc 由装载器填。
- 段映射规则：宿主页 4K、Mach-O ABI 页 16K，统一按 16K 边界映射，尾页清零；`__PAGEZERO`（arm64 vmsize 4GB）做地址禁区校验。
- fat 二进制：fat header big-endian，每 slice 的 align 字段是 2 的幂指数（ARM64 为 14）；slice 选择按 cputype 精确匹配（参考 darling `fat_slice.c:55-145`，其不匹配 subtype 的行为沿用并注释）。

### 3.3 桩模板改动（x16 版）

对 sandbox `k_stub_tmpl[31]` 的重排清单：

1. **存号顺序硬约束**：`str x16,[sp,#48]`（存号）必须在 `ldr x16,lit` 之前；`mov x0, x16` 传号给分发器。
2. 入口特判 `cmp x8,#93/#139` 换 Darwin 常量：M0 单线程不触发 `__unmapself` 类路径（Apple 的线程栈释放在内核侧 `bsdthread_terminate`），特判按 Darwin 语义占位，文件头注释标注「M2 落真实 libSystem 后复验」。
3. 帧尺寸 144B（Go clone 避让设计）对 Apple libc 无意义但无害，结构保留以减少变量。
4. 回穿哨兵 `cmn x0,#4096` 与 `DISPATCH_PASS` 契约不变（宿主侧约定，与 guest ABI 无关）。
5. 每条改动机器字与 `scripts/stub_v3_ref.s` 同法对表验证。

### 3.4 扫描判档

- Mach-O 装载一律有节信息，走「只扫 `S_ATTR_PURE_INSTRUCTIONS` 节」策略（档 B 等价，宽判据）。
- 无节信息的 Mach-O 视为非法输入，**显式失败**，不做档 A 回退——严判据对 Darwin 是全漏报，静默跳过等于放任意真 svc 逃逸到宿主内核（宿主 seccomp 白名单外的号直接 SIGSYS 杀进程，这层保护反而兜不住有危害的号）。

## 4. 组件设计

```
app/                                ← 新模块，MIT；从 sandbox 拷贝的文件保留原版权头
├── docs/
│   ├── m0-design.md                ← 本文档
│   └── macho_ref.md                ← 生成器常量与 XNU 源码对表记录（task#1 后补验证标记）
├── scripts/m0/
│   ├── gen_macho.py                ← 纯 Python 生成测试 Mach-O（手编码机器字，零工具链依赖）
│   └── run_m0.sh                   ← 一键：生成 → 交叉编译 → 运行 → 断言 stdout → 失败非零退出
├── loader/
│   ├── macho_load.c / .h           ← Mach-O 解析 + 匿名 RWX 装载（移植 elf_load.c 模式）
│   └── initial_stack.c             ← LC_UNIXTHREAD 初始栈（M0 最小布局，接口预留完整布局）
├── patch/
│   ├── macho_svc_patch.c           ← S_ATTR_PURE_INSTRUCTIONS 节扫描（宽判据）
│   ├── darwin_stub.S               ← x16 版桩模板
│   └── darwin_dispatch.c           ← 最小号表：write/exit/mmap（宿主 Linux syscall 直发）
└── tests/
    ├── t1_direct_call/             ← R1：guest 直接 bl shim（无 svc，隔离装载变量）
    ├── t2_raw_svc/                 ← R2+R3：guest 原生 svc #0x80（验证打桩 + 号映射）
    └── t3_fat/                     ← fat 二进制 ARM64 slice 选择
```

### 4.1 gen_macho.py

- 全部指令机器字由生成器内的编码函数计算（`enc_b`/`enc_movz`/`enc_movk` 等小函数，参照 `patch_code.h` 风格），每条指令附 ABI 出处注释；不依赖 clang/汇编器。
- 三个用例：
  - **T1**：静态 `MH_EXECUTE`，入口直接 `bl shim_entry`（shim 由装载器作为宿主侧导出面提供），写 hello 后经 shim exit。不经过 svc，隔离出装载层变量。
  - **T2**：入口 `movz/movk x16, #0x300004` → `svc #0x80`（write）→ `movz/movk x16, #0x300001` → `svc #0x80`（exit）。装载时被 `macho_svc_patch.c` 改写进桩，验证 R2/R3。
  - **T3**：fat 容器（big-endian header）包 T2 的 ARM64 slice，验证 slice 选择。
- 生成器对产物做自校验断言（magic、ncmds、sizeofcmds、段对齐 16K、slice 偏移按 align 重排）。

### 4.2 macho_load.c

从 `elf_load.c` 移植骨架，改动映射到下表（MIT 许可，保留原文件版权头注释并注明改写来源）：

| elf_load.c | macho_load.c |
|---|---|
| ELF header/phdr 解析 | Mach-O header/load command 解析（仅 M0 三类命令，未知命令显式拒绝） |
| ET_DYN/ET_EXEC 基址策略 | Mach-O 无重定位概念，静态镜像按 `__TEXT` vmaddr 固定映射，冲突即失败 |
| 匿名 RW 占位 + MAP_FIXED_NOREPLACE | 同 |
| PT_LOAD 段拷贝 + bss 清零 | LC_SEGMENT_64 段拷贝 + `filesize < vmsize` 尾页清零 |
| svc_patch 调用（RW 窗口内） | 同（`macho_svc_patch`，RW 窗口内完成改写） |
| RWX 收窄按 p_flags | 收窄按 segment initprot |
| 伪造栈 + 切 sp 跳入口 | 同，入口取 LC_UNIXTHREAD pc/sp（无 LC_UNIXTHREAD 显式失败，M0 不支持 LC_MAIN） |

### 4.3 darwin_dispatch.c

- 号表用静态表（fail-closed）：未知号一律回错误，不回穿宿主（防逃逸）。
- write/exit/mmap 直发宿主 Linux syscall（`svc #0` + Linux 号，与 sandbox 引擎同法）。
- shim 自身定义的临时错误约定：x0 负值 = -errno（Linux 风格）；真实 Darwin 错误约定钉死后在 `macho_ref.md` 记录差异与迁移项。

## 5. 测试环境策略

| 层 | 环境 | 覆盖 | 定位 |
|---|---|---|---|
| 主测试面 | aarch64 Linux 构建机（sandbox 全量构建所用的那台） | R1-R4 全部逻辑路径，原生执行 | **唯一可信执行面** |
| 可选快迭代面 | 本机 x86_64 WSL2 + `qemu-aarch64`（已确认安装） | 同上逻辑 | 仅在已知限制内使用 |
| 设备面 | Pad + `hdc`（工具链已确认，设备当前未连接） | HongMeng 匿名 RWX + seccomp 实况 + task#2 探针 | 里程碑验收必须 |

**qemu-user 已知限制（记录在案，不回避）**：打桩路径是「qemu 翻译的装载器改写指令字 → qemu 翻译的 guest 执行改写后的字」，依赖 qemu 的 translation block 失效逻辑正确处理该自改码序列；sandbox 的打桩机制只在原生 aarch64 验证过，qemu-user 下无先例。qemu 出伪影时调试对象是 qemu 而非本代码。因此：qemu 仅作开发期快速迭代，**机制验收以原生 aarch64 结果为准**；qemu 上首跑 T2 前先跑一个「改写后立即执行」的最小 SMC 探针用例，探针红则 qemu 面整体弃用，不进入排查。

设备复测目的：拿到 Mach-O 版打桩在 HongMeng 上的第一手证据，顺带执行 task#2 探针（PAC 状态、跨进程 process_vm、CLONE_NEW*、svc #0x80 打桩）。

## 6. M0 明确不覆盖

dyld 协作、真实 libSystem、Mach port/IPC、线程（pthread/bsdthread_terminate）、信号帧与 sigreturn、commpage、TPIDRRO_EL0 改写、arm64e/PAC、chained fixups、LC_LOAD_DYLINKER、LC_MAIN。每项归属：栈完整布局与信号 → M1；libSystem/dyld/TLS/commpage → M2；AppKit/图形 → M3/M4。

## 7. 验收标准

1. `scripts/m0/run_m0.sh` 一键全链：生成三个用例 → `aarch64-linux-gnu-gcc` 交叉编译（已确认本机安装）→ 主测试面运行 → stdout 逐字节断言 → 任一失败非零退出；每阶段显式打印。
2. T1/T2/T3 在主测试面全绿；设备面（Pad 接入后）T1/T2 复测全绿。
3. `macho_ref.md` 落齐：号编码公式、栈布局、fat 格式、错误约定的对表结果与出处；未钉死项显式标注「待验证」。
4. 毁灭性重建演练：`rm -rf build && ./scripts/m0/run_m0.sh` 从零全绿。

## 8. 工作量与前提

| 项 | 量级 |
|---|---|
| 生成器 + T1（装载 + 切入） | 1~2 天 |
| T2（x16 桩重排 + 分发 + 号映射） | 1~2 天 |
| T3 fat + 三层环境复测 + 验收脚本与演练 | 1~2 天 |
| 纯工程合计 | 3~6 个工作日 |
| 日历时间（含构建机协调、设备接入等待） | 1~2 周 |

成立前提：
1. 原生 aarch64 测试面可用（**待定：sandbox 构建机的使用方式，ssh 还是本地跑，待用户确认**）。
2. 号编码对表（task#1）不返工。
3. 设备接入（hdc list targets 当前为空）。

## 9. 依赖与排期关系

- **task#1（darling submodule 克隆与 darlingserver 调研）**：为 3.1 的对表提供源码；并行推进，不阻塞 M0 开工。
- **task#2（设备探针）**：设备接入后与 M0 设备复测合并执行。
- **M1（嵌套 PoC，darling 进 sandbox guest）**：独立轨道，与 M0 并行。
- **M2 及以后**：以 task#1 的 darlingserver 调研结论修正工作量后另立设计文档。
