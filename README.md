# AIMS Backend — Industrial Analyzer Smart O&M Platform

> **Windows 离线安装版（1.0.14，基准 1.0.13 + fix-3 移植）**
>
> 本仓库现在同时是「Windows 桌面独立软件」的源码：单文件安装包、零外部依赖、
> 内置 PostgreSQL 16 + pgvector + 本地 AI 引擎、桌面托盘启动器、一键备份/恢复、
> 覆盖升级与安全卸载。
>
> | 我该看哪个文档 | 内容 |
> |---|---|
> | [docs/部署说明.md](docs/部署说明.md) | 目录布局、安装/升级/卸载、配置项、ARM64 与 TimescaleDB 的真实情况 |
> | [docs/用户手册.md](docs/用户手册.md) | 终端用户：启动、托盘、登录、备份恢复 |
> | [docs/故障排查.md](docs/故障排查.md) | 症状 → 原因 → 处理 |
> | [docs/功能对照表.md](docs/功能对照表.md) | 136 个接口逐模块对照，证明功能零删减 |
> | [docs/依赖与许可证清单.md](docs/依赖与许可证清单.md) · [LICENSES.txt](LICENSES.txt) | 组件、版本、许可证 |
> | [docs/测试报告.md](docs/测试报告.md) | 已执行的测试与证据，以及**尚未执行**的部分 |
> | [docs/模板中心说明.md](docs/模板中心说明.md) | .aimstpl 模板包、导入导出、应用机制、安全限制 |
> | [docs/计划书对照与差距分析.md](docs/计划书对照与差距分析.md) | 产品化计划书逐条对照、技术选型理由、剩余任务分解 |
>
> 快速上手（构建机）：
>
> ```powershell
> cd build; .\build_x64.ps1          # 依赖 → 内置PG → 打包 → 冒烟 → 出安装包
> .\package_release.ps1 -Installer ..\installer_output\AIMS-1.0.11-x64-Setup.exe
> ```
>
> 快速上手（目标机，无需任何开发环境）：
>
> ```
> 双击 AIMS-1.0.11-x64-Setup.exe → 桌面 AIMS 图标 → 托盘菜单
> 运维：C:\Program Files\AIMS\tools\*.ps1（备份/恢复/诊断/卸载）
> 验收：tools\Windows-Acceptance.ps1 -Setup <安装包>
> ```
>
> 安装布局：程序在 `C:\Program Files\AIMS`，数据在 `C:\ProgramData\AIMS`
> （Config / Database / Models / Logs / Uploads / Backup），升级与卸载默认都不动数据。

## 界面截图（1.0.14，中文界面）

**仪表盘** — 设备总数、在线、告警、故障、工单与状态分布。

![仪表盘](docs/screenshots/01-dashboard.png)

**报警** — 报警列表，确认/解决按权限显示（1.0.13）。

![报警](docs/screenshots/02-alarms.png)

**标定管理** — 新建标定记录、漂移趋势与标定记录表（1.0.13）。

![标定管理](docs/screenshots/03-calibration.png)

**修改密码** — 首次用默认账号登录时强制先改密码，才能用其他功能（1.0.13）。

![修改密码](docs/screenshots/04-change-password.png)

**用户管理** — 账号列表、启用/停用与超级管理员（1.0.13）。

![用户管理](docs/screenshots/05-users.png)

后端基础框架，对应前端原型 `AIMS_完整版.html`（Dashboard / Devices / Comm / Data /
Data Analysis / AI Center / Knowledge / Maintenance / Assets / Lab / System 等模块）。

## 技术栈

| 组件 | 说明 |
|---|---|
| **FastAPI** | Web 框架，自动生成 OpenAPI 文档 (`/docs`) |
| **PostgreSQL 16** | 主数据库 |
| **TimescaleDB** | `measurements` 表转换为 hypertable，用于分析仪时序数据 |
| **pgvector** | `knowledge_chunks.embedding` 向量列，支撑 AI Center 的知识库 RAG 检索 |
| **SQLAlchemy 2.0** | ORM |
| **Docker Compose** | 一键启动 db + api + adminer |

## 目录结构

