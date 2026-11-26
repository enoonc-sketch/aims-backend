# AIMS 安全加固说明（2.0.0-c-sec1）

## 本次修改

| # | 级别 | 问题 | 修复 |
|---|---|---|---|
| 1 | 高 | `config.cpp` 的 `random_token_urlsafe` 在读不到 `/dev/urandom` 时（**Windows 上必然如此**）退化为 `srand(time)`+`rand()`，开发模式自动生成的 `SECRET_KEY` 可被预测 → JWT 可伪造 | 改用 `secure::random_string`（OpenSSL `RAND_bytes`），失败即抛异常 |
| 2 | 中 | JWT `jti`、首个管理员口令用 `std::random_device`（标准不保证密码学强度，部分实现可确定）；口令有模偏差 | 统一走 CSPRNG + 拒绝采样 |
| 3 | 中 | bcrypt 盐在系统 RNG 失败时退化为 `std::random_device` | 失败关闭（抛异常） |
| 4 | 中 | 非生产环境且 `HOST=0.0.0.0` 时，`admin/admin123` 开发账号仍可用，局域网可登录 | 开发账号仅在回环地址监听时启用 |
| 5 | 中 | 安装器给 `ProgramData\AIMS\Config` 赋 `users-modify`：任意本地用户可读 `SECRET_KEY`/初始口令，可改 `aims.env` | Config 目录对普通用户只读；`aims.env`、`first-login.txt` 用 icacls 去继承、仅管理员/SYSTEM 完全控制 |
| 6 | 低 | 安装脚本生成随机串有模偏差 | 拒绝采样 |
| 7 | — | 无编译期加固 | CMake 新增 `AIMS_HARDENING`（默认开：CFG/ASLR/DEP/CET、栈保护、FORTIFY、RELRO/PIE）与 `AIMS_SANITIZERS` |

新文件：`backend/src/secure_random.h`。

## 已审查且良好的部分（未改动）
- JWT：固定 HS256、拒绝 alg=none、常量时间比较签名、校验 iss/aud/exp/nbf/jti
- 密码：bcrypt；登录失败锁定（按账户/按 IP）；限流；默认口令自动禁用
- SQL：业务查询全部参数化；动态拼接的仅为代码内常量的列/表名
- SSRF 防护、模型删除路径限制、Fernet 用 `CRYPTO_memcmp`
- 生产环境强制 ≥32 位非弱 `SECRET_KEY`；默认只监听 127.0.0.1

## 需要你确认 / 下一步建议
1. **在 Windows CI 上编译并跑全部测试**（我这边没有 Drogon/Qt 工具链，未能编译验证）。`/W4` 和 `-Wextra` 可能产生新警告，但不会报错；若 `/Qspectre` 缺少 Spectre 库，去掉该项即可。
2. 若 Config 目录收紧后，程序以普通用户运行时需要写 `aims.env`（网络设置页），会提示“请以管理员身份运行”——这是预期行为。
3. 前端→后端是 `http://127.0.0.1`，仅限本机时可接受；若开放局域网 (`0.0.0.0`)，应加 TLS（反向代理或 Drogon SSL）。
4. 建议在 CI 中加入：`AIMS_SANITIZERS=ON` 的测试任务、CodeQL / clang-tidy 静态扫描、vcpkg 依赖漏洞检查、对 table_import / pdf_text / modbus 解析器做 fuzz 测试、发布包代码签名。

## CI 安全流水线（sec2）
- `cpp-security.yml`：ASan+UBSan 全量测试、CodeQL、gitleaks 密钥扫描、OSV 依赖漏洞扫描；每周一 02:00（北京时间）定时运行
- `cpp-stage6-windows.yml`：最小权限、并发取消、超时；新增“不安全生产配置必须拒绝启动”门禁；onnxruntime 包 SHA256 记录与可选固定（仓库变量 `ORT_NUPKG_SHA256`）；输出安装包 SHA256
- `dependabot.yml`：每周更新 Actions 版本

## API 权限审查（sec3）

共审查 251 个路由：96 个按权限码控制，33 个仅限超级管理员，119 个只要求登录（几乎都是只读 GET），少数为公开或自带认证。

### 已修复
| 接口 | 原来 | 现在 |
|---|---|---|
| `POST/PUT/DELETE /external/sources*`、`/test-login` | 任意已登录用户（含 viewer） | `communication.write` |
| `POST/PUT/DELETE /external/databases*`、`/refresh` | 任意已登录用户 | `communication.write` |
| `POST /external/gaps/{id}/resolve` | 任意已登录用户 | `communication.write` |
| `POST /templates/{id}/default`、`/favorite` | 任意已登录用户（会改全局默认模板） | `template.write` |
| 网关 `X-Gateway-Key` 校验 | 普通 `==` 比较 | 常量时间比较 `CRYPTO_memcmp` |

