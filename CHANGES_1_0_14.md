# AIMS 1.0.14 — 合并版（1.0.13 + fix-3 全部新增功能）

> **本文件取代此前未合并的 1.0.14**（`AIMS-1_0_14-Source.zip`，fix-3 直接改号，330 文件，md5 `f4c1620fafdb2d6a10b42470daeef80d`，仅作备份保留、不发布）。
> 本版以仓库 `enoonc-sketch/aims-backend` main HEAD **1.0.13**（commit `2bcd489f883ddf9c58838e4a0380c573c142c028`，2026-11-15，Release v1.0.13）为基线，
> 移植用户上传的 **fix-3**（`AIMS-1_0_0-Source-i18n-fix-3.zip`，md5 `b6eb203c3e1b690986a484cc5343b24b`，基线仍标 1.0.0）
> **相对 1.0.13 的全部新增功能**，不只是第九节。1.0.13 已有的功能（账号中心、操作级权限、标定流程、AI model_version 快照、
> Modbus 模拟器、托盘报警、Edge --app 窗口等）全部保留，未回退任何一项。

## 移植总览

- **已在 1.0.13 的 fix-3 功能**：不重复移植，见对照表（i18n 大部、§2 交付包修复、§4.1/§4.2、§5 迁移幂等、§6、§7.4–§7.6 等）。
- **本次移植的 fix-3 功能**：第九节全部（强制改密界面、维护窗口、断线补传）+ §8.1 门禁扩大 + §1 的 24 条缺失 i18n 词条
  + `prod_client` 夹具 + e2e_smoke §9 检查块 + README「采集可靠性」一节 + CHANGES_I18N_FIX.md §8–§9。
- **未移植/未采用的 fix-3 内容**（均有明确理由，见对照表）：`admin/admin` 默认口令（保留 1.0.13 的 `admin/admin123`）、
  「模型应用」标签名（保留 1.0.13 的「模型状态」）、数据分析页 3 条死键词条、`.github/workflows/build-installer.yml`
  （1.0.13 改用 `build/build_x64.ps1` 打包）、桌面 webview 测试 5 条（1.0.13 桌面端为浏览器 UI，无 webview 代码）、
  随机口令 first-login 测试 1 条（1.0.13 有自定义口令版同区域测试）。
- **唯一删除的仍只有非功能性内容**：`aims_data/`（`.dev_secret_key` 与 diagnose 日志）、`__pycache__`、真实密钥 `.env`。
  功能代码、测试、迁移、前端界面一律不删；重复功能两边都保留并在对照表注明。

## 两个强制改密机制并存（fix-3 pwd_default + 1.0.13 must_change_password）

fix-3 的令牌方案**没有删除**，与 1.0.13 的数据库列方案并存、互相兼容：

| | fix-3（令牌） | 1.0.13（数据库列） |
|---|---|---|
| 标记 | 登录签发令牌时打上 `pwd_default` 声明（`app/api/v1/auth.py: _issue_tokens`，判定函数 `uses_default_password`，见 `app/core/security.py`；覆盖 `admin123` 与遗留 `admin` 两个默认口令） | `users.must_change_password` 列（迁移 010，`DEV_ADMIN_FORCE_PASSWORD_CHANGE` 开关） |
| 拦截 | `app/api/deps.py: get_current_user` 读令牌置 `request.state.pwd_default`，非改密接口 403 | `app/api/deps.py: enforce_password_change` 查列（或计算出的默认口令），非改密接口 403 |
| 放行接口 | `/auth/me`、`/auth/change-password`、`/auth/logout`、`/auth/refresh`、`/auth/login`、`/auth/ui-state`（两边取并集） | 同左 |
| 清除 | 改密后新口令哈希不再是默认口令，新令牌不再带 `pwd_default` | 改密后列清零 |
| 开关 | `DEV_ADMIN_FORCE_PASSWORD_CHANGE=false` 时两套同时关闭 | 同左 |

**统一的 API 契约**：两套机制在 403 错误码字符串上确实冲突——fix-3 的测试断言 `detail.startswith("PASSWORD_CHANGE_REQUIRED")`（大写），
1.0.13 的测试断言 `detail == "password_change_required"`（小写、全等）。没有一个字符串能同时满足两条断言，
因此统一采用 1.0.13 的小写 `password_change_required`，fix-3 的 `test_default_password_change.py` 断言已按此改写；
前端 403 处理改为大小写不敏感匹配，并同时看 `/auth/me` 的 `must_change_password` 标志。
`/auth/me` 返回值是两处标记的 OR，refresh 重新签发时重新计算标记（改密前 refresh 仍带标记，改密后不再带）。
完整流程（登录 → 403 → 改密 → 两处标记都清掉 → 其他接口可用）已用临时测试直接读 JWT 声明验证通过，见下方验证结果。