```
aims-backend/
├── docker-compose.yml       # api / db(自定义镜像) / adminer 三个服务
├── Dockerfile                # FastAPI 应用镜像
├── requirements.txt
├── .env.example               # 复制为 .env 后按需修改
├── db/
│   ├── Dockerfile             # postgres:16 + TimescaleDB + pgvector
│   └── init/
│       └── 00_extensions.sql  # CREATE EXTENSION timescaledb / vector / ...
│                                （表结构由 app/models/ + migrations/ 定义，见下）
├── app/
│   ├── main.py                 # FastAPI 入口
│   ├── core/config.py          # 环境变量配置（pydantic-settings）
│   ├── db/session.py           # SQLAlchemy engine / Session / get_db 依赖
│   ├── models/                 # ORM 模型，按业务域拆分为 8 个文件，共 35 张表
│   ├── schemas/                # Pydantic 请求/响应模型
│   └── api/v1/                 # dashboard / devices / measurements / alarms / ai 路由
└── tests/                       # pytest 集成测试（对应 5 个核心 API 模块）
```

## 35 张核心业务表（按业务域）

| 业务域 | 表数 | 表名 |
|---|---|---|
| System 系统 | 7 | users, roles, user_roles, permissions, role_permissions, system_settings, audit_logs |
| Device 设备 | 6 | device_models, devices, device_components, gateways, gateway_devices, device_calibration_records |
| Measurement 测量（Timescale hypertable） | 2 | measurement_imports, measurements |
| Alarm 报警 | 2 | alarm_rules, alarms |
| Maintenance 运维 | 4 | work_orders, maintenance_records, maintenance_sop, spare_parts |
| Asset 资产 | 2 | assets, asset_documents |
| Lab 实验室比对 | 2 | lab_samples, lab_correlation_results |
| Knowledge 知识库（pgvector） | 2 | knowledge_documents, knowledge_chunks |
| AI Center | 5 | ai_diagnoses, ai_predictions, ai_health_scores, ai_chat_sessions, ai_chat_messages |
| Analysis / Dashboard | 3 | data_analysis_datasets, dashboard_snapshots, notifications |

详细字段定义见 `app/models/`（唯一权威来源，见下方"数据库迁移"一节）。

## 已实现的核心 API（对应原型页面）

对应原型的 **Dashboard / Devices / Data / AI Center / (Alarms 集成在 Comm/Dashboard 中)** 页面，
`app/api/v1/` 下实现了 5 个模块：

- `GET /api/v1/dashboard/stats` — 首页 KPI（设备总数/在线/告警数/工单数…）
- `GET /api/v1/dashboard/health-overview` — 设备健康度图表数据
- `GET|POST|PATCH|DELETE /api/v1/devices` — 设备 CRUD + 组件列表
- `GET|POST /api/v1/measurements`、`POST /api/v1/measurements/batch`、`GET /api/v1/measurements/trend`
  — 时序数据写入/查询/趋势（对应 Data / Data Analysis 页面）
- `GET|POST /api/v1/alarms`、`/acknowledge`、`/resolve`、`/rules` — 告警列表与规则
- `POST /api/v1/ai/diagnose`、`/predict`、`GET /ai/health/{id}`、`POST /ai/chat`
- AI 中心 ↔ 其他菜单联动（设备搜索 / 选型）：`GET /ai/devices/search`、`POST /ai/devices/select`、`GET /ai/devices/{id}/context`、`GET /ai/devices/facets`；`POST /ai/chat` 可带 `device_id`。详见 `CHANGES_AI_DEVICE_BINDING.md`
- AI Studio（维护 SOP/ROI 由 AI 生成、数据分析 AI 读取、知识库 AI 问答、实验室由数据分析数据驱动的比对与 AI 认证）：`POST /ai/sop/generate`、`POST /ai/roi/generate`、`POST /ai/analysis/read`、`POST /ai/knowledge/ask`、`POST /lab/analysis-compare`、`POST /lab/certify`、`GET /lab/certifications`。详见 `CHANGES_AI_STUDIO.md`
- AI 选型 ↔ AI Studio 打通：选型评分与型号推荐纳入 AI 认证结果与成本健康度；AI 中心 360 面板新增“化验认证”“ROI/维护成本健康度”两个跳转项；认证未通过/有条件通过时可一键创建工单；`GET /lab/certifications?latest=true` 改为 SQL 级查询并加了索引。详见 `CHANGES_AI_SELECTION_BINDING.md`
  — AI 诊断 / 预测 / 健康评分 / 知识问答（无 `AI_API_KEY` 时使用内置规则引擎离线运行）
