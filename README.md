# Honguo

Honguo 将 iDroid 的 macOS 用户态运行路径移植到 HarmonyOS ARM64，目标是在鸿蒙设备上
启动 macOS 桌面并运行 ARM64 应用。移植以 iDroid 的实验性 macOS 支持为验收基线。

HarmonyOS API 26 平板已通过调试 HAP 安装、六项宿主检查和 iDroid `ikernel` 自有
Mach-O 运行测试。真实系统启动、Finder 与图形应用分别验收。

| 入口 | 内容 |
| --- | --- |
| [macOS 用户态移植路线](app/docs/roadmap.md) | iDroid 对齐范围、架构、鸿蒙参考代码和验收条件。 |
| [iDroid 构建与合并](app/ports/idroid/README.md) | 固定版本、源码边界、补丁重放、冲突处理和回退。 |
| [HarmonyOS 应用工程](app/README.md) | HAP 构建、Ability 调试入口和回归样例。 |
| [兼容性验证记录](app/docs/compatibility-validation.md) | 已验证的 Mach-O、Cocoa 和 Darling 样例、测试记录与制品。 |
| [Git 仓库管理规范](docs/git-workflow.md) | 源码、签名配置、制品和合并规则。 |