## 迁移编号

fix-3 的迁移 `010_maint_windows_ingest_log`（`down_revision = 009_security_hardening`）与 1.0.13 的 010 冲突，
已重编号为 **`014_maint_windows_ingest_log`**，`down_revision = "013_ai_traceability"`，修订号 28 字符（PostgreSQL 上限 32）。
1.0.13 迁移链：001_initial_schema → 002_ai_core_packs_binary_storage → 003_gateway_port → 004_component_tag_comm →
005_business_indexes → 006_measurement_import_source → 007_industrial_core → 008_chain_feedback_loop →
009_security_hardening → 010_must_change_password → 011_quality_alarm_suppression → 012_calibration_flow →
013_ai_traceability → **014_maint_windows_ingest_log**（线性，无分支、无重复修订号，`test_migrations_form_one_linear_chain` 已更新断言）。

014 迁移只做两件事（幂等）：给已有的 `maintenance_windows` 表补 fix-3 才有的 4 列
（`kind`、`ended_at`、`suppressed_breaches`、`work_order_id`），并新建 `gateway_ingest_log` 表；
downgrade 只删这 4 列和新表，绝不删 `maintenance_windows` 表本身。
**统一表结构**：1.0.13 已有 `maintenance_windows` 表（011 迁移，`starts_at` / `ends_at`，模型在 `app/models/alarm.py`），
fix-3 的表同名同模型类名但列不同（`start_time` / `end_time` 等），两个模型类无法共存——已合并为一张并集表，
用 1.0.13 的 `starts_at` / `ends_at` 命名，fix-3 的服务/API/测试已按此适配，对外 API 字段仍用 `start_time` / `end_time`。

## 对照表：fix-3 全部新功能 × 是否已在 1.0.13 / 是否本次移植 / 移植后位置