- `GET|POST|PATCH /api/v1/maintenance/work-orders`、`/close`、`/records`、`/sop`、`/sop/generate`、
  `/spare-parts`、`/spare-parts/{id}/adjust-stock`
  — 工单全生命周期、维护记录、SOP 库（按设备型号+类型生成）、备件库存（对应 Maintenance 页面）
- `GET|POST|PATCH|DELETE /api/v1/assets`、`/{id}/roi`、`/by-device/{id}/roi`、`/{id}/documents`
  — 资产登记、按直线折旧法计算 ROI/净值（对应 Assets 页面 + Maintenance > ROI Analysis 页签）

启动后访问 `http://localhost:8000/docs` 查看完整 OpenAPI 交互文档。

其余业务域（Lab / Knowledge / System 等）已建表并可直接在
`app/models/` 基础上按相同模式扩展 Pydantic schema + 路由。

## 快速开始（Docker Compose）

```bash
cp .env.example .env          # 按需修改数据库密码 / AI_API_KEY 等
docker compose up -d --build  # 构建并启动 db(TimescaleDB+pgvector) / api / adminer

# 首次启动：db 容器执行 db/init/00_extensions.sql 建扩展；api 容器启动时
# AUTO_INIT_DB=true 会自动从 app/models/ 建 35 张表 + 写入演示数据
# （见 app/db/init_db.py:create_tables / _seed_if_empty）
docker compose logs -f api    # 查看 API 日志
```

- API 文档: http://localhost:8000/docs
- 健康检查: http://localhost:8000/health
- Adminer(数据库管理): http://localhost:8080 （系统: PostgreSQL，服务器: db，用户名/密码见 .env）

停止并清空数据卷：

```bash
docker compose down -v
```

## 本地开发（不使用 Docker 运行 API）

```bash
python -m venv .venv && source .venv/bin/activate
pip install -r requirements.txt

# 仍需要一个可用的 Postgres(+timescaledb+vector)，例如只启动 db 服务：
docker compose up -d db

export DATABASE_URL=postgresql+psycopg2://aims:aims_password@localhost:5432/aims
uvicorn app.main:app --reload
```

## 数据库迁移

**唯一权威来源是 `app/models/*.py`**（SQLAlchemy ORM 模型）。表结构不再有第二份手写
副本：早期 `db/init/01_schema.sql` 曾整份手抄一遍 35 张表定义，和模型各改各的，
已经出现过真实的字段遗漏（`device_components.gateway_id`/`tag_address` 在模型里存在、
SQL 文件里没有）——该文件与 `02_seed.sql`（同理重复 `_seed_if_empty()` 的种子数据）
已删除。TimescaleDB hypertable 转换、pgvector ivfflat 索引这些 ORM 建表语句表达不了的
Postgres 专属操作，改为在 `app/db/init_db.py:_ensure_postgres_extras()` 里用一小段
幂等 SQL 执行，紧跟在 `Base.metadata.create_all()` 之后。

项目已接入 `alembic`（`migrations/`，`target_metadata = Base.metadata`），用于给已有
数据库做增量变更（新增列等）：

```bash
alembic upgrade head                              # 应用尚未执行的迁移
alembic revision --autogenerate -m "describe change"  # 改动 app/models/ 后生成新迁移
alembic upgrade head
```

- 配置：`alembic.ini` + `migrations/env.py`
- 从零启动（新数据库、无历史数据）不需要手动跑 alembic：`AUTO_INIT_DB=true`
  时 `create_tables()` 已用 `Base.metadata.create_all()` 建好全部表，
  `migrations/versions/001_initial_schema.py` 起点也正是这份 metadata。
  alembic 主要用于**已有数据、需要增量升级列/索引**的场景。

## 测试

测试为集成测试，需要一个可用的 Postgres 测试库（含 `vector` 扩展；不需要
`timescaledb`，测试通过 `Base.metadata.create_all` 建普通表即可）：

