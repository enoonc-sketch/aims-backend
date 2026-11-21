# AIMS 1.0.14-p1 — 安全 / 稳定性补丁 + 全功能测试模式

> 基线：`AIMS-1.0.14-Source.zip`（md5 `cb18ef8c0d3e87d44bd48b6f700fca55`）。本补丁只做加固与测试补充，**不改数据库结构**（无需迁移）；新增高级设置接口与界面（§九），其余为加固与测试，
> 无需数据库迁移。补丁文件 `aims-1.0.14-p1.patch`，共 81 个文件。
>
> **验证状态（如实说明）**：全部改动已通过 Python 语法解析；补丁作者的环境缺少 SQLAlchemy / bcrypt / pytest，
> **新增测试用例与全量 pytest 尚未执行**。合入前必须在构建机跑完第六节的命令，结果补记到 `docs/测试报告.md`。

## 一、修复项总览

| 编号 | 等级 | 问题 | 处理 |
|---|---|---|---|
| P1-01 | 中 | 外部抓取只在 `page.goto` 后校验最终 URL；跳转链中间一跳、iframe/XHR 子资源、DNS 重绑定可访问内网 | 浏览器上下文内每个请求发出前都重新校验（§二） |
| P1-02 | 低 | 异常检测模型用 `joblib.load` 反序列化，可写模型目录即可在服务进程执行代码 | HMAC-SHA256 签名 + 加载前验签（§三） |
| P1-03 | 低 | 升级后旧模型无签名会被拒绝加载，诊断退回规则包 | 新增 `retrain-anomaly` 命令批量重训（§四） |
| P1-04 | 低 | `init_db.py` 用 f-string 拼 SQL 标识符（目前全是常量，无注入面） | 加标识符/DDL 白名单断言，防止日后误改 |
| P1-05 | 稳定性 | 17 个文件共 50 处 `except Exception: pass` 静默吞异常，故障无法排查 | 改为 debug 级日志 + 调用栈，行为不变；加回归门禁 |
| P1-07 | 功能 | 没有高级设置；保留天数等参数无校验，非法值静默回退 | 新增高级设置接口与界面（§九） |
| P1-08 | 功能 | 登录锁定、令牌有效期、上传上限等只能改环境变量并重启 | 纳入高级设置，运行时生效（§十） |
| P1-09 | 功能 | 托盘只有基础入口，后端挂了没有提醒，报警通知无法暂停/筛选 | 新增服务状态、快速自检、通知控制等（§十一） |
| P1-10 | 安装/卸载 | 没有安装前检查；**`--purge` 的卸载前备份写进随后被删除的目录** | 新增安装前检查、卸载预览，最终备份放到数据目录外、失败不删（§十二） |
| P1-11 | 功能 | 推理引擎只能联网安装，离线机器无法使用 | 构建时可内置 llama.cpp，安装时校验后自动部署（§十三） |
| P1-12 | 打包 | 只有 Windows 安装包与 Docker | 新增 Linux systemd 安装/卸载与说明（§十四） |
| P1-13 | 测试 | 功能测试要命令行 + 账号密码 | 页面直接运行，免配置、只读（§十五） |
| P1-14 | 测试 | 测试账号 admin/admin 无法登录（新装为随机口令、默认口令强制改密、口令至少 12 位） | 新增仅本机 + 非生产的 `TEST_ADMIN_DEFAULT` 开关（§十六） |
| P1-15 | 网络 | 失效的已保存端点、4 秒超时、无重试、托盘本机请求走系统代理，导致“无法连接后端” | 自动回退、15 秒超时、GET 重试、托盘与工具本机请求绕过代理、连接提示条（§十七） |
| P1-16 | 功能 | 网络参数只能手改 aims.env；没有网络检测手段 | 新增网络配置页（校验 + 待重启提示 + 审计）与网络检测工具（一键诊断、网关批量检测、DNS、目标检测）、防火墙脚本（§十八） |
| P1-17 | 功能 | 模型推荐没有“最小模型”选项 | 新增 minimal 模式并设为页面默认（§十九） |
| P1-18 | 安全 | 没有面向运维的安全自检 | 新增系统安全检测页（6 类 20 余项，含评分与修复建议）（§二十） |
| P1-06 | 测试 | 缺少对运行中实例的全接口联通/安全/稳定性测试 | 新增全功能测试模式 `tools/full_function_test.py`（§五） |

**复核后撤销的一项**：初审曾把"`DEV_ADMIN_PASSWORD` 默认 `admin123`"列为中风险。复核 `app/core/config.py` 确认
该值自 H-01 起只用于识别旧安装，新装生成一次性随机口令写入 `first-login.txt`，生产环境 `ALLOW_DEV_ADMIN` 强制拒绝——**不是漏洞，未修改**。

## 二、P1-01 外部抓取逐请求 SSRF 拦截

`app/services/external_scraper.py`

- 新增 `_make_request_guard()`，通过 `context.route("**/*", ...)` 挂在浏览器上下文上，覆盖 30x 跳转、iframe、XHR、
  子资源、表单提交。每个请求复用已有的 `ssrf_guard.validate_public_url`（只允许 http/https，解析后的全部 IP 必须是公网地址）。
- 不通过的请求 `route.abort("blockedbyclient")` 并记 warning 日志；`data:` / `blob:` / `about:` 放行。
- 判定结果按 `scheme://host` 在上下文内缓存，一个页面的几十个子资源只解析一次 DNS。
- `new_context(..., service_workers="block")`：Service Worker 发出的请求不经过 `context.route`，必须禁用，否则可绕过。
- 原有的 `_assert_public_url`（goto 后检查最终 URL）保留，作为第二道检查。

**行为变化**：厂商平台页面如果引用了内网资源（例如内网 CDN），这些资源会被拦截，页面可能显示不全。
抓取日志里会出现"外部抓取拦截非公网请求"，据此判断。

