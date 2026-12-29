# Honguo

Honguo 将 iDroid 的 macOS 用户态运行路径移植到 HarmonyOS ARM64，目标是在鸿蒙设备上
启动 macOS 桌面并运行 ARM64 应用。移植以 iDroid 的实验性 macOS 支持为验收基线。

HarmonyOS API 26 平板已安装签名 HAP，能从原始 IPSW 在设备上安装 macOS 27.2.1，
运行系统的 `/bin/sh`、`uname` 与 `sw_vers`。客体 Metal 探针已通过 GPU 写入和回读。
桌面还在调试，WindowServer 的首帧曾为黑屏，Finder 和图形应用仍需单独验收。

| 入口 | 内容 |
| --- | --- |
| [macOS 用户态移植路线](app/docs/roadmap.md) | iDroid 对齐范围、架构、鸿蒙参考代码和验收条件。 |
| [iDroid 构建与合并](app/ports/idroid/README.md) | 固定版本、源码边界、补丁重放、冲突处理和回退。 |
| [HarmonyOS 应用工程](app/README.md) | HAP 构建、Ability 调试入口和回归样例。 |
| [兼容性验证记录](app/docs/compatibility-validation.md) | Pad 上的镜像安装、系统命令、图形链路及早期样例。 |
| [Git 仓库管理规范](docs/git-workflow.md) | 源码、签名配置、制品和合并规则。 |