```bash
docker compose up -d db
export TEST_DATABASE_URL=postgresql+psycopg2://aims:aims_password@localhost:5432/aims
pip install -r requirements.txt
pytest -v
```

测试覆盖 Dashboard / Devices / Measurements / Alarms / AI Center / Maintenance / Assets
七个模块的主要路径和边界情况（404、重复编码冲突、库存不足、ROI 折旧计算等）。

## 环境变量说明（.env）

| 变量 | 说明 |
|---|---|
| `DATABASE_URL` | SQLAlchemy 连接串，Docker Compose 中自动指向 `db` 服务 |
| `SECRET_KEY` | JWT 签名密钥。**生产必填**（≥32 位随机值，`python -m app.cli gen-secret`）；开发/独立 EXE 可留空，自动生成并保存在数据库同目录的 `.dev_secret_key` |
| `ALLOW_DEV_ADMIN` / `DEV_ADMIN_USERNAME` / `DEV_ADMIN_PASSWORD` | 开发/桌面环境空库时自动创建的默认管理员（默认 `admin` / `admin123`；`ALLOW_DEV_ADMIN=false` 可关闭）。已有数据库不会被改动账号（旧版 admin/admin 的老库照常能登录），要改成 admin/admin123 可用 `python -m app.cli reset-password admin`。生产环境一律禁止，强制开启会拒绝启动 |
| `BOOTSTRAP_ADMIN_USERNAME` / `_PASSWORD` | 空库首次启动时注入的管理员（须满足密码策略），优先于开发管理员 |
| `AI_PROVIDER` / `AI_API_KEY` / `AI_API_BASE` / `AI_CHAT_MODEL` | AI Center 对接的 LLM（OpenAI 兼容接口），留空则以内置规则引擎离线运行 |
| `AI_EMBEDDING_DIM` | 需与 `knowledge_chunks.embedding` 的 `vector(N)` 维度一致 |
| `CORS_ORIGINS` | 前端域名，逗号分隔 |

## 管理员密码设置

首次安装建管理员、已有账号改密码、忘了密码，都走下面这几条路。密码策略见本节末尾。

### 首次安装：setup 向导

```bash
AIMS-Backend.exe setup            # 打包好的 EXE
python run_standalone.py setup    # 源码部署
```

一步完成密钥 + HTTPS 证书 + 首个管理员。密码交互输入、不回显，须满足密码策略；连续 3 次不合格会退出（其他配置已保存，再运行一次即可）。

### 已安装：管理员命令行（在服务器本机上用，不经过网络接口）

```bash
AIMS-Backend.exe list                        # 查看账号（superuser / active / DISABLED）
AIMS-Backend.exe create-admin <用户名>        # 新建管理员（交互输密码）
AIMS-Backend.exe reset-password <用户名>      # 重置密码 + 重新启用 + 让所有旧会话失效
AIMS-Backend.exe activate <用户名>            # 仅重新启用
```

源码部署对应 `python scripts/manage_users.py <子命令> <用户名>`，
或 `python -m app.cli create-admin --username <用户名>`（另有 `reset-password` / `unlock` 清除登录失败锁定）。

### EXE 下跑命令行之前：先开调试控制台

EXE 是按无控制台（GUI 子系统）打包的，直接在 cmd 里跑上面的命令看不到输出、也等不到密码输入。
先在同一个 cmd 窗口里执行，再跑命令（新开窗口要重设）：

```bash
set AIMS_DEBUG_CONSOLE=1
AIMS-Backend.exe list
```

注意：该模式下密码输入关不掉回显，输密码时会显示在屏幕上。
不想让密码出现在屏幕上，用环境变量传密码（不要把密码写在命令行参数里，会进 shell 历史和进程列表）：

```bash
set AIMS_ADMIN_PW=<新密码>
AIMS-Backend.exe reset-password admin --password-env AIMS_ADMIN_PW
```

### 密码策略（`app/core/security.py: validate_password_strength`）

- 至少 12 位，最多 72 字节（bcrypt 上限，超了直接拒绝，不会静默截断）。
- 不能包含用户名（用户名 ≥ 3 位时）。
- 至少 6 个不同字符（太重复会被拒）。
- 大写字母 / 小写字母 / 数字 / 符号，四类里至少混 3 类。
- 不能是常见密码。

