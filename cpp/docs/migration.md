# AIMS C++ / Qt 版 — 迁移手册（从 Python 版迁移）

> 原则（方案 §6）：**零拷贝**——C++ 版直接打开同一份数据文件/库，
> 不导数据、不改表结构。切换 = 停 Python 版、起 C++ 版；回退见
> `rollback.md`。

## 1. 能零拷贝迁移的（已实现）

| 项目 | Python 版位置 | C++ 版做法 |
|---|---|---|
| SQLite 数据库 | `aims_data/aims.db` 或 `Database\aims.db` | 直接打开同一文件。表结构不变；`alembic_version` 继续用，C++ 迁移运行器只跑 018 以后的新迁移 |
| 配置 | `config/aims.env` / `Config\aims.env` | 键名不变，直接读同一份文件（`DATABASE_URL`、`SECRET_KEY`、`PORT`、`MODELS_DIR` 等） |
| 首次登录凭据 | `Config\first-login.txt` | 同一文件、同一位置（阶段 6 修了 C++ 的写入位置：库在 `Database\` 里时写 `<数据根>/Config/first-login.txt`，不再写进 `Database\Config\`） |
| 模型文件 | `cores/models/*.gguf` | 原样复用，不重新下载 |
| 上传文件、模板包、PDF 报告 | 同路径 | 路径不变，直接读 |
| 用户、角色、权限、密码 | 同一数据库 | 密码哈希算法与参数不变，旧密码继续有效；JWT 密钥同一份，两版签发的 token 互相认（过渡期必需） |

迁移步骤（SQLite 部署）：

1. 停 Python 版（退出托盘 launcher；确认 8000 端口已释放）。
2. 备份：复制 `Database\aims.db`（安装程序在覆盖升级时已自动备份一份
   到 `Backup\aims-pre-upgrade-<旧版本>.db`）。
3. 运行 C++ 安装包（同一安装目录、同一数据目录；`aims.env` 已存在时
   不会被重写）。
4. 安装程序跑 `AIMS.exe --init-only`：迁移运行器检查 `alembic_version`
  （已是 017，无新迁移，零改动），种子只补缺失项（已有的角色/权限/
   管理员不动）。
5. 启动 C++ 版，用原账号登录，核对仪表盘数字与 Python 版一致。

## 2. 不能零拷贝的（已知缺口，阶段 7 前置工作）

### PostgreSQL 部署（Python 安装版的默认形态）

> **决定（2026-11-25，T 定“都修”时一并定）：PG 部署路线选“保留原集群
> 直连”，不做 PG→SQLite 导出工具。**理由：① 与 Python 版行为一致——
> 同一 `DATABASE_URL`、同一集群，是零拷贝原则的延续；② 无数据迁移
> 风险——导出工具不存在、需新开发，且导出会丢 PG 特性（序列、类型、
> RRF SQL 的 PG 方言），导完仍需在真 PG 上跑对照验证，省不了验证成本；
> ③ SQLite 部署不受影响。剩余工作：C++ 安装包接手原集群的启停（目
> 前仍由 Python 版的 `tools\` 脚本负责）——需 Windows 侧实现 + T 真机
> 验证，是切换前的跟进项，不在本次改动内。

Python 安装版默认用**内置 PostgreSQL**（`pgsql\` + `Database\` 集群），
而 C++ 安装包**不带内置 PostgreSQL**。分两种情况：

- **已有外置/独立 PostgreSQL 服务**（非安装包内置）：C++ 后端经
  libpqxx 直连同一个库（`DATABASE_URL` 不变），表结构不变。但以下
  行为在 C++ 里**只编过、没在真 PG 上跑过**（阶段 1–5 沿用记录）：
  RAG 的 PG RRF SQL、ingest spool 与 continuity 的 SQL（SQLite 方言）、
  PG 侧建表（迁移运行器明确拒绝从 SQLite 快照给 PG 建表）。**阶段 7
  必须先在真 PG 上跑通对照，才算这类部署可迁移。**
- **安装包内置 PostgreSQL 集群**：C++ 安装包不装 `pgsql\`，也不负责
  启停原集群。按 2026-11-25 已定的路线，**保留原集群与原 `DATABASE_URL`**
  （C++ 连原集群），而不是把 PG 数据倒进 SQLite——PG→SQLite 的导出工具
  不存在，不要手工倒库。原集群的启停在阶段 7 之前仍由 Python 版的 `tools\`
  脚本负责；C++ 安装包接手原集群启停是切换前的跟进项（需 Windows 侧实现
  + T 真机验证）。

### 2.1 升级前必须确认的三件事

1. `aims.env` 里的 `DATABASE_URL` 是 `sqlite:` 还是 `postgresql:`？
   SQLite → 按 §1 走；PostgreSQL → 先看上面，**不要直接覆盖安装**。
2. `first-login.txt` 在不在 `Config\` 里？不在 → 先找回来（或用
   `BOOTSTRAP_ADMIN_*` 重建管理员，见安装手册 §4）。
3. 备份在不在 `Backup\` 里？覆盖安装会自动备份一次，但手动再备一份
   更稳（直接复制 `aims.db` 文件即可，程序停了之后复制才是一致的）。

## 3. 双版本共存规则（方案 §6.4）

- 两版**不同时跑**（同抢 8000 端口与数据目录锁）；切换靠停一版、起
  另一版。
- 单实例互斥：C++ 版同时认 Python 版的两个互斥体名（安装版 launcher
  `Global\AIMS.Desktop.Launcher.7f3c1a2b`、便携版
  `AIMS-Backend-Mutex`），避免双版本同时启动互相顶掉。
- 任何时候切回 Python 版都只需停 C++ 版、起 Python 版，数据文件是同
  一份，无需导回。