## 三、P1-02 异常检测模型完整性校验

`app/services/anomaly.py`

- 训练：`joblib.dump` 改为先写内存，计算 `HMAC-SHA256(SECRET_KEY, "aims-anomaly-model\0" + 模型字节)`，
  写入同名 `.sig`（格式 `v1:<hex>`）。模型和签名都"写临时文件 → fsync → `os.replace`"，崩溃不留半个文件。
- 加载：先验签，通过后才 `joblib.load(BytesIO(...))`。签名缺失、格式不对、不匹配都**不反序列化**，记 `SECURITY:` 错误日志，
  `score()` 返回 `None`——与"未训练"同一路径，诊断自动回退到规则包，接口不报错。
- 用 HMAC 而不是裸 SHA-256：能改模型的人也能改旁边的哈希，裸哈希拦不住；HMAC 需要 `SECRET_KEY`。
- 密钥轮换：`SECRET_KEY` 与 `PREVIOUS_SECRET_KEY` 签的模型都接受，新训练一律用当前密钥。
- 未配置 `SECRET_KEY` 时拒绝保存模型（开发环境会自动生成密钥，实际不会遇到）。

**行为变化（升级必读）**：补丁前训练的 `.joblib` 没有签名，升级后会被拒绝加载，异常检测分量暂时缺席，
直到执行 §四 的重训。**更换 `SECRET_KEY` 且不保留 `PREVIOUS_SECRET_KEY` 时，所有模型同样需要重训。**

## 四、P1-03 旧模型重训命令

`app/cli/__main__.py` 新增子命令；Windows 入口 `tools/retrain_anomaly_models.ps1`（先 dry-run，确认后执行）。

```
python -m app.cli retrain-anomaly [--dry-run] [--days 30] [--device ID ...] [--all] [--force]
                                  [--purge-backups] [--strict]
```

- 默认只处理"有模型文件但签名缺失/无效"的（设备, 组分）；已签名有效的跳过，可重复执行。
- 训练数据与 `POST /ai/diagnosis/train` 相同（`ai._recent_values`，排除 bad / calibrating / maintenance / comm_lost）。
- 旧文件先改名 `.unsigned.bak`；训练失败自动改回，不会"丢"模型；成功后重新验签才算完成。
- 少于 `MIN_TRAINING_POINTS`（20）个点的组合列出并跳过；数据库中已无对应设备的模型文件标"孤立"，只报告不处理。
- 写审计 `CLI_RETRAIN_ANOMALY`（成功数、失败清单、参数），与其他 CLI 命令一致 `user_id=NULL`。
- `--strict`：有失败时退出码 1，供 CI/部署脚本判断。

## 五、P1-05 / P1-06 稳定性与全功能测试模式

**静默异常（P1-05）**：50 处 `except Exception: pass` 全部改成
`logging.getLogger(__name__).debug("ignored exception (best-effort path)", exc_info=True)`，原注释保留，控制流不变。
分布：`run_standalone.py` 14、`app/launcher/*` 19、`app/deploy/*` 9、其他（auth / middleware / rag / system_info / tools）8。
默认 INFO 级别下日志量不变；排障时把日志级别调到 DEBUG 即可看到。
新增门禁 `tests/test_no_silent_except.py`，以后再写这种代码测试失败。

**全功能测试模式（P1-06）**：`tools/full_function_test.py`，对运行中的实例测试，接口列表从 `/openapi.json` 自动发现。
只发 GET 请求和预期被拒的请求，不写业务数据。

| 模式 | 内容 |
|---|---|
| `connectivity` | 登录后逐个调用全部 GET 接口，5xx / 超时判失败，记录耗时 |
| `security` | 无令牌 / 乱码令牌 / `alg=none` 令牌访问全部受保护接口必须被拒；普通用户访问超管接口必须 403；SQL/XSS/路径穿越/JNDI 载荷不得 5xx；登录暴破触发 429/锁定；安全响应头；CORS 不放行未知来源；超大请求体被拒 |
| `stability` | 并发压测，统计错误率、P50/P95/P99、吞吐，压测后检查 `/health` |
| `all` | 依次执行以上三项（默认） |

一键入口 `tools/run_all_tests.ps1`：先 pytest 全量，再全功能测试，报告写到 `test_reports/`。

注意：
- 安全测试默认连发 30 次错误登录，测试机 IP 可能被短时锁定；`--brute 0` 跳过。
- 生产环境默认关闭 `/openapi.json`：临时 `DOCS_ENABLED=true`，或用 `--spec` 指定导出的文件。
- 自签证书加 `--insecure`。

## 六、升级与验证步骤

```bash
# 1. 合入
git apply aims-1.0.14-p1.patch
# 2. 新增测试 + 相关回归
pytest tests/test_scraper_request_guard.py tests/test_anomaly_model_integrity.py \
       tests/test_cli_retrain_anomaly.py tests/test_no_silent_except.py \
       tests/test_full_function_mode.py tests/test_external_data.py tests/test_diagnose.py -v
# 3. 全量
pytest -q
# 4. 部署后：重训旧模型
python -m app.cli retrain-anomaly --dry-run
python -m app.cli retrain-anomaly
# 5. 对运行实例跑全功能测试
python tools/full_function_test.py --base https://127.0.0.1:8000 --user <admin> --password '***' \
       --normal-user <普通用户> --normal-password '***' --insecure --report report.json
# 6. 诊断确认正常后清理备份
python -m app.cli retrain-anomaly --purge-backups
```

**回滚**：`git apply -R aims-1.0.14-p1.patch`。重训生成的签名模型在旧代码下照常可用（旧代码直接 `joblib.load`，忽略 `.sig`），
无需额外处理。

## 七、可能需要按实际环境调整的地方

