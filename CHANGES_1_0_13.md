# AIMS 1.0.13 变更记录

- 基线：已发布 **1.0.12**（`~/workspace/work-aims-1012/aims-backend-1.0.12`）。
- 版本：`APP_VERSION = "1.0.13"`（`app/deploy/__init__.py`）；安装器 `installer/AIMS.iss` 与 `installer/AIMS-Backend.iss` 同步升到 1.0.13。
- 来源：评审清单 6 点（报告 `~/workspace/work-aims-i18n-fix2/REPORT-I18N-FIX2-AND-REVIEW.md` §6–§7），以 1.0.12 为底分 P0–P3 四批做；-2 平行包（1.0.0 旧底）不整包用，只采纳其中 1 处小项（见 P0 §4——实测已在 1.0.12 里，零增量）。
- 迁移链：010 → 011 → 012 → 013（单链无分叉，`alembic heads` 单 head）。
- 未推、未打 tag、未建 Release；做完等 T 核对再定发版。

## P0 — 安全先行（评审清单 ① 的剩余项）

### 1. 操作级权限接线

新增权限码（`app/db/init_db.py` 的 `_seed_permissions`，已授的不回收）：

| 权限码 | 含义 | 默认授予 |
|---|---|---|
| `alarm.rule.write` | 新建/改报警限值 | admin 角色 |
| `calibration.write` | 写标定参数（标定类工单的创建与完成；标定记录的 POST/PATCH/DELETE，合并时由 P2 端点接线） | maintainer、admin |
| `data.delete` | 删除测量数据 | admin |
| `audit.export` | 导出审计日志 | admin（审计角色由管理员自建后授此码） |

新增内置角色（`_seed_roles`）：`operator`（只读 + `alarm.ack`）、`maintainer`（标定写 + 确认/解决报警）。`admin` 角色恒为全部权限（已有逻辑，新码自动进入）。`auditor` 不内置：它是自定义角色的惯用名（旧测试用它当例子），管理员需要审计角色时自行建角色、再授 `audit.export`。

接线（`require_permission`，未登录 401、无权限 403）：

- `app/api/v1/alarms.py`：`POST /alarms/rules` → `alarm.rule.write`；`POST /alarms/{id}/acknowledge` → `alarm.ack`；`POST /alarms/{id}/resolve` → `alarm.close`。手动建报警（`POST /alarms`）与 AI 诊断入口未动（仍只要求登录）。
- `app/api/v1/maintenance.py`：标定类工单的创建（`POST /work-orders`，`order_type == "calibration"`）与完成（`POST /work-orders/{id}/complete`）须 `calibration.write`；维修/检查/更换类工单仍只要求登录。批量导入工单未按类型逐行鉴权（已知缺口，见下）。
- `app/api/v1/measurements.py`：新增 `DELETE /measurements/imports/{import_id}`（204），删一个导入批次及其全部测量行，只删这批；须 `data.delete`。**1.0.12 里 measurements.py 没有任何删除端点**，这是补上的唯一删数据入口。云同步来的批次也能删（删本地已入库的行，下次同步可能重新导进来）。
- `app/api/v1/calibration.py`（P2 端点，合并时接线）：POST/PATCH/DELETE 须 `calibration.write`；GET 列表/详情/到期/趋势只要求登录。

已有 7 处接线（全在 `app/api/v1/industrial.py`）未动。

### 2. 审计保留期可配 + 导出

- `app/services/retention.py` **无须改**：保留天数本来就走 `system_settings` 的 `audit_log_retention_days`，默认 730 天。补的是缺口：演示种子里加上该键（730 天），这样它会出现在系统设置列表里，可用 `PUT /system/settings/{key}` 改。
- 新增 `GET /system/audit/export`（`app/api/v1/system.py`）：`audit.export` 权限；`format=json|csv`，`start`/`end` 时间范围、`action`、`user_id` 过滤；JSON 带 `retention_days`（当前保留期）与 `exported_at`；CSV 带 `Content-Disposition: attachment`。
- **没有给审计加改/删 API**；审计记录仍只能读与导出，到期由保留任务清理。
- 管理界面说明保留期：系统设置 → 审计日志页签顶部显示当前保留天数与“不可修改、不可删除，只能导出”，并放导出 JSON/CSV 按钮。