### 其他方式

- 空库首次启动注入管理员：环境变量 `BOOTSTRAP_ADMIN_USERNAME` / `BOOTSTRAP_ADMIN_PASSWORD`（须满足密码策略），优先于开发管理员。
- 开发环境空库自动创建的开发管理员：`ALLOW_DEV_ADMIN` / `DEV_ADMIN_USERNAME` / `DEV_ADMIN_PASSWORD`（默认 `admin` / `admin123`），生产环境禁止，强制开启会拒绝启动。
- 登录状态下改密码：`POST /api/v1/auth/change-password`。


## 采集可靠性：断线补传、维护窗口、首次改密（1.0.14 新增，fix-3 §9 移植）

### 断线补传（存储-转发）
工业现场网络会断。**采集端**用 `tools/edge_forwarder.py`（纯标准库，可直接放到网关电脑上）：读数先落盘到本地
SQLite 队列，再按时间顺序分批推给 `POST /api/v1/communication/ingest`；断网、服务重启、5xx 都不丢，
恢复后自动补传；限流（429）遵守 `Retry-After`；令牌过期自动重登；403/404（账号被要求改密码、`gateway_code`
填错）这类配置问题只报错、不丢数据；真正被服务端 4xx 拒收的"毒数据"会被二分隔离进死信表，不堵住后面的队列。

**服务端**：按 (点位, 时间) 去重，所以重发是幂等的。一批读数里最新一条也早于 `INGEST_LIVE_WINDOW_MINUTES`
（默认 15 分钟，或请求里 `backfill=true`）就按补传处理：不做"时间戳过旧"判断（断网超过 24 小时的数据照样可信）、
**不会因为收到旧数据就关闭通讯中断报警、也不会把离线设备置为在线**；补传期间的越限读数照常报警，报警时间取
读数自己的时间，信息里注明"补传/历史数据"。每次推送在 `gateway_ingest_log` 留一行（保留 30 天），
`GET /api/v1/communication/sync-status` 与界面「通讯管理 → 补传 / 同步状态」显示每个网关补传了多少、数据滞后多久——
滞后持续增大说明采集端还有数据没补上来。行为变化：自动识别为补传的批次不再把设备置为在线（旧数据不能证明设备
"现在"在线）；`tests/test_chain_e2e.py` 里模拟"设备曾在线、之后沉默"的用例已改为显式声明 `backfill=false`。

### 维护窗口（报警屏蔽）
分析仪标定 / 维护期间读数本来就不准。`POST /api/v1/maintenance/windows`（界面：维护管理 → 维护窗口）登记一个窗口：
**必须写原因、必须有到期时间（最长 7 天）**，可限定到某个组分，可预约，可提前结束，创建/结束都写审计。窗口内之后入库的读数
质量记为 `maintenance`：不触发工艺报警、不触发数据质量报警、不进入诊断/预测/健康评分/异常模型/LLM 上下文，
也不污染尖峰/冻结判断的基线；窗口内通讯中断扫描也不开报警。被压制的越限次数记在窗口上（屏蔽了什么可追溯）。
设备自己上报 `quality=calibration|maintenance` 也按维护处理（服务端记为 `calibrating` / `maintenance` 两个细标签，
处理相同：不报警、不进 AI 证据）。窗口不回溯已入库的数据。

1.0.14 的 `maintenance_windows` 表是 1.0.13 与 fix-3 的并集：1.0.13 已有该表（011 迁移，`starts_at` / `ends_at`），
1.0.14 用 014 迁移补上 fix-3 才有的 `kind` / `ended_at` / `suppressed_breaches` / `work_order_id` 四列，
并新建 `gateway_ingest_log` 表；两边接口共用同一张表，不会重复建表。