- `tests/test_anomaly_model_integrity.py` 与 `tests/test_cli_retrain_anomaly.py` 用 monkeypatch 把
  `settings.models_dir_path` 换成临时目录；若该属性在 Settings 上不是 property，夹具需相应改写。
- `tests/test_full_function_mode.py` 依赖 conftest 的 `client` 夹具及开启的 `/openapi.json`；生产配置的测试客户端下会跳过不了，需在开发配置下运行。
- `tools/full_function_test.py` 的登录兼容 JSON 与表单两种提交、`access_token` 在顶层或 `data` 下两种返回；若实际登录接口字段不同需调整 `login()`。

## 九、P1-07 高级设置（新增功能）

项目原来没有"高级设置"：系统设置页只有 API 端点和刷新间隔两个输入框；8 个数据保留天数只能用
`PUT /system/settings/{key}` 手工改，**写成 "abc" 或 -5 也能存进去**，保留任务再悄悄回退成默认值，管理员以为改了其实没生效。

**设置注册表** `app/services/settings_registry.py`：只登记代码里真正有读取方的项（不加没人读的空开关）——
`ui.refresh_interval`（5–3600 秒）、`ui.api_endpoint`（http/https 完整地址或留空），以及 `retention.RETENTION_KEYS` 的全部 8 个保留天数
（审计日志 90–3650 天，登录失败/网关入库 1–365 天，其余 7–3650 天）。每项有类型、范围、默认值、说明和读取方。

**接口**（读：登录用户；其余：超级管理员）

| 接口 | 作用 |
|---|---|
| `GET /system/advanced` | 全部登记项：存储值、生效值、默认值、是否默认、存储值是否不合法 |
| `PUT /system/advanced` | 批量保存；**任一项不合法整批不写**（422 + 每项错误）；未登记的 key 忽略并返回；审计记新旧值 |
| `POST /system/advanced/reset` | 恢复默认（删行）；`keys` 为空 = 全部 |
| `GET /system/advanced/export` | 导出 `aims-settings.json`（生效值，含默认） |
| `POST /system/advanced/import[?dry_run=true]` | 导入；dry_run 只返回将修改哪些项和错误 |
| `POST /system/advanced/retention/preview` | 只统计不删除：按当前或拟修改的天数，各表将删除多少行 |
| `POST /system/advanced/retention/run?confirm=true` | 立即执行一次保留清理（与每日任务相同），审计 `RETENTION_RUN_MANUAL` |

**行为变化**：旧接口 `PUT /system/settings/{key}` 对**已登记**的 key 也开始校验，非法值返回 422；未登记的 key（如 `site_name`）行为不变。

**界面**：系统设置页新增"高级设置"标签——按分组显示、搜索、只看已修改、前端即时校验（与后端同规则）、
未保存计数、单项/全部恢复默认、导出/导入（导入前先 dry-run 并列出将修改的项让用户确认）、
保留清理预览（含未保存的拟改值，改短时直接看到会删多少行）和立即清理（有未保存的保留天数修改时拒绝执行，避免误以为按新值清理）、
离开页面时有未保存修改会提示。普通用户只读。界面类设置保存后同步到本机，刷新间隔/端点立即生效。
新增中英文词条 41 条，en/zh 键一致；新增 innerHTML 拼接已通过项目自带的 `tools/check_frontend_escaping.py` 扫描。

**测试** `tests/test_advanced_settings.py`：注册表解析（11 组参数）、生效值回退、读写权限（6 个写接口普通用户全部 403）、
批量原子性与审计、旧接口校验、恢复默认、导出导入往返、清理预览不删除、立即清理需确认。

## 九、P1-07 高级设置（新增功能）

项目原来没有"高级设置"：系统设置页只有 API 端点和刷新间隔两个输入框；8 个数据保留天数只能用
`PUT /system/settings/{key}` 手工改，**写成 "abc" 或 -5 也能存进去**，保留任务再悄悄回退成默认值，管理员以为改了其实没生效。

**设置注册表** `app/services/settings_registry.py`：只登记代码里真正有读取方的项（不加没人读的空开关）——
`ui.refresh_interval`（5–3600 秒）、`ui.api_endpoint`（http/https 完整地址或留空），以及 `retention.RETENTION_KEYS` 的全部 8 个保留天数
（审计日志 90–3650 天，登录失败/网关入库 1–365 天，其余 7–3650 天）。每项有类型、范围、默认值、说明和读取方。

**接口**（读：登录用户；其余：超级管理员）

| 接口 | 作用 |
|---|---|
| `GET /system/advanced` | 全部登记项：存储值、生效值、默认值、是否默认、存储值是否不合法 |
| `PUT /system/advanced` | 批量保存；**任一项不合法整批不写**（422 + 每项错误）；未登记的 key 忽略并返回；审计记新旧值 |
| `POST /system/advanced/reset` | 恢复默认（删行）；`keys` 为空 = 全部 |
| `GET /system/advanced/export` | 导出 `aims-settings.json`（生效值，含默认） |
| `POST /system/advanced/import[?dry_run=true]` | 导入；dry_run 只返回将修改哪些项和错误 |
| `POST /system/advanced/retention/preview` | 只统计不删除：按当前或拟修改的天数，各表将删除多少行 |
| `POST /system/advanced/retention/run?confirm=true` | 立即执行一次保留清理（与每日任务相同），审计 `RETENTION_RUN_MANUAL` |

**行为变化**：旧接口 `PUT /system/settings/{key}` 对**已登记**的 key 也开始校验，非法值返回 422；未登记的 key（如 `site_name`）行为不变。

**界面**：系统设置页新增"高级设置"标签——按分组显示、搜索、只看已修改、前端即时校验（与后端同规则）、
未保存计数、单项/全部恢复默认、导出/导入（导入前先 dry-run 并列出将修改的项让用户确认）、
保留清理预览（含未保存的拟改值，改短时直接看到会删多少行）和立即清理（有未保存的保留天数修改时拒绝执行，避免误以为按新值清理）、
离开页面时有未保存修改会提示。普通用户只读。界面类设置保存后同步到本机，刷新间隔/端点立即生效。
新增中英文词条 45 条，en/zh 键一致；新增 innerHTML 拼接已通过项目自带的 `tools/check_frontend_escaping.py` 扫描。