### 3. IEC 62443 分区（只写文档，不写代码）

`docs/部署说明.md` 新增 §13“网络分区建议”：管理网/控制网/办公网三区划分、防火墙端口清单（8000 仅管理网内运维终端、55432 仅本机、网关只许向 AIMS 单向推送）、网关单向推送、对外联网最小开放原则。文档里如实写明：网关断线缓存待补传取决于网关本身是否支持 store-and-forward（AIMS 不替网关缓存）；AIMS 唯一的出向连接是运维手工点的连通性探针。

### 4. -2 唯一采用项（e2e_smoke 临时口令环境变量化）

**已在 1.0.12 里，无须合**：`tools/e2e_smoke.py:17` 已是 `TMP_P = os.environ.get('AIMS_E2E_TMP_PASS', 'E2e-Tmp-Pass!2026')`，与 -2 包逐字相同；“改密步骤默认跳过”的部分不合（1.0.12 的首次登录强制改密仍在冒烟里跑）。`tests/test_audit_export_1013.py` 里的静态测试把这两点锁定为回归守卫。

### 5. 前端（P0 部分）

- 新增角色判断 helper（`aimsHasRole` / `aimsCanAck` / `aimsCanResolve` / `aimsCanCalibrate` / `aimsCanRuleWrite` / `aimsCanDeleteData`），依据是 `/auth/me` 返回的已有角色列表与超管标志；只决定按钮显不显示，真正放行仍由服务端决定。
- 报警列表：确认按钮须 `alarm.ack`，解决按钮须 `alarm.close`，无权限不显示。
- 报警规则页：新增“新建规则”按钮 + 内联表单（设备 ID、组分、上下限、等级），仅管理员/超管可见——1.0.12 的规则页只有只读表格，没有新建入口。
- AI 认证页“创建工单”（标定工单）：仅维护员/管理员/超管可见。
- 数据导入记录：每行加“删除”按钮（仅管理员/超管可见），调新增的删除端点。
- 系统设置 → 审计日志：保留期说明 + 导出 JSON/CSV 按钮。
- 浅色苹果风未变；未加小字注释。

## P1 — 质量标记 + 报警抑制（评审 ②③ 的核心）

### 1. 质量标记扩展

- `app/services/data_quality.py`：`good/uncertain/bad` 扩展为含 `calibrating`（标定中）、`maintenance`（维护中）、`comm_lost`（通讯中断）。`QUALITY_CODES` 同步扩展；`ComponentAssessor` 接受网关/设备明确上报的这三个质量码；`QualityReport.summary()` 返回六个键。
- 设备标定/维护状态联动（`device_quality_override`）：**只认 `Device.status == "calibrating" / "maintenance"`**（操作员/检修流程在设备页显式置位，自由字符串字段，无新增表或字段）。判定来源写在代码注释里。
  - 刻意不用「有未结案维护工单」作判定：报警自动建的工单（process 报警 -> repair、comm/data_quality 报警 -> inspection，status=open）会让任何报过警的设备永远被当作维护中，形成「报过一次警就再也不报警」的反馈回路。
  - `comm_lost` 不从 `device.status == "offline"` 推导：设备默认状态就是 offline，这样推导会把所有新设备读数都标 `comm_lost`；只认网关/设备明确上报的质量码。
  - 数值本身不可信时仍是 `bad`（劣化顺序 bad > comm_lost > calibrating/maintenance > uncertain > good）。
