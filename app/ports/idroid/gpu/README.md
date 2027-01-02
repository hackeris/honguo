# iDroid 图形依赖

Honguo 以 iDroid 的 `gpu/sources.lock` 为起点。上游的 `scripts/gpu-sources.sh`
先分别检出 reims-vgpu 和 metal2vulkan，应用 iDroid 自己的补丁。
`trees.json` 中的 `idroid` 记录这一步的 Git 树，`honguo` 记录叠加本目录补丁后的树。
iDroid 本身的修订号在 [upstream.lock](../upstream.lock)。三者一同验收。

## 构建

在仓库根目录执行。使用含 OHOS 原生 SDK 的 DevEco 安装和带
`aarch64-unknown-linux-ohos` 标准库的稳定版 Rust。测试环境的 Rust 为 1.98.1。
`GUEST_ZIP` 指向 [guest.lock](../guest.lock) 对应的 iDroid guest 工作流制品。
`guest.py` 核对版本锁、SHA-256 和预期的文件集合。上游从缓存复用制品时，
用 APK 工作流的 `ios-kept` 输入清单逐项比较源码树，输入完全相同时可沿用发布前的
归档，在 `guest.lock` 中以 `artifact_commit` 记录实际构建提交。完整桌面需要与主机匹配的
macOS 驱动和服务。制品只留在本地的生成目录。

```sh
port=app/ports/idroid
python3 "$port/upstream.py" prepare
python3 "$port/guest.py" --archive "$GUEST_ZIP"
rustup target add --toolchain stable aarch64-unknown-linux-ohos
python3 "$port/gpu/build.py"
python3 "$port/gpu/build.py" resolve
```

没有下载缓存时，构建脚本调用 iDroid 的源代码准备脚本。离线构建可指定
`--sources "$SRC"`，其中两个子目录须是已应用 iDroid 补丁且 HEAD 树与记录一致的
Git 仓库。Cargo 使用上游锁文件，可在依赖齐备后设置 `CARGO_NET_OFFLINE=true`。
用 `OHOS_SDK_NATIVE` 覆盖原生工具链位置。只有两棵树通过检查、共享库链接和裁剪
成功之后才会切换 `active`。CMake 在构建时复核源码树和库摘要。

## 宿主接口

- 应用使用 IPC 原生子进程加载系统 Vulkan。iDroid 的 gpu-host 维持 Wire 3 服务，
  通过进程内的 reims-vgpu 库调用 metal2vulkan。macOS 的 Metal 框架从
  `RgfxAccelerator` 找到工作流提供的 `reims-graphics.bundle`。
  运行时按上游要求协商 Vulkan 1.3。当前 Pad 的 Vulkan 1.2 应用版本会限制
  核心时间戳和动态视口入口的加载。
- 在 OHOS 上，已登记的 BAR 2 映射直接提供独立的文件描述符。限定单一文件、
  零起始偏移和完整长度，保留上游的控制环写入及第二个映射的读取验证。
  关闭副本不会释放设备自身持有的映射。此流程无需利用 `/proc` 或 `fstat` 猜测所有权。
