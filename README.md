# 鸿果（Honguo）

鸿果 将 iDroid 的 macOS 用户态运行路径移植到 HarmonyOS ARM64，目标是在鸿蒙设备上
启动 macOS 桌面并运行 ARM64 应用。移植以 iDroid 的实验性 macOS 支持为验收基线。

HarmonyOS API 26 平板已安装签名 HAP，能从原始 IPSW 在设备上安装 macOS 27.2.1，
运行系统的 `/bin/sh`、`uname` 与 `sw_vers`。客体 Metal 探针已通过 GPU 写入和回读。
iDroid v0.15.2 适配已在 Pad 上验证桌面、Finder 与计算器。切后台时仍复现了系统 OOM 对
图形进程的终止。
应用与文件功能的回归范围见[与 iDroid 的差异](app/docs/idroid-macos-alignment.md)。

![鸿蒙 Pad 上运行的 macOS 桌面，Finder 显示应用程序，前台打开计算器](docs/images/macos-desktop.jpg)

*鸿果 v0.1.1 在 HarmonyOS 平板上运行 macOS 27.2.1，原生分辨率 2800 × 1840。*

## 移植源码

鸿果将上游版本固定在 [upstream.lock](app/ports/idroid/upstream.lock)。
[iDroid 补丁](app/ports/idroid/patches) 按 [series](app/ports/idroid/patches/series) 顺序重放。
[图形补丁](app/ports/idroid/gpu/patches) 分别维护 reims-vgpu 和 metal2vulkan 的适配。
鸿蒙专用实现位于 [系统适配层](app/ports/idroid/ohos) 和 [应用原生层](app/entry/src/main/cpp/macos)。

| 入口 | 内容 |
| --- | --- |
| [macOS 用户态移植路线](app/docs/roadmap.md) | iDroid 对齐范围、架构、鸿蒙参考代码和验收条件。 |
| [iDroid 构建与合并](app/ports/idroid/README.md) | 固定版本、源码边界、补丁重放、冲突处理和回退。 |
| [HarmonyOS 应用工程](app/README.md) | HAP 构建、Ability 调试入口和回归样例。 |
| [兼容性验收与排查](app/docs/compatibility-validation.md) | 当前的 Pad 验收方法、内存观察和会话故障定位。 |
| [Git 仓库管理规范](docs/git-workflow.md) | 源码、签名配置、制品和合并规则。 |
| [与 iDroid 的差异](app/docs/idroid-macos-alignment.md) | 已验证功能、设备限制和待测项目。 |

## 许可证

鸿果采用 [GNU 通用公共许可证第 3 版](LICENSE) 或任何后续版本
（`GPL-3.0-or-later`）。项目基于 [iDroid](https://github.com/tiann/iDroid)，
固定版本与移植补丁见 [iDroid 移植说明](app/ports/idroid/README.md)。

第三方代码和素材保留各自的版权及许可声明，包括 [Sandbox](app/ports/sandbox/LICENSE)。
在鸿果主界面选择「下载 macOS 镜像」，将原始 IPSW 保存到「文件管理」可见的目录，再从中选择镜像安装。