**测试** `tests/test_advanced_settings.py`：注册表解析（11 组参数）、生效值回退、读写权限（6 个写接口普通用户全部 403）、
批量原子性与审计、旧接口校验、恢复默认、导出导入往返、清理预览不删除、立即清理需确认。

## 九、P1-07 高级设置（新增功能）

项目原来没有"高级设置"：系统设置页只有 API 端点和刷新间隔两个输入框；8 个数据保留天数只能用
`PUT /system/settings/{key}` 手工改，**写成 "abc" 或 -5 也能存进去**，保留任务再悄悄回退成默认值，管理员以为改了其实没生效。

**设置注册表** `app/services/settings_registry.py`：只登记代码里真正有读取方的项（不加没人读的空开关）——
`ui.refresh_interval`（5–3600 秒）、`ui.api_endpoint`（http/https 完整地址或留空），以及 `retention.RETENTION_KEYS` 的全部 8 个保留天数
（审计日志 90–3650 天，登录失败/网关入库 1–365 天，其余 7–3650 天）。每项有类型、范围、默认值、说明和读取方。

**接口**（读：登录用户；其余：超级管理员）

| 接口 | 作用 |
|---|---|
| `GET /system/advanced` | 全部登记项：存储值、生效值、默认值、是否默认、存储值是否不合法 |
| `PUT /system/advanced` | 批量保存；**任一项不合法整批不写**（422 + 每项错误）；未登记的 key 忽略并返回；审计记新旧值 |
| `POST /system/advanced/reset` | 恢复默认（删行）；`keys` 为空 = 全部 |
| `GET /system/advanced/export` | 导出 `aims-settings.json`（生效值，含默认） |
| `POST /system/advanced/import[?dry_run=true]` | 导入；dry_run 只返回将修改哪些项和错误 |
| `POST /system/advanced/retention/preview` | 只统计不删除：按当前或拟修改的天数，各表将删除多少行 |
| `POST /system/advanced/retention/run?confirm=true` | 立即执行一次保留清理（与每日任务相同），审计 `RETENTION_RUN_MANUAL` |

**行为变化**：旧接口 `PUT /system/settings/{key}` 对**已登记**的 key 也开始校验，非法值返回 422；未登记的 key（如 `site_name`）行为不变。

**界面**：系统设置页新增"高级设置"标签——按分组显示、搜索、只看已修改、前端即时校验（与后端同规则）、
未保存计数、单项/全部恢复默认、导出/导入（导入前先 dry-run 并列出将修改的项让用户确认）、
保留清理预览（含未保存的拟改值，改短时直接看到会删多少行）和立即清理（有未保存的保留天数修改时拒绝执行，避免误以为按新值清理）、
离开页面时有未保存修改会提示。普通用户只读。界面类设置保存后同步到本机，刷新间隔/端点立即生效。
新增中英文词条 45 条，en/zh 键一致；新增 innerHTML 拼接已通过项目自带的 `tools/check_frontend_escaping.py` 扫描。

**测试** `tests/test_advanced_settings.py`：注册表解析（11 组参数）、生效值回退、读写权限（6 个写接口普通用户全部 403）、
批量原子性与审计、旧接口校验、恢复默认、导出导入往返、清理预览不删除、立即清理需确认。

## 十、P1-08 高级设置第二批：运行时参数

以前这些参数只能改环境变量并重启；现在在高级设置里改，**保存后立即生效（本进程立即，其他进程最多 10 秒）**，不需要重启。
没存值时默认值就是环境变量的值，所以升级后行为不变。

| 分组 | 设置项 | 范围 | 读取方 |
|---|---|---|---|
| 登录与会话安全 | 账号连续失败锁定次数 `security.login_max_failures` | 3–20 | `auth.py` 锁定检查 |
| | 单 IP 失败上限 `security.login_max_failures_per_ip` | 5–500 | 同上 |
| | 锁定时长 `security.login_lockout_minutes` | 1–1440 分钟 | 同上 |
| | 访问令牌有效期 `security.access_token_minutes` | 1–60 分钟 | `security.create_access_token`、登录返回值 |
| | 登录保持天数 `security.refresh_token_days` | 1–90 天 | 刷新令牌签发 |
| 导入与上传 | 上传大小上限 `upload.max_mb` | 1–环境变量值 | `upload_security.default_limits` |
| | 导入最大行数 / 列数 | 100–5,000,000 / 5–5000 | 同上 |
| 数据采集 | 断线补传判定窗口 `ingest.live_window_minutes` | 1–1440 分钟 | `communication` / `measurements` / `industrial` |
| AI | 本地模型最大生成长度 `ai.local_max_tokens` | 32–4096 | `llm_local.chat_local` |

实现：`settings_registry.runtime(key)` 带 10 秒缓存，写入接口调用 `invalidate()`；**设置表读不到时一律回退环境变量值，绝不因此让登录/上传/采集失败**。

**刻意没有纳入的**（需要重启或改了有风险）：限流阈值（中间件启动时构造）、数据库连接池、监听地址/端口、TLS、CORS、
可信代理、`SECRET_KEY`、本地模型线程数/上下文长度（模型句柄加载时固定）。上传大小只能调低：请求体闸门在启动时按环境变量固定，
调高需改 `MAX_UPLOAD_BYTES` 并重启。令牌有效期修改只影响之后签发的令牌。

测试：`tests/test_advanced_settings_runtime.py`（默认值来自环境变量、数据库覆盖与非法值回退、数据库不可用不抛错、
上传上限不能超过环境变量、锁定次数改成 3 后第 4 次登录 429、保存后缓存失效）。

