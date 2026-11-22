# 后端补丁：客户端自动更新托管
把 `files/` 覆盖到仓库根目录（新增 `app/api/v1/client_updates.py`、`tests/test_client_updates.py`，修改 `app/api/v1/router.py` 注册路由）。
更新包放在 `<数据目录>/client_updates/`（安装版：`C:\ProgramData\AIMS\client_updates`），升级和卸载都不动。
