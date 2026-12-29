# Honguo Git 仓库管理规范

Git 仓库以 `honguo/` 为根，`app/` 是 HarmonyOS 应用工程。主分支使用 `main`，远端配置后使用 `origin`。

## 纳入版本控制的内容

- 提交项目源码、资源、构建模板、依赖锁文件、设计文档和可重跑的测试。自有 Mach-O 样例提交源码，由构建生成二进制。
- `.temp/` 存放参考仓库和上游检出，包括指向外部工作区的 Sandbox 链接。实际引入上游代码时，在变更说明中记录仓库地址、完整提交号、涉及路径和许可证，随代码保留所需的版权声明。
- `.local/` 存放构建日志和设备验收原始材料。`.worktrees/` 存放独立的开发和审查检出。
  `app/.generated/` 只放自动生成的依赖和中间结果。源码、补丁、样例源文件和测试必须能从 Git 重建。
  禁止提交 HAP、目标文件、构建缓存、固件、系统镜像、提取后的系统文件或设备原始日志。
- iDroid 采用[固定提交和补丁队列](../app/ports/idroid/README.md)。鸿蒙侧代码放在
  `app/entry/src/main/` 和 `app/ports/idroid/ohos/`。上游更新先在独立仓库重放、审查和测试，
  然后一起提交版本锁和补丁集。构建不要依赖个人工作目录中的手工修改。
- Darling 和 Sandbox 的适配以 `app/ports/` 中的补丁维护。升级上游时同步更新使用该版本的构建脚本、补丁应用顺序和来源说明。

## 构建与签名配置

- `app/build-profile.template.json5` 是可提交的工程级配置。新检出从模板生成 `app/build-profile.json5`，可以直接构建未签名 HAP。调整共用构建参数时更新模板。
- `app/build-profile.json5` 是本机配置，Git 忽略它。证书、Profile、密钥库、加密口令和签名材料留在本机。模块级 `app/entry/build-profile.json5` 随源码提交。
- 真机调试使用 `app.hackeris.honguo` 及覆盖目标设备的调试 Profile。涉及 Mach-O 执行的测试使用含 `ohos.permission.kernel.ALLOW_WRITABLE_CODE_MEMORY` 的 Profile。
- 签名配置指向 Honguo 专用的一组证书、Profile 和密钥库。验签后在目标设备实际安装，
  回读包名、版本和架构。只通过验签的包不记作安装通过。

## 分支、提交与合并

1. 从最新 `main` 建短期主题分支。功能使用 `feat/<主题>`，修复使用 `fix/<主题>`，纯文档使用 `docs/<主题>`。
2. 一个提交处理一个可说明的改动，提交前检查暂存内容。标题采用 `类型(范围): 简短说明`，例如 `feat(loader): 装载 Mach-O 数据段`。行为变更和大范围格式调整分别提交。
3. 通过合并请求进入 `main`。说明改动行为、验证结果和仍待验证的范围。单一主题默认压缩合并。共享分支需要回退时使用 `git revert`，保留历史。

## 验证与版本

- 文档改动检查链接和命令。应用或构建改动验证干净配置能生成 HAP。装载器或样例改动同时运行对应 ARM64 样例，并保留现有返回 `42` 的用例。
- 涉及内存执行权限、签名或 HarmonyOS 设备行为的改动，记录真机验收结果。记录包括验证的提交、设备系统版本、构建产物和可观察结果。模拟器结果和真机结果各自注明。
- 涉及 Darling 启动协议或 Sandbox 私有接口的改动，将调试 HAP 和配套 rootfs 作为一组构建和验证，记录两份制品的 SHA-256、样例退出码、前缀残留和引擎清理结果。阶段摘要更新到 [真机验收](../app/docs/compatibility-validation.md)。
- 需要发布时同步更新 `AppScope/app.json5` 的 `versionName` 和递增的 `versionCode`，在验收通过的 `main` 提交上打 `v<版本>` 标签。制品随发布记录保存，并附 SHA-256。