### 首次登录必须改密码（两套机制并存）
开发/桌面环境空库自动创建的默认账号是 `admin / admin123`（1.0.13 的默认值，fix-3 的 `admin / admin` 未采用；
但老库里遗留的 `admin/admin` 账号同样会被强制改密）。用默认口令登录时**两处标记同时打上**：令牌带 `pwd_default`
标记（fix-3 方案），数据库 `users.must_change_password` 列也为真（1.0.13 方案）；两者都表示"在用默认口令"。
除改密码相关接口（`/auth/me`、`/auth/change-password`、`/auth/logout`、`/auth/refresh`、`/auth/login`、
`/auth/ui-state`）外所有接口返回 403 `password_change_required`（统一用 1.0.13 的小写错误码）；
前端弹出不可关闭的改密码窗口，改完才进入系统。改完密码后两处标记同时清掉（新口令的哈希不再是默认口令，
新令牌不再带 `pwd_default`），其他接口恢复正常。`DEV_ADMIN_FORCE_PASSWORD_CHANGE=false` 时两套机制同时关闭。
所有人也可在「系统设置 → 登录」页的"修改密码"里自助修改。生产环境不创建默认账号。

## 后续可扩展方向

1. 补充 Lab / Knowledge / System 模块的 REST API（表结构已就绪，Maintenance / Assets 已完成）。
2. 接入真实鉴权（JWT + `users`/`roles`/`permissions` 表，`passlib`/`python-jose` 已在依赖中）。
3. 知识库文档解析 + 分块 + Embedding 写入 `knowledge_chunks`，实现真正的 RAG 问答。
4. `ai_predictions` 目前为线性基线模型，可替换为真实时序预测模型。
5. 引入 Alembic 做结构化数据库迁移，替代当前的一次性 init SQL。
6. Work Order 目前需要手动创建；可加一个后台任务，在 `alarms` 触发 critical 告警时自动生成工单。

---

## 独立 EXE 模式（Windows 一键运行，无需 Docker / Postgres）

已完善数据库初始化逻辑，默认支持 **SQLite 单文件数据库**，可用 PyInstaller 打包成独立可执行文件。

### 已完善内容

1. **数据库自动初始化**（`app/db/init_db.py`）
   - 启动时自动 `CREATE TABLE`（35 张表）
   - 空库时（开发环境）自动创建开发管理员 admin / admin123；演示设备数据需设置 `SEED_DEMO_DATA=true`
2. **双数据库支持**
   - 默认：`sqlite:///./aims_data/aims.db`（适合 EXE / 本地开发）
   - 生产：继续使用 PostgreSQL + TimescaleDB + pgvector（Docker Compose）
3. **知识库向量列兼容**
   - PostgreSQL → `pgvector.Vector`
   - SQLite → JSON 数组存储 embedding（功能降级，不影响其它 API）
4. **打包脚本**
   - `build_exe.spec` + `build_exe.bat`（Windows 一键生成 `AIMS-Backend.exe`）
   - 入口：`run_standalone.py`

### 在 Windows 上打包 EXE

```bat
# 1. 进入项目目录
cd aims-backend

# 2. 双击运行（或命令行）
build_exe.bat
```

完成后输出：

```
dist\AIMS-Backend.exe
```

### 运行 EXE

1. 双击 `AIMS-Backend.exe`
2. 控制台会显示地址，并自动打开浏览器：`http://127.0.0.1:8000/docs`
3. 数据库文件自动创建在 EXE 同目录：`aims_data\aims.db`
4. 开发管理员：`admin` / `admin123`（仅非生产环境；生产请用 `python -m app.cli create-admin`）
5. 停止：关闭控制台窗口或 `Ctrl+C`

### 从源码以 SQLite 模式运行（开发调试）

```bash
# 不需要 Docker
export DATABASE_URL=sqlite:///./aims_data/aims.db
export AUTO_INIT_DB=true
python run_standalone.py
# 或
uvicorn app.main:app --host 0.0.0.0 --port 8000
```

### 注意

- EXE 模式使用 SQLite，**不支持** Timescale hypertable 与 pgvector 近似搜索；适合演示、离线部署、单机使用。
- 若需要完整时序分析 + 向量 RAG，请继续使用 Docker Compose 的 PostgreSQL 方案。
- 打包请在 **Windows** 机器上执行 `build_exe.bat`（跨平台交叉编译不推荐）。

---

## v0.3 继续完善内容

### 新增 API 模块

