# 0.5.5 — 安装包改为"按电脑安装"（基于 0.5.4）

1. `installer/AIMS-Backend.iss`：`PrivilegesRequired=admin`、默认装到 `{autopf}\AIMS Backend`（Program Files，所有用户可用，安装时弹 UAC）。
2. 数据目录权限：`[Dirs]` 给 `aims_data`、`data`、`cores\models` 授予"用户可修改"并在卸载时保留；程序目录本身保持只读。
3. 安装结束"立即运行"加 `runasoriginaluser`，以当前登录用户而不是管理员启动。
4. `run_standalone.py`：崩溃日志在安装目录不可写时依次回退到 `aims_data`、系统 TEMP；新增对应测试。
5. 版本号 0.5.4 → 0.5.5（`app/main.py` 三处、`.iss`、workflow 示例标签），README 的安装包说明同步。
