# Darwin Core

HarmonyOS ARM64 实验应用。点击「运行样例」后，Native 层从内置 Mach-O 的
`LC_MAIN` 定位 `__TEXT,__text`，复制到匿名内存，把权限从 RW 改为 RX，
再以普通函数调用进入样例。样例只执行 `madd` 和 `ret`。界面预期显示
「通过，Mach-O 返回 42」，失败时显示阶段和 errno。

## 构建

在本目录执行以下命令。将 `DEVECO_HOME` 指向含有 `bin/hvigorw`、
`bin/ohpm` 和 `sdk` 的 Linux DevEco 命令行工具目录。

```sh
if [ ! -e build-profile.json5 ]; then
  cp build-profile.template.json5 build-profile.json5
fi
mkdir -p .local/{hvigor,ohpm,cache,tmp}
export HVIGOR_USER_HOME="$PWD/.local/hvigor"
export TMPDIR="$PWD/.local/tmp"
export XDG_CACHE_HOME="$PWD/.local/cache"
export npm_config_cache="$PWD/.local/cache/npm"
export DEVECO_SDK_HOME="$DEVECO_HOME/sdk"
"$DEVECO_HOME/bin/ohpm" install --all --cache "$PWD/.local/ohpm"
"$DEVECO_HOME/bin/hvigorw" assembleHap --mode module \
  -p module=entry@default -p product=default -p buildMode=debug --no-daemon
```

模板生成未签名 HAP，路径为
`entry/build/default/outputs/default/entry-default-unsigned.hap`。
本机配置启用调试签名后，签名 HAP 位于
`entry/build/default/outputs/default/entry-default-signed.hap`。
签名配置和提交规则见 [Git 仓库管理规范](../docs/git-workflow.md)。

## 真机验收

调试签名使用包名 `app.hackeris.honguo`，Profile 需包含
`ohos.permission.kernel.ALLOW_WRITABLE_CODE_MEMORY`。将签名 HAP 安装到
Profile 已登记的目标平板或 2-in-1 后，点击「运行样例」。日志标签为 `DarwinCore`。