## 十一、P1-09 托盘功能

`app/launcher/main.py`（Windows 托盘不支持二级菜单，新增项平铺在原菜单中，原有项全部保留）：

| 新增 | 作用 |
|---|---|
| 最近报警（最多 5 条） | 紧跟"当前报警"一行列出：🔴/🟡 + 触发时间 + 设备编号/组分 + 报警内容（过长截到 60 字）；点一条打开该设备（`#dev/<设备编号>`，前端在设备页按编号筛选；未登录先登录再跳转）；没有设备编号的打开报警页；超过 5 条时末行"另有 N 条，查看全部报警"；没有报警时不占菜单 |
| ✔ 确认以上 N 条报警（登录人） | 列在最近报警下方。以**界面当前登录的账号**身份确认，只确认菜单上列出的这几条（菜单显示后新来的不会被顺带确认），确认前弹窗二次确认；结果用气泡显示（已被他人处理的会说明），并立即刷新报警数。未登录显示“登录后可在此确认报警”（点击打开主界面）；无 `alarm.ack` 权限显示灰色“当前账号无确认报警权限” |
| 服务状态：运行正常 / 数据库未就绪 / 后端无响应 | 只读状态行，点一下执行快速自检 |
| 高级设置 | 直接打开 系统设置 → 高级设置（`#sys/advanced`） |
| 打开备份目录 | |
| 快速自检 | 秒级本机检查：后端 `/health`、数据库、数据盘剩余（< 2 GB 提示会提前清理）、最近备份时间（> 48 小时提示）、未处理报警数 |
| 只通知严重报警 | 勾选后 warning 级新报警不弹气泡 |
| 暂停报警通知 1 小时 / 恢复报警通知（已暂停到 HH:MM） | 到期自动恢复；托盘提示文字显示"通知已暂停" |
| 服务异常时提醒 | 后端连续 3 次（15 秒）取不到状态弹一次"服务无响应"，恢复时弹一次"已恢复"，不会反复弹；托盘提示文字显示"服务无响应" |

**一键确认的安全口径**：新接口 `POST /auth/ui-state/alarms/ack` 只认启动器口令（与 `GET /ui-state` 相同，只有本机托盘拿得到），
身份取界面当前登录用户（`access` 记录的令牌未过期的用户）。账号须启用、无需先改密码、有 `alarm.ack` 权限——
与在界面上点“确认”完全同一套判定，托盘不会多出权限。只改仍为 active 的报警，写 `acknowledged_by/at`，
并记审计 `ALARM_ACK_TRAY`（含 id 列表）。`GET /ui-state` 新增 `can_ack_alarms` 字段供托盘决定显示哪一项。
新增 `tests/test_tray_ack_alarms.py`（7 个用例：口令、参数校验、未登录/无权限/会话过期/账号停用均 409、只确认列出的 active 报警并记审计）。

托盘报警摘要 `app/services/tray_summary.py` 由 3 条改为 5 条，并增加 `device_id` / `device_code` / `device_name` / `component` / `triggered_at` 字段（原字段不变，设备已删除时这些字段为空）。

新偏好写在原 `launcher.json`（`alarm_critical_only` / `alarm_snooze_until` / `health_notify`），文件缺失或值非法时回默认。
`tests/test_launcher_tray.py` 的菜单顺序断言已按新菜单更新；新增 `tests/test_launcher_tray_p1.py`（16 个用例）；
`tests/test_access_permissions.py` 的摘要测试补充新字段断言。

## 十二、P1-10 安装与卸载基本功能

**安装前检查** `AIMS-Backend.exe deploy precheck [--api-port N] [--json 文件]`（新模块 `app/deploy/precheck.py`，只读、秒级、不需要数据库）：
操作系统（64 位 Windows 10 1809+）、程序盘/数据盘剩余空间（< 3 GB 失败，< 6 GB 提示）、数据目录可写、应用端口（被其他程序占用为失败，被 AIMS 自己占用为正常）、
防降级（已安装版本比安装包新为失败）、内置模型引擎完整性。有失败项退出码 **6**。安装程序在 provision 之前调用并把失败原因弹给用户；`tools\install.ps1` 有失败项直接中止（`-SkipPrecheck` 跳过）。

**卸载预览** `deploy uninstall --dry-run [--purge] [--json]`：列出将停止、删除、保留什么以及数据总量，不改动任何东西；`tools\uninstall.ps1 -WhatIf` 同。

**修复一个数据安全缺陷**：原来 `uninstall --purge` 的"卸载前备份"写进 `Backup` 目录，紧接着整个 `Backup` 目录就被删除——等于没有备份。现在：
- 最终备份写到**数据目录之外**（默认 `公用文档\AIMS-卸载备份`，可用 `--final-backup-dir` 指定；指定到数据目录内会被拒绝），复制成功才删除；
- 数据库未运行或备份失败时**中止删除**、退出码 4、数据完好；`--force` 强制删除，`--no-final-backup` 显式跳过；
- 安装程序据退出码判断：最终备份失败时不再执行 `DelTree`，并提示数据已保留；
- `tools\uninstall.ps1 -Purge` 的 YES 确认提前到停服务之前（取消时什么都不动），并先启动数据库以便备份；
- 卸载时同时清理 `AIMS Autostart` 计划任务。

## 十三、P1-11 内置模型引擎

以前推理引擎只能装完后在"模型下载"页联网安装，离线机器没法用。现在构建时可把官方 llama.cpp Windows CPU 版打进安装包：