| 模块 | 前缀 | 说明 |
|------|------|------|
| **Auth** | `/api/v1/auth` | `POST /login`、`POST /refresh`、`POST /logout`、`POST /change-password`、`GET /me`（JWT；开发环境默认 admin/admin123） |
| **System** | `/api/v1/system` | 用户 CRUD、角色列表、系统设置、审计日志 |
| **Lab** | `/api/v1/lab` | 实验室样品、线性回归比对 `POST /correlations/compute` |
| **Knowledge** | `/api/v1/knowledge` | 文档/分块 CRUD、关键词检索 `/search` |

### 其它改进

- JWT 鉴权依赖（`get_current_user` / `get_current_superuser`），System 写操作需登录
- 演示种子数据扩充：备件、资产、工单、知识库文档、Lab 样品、系统设置
- 独立模式启动后默认打开 **`/ui`**（内置前端原型 HTML）
- EXE 打包时自动把 `AIMS_*.html` 打进包内
- Dashboard 今日告警统计改为 SQLite 兼容写法
- 测试 conftest 默认支持内存 SQLite，无需 Postgres 即可跑测试

### 快速验证（源码）

```bash
python run_standalone.py
# 浏览器打开 http://127.0.0.1:8000/ui
# API 文档 http://127.0.0.1:8000/docs
# 登录: POST /api/v1/auth/login  {"username":"admin","password":"admin123"}
```

---

## v0.4 全部完善

### 1. 前端对接后端
- `AIMS_完整版.html` 已注入 **API Bridge**（`aimsFetch`）
- 默认 API：`http://127.0.0.1:8000/api/v1`
- 已对接：设备列表、Dashboard 统计、资产、登录、诊断/预测/健康、AI 对话、知识库检索、RAG、Lab 比对
- 后端不可用时自动回退本地演示数据

### 2. Alembic 数据库迁移
```bash
# 使用当前 DATABASE_URL
alembic upgrade head

# 生成新迁移（改模型后）
alembic revision --autogenerate -m "describe change"
alembic upgrade head
```
- 配置：`alembic.ini` + `migrations/env.py`
- 初始版本：`migrations/versions/001_initial_schema.py`（35 张表）

### 3. Critical 告警自动生成工单
- `POST /api/v1/alarms` 当 `severity=critical` 时，自动创建 `priority=urgent` 的工单
- 逻辑：`app/services/alarms_hooks.py`（同 alarm 已有 open 工单则不重复）

### 4. 知识库 Embedding + RAG
- `app/services/rag.py`：词袋余弦相似度（离线）+ 可选 OpenAI embedding
- `POST /api/v1/ai/chat` 支持 `"use_rag": true`
- `POST /api/v1/knowledge/chunks` 在配置了 `AI_API_KEY` 时自动写 embedding
- `GET /api/v1/knowledge/search` 混合检索（关键词 + 向量）

### 推荐验证流程
```bash
python run_standalone.py
# 打开 http://127.0.0.1:8000/ui
# 系统页登录（开发环境默认 admin / admin123）
# Knowledge 搜索 Methane → 应返回种子文档
# AI Chat 勾选/调用 use_rag 提问
# POST critical 告警 → 检查 Maintenance 工单
```

---

## Windows 打包 EXE（推荐步骤）

> 若以前打包失败，请按下面 **干净重装** 做一遍。

### 环境要求
- Windows 10/11
- **Python 3.10 或 3.11**（不推荐 3.12+）
- 安装时勾选 **Add Python to PATH**
- 项目放在简单路径，例如 `C:\aims-backend`（避免桌面/中文路径）

### 推荐：目录模式（最稳）

```bat
build_exe.bat
```

成功后运行：

```
dist\AIMS-Backend\AIMS-Backend.exe
```

### 备选：单文件模式

```bat
build_onefile.bat
```

成功后运行：

```
dist\AIMS-Backend.exe
```

### 若仍然失败
1. 把黑色窗口里的 **红色报错全文** 复制保存  
2. 确认 `python --version` 为 3.10.x / 3.11.x  
3. 关闭杀毒软件后再打包  
4. 删除 `.venv`、`build`、`dist` 后重试  

EXE 仅使用 SQLite，不依赖 Docker / PostgreSQL。


---

