# Sandbox 启动适配

[procfs 补丁](darling-proc-compat.patch)、[Unix socket 补丁](darling-socket-compat.patch)、
[Mach-O 扫描补丁](darling-macho-compat.patch)、[客体内存拷贝补丁](sandbox-s2c-memory.patch)
和 [时钟等待补丁](sandbox-clock-nanosleep.patch)基于 Sandbox
`62bf1aec2d58622ef53a5a16853484f864fe4465`，用于 Darling 2a 启动。
这些补丁遵循上游 MIT 许可证。 [Sandbox 上游仓库](https://gitcode.com/realhackeris/sandbox)

- 跟随式 `stat`、`fstatat` 和 `statx` 可以查询 `ns/user` 与 `ns/mnt`。
  同一客体视图中的进程共享两种合成身份。查询其他进程时沿用现有名册和代际检查，
  身份字段来自引擎合成，namespace 文件描述符和宿主 inode 未对客体开放。
- `dup` 系列为合成目录流增加独立的引擎私有 fd 引用，源 fd 与副本继续共享目录游标。
  关闭任一 fd 后，其余引用可继续读取。目录流丢失时仍由合成域拒绝读取。
- `/proc/<pid>/task/<tid>/children` 只列 Sandbox 能验证的客体进程。宿主提供
  `children` 时，按宿主记录的创建线程投影。Pad 缺少该文件，引擎在主线程入口按
  客体名册返回存活的直接子进程，并用进程代际排除 PID 复用。此时结果是进程级快照。
- AF_UNIX `sendmsg` 在映射地址超出 `sun_path` 时，打开已通过路径和权限校验的
  socket，用引擎临时持有的文件描述符定位 socket inode。发送结束后释放引用。
  这条适配覆盖 Darling 的单次 datagram 发送。
- thin arm64 Mach-O 的可执行文件映射（magic `0xFEEDFACF`、cputype `0x0100000C`）
  进入 svc 扫描：只枚举 `LC_SEGMENT_64` 中 `S_ATTR_PURE_INSTRUCTIONS` 的节，
  按档 A 严判据（只认 `svc #0`）打桩，Darwin `svc #0x80` 保持原样。Darling
  运行时的 `dyld` 与 `libsystem_kernel` 各有 3 个 Linux 入口
  （`_linux_syscall`、`_linux_syscall_cancelable`、`_sig_restorer`）。Mach-O
  按段映射，桩表向下分配：向上紧邻的是按序映射的 `__DATA_CONST`/
  `__LINKEDIT`，实测桩表落在 `0x100008000` 时 mldr 报
  `Cannot mmap segment __DATA_CONST ... File exists`，向下扫掠避开后续段。
- Darling 的内存回调可调用私有入口 `0x48504701`。入口只拷贝当前客体进程的内存，
  源地址和目标地址均交给引擎现有的受检访问接口，单次最多 4096 字节。零长度调用用于探测支持。
- 开启分发跟踪时，`clock_nanosleep` 走 C 分发器。时钟 ID 转换完成后，分发器沿用阻塞系统调用的释放窗口，
  睡眠期间允许同一客体进程的其他线程继续进入引擎。

## 复验

从 `honguo/` 将补丁应用到另建的 Sandbox 源码副本。

```sh
sandbox_repo=.local/darling-2a/sandbox-local
patches=("$PWD"/app/ports/sandbox/darling-{proc,socket,macho}-compat.patch
         "$PWD"/app/ports/sandbox/sandbox-{s2c-memory,clock-nanosleep}.patch)
git -C "$sandbox_repo" apply --check "${patches[@]}"
git -C "$sandbox_repo" apply "${patches[@]}"
```

在 ARM64 Linux 中从已打补丁的 Sandbox 工程运行 `bash scripts/unit_test_proc_roster.sh`。
以 AArch64 GNU C 工具链交叉编译名册驱动，在 QEMU Debian 13 中复验。内核提供
`children` 及人为将该文件置为 `ENOENT` 两种情形下，`off`、`observe`、`collab`
分别通过 641、667、690 项检查。日志为
`.local/darling-2a/next/vm/serial-fallback.log`。HarmonyOS SDK 使用上游引擎的 CMake
源清单和导出表生成 ARM64 `libsandbox_engine.so`。

同一个 ARM64 Linux 环境通过了 `tests_vfs_socket`，包含长映射地址下通过 socket
引用发送 datagram 的用例。日志为 `.local/darling-2a/next/socket-test/serial.log`。

Pad 复验（`darling --cold --trace`）的 trace 记录 `mmap2macho` 与随后 `mmap2`，
交接日志出现 `honguo handoff pc=0x1000001000`，`task_self_trap` 和
`mach_reply_port` 均返回成功。交接后 Sandbox 的分发器对 `process_vm_readv/writev`
返回 `ENOSYS`，`dyld` 随后因旧的 `vchroot_path` RPC 失败而中止。详细日志在
`.local/darling-2a/bootstrap-rpc/pad-rpc-detail.EYU5fH/`。

Pad 上使用现有 Sandbox 复验了 launcher 接下来要读取的进程字段。可见客体进程的
`comm` 可读，`stat` 查询 `exe` 返回 `ENOENT`，`cmdline` 只返回 `sleep\0`。
因此，Darling 对已有实例的核对还需要可比较的执行文件与前缀身份。补丁版引擎可
交叉编译并随 Honguo 调试 HAP 部署。 [Darling 真机复验](../darling/README.md#在-honguo-中运行)