- `app/models/measurement.py`：`quality` 列仍为 `String(20)`——`calibrating` / `maintenance` 均为 11 字符，`comm_lost` 9 字符，无需放宽列宽；001 建表无 CHECK 约束，无需放宽。只补了允许值注释。
- 非 good 读数不进报警判定与 AI 证据：
  - `app/services/data_chain.py`：阈值判定排除 `bad/calibrating/maintenance/comm_lost`。
  - `app/services/diagnosis_flow.py`：`gather_evidence` 剔除同样四种质量，返回三元组 `(values, bad_excluded, quality_excluded)`，证据里新增 `quality_excluded` 计数；工单简述里同步注明。
  - `app/api/v1/ai.py`：`_recent_values` 同样剔除（与 `diagnosis_flow` 同一证据口径）。
  - **`uncertain 保持 1.0.12 现状**：照常参与报警判定（仅在报警信息里注明存疑原因），仍是 AI 证据。本批不静默改语义，测试 `test_uncertain_reading_still_raises_alarm` 钉住。

### 2. ISA-18.2 死区 / 延时 / 抖动抑制

- `app/models/alarm.py` + `app/schemas/alarm.py`：`AlarmRule` 加 `deadband`（默认 0）、`delay_seconds`（默认 0）、`chatter_window_seconds`（默认 60）、`chatter_limit`（默认 0 = 不启用）。
- `app/services/data_chain.py`（`_evaluate_component`）：
  - **延时**：越限持续满 `delay_seconds` 才开报警；持续时间跨批次按库里历史回溯（`_breach_run_start`，往回 200 行）；限值与死区边之间的中性区读数不中断计时，回落到死区内才清零；被排除质量的读数不确认也不中断。
  - **死区（迟滞）**：仅 `deadband > 0` 的规则生效——上一次已知读数未回落到 `[low+deadband, high-deadband]`，本次越限不算新一次、不开新报警；最新一条有效读数回落到死区内，自动关闭该规则未结案报警（`resolution="自动恢复：读数回落至死区内"`）。`deadband=0` 的旧规则不走这两条，与 1.0.12 一致。
  - **抖动**：`chatter_limit > 0` 时，窗口内该规则已开报警数达到上限，后续触发被抑制，只记一条 `status="suppressed"` 的报警行（message 注明次数与窗口，不建诊断、不建工单）；同一窗口内不再重复记。
- `frontend.html`：规则页加一列「死区/延时/抖动」展示四个字段值（创建仍走 API，字段有缺省值）。
- 向后兼容：旧规则（四个字段缺省）行为与 1.0.12 一致（测试钉住：缺省立即报警、`deadband=0` 解决后再次越限立即重开）。

### 3. 报警屏蔽 + 检修窗口

- 新表（`app/models/alarm.py`，迁移 `011`）：`alarm_shelves`（id, rule_id, component_name, reason, expires_at, created_by, created_at）、`maintenance_windows`（id, device_id, component_name, starts_at, ends_at, reason, created_by, created_at）。
- `app/services/alarm_suppression.py`（新增）：屏蔽命中规则或点位、且未过期；检修窗口覆盖此刻、命中设备（与点位，若填了）。屏蔽优先于检修窗口。
- `app/services/data_chain.py`：每条规则判定前查抑制；被抑制的不新开报警，但记进 `ChainOutcome.suppressed`（计数 + 日志），入库响应里新增 `alarms_suppressed` 字段，不静默丢。
- `app/api/v1/alarms.py`：屏蔽 CRUD（`GET/POST /alarms/shelves`、`DELETE /alarms/shelves/{id}`，列表只返回未过期的——到期自动恢复即查询时过滤过期）与检修窗口 CRUD（`GET/POST /alarms/maintenance-windows`、`DELETE /alarms/maintenance-windows/{id}`）。创建时至少填 rule_id/component_name（屏蔽）或 device_id/component_name（窗口）其一，否则 422；不存在的 rule/device 报 404；窗口要求 ends_at > starts_at。未动鉴权装饰器（权限接线是 P0 的活，resolve 端点合并时接了 `alarm.close`）。

### 4. 报警统计 + 责任人补全

- `app/models/alarm.py`：`Alarm` 加 `resolved_by`（FK users）、`resolution`（处理结果文本）。
- `POST /alarms/{id}/resolve`：接受可选 `{resolution}`，写入 `resolved_by=当前登录用户`（与确认同一防伪造口径）、`resolution`；无 body 时行为不变。
- `GET /alarms/stats`（新增，`app/api/v1/alarms.py`，`dashboard.py` 未动）：最近 24h 每小时报警数（24 个整点桶，含当前小时）与最常报警点位 Top-N（全时段，参数 `limit` 默认 10，范围 1–100）。`status="suppressed"` 的抖动抑制标记行不计入统计。

### 迁移 011

新建 `migrations/versions/011_quality_alarm_suppression.py`（down_revision=010）：`alarm_rules` 加 4 列（带 server_default）、`alarms` 加 `resolved_by`/`resolution`、建 `alarm_shelves` / `maintenance_windows` 两张表。全部幂等（全新库 create_all 已建时跳过）。

## P2 — 标定流程（评审 ④）

- 新建 `app/api/v1/calibration.py`：标定 CRUD（POST `/calibration/` 201、GET 列表按设备/组分/结果过滤、时间倒序、GET 详情、PATCH、DELETE）；`GET /calibration/due`（7 天内到期，含已过期，按到期日排序，`days` 默认 7、上限 90）；`GET /calibration/{device_id}/trend`（时间升序偏差序列 + 最小二乘回归斜率 `slope_per_day`，<2 条时斜率为 null，另附首尾差与方向）。
- `app/models/device.py`：`Device` 加 `next_due`（Date，下次标定到期）；`DeviceCalibrationRecord` 加标准气字段 `gas_batch` / `gas_concentration` / `gas_expires_at` 与前后偏差 `deviation_before` / `deviation_after`（旧 `deviation` 保留兼容，趋势取 `deviation_after`、无则回落 `deviation`）。
- **过期标准气拒绝（400）而非警告**：过期标准气会使标定结果无效，警告可被忽略、会让坏数据进流程；创建与 PATCH 改过期均拒绝。
- 周期提醒：`app/services/external_scheduler.py` 加 `scan_calibration_due(db, days=7)`（纯查询 + 每台到期设备记一条 warning 系统日志；未发明新通知通道，因现有 notifications 表必须绑定 user_id，定时任务无“提醒谁”的上下文）与每日 08:00 UTC 任务；`app/main.py` lifespan 里与 retention 并排注册。
- 化验 vs 在线比对与标定联动：`app/services/lab_analysis.py` 新纯函数 `link_calibration(pairs, last_calibration)`——标定后偏差归零/显著缩小（≤ max(1.0%, 标定前均值×25%)）→ `instrument_drift`（仪表漂移）；标定后仍偏 → `process_change`（工况变化）；无标定记录或无标定后样本 → `unknown`（不猜）。`app/services/studio_data.py` 的 `lab_compare` 取最近一次标定记录（优先同组分，无则取设备最近一次）调它，返回新增 `calibration_link` 字段。
- 前端：`frontend.html` 新增标定页（导航、列表+新建表单+趋势展示+到期提醒入口），复用既有白卡片/样式/`aimsFetch`，进 `AIMS_LOCKED_PAGES`，中英文标题，无小字注释。
- 迁移 012：`migrations/versions/012_calibration_flow.py`（down_revision=011），幂等加列。

## P3 — AI 追溯 + 交付（评审 ⑤⑥）

### 1. AI 诊断可追溯补全

- `app/models/ai.py`：`AIDiagnosis` 加 `model_version`、`rule_pack_version`（字符串快照列，允许空以兼容旧行；**不加外键**，避免 PG/SQLite 迁移差异）。
- `app/services/diagnosis_flow.py`：新增 `get_current_model_version(db)` / `get_rule_pack_version()`；`build_draft` 写诊断时把当时版本快照进草稿顶层与 `evidence`，`persist` 落库到两列，`work_order_brief` 的工单摘要也带版本行。
  - 模型版本来源：`ai_model_versions` 最新行（id 最大）的 `version`；表里没有“诊断专用 model_key”的约定，取最新行——若之后多种模型共用此表，应按 task/model_key 过滤后再取最新。无行时写 `"unknown"`。
  - 规则包版本来源：`cores/ai/diagnosis_rules.json` 顶层 `"version"`（当前为 `"1.0"`）；文件缺失/损坏/无 version 字段时写 `"unknown"`，不拖垮诊断。
- `app/schemas/ai.py` / `app/api/v1/ai.py`：`DiagnosisResult` 与 `DiagnosisOut` 加 `model_version` / `rule_pack_version`；`DiagnosisResult` 另加 `evidence`（诊断依据快照），前端据此展示版本与证据。
- 迁移 013：`migrations/versions/013_ai_traceability.py`（down_revision=012），幂等补列。
- `frontend.html`：诊断结果（`runDiagnosis`）加一行“模型版本 / 规则包版本”与一行“诊断依据：规则 / 有效读数 / 已剔除 bad 读数”，正常字号，不用小字注释样式。
- 注意：`DiagnosisResult.model_version` 会触发 Pydantic `model_` 保护命名空间警告（与既有的 `model_name` / `model_id` 同款警告一致，仅警告，不影响运行）。

### 2. SOP 执行前审批门（待定——未做）

**未写任何审批代码。** 评审未明说、反馈闭环缺这块（SOP 草稿只有“未经批准、执行前必须由具备资质的人员审核”的免责声明，见 `app/services/ai_generate.py:111`），是否加这道门（会增加操作步骤）**需 T 定**，定了再做。

### 3. TimescaleDB（只验证、不新写降采样）

- 读过 `app/deploy/schema.py:172-210`（`ensure_postgres_extras`）：有 TimescaleDB 扩展时 `create_hypertable('measurements','time')`，无则建 BRIN 索引兜底；连续聚合/降采样仍为 0（不新增）。
- 验证：SQLite 引擎下报告全 False、不建超表、不建 BRIN——兜底逻辑未被破坏。
- **未验证**：沙箱无 PG，PG 16 + TimescaleDB + pgvector 全量测试必须在真环境做。

### 4. 协议仿真器（已做）

- 新增 `tools/modbus_simulator.py`（只用 Python 标准库 socket，**无新依赖**）：Modbus TCP 服务，响应功能码 03（读保持寄存器）；寄存器值可配（`--registers` / `--registers-file`，40001 对应协议地址 0），可随时间漂移（`--drift 40001:振幅:周期秒`）；非法功能码回异常 0x01、越界地址回 0x02、非法数量回 0x03。
- `--ingest` 模式：把仿真读数以网关 ingest 格式 POST 到本地 AIMS `/communication/ingest`（`--gateway` / `--map` / `--interval`；鉴权走 `--token` 或 `--username` + `--password` 登录换 token；`--once` 只推一次）。用法见文件头注释。
- 范围说明：先只做 Modbus TCP 读保持寄存器；OPC UA / MQTT 后续再定。仿真器与真实网关行为对照仍需真机做。

### 5. 交付验证（不写采集代码，只留演练记录模板）

- 不写真实设备联调、72h soak、PG 备份恢复演练的代码。
- 新增 `docs/演练记录模板.md`：联调记录表（设备型号/协议/点位/连续运行时长）、72h soak 记录表（RSS/线程/句柄采样）、PG 备份→恢复→校验演练检查单。三项均注明**必须真机真设备**。

## 合并说明（四批合进一树时做的事）

- 迁移链由各批的 010→011/012/013 改为单链 010→011→012→013；`tests/test_merge_integration.py` 链尾断言改为 `[-4:] == [010, 011, 012, 013]`。
- P2 标定写端点（POST/PATCH/DELETE）按 P0 接 `calibration.write`；读端点只要求登录。
- `app/api/v1/alarms.py` 合并：P0 的权限（建规则 `alarm.rule.write`、确认 `alarm.ack`、解决 `alarm.close`）+ P1 的 `resolved_by`/`resolution`、stats、屏蔽/检修窗口端点。
- `app/services/diagnosis_flow.py` 合并：P1 的 `quality_excluded` 三元组证据口径 + P3 的版本快照（`ai_cores.match_diagnosis` 模块引用口径以 P3 为准）。
- `frontend.html` 合并：P0 的角色按钮/新建规则表单、P1 的死区列、P2 的标定页、P3 的诊断版本行；三方冲突最后一处取 P0 的新建规则表单 + P1 的 colspan=7。
- `git merge-file` 在本机静默丢了另一侧改动（已验证），改用 `diff3 -m` 逐文件合并并逐个消解冲突标记；合并后全树无 `<<<<<<<` 残留。
- 删除 `CHANGES_1_0_13_P1.md`（内容已并入本文件）。

## 测试（各批 + 合并后）

各批在独立副本上先写测试复现失败、再改代码循环到通过（复现脚本留在测试文件里）：

- P0：新增 12 项（`test_access_permissions.py` +6 权限矩阵、`test_audit_export_1013.py` +6 导出/保留期/e2e_smoke 守卫），全过；独立全量 802 通过、2 跳过、1 失败（`auditor` 内置与旧测试冲突，已改回不内置，相关 6 文件重跑 132 通过）。
- P1：新增 27 项（`test_quality_alarm_1013.py`），全过；相关旧测试 67 通过；独立全量 817 通过、2 跳过、1 失败（迁移链尾断言，推进到 011 后复核 30 通过）。
- P2：新增 20 项（`test_calibration_1013.py`），全过；相关旧测试 54 通过；独立全量 810 通过、2 跳过、1 失败（迁移链尾断言，修后 31 项全过，未再重跑全量）。
- P3：新增 13 项（`test_ai_traceability_1013.py` 6 项 + `test_modbus_simulator_1013.py` 7 项），全过；相关旧测试 181 项全过；独立全量 803 通过、2 跳过、1 失败（迁移链尾断言，改后 22 项全过，未再重跑全量）。
- 各批独立全量的唯一失败都是迁移链尾断言（旧测试把链尾钉死为 010），不是回归；报告 §5 的沙箱 `test_ai_cores_download.py` 4 项失败在各批全量里均未复现。
- 合并后全量回归：**863 通过、2 跳过、0 失败**（`pytest tests/ -q`，沙箱 venv，401.54 秒，23 个警告全是既有警告——Pydantic `model_` 命名空间、`to_pydatetime` FutureWarning、websockets 废弃警告；`test_ai_cores_download.py` 4 项本次全部通过）。基线 1.0.12 为 791 通过、2 跳过、0 失败；863 − 791 = 72，正好是四批新增测试 12+27+20+13，新增失败 0。

## 已知缺口 / 未验证（留给后续与真机）

- 批量导入工单（`POST /maintenance/work-orders/import`）未按 `order_type` 逐行鉴权：混在导入文件里的标定工单仍只要求登录。
- 审计列表（`GET /system/audit-logs`）仍是超管专属；auditor 角色能导出审计、但打不开列表页（导出端点与列表端点的门不一致）。
- 前端按钮按角色隐藏是显示层收敛：管理员在“权限设置”里改过角色权限后，以服务端判定为准（按钮可见也可能 403）。
- 设备标定/维护状态联动目前须人工在设备页把 `Device.status` 置为 `calibrating`/`maintenance`，无自动置位入口。
- SOP 执行前审批门未做，需 T 定。
- 真机验证（Windows / 真设备，至少 5 次动作）：
  1. operator / maintainer / 自建 auditor 账号逐项点一遍（改限值、确认/解决、标定工单创建与完成、删导入批次、审计导出 JSON/CSV），确认前后台一致；
  2. 接一台分析仪做标定，看标定期间读数是否被正确标记且不报警；一次真实标定全流程（标定前后偏差入库、到期提醒、漂移趋势出图）；
  3. 在波动点位上观察 24h，看死区/延时/抖动抑制后报警数是否明显下降；
  4. 一次真实检修窗口演练（建窗口 → 检修期间不新开报警 → 窗口结束恢复）；
  5. 一次化验–在线偏差事件，看 `calibration_link` 结论是否与人工判断一致；
  6. 72h soak（`tools/perf_bench.py --soak` 已有工具，未执行）；
  7. PG 备份→恢复→校验演练（脚本齐全，未在真实 PG 上演练）；
  8. 真设备联调（至少一台 Maxum 或同类分析仪 + 网关，连续跑几天不重启；仿真器与真实网关行为对照）；
  9. PostgreSQL 全量（PG 16 + TimescaleDB + pgvector；沙箱无 PG）；
  10. 1.0.12 遗留未验证项仍未验证：托盘气泡、Edge `--app #alarm` 深链、安装/卸载/升级/UAC。
- 前端标定页与诊断详情在 Windows 真机 Edge --app 下的实际点击操作未验证（沙箱只做了标记断言与 JS 语法检查）。

## 未碰的红线

- 未改回 admin/admin（仍为 admin123 + 强制改密）；锁定屏未动（仍是原地锁定屏，不跳登录页）；未合 -2 的门禁/AI 改名/测试断言；未带入 `aims_data/.dev_secret_key` 与诊断日志；未删除任何功能。
- 推送清单须排除 `.github/workflows`（应用无 workflows 权限，含了报 403）与 `aims_data/`（本地数据与密钥）。