- 构建：`build_x64.ps1 -BundleEngine [-EngineTag b4500] [-UpdateLock]`（ARM64 同，x64 引擎仿真运行）。新函数 `Get-VendorEngine` 下载
  `llama-<tag>-bin-win-cpu-x64.zip`，**与 `vendor.lock.json` 固定的 SHA-256 比对**（与 PostgreSQL 同一套校验；首次用新构建号需 `-UpdateLock`），
  解压到 `vendor\engines\bundled\llama-cpu\`，写 `bundle.json`（逐文件 SHA-256）。不加 `-BundleEngine` 时会清掉上次残留，安装包不带引擎。
- 安装：`AIMS.iss` 把它装到 `{app}\engines\bundled`，provision 之后执行 `deploy engine install-bundled`——**逐文件校验哈希**后复制到数据目录
  `Models\engines\llama-cpu`，登记 `source=bundled`；用户之前在线装过的同名引擎不覆盖（`--force` 覆盖）。安装包没有内置引擎时直接跳过，不影响安装。
- 查看：`deploy engine status [--json]`；模型下载页的引擎列表新增 `source` 字段（bundled / download）。
- 卸载：程序目录下的 `engines` 随程序删除；数据目录里已部署的引擎按"保留数据"规则处理。

## 十四、P1-12 各系统打包文件

| 目标 | 文件 |
|---|---|
| Windows x64 / ARM64 | `build/build_x64.ps1`、`build/build_arm64.ps1`、`build/build_common.ps1`（新增 `-BundleEngine`）、`installer/AIMS.iss` |
| Windows 运维脚本 | `tools/install.ps1`（安装前检查 + 内置引擎）、`tools/uninstall.ps1`（`-WhatIf` / 最终备份） |
| Linux（systemd） | 新增 `packaging/linux/install.sh`（环境检查 → 系统用户 → venv → 配置 → systemd → 健康检查，幂等）、`uninstall.sh`（`--dry-run`、`--purge` 前打包备份，失败不删）、`aims.service`（`NoNewPrivileges`/`ProtectSystem=strict` 等加固，默认只监听 127.0.0.1） |
| Docker | 原 `Dockerfile` / `docker-compose.yml` 不变 |
| 说明 | 新增 `packaging/README.md` |

## 十五、P1-13 页面功能测试（不需要密码、不改后端）

系统设置新增 **功能测试** 标签，在页面里直接运行，**没有任何后端开关**：
- 测试账号：页面上默认填好 **账号 admin / 密码 admin**（可在页面修改），也可勾选“改用当前页面登录状态”。测试账号登录得到的令牌只放在内存里，
  不写 localStorage、不影响页面自己的登录，测试结束即丢弃。登录失败、被锁定、或该账号仍为默认密码需先改密时，测试会停下并说明原因；
- 联通性：`/health` + 32 个各页面数据接口（固定清单，与页面实际调用一致，不依赖默认关闭的 `/openapi.json`），记录耗时，> 2 秒标"偏慢"；
- 稳定性：对联通性通过的接口做并发压测（并发 1–50、轮数 1–20 可调），统计错误率、吞吐、P50/P95/P99，压测后复查 `/health`；
- 除测试账号登录外**只发 GET 请求，不改数据**；当前账号无权限的接口（403/404）记为"跳过"而不是失败；可随时停止；结果可导出 JSON。

开发过程中曾加过一个后端"免密测试模式"开关，按"测试功能在页面直接用、不在后端设置"的要求已**完全撤除**：
`config.py` / `deps.py` / `main.py` 恢复为原样，登录锁定与限流行为不变。`tools/full_function_test.py`（命令行全功能测试，含安全性测试）仍需登录账号；
`tools/run_all_tests.ps1` 未提供密码时只跑 pytest，并提示到页面运行功能测试。

测试：`tests/test_install_uninstall_p1.py`（17 个用例：安装前检查各项、版本比较、卸载预览不改动、最终备份在数据目录外、备份失败/数据库未运行/目录在数据目录内均中止且数据完好、`--force`/`--no-final-backup`、无 `--yes` 拒绝、新命令解析、安装脚本接线）；
`tests/test_frontend_function_test.py`（3 个用例：页面元素、默认测试账号 admin/admin 且只读（除登录外只发 GET、令牌不落盘）、接口清单都是真实存在的 GET 路由）。

## 十六、P1-14 测试环境默认账号 admin / admin

按要求让测试环境真的能用 **admin / admin** 登录（页面“功能测试”的默认账号）。新开关 `TEST_ADMIN_DEFAULT`（默认 false）：
- 开启后，后端启动时 `app/services/test_admin.py` 确保 admin 账号存在、口令为 admin、启用、超级管理员、无强制改密标志，并清掉它的登录失败记录；有改动时写审计 `TEST_ADMIN_ENSURE`；
- `deps.user_must_change_password` 与 `security.uses_default_password` 对该账号（且口令确实是 admin）豁免强制改密，登录返回 `must_change_password=false`；
- **限制**：只在 `APP_ENV` 非 production 且 `HOST` 为 `127.0.0.1` / `localhost` / `::1` 时允许，否则配置校验失败、后端拒绝启动；
  只影响 admin 这一个账号——登录锁定、限流、其他账号的口令策略与强制改密全部不变。关闭开关后 admin 账号保留，下次登录会被要求改密码。
- 开启方式：Windows `tools\Enable-TestAdmin.ps1`（`-Off` 关闭，自动重启服务）；Linux `install.sh --test-admin`。
- 测试 `tests/test_test_admin_default.py`（5 个用例：仅本机+非生产、默认关闭、开启后 admin/admin 登录不被改密拦截、被改过/停用的 admin 会被重置并审计、开关关闭时不豁免）。

**安全提示**：admin / admin 是公开的弱口令，开启后本机上任何程序都能以超级管理员登录。仅用于隔离的测试机，测试结束务必关闭。

## 十七、P1-15 修复“无法连接后端 / 网络连接不可用”

按代码排查出 4 个会让界面或托盘报“无法连接”的原因，逐一修复：

| # | 原因 | 表现 | 修复 |
|---|---|---|---|
| 1 | 设置里保存过 API 端点（换端口/换机器/旧配置残留），之后所有请求都发往这个失效地址 | 整个界面一直“无法连接后端”，重装也不好，因为地址存在浏览器本地 | 网络层失败且保存的端点与页面地址不同时，自动改用页面所在地址重试；提示条提供“恢复默认地址”一键清除 |
| 2 | 前端请求默认超时只有 **4 秒** | 首次查询、AI 接口、机器忙时被误报为“无法连接” | 默认超时改为 15 秒（显式指定超时的请求不变） |
| 3 | 网络瞬断/后端刚重启时没有重试 | 偶发失败 | GET 请求网络层失败后 800ms 自动重试一次；**写请求不自动重放**，避免重复提交 |
| 4 | 托盘访问本机后端用 `urllib.request.urlopen`，会读 Windows 系统代理 | 开着代理/VPN 客户端且代理例外没有 127.0.0.1 时，托盘一直“后端无响应”、报警“未获取”，快速自检、一键确认也失败 | 托盘的本机请求统一走 `_local_open`（`ProxyHandler({})`，与 supervisor/deploy 一致）；`tools/edge_forwarder.py`、`tools/modbus_simulator.py` 访问本机地址时同样绕过代理，访问其他地址行为不变 |

另外：连不上时页面顶部显示提示条（当前地址 + “重试” / “恢复默认地址”），连上后自动消失；浏览器断网/恢复联网（`offline`/`online` 事件）时自动显示/刷新数据；
登录页“无法连接”提示补充了排查方向（AIMS 是否在运行、API 端点、系统代理/VPN）。

测试 `tests/test_network_fix_p1.py`（5 个用例）。浏览器里的实际效果（提示条、回退、重试）需要在页面上验证。

## 十八、P1-16 网络配置 + 网络检测工具

系统设置新增 **网络配置** 标签（仅超级管理员；后端 `app/services/network_config.py` + `/system/network*` 接口）。

**网络配置**：写入 `aims.env`，**重启 AIMS 后生效**（这些参数都在进程启动时读取，不做热改，避免“界面显示已改、实际没生效”）。页面用 ● 标出“已保存未生效”的项。
原地改写对应行，注释和其他配置不动；临时文件 + 替换，写一半不会损坏配置文件；每次修改记审计 `NETWORK_CONFIG_UPDATE`（新旧值）。

| 项 | 校验 |
|---|---|
| 监听范围 `HOST` | 只能 127.0.0.1（仅本机，默认）或 0.0.0.0（局域网）。不允许填具体网卡 IP（托盘/自检都走 127.0.0.1，会全部连不上）。改成局域网须二次确认风险；开着测试默认账号 admin/admin 时禁止开放到局域网 |
| 端口 `PORT` | 1024–65535，改成新端口时必须空闲 |
| 允许的访问域名/IP `ALLOWED_HOSTS` | 合法主机名 / IP |
| 允许跨域的站点 `CORS_ORIGINS` | `http(s)://主机[:端口]`，禁止 `*` / `null` |
| 可信反向代理 `TRUSTED_PROXY_IPS` | 合法 IP / 网段 |
| 出站代理 `HTTP_PROXY` / `HTTPS_PROXY` | `http/https/socks5://地址:端口`；**拒绝在地址里写账号密码**（会明文落盘） |
| 不走代理 `NO_PROXY` | **自动补上 127.0.0.1、localhost、::1**，防止本机自检和托盘被代理拦截 |

