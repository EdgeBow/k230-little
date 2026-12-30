# K230 小核增量备份

`main` 保存本地 SDK 工作区的 `src/little` 改动，基于 [官方 v2.0](https://github.com/kendryte/k230_sdk/tree/7e302f733311d284be255f0d81d3463b6ae6ee6d)。共 56 个文件，其中 10 个内容修改、13 个仅执行权限变化、33 个新增。包括 LVGL 界面和字体、Buildroot 配置、Linux 和 U-Boot 设备树以及 U-Boot 配置头。未包含下载缓存、外部 Buildroot 展开目录、快捷方式及 tuning-server 压缩包。

[原始 EIP 存档](https://github.com/EdgeBow/k230-little/tree/EIP-V1.0.0.20261117) 单独保留 20261117 目录的 59 个文件和原有布局，含三份路径说明。

## 恢复

在本仓库根目录校验后，将文件复制到一份干净的官方 v2.0 SDK。复制会覆盖同名文件，请先备份目标目录的改动。

```sh
sha256sum -c SHA256SUMS && cp -a src/little /path/to/k230_sdk/src/
```

构建时可能重新生成 `sdk_autoconf.h`。Buildroot 配置中的免密 root 自动登录选项已注释，未启用。此备份仅覆盖小核目录，不包含完整 SDK 或大核改动。
