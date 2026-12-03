# Darwin Core

HarmonyOS ARM64 实验应用。Native 层按 Mach-O 的虚拟地址差装载内置映像的
`__TEXT` 和可选的 `__DATA`，将代码所在页设为 RX、数据页设为 RW，
然后调用 `LC_MAIN` 指向的入口。

- 「运行样例」执行 `madd` 和 `ret`，预期返回 `42`。
- 「运行数据段样例」通过 PC 相对寻址修改 `__DATA` 中的计数器。同一次装载
  预期返回 `41` 和 `42`，重新装载预期返回 `41`。

执行失败时，界面显示阶段和可用的 errno。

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
Profile 已登记的目标平板或 2-in-1 后，依次运行两个样例。日志标签为 `DarwinCore`。
