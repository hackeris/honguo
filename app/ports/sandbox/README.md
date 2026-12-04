# Sandbox 启动适配

[darling-proc-compat.patch](darling-proc-compat.patch) 基于 Sandbox
`62bf1aec2d58622ef53a5a16853484f864fe4465`，用于 Darling 2a 启动。
补丁遵循上游 MIT 许可证。 [Sandbox 上游仓库](https://gitcode.com/realhackeris/sandbox)

- 跟随式 `stat`、`fstatat` 和 `statx` 可以查询 `ns/user` 与 `ns/mnt`。
  同一客体视图中的进程共享两种合成身份。查询其他进程时沿用现有名册和代际检查，
  身份字段来自引擎合成，namespace 文件描述符和宿主 inode 未对客体开放。
- `dup` 系列为合成目录流增加独立的引擎私有 fd 引用，源 fd 与副本继续共享目录游标。
  关闭任一 fd 后，其余引用可继续读取。目录流丢失时仍由合成域拒绝读取。

## 复验

从 `honguo/` 将补丁应用到另建的 Sandbox 源码副本。

```sh
sandbox_repo=.local/darling-2a/sandbox-local
patch="$PWD/app/ports/sandbox/darling-proc-compat.patch"
git -C "$sandbox_repo" apply --check "$patch"
git -C "$sandbox_repo" apply "$patch"
```

在 ARM64 Linux 中从已打补丁的 Sandbox 工程运行 `bash scripts/unit_test_proc_roster.sh`。
本轮以 AArch64 GNU C 工具链交叉编译相同驱动和引擎模块，然后在 QEMU Debian 13 中
运行。旧实现出现 9 项预期失败，补丁版 `off`、`observe`、`collab` 分别通过
635、661、684 项检查。HarmonyOS SDK 使用上游引擎的 CMake 源清单和导出表生成了
ARM64 `libsandbox_engine.so`。日志与制品在 `.local/darling-2a/`。

Pad 上使用现有 Sandbox 复验了 launcher 接下来要读取的进程字段。可见客体进程的
`comm` 可读，`stat` 查询 `exe` 返回 `ENOENT`，`cmdline` 只返回 `sleep\0`。
因此，Darling 对已有实例的核对还需要可比较的执行文件与前缀身份。补丁版真机复验
需要完整 Sandbox HAP 和匹配的调试签名。 [Darling 2a 启动复验](../darling/README.md#2a--arm64-启动复验)