## 桌面版与安装包（0.5.4）

- 双击 `AIMS-Backend.exe` 打开的是系统自带的 Edge --app 窗口（无地址栏、像桌面软件），不再用内嵌窗口；关窗口应用仍在托盘后台运行，托盘菜单选“退出程序”才真正退出。控制台窗口仍会保留，用来显示启动报错和日志。
- 机器上没有 Edge/Chrome 时退回系统默认浏览器；`AIMS_OPEN_BROWSER=0` 则什么都不打开、只跑服务。
- 运行 `build_installer.bat` 打 Windows 安装包：先调用 `build_exe.bat`，再用 Inno Setup 6（<https://jrsoftware.org/isdl.php>，或 `choco install innosetup`）编译 `installer\AIMS-Backend.iss`，产出 `installer_output\AIMS-Backend-Setup.exe`。按电脑安装（所有用户可用）：需要管理员权限，默认装到 `C:\Program Files\AIMS Backend`；数据目录 `aims_data`、`data`、`cores\models` 在安装目录内，安装包已授予普通用户读写权限，卸载时不会被删除。同一台电脑上的所有 Windows 用户共用这份数据。
- 重复双击不会再起第二个服务：检测到本机端口上已有 AIMS 在运行时，只会再开一个窗口连到它；端口被其他程序占用时会立刻报错并保持控制台打开（改 `.env` 里的 `PORT` 即可）。
- 程序图标取自 `assets/aims-logo.png`：`assets/aims.ico` 用于 EXE、快捷方式和安装包。换图标时替换 `assets/aims.ico` 即可。
- 数据安全：启动时自动备份数据库到 `aims_data\backups\`（12 小时内最多一份，保留最近 7 份，`AIMS_BACKUP_KEEP=0` 关闭）；日志同时写入 `aims_data\logs\aims.log`（2MB × 3 轮转，`AIMS_LOG_FILE=0` 关闭）。恢复备份：先关闭程序，再在安装目录里运行 `AIMS-Backend.exe backups`（列出备份）和 `AIMS-Backend.exe restore`（恢复最新一份；`restore aims-时间戳.db` 恢复指定的一份）。恢复前会校验备份并把当前数据库另存为 `backups\pre-restore-时间戳.db`；程序还在运行时会拒绝恢复。
- 默认构建是轻量版（不含 AI 栈）；完整版请先 `set AIMS_BUILD_AI=1` 再构建。

## 数据分析开源 CORES（EXE 构建时自动下载）

构建脚本会自动下载并打包以下开源核心：

| 核心 | 用途 | 协议 |
|------|------|------|
| SheetJS (xlsx) | 解析 Excel 导入 | Apache-2.0 |
| Chart.js | 曲线/趋势图 | MIT |
| chartjs-adapter-date-fns | 时间轴 | MIT |

- 下载脚本：`scripts/download_cores.py`
- 清单：`cores/manifest.json`
- 本地目录：`cores/vendor/`
- 运行时访问：`http://127.0.0.1:8000/cores/...`
- API：`GET /api/v1/analysis/cores-info`

手动下载：

```bat
python scripts\download_cores.py
```


### 人工智能开源 CORES

| 核心 | 文件 | 用途 |
|------|------|------|
| Diagnosis Rule Pack | `cores/ai/diagnosis_rules.json` | 离线故障诊断规则 |
| Health Score Weights | `cores/ai/health_weights.json` | 健康评分扣分权重 |
| RAG Prompt Pack | `cores/ai/rag_prompts.json` | 对话/RAG 系统提示词 |
| Prediction Baseline | `cores/ai/prediction_baseline.json` | 线性外推预测配置 |

构建时由 `scripts/download_cores.py` 复制到 `cores/vendor/ai/` 并打进 EXE。

- API: `GET /api/v1/ai/cores-info`
- 诊断接口自动匹配规则包；配置 `AI_API_KEY` 时可再经 LLM 润色


---

## 0.5.0

See `CHANGES_MERGE_0_5_0.md` (chain loop + industrial core + security hardening), `CHANGES_CHAIN_LOOP.md`, `CHANGES_AIMS_CORE_V04.md`, `CHANGES_SECURITY_HARDENING.md`.