外部数据源接口最危险：viewer 原本可以新建一个指向任意 URL 的数据源，让服务器用保存的账号密码去登录（有 SSRF 防护，但仍属越权），还能删除别人的数据源。

### 防回归
`tests/check_route_auth.py`：CI 自动检查所有非 GET 路由必须有权限码 / 超管检查，例外必须写进白名单并注明理由。

### 未改动、需要你决定
1. **只读接口没有细分权限**：`device.read`、`measurement.read` 等权限码已定义，但 GET 接口只检查登录。对单工厂桌面软件通常可以接受；如需"按角色隐藏数据"，需要逐个加上，并给 viewer 角色补授权（目前 viewer 没有任何权限码）。
2. **没有对象级（行级）隔离**：任何有写权限的用户都能改别人的工单、模板（模板有 `ensure_can_modify`，其余没有）。多部门共用时需要设计归属模型。
3. `GET /system/settings`、`/system/advanced` 对所有登录用户可读。当前没有发现里面存密钥（AI_API_KEY 只在 aims.env 里），以后若往 system_settings 存敏感值，需要改为超管可读。

## 权限回归测试（sec3 追加）
`tests/test_authz.cpp` → `aims_authz_test`（已加入 ctest，Windows CI 和 ASan 任务都会自动运行）。直接调用控制器处理函数，不启动 HTTP 服务。

| 用例 | 断言 |
|---|---|
| NoTokenIs401 / GarbageTokenIs401 | 11 个修复接口：无令牌/伪造令牌 → 401 |
| ViewerWithoutPermissionsIs403 | 无任何权限的用户 → 403 |
| OperatorIs403 | operator（只读+告警确认）→ 403 |
| EngineerPassesGuard / SuperuserPassesGuard | 有权限者不被 401/403 拦截（得到 404/422） |
| DeniedViewerDoesNotModifyData | 被拒绝的删除请求不会真的删数据 |
| DeniedRequestsAreAuditedAsDenied | 被拒请求写入审计日志，outcome=denied |
| GatewayIngest*（4 个） | 缺密钥/错密钥/近似密钥/未知网关 → 401；正确密钥通过；用户 JWT 不能代替网关密钥 |

## 只读接口权限（sec5）
- 新增 `require_page(req, "<page_id>", err)`：检查 `page.<id>` 权限码（超管放行，无角色用户拒绝）。
- 98 个只读接口改为按页面授权：dash/dev/comm/alarm/data/danal/ai/know/tpl/maint/asset/lab/ext。
- 仅需登录的白名单（8 个）：/auth/me、系统模块/角色/设置/高级设置/组件列表、网关同步状态（全局 UI 所需，不含业务数据）。
- **升级兼容**：现有角色在首次建库时已被授予全部 13 个页面权限，所以升级后谁都不会突然失去访问；管理员在「角色权限」里去掉某页，该角色才会被拒绝。
- 路由检查脚本现在也覆盖 GET：新加的只读接口没有页面/权限检查，CI 失败。
- 新测试：无页面权限 → 403，授予后 → 200；无令牌 → 401；内置角色保有全部页面。

### 已知限制
1. 前端目前总是显示 14 个页面；被去掉页面权限的用户点进去会看到 403 报错。建议前端按 `/auth/me` 返回的 allowed_pages 隐藏导航。
2. 页面之间有数据依赖（例如维护页的设备下拉框调用 /devices，需要 page.dev）。只授予部分页面时，相关下拉框可能为空。

## 前端按权限隐藏页面（sec5 追加）
- `ApiClient` 解析 `/auth/me` 的 `pages`：null = 不限制（超管/无角色）；数组 = 只显示这些页面；空数组 = 一个都不显示。初始状态默认拒绝，直到 `/auth/me` 返回。
- `MainWindow::applyPagePermissions()`：登录、重新登录时调用，隐藏无权页面；当前页被隐藏时跳到第一个可见页。「系统设置」始终可见（改密码/退出登录）。
- 403（非强制改密）统一处理：状态栏提示 8 秒，并重新同步导航（5 秒内只同步一次，防止连环弹窗）——管理员中途收回权限时，用户界面会自动更新。
- 这只是界面提示，**真正的拦截仍在后端**。
- 新增 Qt 测试：`pagesParse`（null/缺失/列表/空列表/默认拒绝）、`pageIdsMatchNav`（导航顺序与后端页面 ID 一致）。