局域网访问还需放行 Windows 防火墙：新增 `tools\Set-AimsFirewall.ps1`（默认只对“专用/域”网络放行，`-Remove` 撤销）。

**网络检测工具**（同一页面）：
- **一键诊断**：本机服务端口、本机网卡地址、局域网访问地址、DNS、已配置代理是否可达；可带上表单里未保存的值先试再存；
- **检测全部网关**：并发 TCP 握手检测网关表里登记的全部网关（每个最多 2 秒，最多 200 个），显示可达数与每个网关的延迟/失败原因；目标只来自网关表；
- **DNS 查询**：解析主机名，列出全部地址并标注回环/内网/公网；
- **检测目标** `主机:端口`：只做 TCP 握手，目标走与通讯测试相同的校验（已登记的网关/TAG 地址、本机、公网、已配置的代理），不能被当成内网端口扫描器。
诊断与网关检测记审计（`NETWORK_TEST` / `NETWORK_GATEWAY_CHECK`）。

测试 `tests/test_network_config_p1.py`（17 个用例：各字段校验、局域网确认与测试账号互斥、端口占用、代理强制本机例外与拒绝凭据、未知项拒绝、改写配置保留其他行、待重启标识、DNS、网关批量检测、接口仅超管、页面接线）。

## 十九、P1-17 模型下载：推荐最小模型

AI 中心 → 模型下载 的实时推荐新增 **“推荐最小模型”** 模式，并设为页面默认（可在标题旁下拉切回“小模型优先（兼顾效果）”，选择记在本机）。
- 后端 `GET /ai/models/recommend?prefer=minimal`：在内存够、引擎能加载的模型里挑**参数最少**的（同参数挑文件更小、已下载的）；都不满足时退到引擎能加载的最小模型。
  按当前清单即 **Qwen2.5 0.5B Q4_K_M（约 0.4 GB，约需 0.54 GB 内存）**；
- 所有模式的返回都新增 `smallest_llm_id`；原有 `small` / `quality` 模式行为不变；
- 测试：`tests/test_model_recommend.py` 新增 4 个用例（大内存也选最小、各模式都给出最小、引擎加载不了的跳过、接口接受 minimal）。

## 二十、P1-18 系统安全检测

系统设置新增 **安全检测** 标签（仅超级管理员；`POST /system/security-check`，新模块 `app/services/security_check.py`）。
在服务内部检查本机实际安全状态，**只读、不发外部请求、几秒完成**，与发布前从外部打运行实例的 `tools/security_audit.py` 互补。每项给出 通过/警告/失败、现状、风险、修复方法，并给出 0–100 安全评分（失败 −15、警告 −4）。