| # | fix-3 新功能（来源） | 已在 1.0.13？ | 本次移植？ | 移植后位置 / 备注 |
|---|---|---|---|---|
| 1 | §1 侧栏 data-i18n 键驱动（修 alarm/tpl 错位） | 是 | 否（已有） | — |
| 2 | §1 I18N_PAIRS 约 300 条 + 快照/还原引擎 | 是（更全：79 处 vs donor 48） | 补 24 条缺失词条 | `frontend.html` I18N_PAIRS；3 条死键未补，见 #25 |
| 3 | §1 提示语去英文菜单名、动态文案 L() | 是 | 否（已有） | — |
| 4 | §1 `test_frontend_i18n.py` | 是（1.0.13 版更全） | 否（已有） | — |
| 5 | §2 `build/` 目录 | 是 | 否（已有） | — |
| 6 | §2 jose→PyJWT（`test_security_hardening.py` + `security.py` 注释） | 是 | 否（已有） | — |
| 7 | §2 requirements.txt `reportlab`、`pytest.ini` | 是 | 否（已有） | — |
| 8 | §2 `ai.py` distinct 修复 | 是 | 否（已有） | — |
| 9 | §3 `test_frontend_i18n.py` 新增 | 是 | 否（已有） | — |
| 10 | §4.1 `link_gateway` 查 `db.new`（TAG 绑网关 500 修复） | 是（`data_chain.py:123`） | 否（已有） | — |
| 11 | §4.2 ScraperError 三处转换 | 是（6 文件） | 否（已有） | — |
| 12 | §4.3 `tools/e2e_smoke.py` | 是（1.0.13 版） | §9 检查块已移植 | `tools/e2e_smoke.py`（改密流程、维护窗口、补传；403 检查大小写不敏感） |
| 13 | §5 007/009 迁移幂等 | 是 | 否（已有） | — |
| 14 | §5 `test_migrations_fresh_db.py` | 是（1.0.13 版） | 追加 014 修订号长度检查 | `tests/test_migrations_fresh_db.py` |
| 15 | §6 `TEST_DATABASE_URL` 全切换 | 两边都有 | 否 | — |
| 16 | §7.1 默认 `admin/admin` + `ALLOW_DEV_ADMIN` 默认开启 | 否（1.0.13 用 `admin/admin123`） | **未采用默认口令**；遗留 `admin` 纳入强制改密判定 | `app/core/security.py: uses_default_password`（覆盖 admin123 + 遗留 admin） |
| 17 | §7.2 登录门禁 `AIMS_LOCKED_PAGES` | 是（4 文件） | 范围扩大到 §8.1 | `frontend.html`（除仪表盘外全部锁定） |
| 18 | §7.3 AI 中心「模型应用」标签名 | 否（1.0.13 在 1.0.8 改名「模型状态」） | **未采用标签名**；同页功能已在 1.0.13 | `frontend.html`（`tabApply: "模型状态"`；donor 的标签名断言测试未移植，1.0.13 有等效「模型状态」断言） |
| 19 | §7.4 推理引擎状态条 | 是（更全） | 否（已有） | — |
| 20 | §7.5 安装引擎按钮改用 `aimsFetch`（修必定 401） | 是 | 否（已有） | — |
| 21 | §7.6 `doLogout` 的 `t` 遮蔽修复 | 是 | 否（已有） | — |
| 22 | §7.7 `test_frontend_gating.py` | 是（1.0.13 版） | 追加 4 条 donor 测试 | `tests/test_frontend_gating.py`（改密文案双语、强制改密全链路接线、维护窗口 tab 与同步面板、无函数遮蔽翻译函数） |
| 23 | §8.1 门禁扩大（除仪表盘外侧栏全锁） | 否 | **是** | `frontend.html` `AIMS_LOCKED_PAGES`；`test_login_gate_covers_advanced_pages` 已按扩大后的集合更新 |
| 24 | §8.2 AI 中心命名（模型应用 / 模型下载/本地推理引擎） | 标签名否；引擎区命名是（1.0.13 叫「模型引擎」） | 否（标签名未采用） | — |
| 25 | §8.3 数据分析页去小字 | 部分（1.0.13 保留 19 组分求和说明，仅 I18N 键、未渲染） | 否；3 条 donor 词条为死键未移植 | 未移植：`Numeric 0` / `Please import Excel file.` / `Import file and select curves to display here.`（1.0.13 重构后的数据分析页没有这些元素，1.0.13 的 `test_data_analysis_page_has_no_helper_hints` 守住了它们的缺席；donor 的 `test_data_analysis_page_has_no_small_hint_text` 未移植，1.0.13 有等效测试） |
| 26 | §8.4 撤回的后端拦截（fix-3 称未完成） | 否 | **是（以双机制并存方式完成）** | `app/api/deps.py`、`app/api/v1/auth.py`、`app/core/security.py`（见上节） |
| 27 | §9.1 强制首改 + 改密界面（`pwd_default` 令牌方案） | 否（1.0.13 只有列方案） | **是（与列方案并存）** | `app/api/deps.py`、`app/api/v1/auth.py`、`app/core/security.py`、`frontend.html`（forcePwdOverlay 弹窗 + 登录页改密框） |
| 28 | §9.2 维护窗口（报警屏蔽） | 部分（1.0.13 已有同名表/接口，列不同） | **是（统一表）** | `app/models/maintenance_window.py`（新建 `GatewayIngestLog` + 重导出 `MaintenanceWindow`）、`app/services/maintenance_window.py`、`app/api/v1/maintenance_windows.py`、`app/schemas/maintenance_window.py`、`migrations/versions/014_maint_windows_ingest_log.py`；`app/models/alarm.py` 的 `MaintenanceWindow` 补 4 列；`app/services/alarm_suppression.py` 的 `active_maintenance_window` 按 `min(ends_at, ended_at)` 生效 |
| 29 | §9.3 断线补传 | 否 | **是** | `tools/edge_forwarder.py`（原样）、`app/api/v1/communication.py`（补传判定 + `GET /communication/sync-status`）、`app/schemas/communication.py`、`app/services/data_chain.py`（`suppressed_breaches` 计数、`_LATE_AFTER` 15 分钟标注）、`app/services/data_quality.py`（窗口内读数记 `maintenance` + `window_id`）、`app/services/data_health.py`（窗口内不报通讯中断）、`app/services/ai_context.py` / `chain_trace.py`（维护读数排除在 LLM 上下文外）、`app/services/retention.py`（`gateway_ingest_log` 30 天、`maintenance_windows` 730 天）、`app/core/config.py`（`INGEST_LIVE_WINDOW_MINUTES = 15`）、`.env.example` |
| 30 | §9.4 迁移 `010_maint_windows_ingest_log` | 否 | **是（重编号为 014）** | `migrations/versions/014_maint_windows_ingest_log.py` |
| 31 | §9.5 新增测试（~45 个） | 否 | **是** | `tests/test_maintenance_windows.py`、`test_backfill.py`、`test_edge_forwarder.py`、`test_default_password_change.py`（403 断言改为统一小写 `password_change_required`；`test_old_admin123_account_is_still_disabled_even_when_dev_admin_allowed` 未移植——它断言 donor 的 admin/admin 默认，1.0.13 在 `test_security_hardening.py:344,357` 有反向测试） |
| 32 | §9.6 补传不置设备在线（行为变化） | 否 | **是** | `app/api/v1/communication.py`；`tests/test_chain_e2e.py` 按 donor 原文改为 `_push(..., backfill=False)`（`_push` 增加 `backfill` 参数） |
| 33 | （diff）`.github/workflows/build-installer.yml` | 否（1.0.13 已删，仅留 `build-exe.yml`） | **未恢复** | 1.0.13 改用 `build/build_x64.ps1` 打包安装程序 |
| 34 | （diff）桌面窗口 webview 测试 5 条 | 否（1.0.13 桌面端无 webview 代码，浏览器 UI） | **未移植** | 1.0.13 的 `test_desktop_window.py` 断言浏览器行为，保留 |
| 35 | （diff）`test_first_login_credentials` 随机口令测试 | 否 | **未移植** | 1.0.13 有 `test_credentials_file_written_with_custom_password`（安装 provision 流程已改） |
| 36 | （diff）`tests/conftest.py` 的 `prod_client` 夹具（autoflush=False） | 部分（1.0.13 只在 `test_functional_regressions.py` 里局部定义） | **是** | `tests/conftest.py`（全局夹具；`test_functional_regressions.py` 的局部定义保留，模块内优先） |
| 37 | （diff）README「采集可靠性」一节 | 否 | **是（按 1.0.14 实际改写）** | `README.md`（默认口令 admin/admin123、双机制、统一小写 403、统一表结构均已按实写） |
| 38 | （diff）`CHANGES_I18N_FIX.md` §8–§9 | 否（1.0.13 的副本只有 §1–§7） | **是（原文附后）** | `CHANGES_I18N_FIX.md` |

