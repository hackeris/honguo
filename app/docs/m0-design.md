# 自有 Mach-O 诊断样例

鸿果工程包含一组由源码构建的 ARM64 Mach-O。它们验证宿主装载、参数传递、跨进程消息和
绘图入口。macOS 系统、应用兼容性和真实桌面使用 [iDroid 运行时](roadmap.md)。

| 入口 | 检查内容 |
| --- | --- |
| `cli` | 启动内置控制台程序，检查输出 `Honguo CLI`、参数和退出状态。样例覆盖数据段、计算和内置 dylib 的指针绑定。 |
| Mach 消息样例 | 由独立原生子进程接收请求。无效目的端口应报错，合法请求应回包 42。连续执行两次时检查服务进程和连接都正常回收。 |
| 图形样例 | 调用 Core Graphics 的矩形绘制入口，并由 ArkUI 显示。点击画布后核对矩形位置变化。 |
| `ikernel-host`、`ikernel-cli` | 分别验证 iDroid 所需的宿主能力和最小来宾。命令行样例的预期输出为 `Honguo ikernel`，退出码为 42。 |

样例源码和构建规则位于 [fixtures](../entry/src/main/cpp/fixtures/CMakeLists.txt)，
内置装载器见 [macho_loader.c](../entry/src/main/cpp/runtime/macho_loader.c)。
整组功能可用[签名 HAP 与调试入口](../README.md)复验。通用 `dyld`、端口权利及完整
AppKit 仍应在[已安装的 macOS 会话](compatibility-validation.md)中分别验证。