| 类别 | 检查项 |
|---|---|
| 运行环境 | 运行模式、SECRET_KEY 强度、局域网开放但无 HTTPS、接口文档是否开放、监听范围、测试默认账号 admin/admin 是否开启 |
| 账号 | 弱口令（常见弱口令、口令与用户名相同；逐个 bcrypt 校验，不输出口令）、待修改初始密码、超管数量（0 个为失败、>3 个警告）、90 天未登录的超管 |
| 登录防护 | 失败锁定阈值、请求限流、近 24 小时登录失败次数与来源 IP 数（≥20 警告、≥100 失败） |
| 网络 | http:// 跨域来源、可信代理过宽（`/0`）、出站代理缺本机例外 |
| 数据与文件 | 配置文件权限、未签名的异常检测模型、最近备份时间（>48 小时警告）、审计日志保留期（<180 天警告） |
| 外部接口 | 缺少采集密钥的网关、是否启用外部 AI 接口 |

单项检测出错只把该项标为警告，不影响其他项；每次检测记审计 `SECURITY_CHECK`（只记分数与失败项名称）；结果可导出 JSON。
`tools/security_audit.py` 的鉴权白名单补登了本补丁新增的托盘确认接口。
测试 `tests/test_security_check_p1.py`（7 个用例）。

## 八、文件清单

| 文件 | 类型 |
|---|---|
| `CHANGES_1_0_14_p1.md` | 新增 |
| `app/api/deps.py` | 修改 |
| `app/api/v1/ai.py` | 修改 |
| `app/api/v1/auth.py` | 修改 |
| `app/api/v1/communication.py` | 修改 |
| `app/api/v1/industrial.py` | 修改 |
| `app/api/v1/measurements.py` | 修改 |
| `app/api/v1/system.py` | 修改 |
| `app/cli/__main__.py` | 修改 |
| `app/core/config.py` | 修改 |
| `app/core/middleware.py` | 修改 |
| `app/core/security.py` | 修改 |
| `app/db/init_db.py` | 修改 |
| `app/deploy/ai_engine.py` | 修改 |
| `app/deploy/cli.py` | 修改 |
| `app/deploy/diagnose.py` | 修改 |
| `app/deploy/doctor.py` | 修改 |
| `app/deploy/precheck.py` | 新增 |
| `app/deploy/provision.py` | 修改 |
| `app/deploy/runtime.py` | 修改 |
| `app/deploy/state.py` | 修改 |
| `app/launcher/main.py` | 修改 |
| `app/launcher/platform_win.py` | 修改 |
| `app/launcher/supervisor.py` | 修改 |
| `app/main.py` | 修改 |
| `app/schemas/ai.py` | 修改 |
| `app/services/access.py` | 修改 |
| `app/services/anomaly.py` | 修改 |
| `app/services/engine_installer.py` | 修改 |
| `app/services/external_scraper.py` | 修改 |
| `app/services/llm_local.py` | 修改 |
| `app/services/model_recommend.py` | 修改 |
| `app/services/network_config.py` | 新增 |
| `app/services/rag.py` | 修改 |
| `app/services/retention.py` | 修改 |
| `app/services/security_check.py` | 新增 |
| `app/services/settings_registry.py` | 新增 |
| `app/services/system_info.py` | 修改 |
| `app/services/test_admin.py` | 新增 |
| `app/services/tray_summary.py` | 修改 |
| `app/services/upload_security.py` | 修改 |
| `build/build_arm64.ps1` | 修改 |
| `build/build_common.ps1` | 修改 |
| `build/build_x64.ps1` | 修改 |
| `frontend.html` | 修改 |
| `installer/AIMS.iss` | 修改 |
| `packaging/README.md` | 新增 |
| `packaging/linux/aims.service` | 新增 |
| `packaging/linux/install.sh` | 新增 |
| `packaging/linux/uninstall.sh` | 新增 |
| `run_standalone.py` | 修改 |
| `tests/test_access_permissions.py` | 修改 |
| `tests/test_advanced_settings.py` | 新增 |
| `tests/test_advanced_settings_runtime.py` | 新增 |
| `tests/test_anomaly_model_integrity.py` | 新增 |
| `tests/test_cli_retrain_anomaly.py` | 新增 |
| `tests/test_frontend_function_test.py` | 新增 |
| `tests/test_full_function_mode.py` | 新增 |
| `tests/test_install_uninstall_p1.py` | 新增 |
| `tests/test_launcher_tray.py` | 修改 |
| `tests/test_launcher_tray_p1.py` | 新增 |
| `tests/test_model_recommend.py` | 修改 |
| `tests/test_network_config_p1.py` | 新增 |
| `tests/test_network_fix_p1.py` | 新增 |
| `tests/test_no_silent_except.py` | 新增 |
| `tests/test_scraper_request_guard.py` | 新增 |
| `tests/test_security_check_p1.py` | 新增 |
| `tests/test_test_admin_default.py` | 新增 |
| `tests/test_tray_ack_alarms.py` | 新增 |
| `tools/Enable-TestAdmin.ps1` | 新增 |
| `tools/Set-AimsFirewall.ps1` | 新增 |
| `tools/__init__.py` | 新增 |
| `tools/edge_forwarder.py` | 修改 |
| `tools/full_function_test.py` | 新增 |
| `tools/install.ps1` | 修改 |
| `tools/modbus_simulator.py` | 修改 |
| `tools/perf_bench.py` | 修改 |
| `tools/retrain_anomaly_models.ps1` | 新增 |
| `tools/run_all_tests.ps1` | 新增 |
| `tools/security_audit.py` | 修改 |
| `tools/uninstall.ps1` | 修改 |
