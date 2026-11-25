# AIMS C++ / Qt 版 — 切换检查点清单（go / no-go）

> 阶段 7。切换决定由 T 本人做；本清单只列标准，不替 T 决定。
> 切换 = main 分支切到 C++ 版；Python 版进入维护模式；旧分支保留。

## 1. 前置条件（全部满足才能 go；任一项不满足即 no-go）

| # | 条件 | 验证方式 | 状态 |
|---|---|---|---|
| 1 | Windows CI 全绿（`cpp-stage6-windows`：构建 + ctest 141 项 + 单进程冒烟 + 打包） | GitHub Actions 运行记录 | ☐ 待最终 CI |
| 2 | T 在真机上连续使用 2 周无 P0/P1 问题 | `parallel-run.md` §3 走查 + §4 问题记录，连续 2 周 | ☐ 待 T 真机试用 |
| 3 | 问题清单清零或全部接受 | 阶段 7 报告 §4 清零表：每项为“已解决”或“接受为已知限制（有理由）”；无“待修” | ☐ 待 T 真机试用 |
| 4 | 回退演练通过（切回 Python 版 < 30 分钟） | 沙箱演练已通过（见阶段 7 报告 §2.3，实测数字见报告）；**真机首次演练仍需 T 在场计时一次** | ☐ 沙箱通过 / 真机待演练 |
| 5 | 备份就绪 | 切换前 `Database\aims.db` 已复制到 `Backup\aims-pre-switch-<日期>.db`；`Config\aims.env` 与 `first-login.txt` 已确认存在 | ☐ 切换当天做 |
| 6 | PG 部署已定路线（仅 PostgreSQL 部署） | 外置 PG：真 PG 对照已跑通；内置 PG 集群：保留原集群直连（2026-11-25 已定，不做 PG→SQLite 导出工具，见 `migration.md` §2）；C++ 安装包接手原集群启停是切换前跟进项 | ☑ 路线已定 / ☐ 真 PG 对照与启停接手待做 |
| 7 | 安装包已在真机上安装成功 | T 的真机：`AIMS-Qt-0.1.0-x64-Setup.exe` 安装、首启、登录通过 | ☐ 待 T 真机验证 |

## 2. 切换步骤（go 之后，按顺序）

1. 停 Python 版：托盘退出；确认 8000 端口已释放、进程已退出。
2. 备份：复制 `Database\aims.db` 到 `Backup\aims-pre-switch-<日期>.db`；
   另复制一份 `Config\aims.env` 到 `Backup\`（`SECRET_KEY` 丢了会让旧会话
   失效、已存外部口令需重录）。
3. 运行 C++ 安装包（同一安装目录、同一数据目录；`aims.env` 已存在时
   绝不重写）。安装程序跑 `AIMS.exe --init-only`，读
   `Logs\install-report.json`，`status` 不是 `ok` 就停下、不要继续。
4. 启动 C++ 版，用原账号登录；核对仪表盘 KPI 与切换前一致。
5. 按 `parallel-run.md` §3 走查一遍核心页（仪表盘/设备/报警/数据），
   无 P0/P1 问题即切换完成。
6. 观察期：切换后头 2 周仍按平行运行清单每天走查，发现 P0/P1 立即按
   `rollback.md` 回退（目标 < 30 分钟），不要先修再观察。

## 3. 切换后：Python 版维护模式

- Python 版进入**维护模式**：只修严重问题（P0/P1，如启动失败、数据损坏、
  安全漏洞），**不加新功能**，不做优化、不改界面。
- Python 版代码与分支保留：main 分支切到 C++ 版；Python 版留在旧分支
  （`main` 切换前的 head 与 `qt-fullrewrite` 合并前的 Python 代码均可追溯），
  需要回退时随时可取。
- 回退窗口：切换后 2 周观察期内可随时回退；观察期结束后回退仍可按
  `rollback.md` 走（数据文件是同一份），但需先确认数据库未被 C++ 版写入
  Python 版不认的新结构（按方案 §6.1 红线，重写期间不许改表结构；若某天
  确实加了 018+ 迁移，回退前必须先确认 Python 版能读该版本，或先从备份恢复）。

## 4. 旧分支保留说明

- `qt-fullrewrite` 分支保留：全部 8 个阶段的开发历史都在上面；切换后不删除。
- Python 版旧分支保留：切换前的 main head（`1e0b88fa` 之后历次 Python 版
  提交）保留在 Git 历史里，不做 force-push、不删分支。
- C++ 版切换后继续在 main 上开发；新功能只加到 C++ 版，不再双版同步。

## 5. 待 T 决定的事项（切换前必须定）

1. **PG 部署路线**（仅 PostgreSQL 部署）：~~保留原集群直连，还是做
   PG→SQLite 导出工具？前者需 C++ 安装包接手原集群启停，后者需新开发
   导出工具。SQLite 部署不受影响。~~ **已定（2026-11-25）：保留原集群
   直连，不做导出工具**（理由见 `migration.md` §2）。剩余跟进项：C++
   安装包接手原集群启停（需 Windows 侧实现 + T 真机验证）。
2. **Windows llama 运行时打包**：~~`package-windows.ps1` 的 `-LlamaDir`
   缺省只警告、不打包；Windows 的 llama 运行时（llama-server.exe 或 DLL）
   从哪里来、打不打包进安装包，需 T 定。~~ **已定（2026-11-25）：打包官
   方 llama.cpp Windows CPU 发布包的 DLL**（`llama.dll` + ggml/libomp，
   默认下载 b12686，`-LlamaRelease` 可改；`-LlamaDir` 指定本地副本优先，
   `-NoLlama` 显式跳过）。不打包 llama-server.exe（后端直接 dlopen
   llama.dll，不调它）。后端已补 Windows 加载路径（exe 旁找 llama.dll、
   dlopen 兼容层，见 `llm_engine.cpp`）。
3. **切换日期**：2 周真机试用从哪天起算（建议从 T 真机装好 C++ 版并走完
   第一轮对照那天起算）。
