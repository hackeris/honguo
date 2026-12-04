# Darling 启动期内存适配

使用 `DARLING_NONROOT` 启动时，`mldr` 向 `darlingserver` 查询 vchroot 路径。
这发生在 macOS 程序和 libSystem 接管之前。此时 mldr 的 RPC 接收钩子遇到
S2C 会中止，路径因此通过普通 RPC 回复携带。

- [darlingserver-vchroot-path-inline.patch](darlingserver-vchroot-path-inline.patch) 在现有
  编号末尾增加 `vchroot_path_inline`，把路径放入有界回复。服务端按调用线程关联的
  Process 查找前缀，路径上限为 4095 字节，回复中的路径以 NUL 结尾。
- [mldr-vchroot-path-inline.patch](mldr-vchroot-path-inline.patch) 让 mldr 读取这条回复，
  检查长度和 NUL 后继续装载。两份补丁应应用到同一构建。

补丁保留了原有 RPC 编号和 `Process::readMemory/writeMemory` 接口。真实启动链还需要
处理系统配置、代码签名状态、执行文件路径和 UUID 等缓冲区。
接入常规跨进程拷贝时，需要验证 libSystem 阶段的 S2C 以及持锁路径的调用时序。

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