## 版本

- `app/deploy/__init__.py`：`APP_VERSION = "1.0.14"`。
- `installer/AIMS.iss`、`installer/AIMS-Backend.iss`：默认版本 1.0.14。
- `README.md` 标题：Windows 离线安装版（1.0.14，基准 1.0.13 + fix-3 移植）。

## 合并中修掉的冲突与回归（测试驱动）

1. **403 错误码**：fix-3 大写 `PASSWORD_CHANGE_REQUIRED` vs 1.0.13 小写 `password_change_required`——统一小写，donor 测试断言改写，前端大小写不敏感匹配。
2. **维护窗口表同名不同列**：并集表 + 014 迁移；`active_maintenance_window` 按 `min(ends_at, ended_at)` 生效（否则提前结束无效）；1.0.13 的 `check_suppression` 短路会跳过逐点计数——在屏蔽分支里先把越限的维护点记到 `suppressed_breaches` 再 `continue`。
3. **数据质量标签**：donor 用 `calibration`，1.0.13 只认 `calibrating`——评估器现把 `calibration` 映射为 `CALIBRATING`（标签仍分 `calibrating` / `maintenance` 两档，处理相同）。
4. **`DEV_ADMIN_FORCE_PASSWORD_CHANGE=false` 必须关掉两套机制**：`uses_default_password`、`enforce_password_change`、`get_current_user` 的令牌检查都按开关门控。
5. **`test_chain_e2e` 的通讯中断用例**：3 小时前的旧数据现被识别为补传、不置设备在线——按 donor 原文显式声明 `backfill=false`。
6. **`test_migrations_form_one_linear_chain`**：链尾断言更新为 010→014 五项。
7. **3 条死键词条**：donor 的 `Numeric 0` 等 3 条 I18N_PAIRS 在 1.0.13 重构后的数据分析页是死键，且 1.0.13 的测试守住其缺席——已从合并版 `frontend.html` 删掉（其余 24 条保留）。

## 验证（SQLite，2026-11-17）

