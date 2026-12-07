# HarmonyOS ARM64 运行路径验收

在 HarmonyOS API 26 的 ARM64 Pad 上，用同一个调试签名 HAP 验证了动态 CLI、
跨进程 Mach 消息和触摸重绘。样例均由项目源码构建为 macOS ARM64 Mach-O，并在
HarmonyOS 端装载执行。

| 阶段 | 真机验收 |
| --- | --- |
| M1 动态 CLI | 主程序通过 dylib 绑定调用源码构建的 `write` 入口。宿主传入 `argv[1]`，接收 stdout，主程序返回退出码 `0`。计算、数据段和单指针动态绑定样例一并通过。 |
| M2 跨进程 Darwin 服务 | Mach-O 调用 `mach_msg`，请求经本机 Unix socket 交给独立的 NativeChildProcess。无效目的端口先返回错误，合法请求回包 `42`，并核对不同的 PID 和服务连接关闭。连续运行两次获得两个服务进程。 |
| M3 轻量 GUI | Mach-O 调用 `CGContextFillRect`，宿主 Canvas 显示矩形。触摸坐标重新进入 Mach-O 后，矩形从 `(16,18)` 移到 `(144,88)`，大小为 `96 × 40`。触摸前后都核对了画布像素。 |

M1 采用内置 dylib、导出字典树和普通非惰性指针绑定，`write` 通过自有
Darwin ARM64 trap 入口接入宿主。M2 使用 Mach 消息头和一对样例端口名，
服务按每次调用独立启动。M3 接入单个 Core Graphics 绘制接口，并通过
ArkUI 转换坐标后上屏。通用 `dyld`、Mach port 权利管理、AppKit 窗口和第三方
应用兼容性分别需要额外验收。
[XNU Mach 消息定义](https://github.com/apple-oss-distributions/xnu/blob/main/osfmk/mach/message.h) ·
[Apple CGContextFillRect 文档](https://developer.apple.com/documentation/coregraphics/cgcontext/fill%28_%3A%29-7a0rk?language=objc)

## 复验

按 [构建说明](../README.md) 安装签名 HAP 后，运行 CLI 样例并核对输出与输入、
退出码 `0`。连续运行两次 Mach 消息样例，核对回包和不同的服务 PID。运行图形
样例后点击画布右上角，核对矩形的位置变化。日志标签为 `DarwinCore`。

## Darling 命令行启动

2026-12-05 在 HarmonyOS `7.0.0.111`（API 26）ARM64 Pad 上，用 Honguo 调试 HAP
内嵌的 Sandbox 和配套 Darling 运行时，三次以新前缀冷启动自有动态 Mach-O
`boot-main`。运行时补丁由提交 `a671e257172ea557624cafa8d8448d48700b9159` 收录。
[构建与复验命令](../ports/darling/README.md)

| 轮次 | 请求 ID | 客体退出 | 关闭与清理 |
| --- | --- | --- | --- |
| 开启 Sandbox 跟踪 | `honguo-1796403864-2101507` | `23` | 通过 |
| 普通冷启动 | `honguo-1796403903-2102228` | `23` | 通过 |
| 保留运行时部署后，走普通调试入口 | `honguo-1796405187-2107853` | `23` | 通过 |

三轮 stdout 均包含下列内容。

```text
honguo-darling-main argc=3
arg1=<honguo>
arg2=<two words>
```

每轮 `shutdown.exit=0`，前缀残留列表为空。Ability 结果均为
`status=0 stage=darling-boot exit=0 signal=0 cleanup=0 killed=0`。最后一轮复验前，
已将部署的运行时文件回读并与配套 rootfs 中的六个二进制条目及启动脚本逐字节核对。

| 制品 | SHA-256 |
| --- | --- |
| `honguo-debug-signed.hap` | `54248d692c407c3b661a5cde56855d6a4014019023f28030be231799eabff696` |
| `darling-rootfs-v1.tar` | `5a516dd32a0ade27f20ec93c2e2576bca54b9510c7c5c3f4a8e028f347483cd9` |
| `boot-main` | `495221af8200acc73978cfcba45ed3712eac5f6515b31d756f64a7b5b671b6ef` |

本地原始材料位于 `.local/darling-2a/bootstrap-rpc/`。三轮对应
`pad-dyld-inline.9xzwFl/`、`pad-dyld-inline.cxCBdb/`、
`arm64-main/pad-installed.sC8mi2/`，配套制品与校验清单位于 `arm64-main/`。

本次启动覆盖了 `libpthread` 初始化和 Darling 系统服务之间的真实 Mach IPC。

## 独立客体 Mach IPC

2026-12-07 在 HarmonyOS `7.0.0.130`（API 26）ARM64 Pad 上，使用 `darling-ipc`
连续运行两轮。每轮在新的 Darling 前缀启动客户端，由 `launchd` 启动独立的 Mach-O
服务端。客户端通过 `bootstrap_look_up` 取得端口，用 `mach_msg` 发送 `41` 并收到
`42`。移除服务后查找返回 `BOOTSTRAP_UNKNOWN_SERVICE`，重新注册后由新的服务端 PID
再次回复 `42`。 [构建与复验](../ports/darling/README.md#mach-ipc-复验)

| 请求 ID | 客户端 PID | 首次服务端 PID | 重启后服务端 PID |
| --- | ---: | ---: | ---: |
| `honguo-1796654909-3756470` | 20507 | 20513 | 20520 |
| `honguo-1796654934-3757492` | 20904 | 20914 | 20921 |

两轮 `ipc.exit=0`、`shutdown.exit=0`，前缀残留列表为空，Ability 报告
`status=0 stage=darling-ipc exit=0 signal=0 cleanup=0 killed=0`。既有 `darling` 调试
命令在同一设备上也回归通过，`boot-main` 返回 `23`。本次使用已启动的 Ability
接收调试命令。该系统版本上，冷启动 Ability 时的 `status` 请求未产生调试结果。

Debian 13 ARM64 系统虚拟机使用相同的 Mach-O 和 Darling 运行时完成了对照。客户端 PID
为 755，两次服务端 PID 分别为 763 和 773。首次回包、端口注销、重新回包及关机清理均通过。

| 制品 | SHA-256 |
| --- | --- |
| `honguo-ipc-debug.hap` | `7148732404f4ad1d4e20dcb82c99ff7243af94179d04b2109dc26263df3eee16` |
| `darling-rootfs-v1.tar` | `cd402dbd171610eeb243e4a3f9587534b497fb155b28034b70efe7e52d9242f1` |

本地原始材料位于 `.local/darling-ipc/`。Ability 日志为 `pad-final-one.log` 和
`pad-final-two.log`，客体结果在 `pad-final-evidence-one/` 和
`pad-final-evidence-two/`，Linux 对照在 `vm-accepted/serial.log`，rootfs 在 `fixture3/`。
