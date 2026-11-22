# 打包与部署文件（补丁 1.0.14-p1）

| 目标系统 | 文件 | 说明 |
|---|---|---|
| Windows 简易 EXE | `build_exe.bat`、`build_onefile.bat`、`BUILD_SIMPLE.bat` | 都先调用 `build_web.bat` 编译界面（构建机需 Node 20+；已有 `web_dist\` 时可设 `AIMS_SKIP_WEB_BUILD=1` 跳过） |
| Windows x64 安装包 | `installer/AIMS.iss`、`build/build_x64.ps1` | `cd build; .\build_x64.ps1 [-BundleEngine -EngineTag b4500 -UpdateLock]` → `installer_output\AIMS-<版本>-x64-Setup.exe` |
| Windows ARM64 | `build/build_arm64.ps1` | 默认 x64 数据库仿真；`-BundleEngine` 同 x64（引擎为 x64 CPU 版，仿真运行） |
| Windows 发行包 | `build/package_release.ps1` | 安装包 + 文档 + 运维脚本 + SHA256SUMS + 清单 |
| Windows 运维 | `tools/install.ps1`、`tools/uninstall.ps1` | 安装前检查 → provision → 内置引擎；卸载 `-WhatIf` 预览、`-Purge` 先做最终备份 |
| Linux（systemd） | `packaging/linux/install.sh`、`uninstall.sh`、`aims.service` | `sudo packaging/linux/install.sh [--port 8000] [--test-admin]`；需要已构建的 `web_dist/`（发行包自带），或装了 Node 20+ 时现场构建（`AIMS_REBUILD_WEB=1` 强制重建）；SQLite 单机，默认只监听 127.0.0.1，对外请用 `deploy/nginx.conf` 或 `deploy/Caddyfile` 反代 |
| Docker（生产） | `Dockerfile`、`docker-compose.yml` | 多阶段构建：`node:20-slim` 编译 aims-web，最终镜像只含 `web_dist/`，不含 Node |

## 安装 / 卸载基本功能

- **安装前检查** `AIMS-Backend.exe deploy precheck`：操作系统版本、程序盘与数据盘空间、数据目录可写、端口占用、防降级、内置引擎完整性。只读。
- **卸载预览** `deploy uninstall --dry-run [--purge] [--json]`：列出将停止、删除、保留什么以及数据总量。
- **删除数据前的最终备份**：`--purge` 先备份到数据目录之外（默认 `公用文档\AIMS-卸载备份`），复制成功才删除；失败中止、数据不动（`--force` 强制，`--no-final-backup` 跳过）。
- **内置模型引擎** `deploy engine status | install-bundled`：构建时 `-BundleEngine` 把 llama.cpp CPU 版打进安装包，安装时逐文件校验 SHA-256 后部署到 `Models\engines\llama-cpu`，离线机器装完即可用；不覆盖用户在线装过的版本。

## 功能测试（页面直接用）

系统设置 → **功能测试** 标签：在浏览器里直接运行，**不需要改后端配置**。默认测试账号 **admin / admin**（页面上可改），也可改用当前页面登录状态。
除登录外只发查询（GET）请求，不修改数据。覆盖联通性（32 个各页面数据接口 + `/health`）与稳定性（可调并发数/轮数，统计错误率、吞吐、P50/P95/P99，压测后复查 `/health`），
无权限的接口记为"跳过"而不是失败；结果可导出 JSON。

## 测试环境默认账号 admin / admin

配置 `TEST_ADMIN_DEFAULT=true` 后，后端启动时确保存在 **admin / admin** 超级管理员，且**不强制改密码**，页面“功能测试”默认账号即可直接登录。
- Windows：`tools\Enable-TestAdmin.ps1`（`-Off` 关闭）；Linux：`install.sh --test-admin`。
- 只在 `APP_ENV` 非 production 且 `HOST` 为本机回环时允许，否则后端拒绝启动；只影响 admin 这一个账号，登录锁定、限流和其他账号的口令策略不变。
- 每次创建/重置该账号写审计 `TEST_ADMIN_ENSURE`。**切勿在正式环境开启。**