- `python -m compileall`：`app/` 通过；前端 JS `node --check` 通过。
- `tests/test_maintenance_windows.py` + `test_backfill.py` + `test_default_password_change.py` + `test_edge_forwarder.py`：**40 通过，0 失败**（含 `test_changing_the_password_unlocks_everything`、`test_refresh_keeps_the_flag_until_password_changed`）。
- `tests/test_password_force_change.py` + `test_migrations_fresh_db.py` + `test_frontend_gating.py` + `test_frontend_i18n.py`：**43 通过，0 失败**。
- `tests/test_chain_e2e.py` + `test_functional_regressions.py` + `test_merge_integration.py` + `test_security_hardening.py` + `test_data_chain.py` + `test_quality_alarm_1013.py`：**153 通过，0 失败**（其中 9 项曾因本机测试 venv 缺 `pandas`/`openpyxl` 报错，装上后通过；非合并问题）。
- `tests/test_merge_integration.py` + `test_first_login_credentials.py` + `test_no_console_window.py` + `test_desktop_window.py`：**35 通过，0 失败**。
- **强制改密全流程临时验证**（直接读 JWT 声明，跑完已删除）：默认口令登录 → `must_change_password=true` 且令牌带 `pwd_default=true`；`/devices` 403 小写；`/auth/me` 放行且标志为真；refresh 后两处标记仍在；改密后新令牌无 `pwd_default`、`must_change_password=false`、`/devices` 200、`/auth/me` 标志为假、数据库列已清零；开关关闭时两处标记都不打、`devices` 直接 200。**2 通过，0 失败**。
- 未跑全套测试（1.0.13 称 863 通过；fix-3 称 626 通过）。`tools/e2e_smoke.py` 已按 §9 更新但未对真实后端执行（需一次性测试实例）。
- 排除检查：合并树不含 `aims_data/`、不含 `__pycache__`、不含真实密钥 `.env`（`.env.example` 仅含 `INGEST_LIVE_WINDOW_MINUTES=15` 占位）。

## 已知事项

- `assets/aims-logo.png`：1.0.13 的新版（1,270,981 字节）因 MCP 拒绝显示大文件、下载链接令牌被脱敏，未能取到；合并包暂用 1.0.8 的旧版（325,872 字节）占位。发布前需用浏览器从仓库下载 1.0.13 的 logo 替换。
- 维护窗口 e2e 检查里"建窗口后立即推一条当前时间的读数"：几毫秒时钟偏差理论上可能让读数落在窗口开始之前；donor 与本机 pytest 均通过，列为已知抖动风险。
- 本合并版未推送 GitHub、未创建 Release；发布是用户确认后的另一步。

## 1.0.14 合并版 bugfix（本包，版本号不变）

本包在合并版基础上修了 18 个真实 BUG（详见仓库外报告 `AIMS-1_0_14-BUGFIX-REPORT.md`，
回归测试 `tests/test_bugfix_1_0_14.py`，6 项）：

- 强制改密：改密后旧令牌不再拦业务接口（两处门禁改按新鲜判定）；`/auth/me`、
  `PATCH /me` 只报新鲜判定；`PATCH /auth/me` 不再被放行。
- 维护窗口：`suppressed_breaches` 按读数去重（全局 + 设备规则不再翻倍）；窗口右端
  改半开（`now == ends_at` 即失效）；旧接口与新接口同约束（reason 必填、最长 7 天）；
  已取消的预约窗口不再出现在默认列表；`load_windows` 按 `min(ends_at, ended_at)`
  预筛、含设备为空的窗口、按 `starts_at, id` 排序；窗口内静默不再把网关/设备打 offline。
- 补传：`edge_forwarder` 旧批次显式发 `backfill=true`；`flush(max_batches)` 按尝试
  次数算；单条/批量/采集事件的 realtime 按读数新鲜程度定（15 分钟窗口）。
- 前端：`aiJump` 重定义删除（AI 中心 ↗ 跳转恢复）；登出/过期藏改密弹窗并清口令框；
  启动先刷新再取 `/auth/me`；改密成功不再被随后的 `/me` 失败拖成"失败"；
  上传路径 403 也弹改密窗。
- 其他：008 降级 `drop_index` 加存在保护；保留期启动时跑一次；`build_x64.ps1`
  测试失败即停；`e2e_smoke` 新实例标志记为显式检查；托盘测试版本号改从 `APP_VERSION` 取。

未修（见 BUGFIX-REPORT）：`assets/aims-logo.png` 仍是 1.0.8 旧版（1.0.13 新版 1.27MB
在 MCP/CLI 路径下取不到字节）；分析文件导入未全量走质量管线（只修了计数丢弃部分）；
CI 未恢复完整安装包构建；`system.py` 管理员建账号即强制改密是既定安全设计，未改。
