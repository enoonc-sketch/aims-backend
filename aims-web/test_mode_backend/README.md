# 后端补丁：测试登录（admin / admin）

把 `files/` 覆盖到仓库根目录：
- 新增 `app/api/v1/test_mode.py`：`GET /api/v1/auth/test-mode`，不用登录，**只返回“测试模式开没开”，不返回密码**。
- `app/api/v1/router.py`：注册这个接口。这份 router.py 已经包含客户端自动更新的路由，和 `client_updates_backend/` 里的是同一份，覆盖哪个都行。
- `app/api/deps.py`：把这个接口加进“强制改密时仍然允许访问”的名单。
- `tests/test_test_mode.py`：2 个测试用例。
- `app/services/test_roles.py`：多角色测试账号（operator / maintainer / engineer / viewer），**同名真实账号不会被修改**。
- `app/services/test_guard.py`：测试账号只能从本机使用（按连接两端的真实地址判断，经反代的请求一律不算本机）。
- `app/api/v1/auth.py`：登录时接入本机检查。
- `app/services/test_admin.py`：admin 重置逻辑改为**同名真实账号不改**（自己改过密码 / CLI 重置过 / 注入建的 admin 一律跳过，审计 TEST_ADMIN_SKIPPED_REAL_ACCOUNT；空库的随机首个管理员、旧 admin123 仍会接管）。跳过时 /auth/test-mode 不再列出 admin。
- `tests/test_test_admin_real_account.py`：7 个用例。
- `tests/test_test_roles.py`、`tests/test_test_guard.py`：对应的测试。

**`main.py` 的启动钩子已经写进 `retire_legacy/step1` 和 `step2` 的 `main.py`。**只打这个补丁、不用 step1/step2 的话，要在 `main.py` 的 lifespan 里加上 `ensure_test_role_accounts()` 这一句（照着 step1 的写法）。

## 怎么开启
后端原本就有测试默认账号的机制（1.0.14-p1 加的），这里只是让前端能感知到它。在 `aims.env` 里设置：
```
TEST_ADMIN_DEFAULT=true
APP_ENV=development
HOST=127.0.0.1
```
重启后端后：
- 启动时会自动创建或重置 `admin` 账号（密码 `admin`、不要求改密）；**如果库里的 admin 是有人设过密码的真实账号，则不动它**，登录页也不显示 admin 的测试按钮；
- 登录页会出现“测试登录（admin / admin）”按钮，点一下就能登录。

Linux 安装脚本加 `--test-admin` 参数就等于设置了上面这些。

## 为什么不把 admin/admin 直接写进前端
- 后端的配置校验保证测试账号**只能在非生产环境、并且只监听本机 127.0.0.1 时**开启。开在生产环境或局域网上，后端会拒绝启动；网络设置里也不能在测试账号开着时开放局域网访问。
- 前端只在后端报告“测试模式已开”时才显示这个按钮。正式安装默认关闭，用户看不到这个按钮，也登不上 admin/admin，不违反安全报告 H-01（不公开默认口令）。
- 旧版后端没有这个接口时会返回 404，前端按“测试模式关闭”处理，不会报错。