- 图形主机沿用上游的 Vulkan 表面复用与双平面布局探测。查不到可用布局时，
  按协议保守复制。调试版可在应用私有 `files` 下放置空文件 `direct_present`，
  下次进入桌面时启用鸿蒙 Vulkan 直接呈现试验。用文件中的 `0` 切回软件面板。
  应用把独立的 XComponent 窗口通过
  IPC Parcel 交给 GPU 子进程，渲染线程在替换窗口前释放旧交换链。直接呈现使用
  FIFO，交换链接收 ArkUI 逻辑方向的画面，再由鸿蒙合成窗口。沿用 iDroid 的 GPU
  完成回执来释放源 IOSurface。当前回执未包含实际亮屏时间。
  调试版可将私有 `files/direct_mailbox` 写为 `1`，在下次启动桌面时请求 MAILBOX。
  交换链仅在驱动报告支持时采用该模式。`report.json` 中的 `presentMode` 记录实际选择。
  无可用呈现窗口或交换链失败时，画面经原有面板交付，发送端使行差分基线失效。
  面板连接仍承载输入和应用可用状态。窗口重建、前后台恢复和光标须在真机一起检查。
  [实现参考](https://github.com/Miku06/honguo/tree/feat/ohos-gpu-passthrough-opt)
- OHOS 把开始多线程复制的最小数据量从 512 KiB 提高到 4 MiB，以降低分发小传输时
  的线程唤醒开销。较大的 IOSurface 复制仍可跨线程拆分。合并上游时检查
  `CopiedPages::copy` 的分块策略与阈值。
- 驱动支持并通过 GPU 写入、CPU 读取异构探针时，OHOS 通过
  `VK_OHOS_external_memory` 导入 `OH_NativeBuffer`作为 Shared Pool 的后备存储。
  非一致内存按访问方向做缓存维护，分配和回收计入宿主预算。线性图像别名也经过
  独立探针。合并上游时核对分配记账、GPU 队列所有权、映射寿命和探针失败后的复制路径。
  调试版可在应用私有 `files` 中将 `gpu_copy_only` 写为 `1`，下次启动时使用复制路径，
  用于同一设备上的对照测量。写为 `0` 后恢复驱动能力探测。
- `ohos-private-pool.patch` 在 OHOS 上用 16 MiB 单元分配私有显存，采用上游
  `PoolSizing::low_ram()` 的分池、闲置预留和回收策略。大对象仍按实际需求申请。
  图形主机对未呈现的表面保留 56 MiB 闲置预算，同时采用上游新的复用时限。
  合并上游时检查分配单元、预留策略和上限计算，并在 Pad 复测 Metal 回读和 WindowServer。
- `ohos-staging-spares.patch` 让 OHOS 只常驻两块 16 MiB 的图形传输暂存缓冲。
  两块缓冲可供一次循环复制复用，额外的并发传输仍按需申请暂存区，完成即释放。
  在 Pad 上用 Metal 读回、桌面复用比例和 `rt-staging-spares-held-most-kib`
  验证。标准桌面测试中，该指标的峰值由 65536 降至 32768 KiB。
- Vulkan 功能位来自查询。工作组和分层输出沿用上游的小工作组配置。
  OHOS 专门化后的着色器经过 [spirv.rs](spirv.rs) 修正控制流结构。缺少
  `shaderInt64` 时，同一入口还会转换物理地址运算。
  根据 [Khronos 对物理缓冲区地址的定义](https://github.khronos.org/SPIRV-Registry/extensions/KHR/SPV_KHR_physical_storage_buffer.html)，
  物理指针可与两个 32 位字的向量用 `OpBitcast` 互转。低字在前，
  保留 8 字节宽度和原有数组步长。当前覆盖标量地址、加减乘、移位、比较和位操作。
  64 位向量、原子操作和未支持的算术返回错误。原生支持 Int64 时直接使用上游输出。
- 在 Linux 上执行 `python3 app/ports/idroid/tests/check-spirv.py`。
  需要 glslang、SPIRV-Tools、Vulkan 加载器和支持设备地址与 Int64 的参考实现。
  默认优先 Mesa lavapipe。脚本比较原始、优化两种输入各 6,144 项输出，
  转换版创建设备时关闭 Int64。开发机测试与 Pad 上的客体驱动测试分别记录。

## 跟进上游

先按[主合并流程](../README.md)准备 iDroid 候选版本。保留旧 GPU 源码，
在另一个目录执行候选版本的 GPU 准备脚本。以下路径均指向未叠加 Honguo 补丁的树。
相同版本演练可让 `new` 与 `old` 指向同一个目录。

```sh
gpu=app/ports/idroid/gpu
old="$PWD/app/.generated/idroid/gpu/src"
new="$PWD/app/.generated/idroid/gpu/candidate"
review="$PWD/.worktrees/gpu-update"
proposal="$PWD/.worktrees/gpu-proposal"
IDROID_GPU_SRC="$new" bash "$IDROID_CANDIDATE/scripts/gpu-sources.sh" reims-vgpu metal2vulkan
python3 "$gpu/review.py" rebase "$old" "$new" "$review"
for repo in reims-vgpu metal2vulkan; do
  git -C "$review/$repo" range-diff refs/honguo/base..refs/honguo/before refs/honguo/candidate..HEAD
done
python3 "$gpu/review.py" export "$review" "$proposal"
diff -ru "$gpu/patches" "$proposal/patches"
diff -u "$gpu/trees.json" "$proposal/trees.json"
```

两个独立的审查检出各自处理三方合并。冲突留在相应 Git 检出中，
执行 `git status`、按接口语义修正，然后 `git add` 和 `git rebase --continue`。
上游已吸收的改动可以移除。新提交使用唯一的 `*.patch` 文件名作为标题。
导出前确认分支为 `honguo-review`，两个工作区均干净。
工具重放每套候选补丁并比较最终树，输出到新目录。输出不含编译结果或上游检出。

审查后同步两个 `series`、补丁文件和 `trees.json`。更新 `guest.lock` 并核对
驱动 Wire 版本、库 ABI、IPC 握手、共享内存的读写与寿命、着色器创建入口和
工作组限制。在单独 Git 工作树用新源目录重建 HAP。验证安装、命令行、
`ikernel-gpu`、`macos-metal` 和桌面首帧，再把锁文件与移植变更一起合并。
回退使用上一个已验证提交重建，避免交叉使用两个版本的客体和宿主。
