# Honguo

Honguo 的目标是在 HarmonyOS ARM64 上运行 macOS ARM64 应用。当前基线已在
HarmonyOS Pad 上通过调试 HAP 内嵌的 Sandbox 与 Darling，将自有动态 Mach-O
命令行样例 `boot-main` 冷启动到 `main`。

| 入口 | 内容 |
| --- | --- |
| [HarmonyOS 应用工程](app/README.md) | HAP 构建、Ability 调试入口和内置回归样例。 |
| [Darling 运行时](app/ports/darling/README.md) | 固定上游、构建配套组件、生成 rootfs 和真机复验。 |
| [Sandbox 引擎](app/ports/sandbox/README.md) | 引擎准备方式、上游补丁和验证范围。 |
| [阶段验收](app/docs/compatibility-validation.md) | 真机通过条件、测试记录和制品哈希。 |
| [推进路线](app/docs/roadmap.md) | 当前验收范围和后续兼容性关口。 |
| [Git 仓库管理规范](docs/git-workflow.md) | 源码、签名配置、制品和合并规则。 |
