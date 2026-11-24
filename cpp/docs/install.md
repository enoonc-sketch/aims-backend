# AIMS C++ / Qt 版 — 安装手册

> 版本：0.1.0-stage6（阶段 6）。安装包尚未在 Windows 上构建/验证：
> `AIMS-Qt.iss` 与 `package-windows.ps1` 只做了静态核查，首个 Windows
> 构建在 CI（`cpp-stage6-windows`），真机验收在阶段 7。
> 本手册写的是设计好的安装行为，不是已验证的实测步骤。

## 1. 系统要求

| 项目 | 要求 |
|---|---|
| 系统 | 64 位 Windows 10 1809+ / Windows 11 |
| 磁盘 | 程序约 200–400 MB，另预留 ≥ 1 GB 做数据库备份 |
| 权限 | 管理员（安装时提权；日常使用不需要管理员） |
| 网络 | 不需要（完全离线安装） |

## 2. 安装步骤

1. 以管理员身份运行 `AIMS-Qt-0.1.0-x64-Setup.exe`。
2. 选择安装目录（默认 `C:\Program Files\AIMS`）与快捷方式任务。
3. 安装程序依次执行：
   - 生成 `C:\ProgramData\AIMS\Config\aims.env`（**仅全新安装**：随机
     `SECRET_KEY` + 随机管理员口令；升级时绝不重写，见 §4）；
   - 运行 `AIMS.exe --init-only`：建表/迁移/创建管理员，写安装报告
     `C:\ProgramData\AIMS\Logs\install-report.json`；
   - 读报告裁决：报告不存在或 `status` 不是 `ok` 时报错，不留“看起来
     装好了但起不来”的系统。
4. 完成页打开 `Config\first-login.txt`，抄下管理员初始口令。
5. 首次登录必须先改密码（`must_change_password=1`），改完才能用其他功能。

## 3. 装了什么、在哪里

| 位置 | 内容 | 升级/卸载时 |
|---|---|---|
| `C:\Program Files\AIMS\AIMS.exe` | 单进程应用（Qt 前端 + 同进程内 HTTP 后端） | 整体替换 |
| `C:\Program Files\AIMS\Qt6*.dll` 等 | windeployqt 收集的 Qt 依赖 + vcpkg 运行时 DLL | 整体替换 |
| `C:\Program Files\AIMS\cores\` | 诊断规则包、模板包、健康权重 | 整体替换（模型文件除外，见下） |
| `C:\Program Files\AIMS\cores\models\*.gguf` | 内置模型（安装包自带的部分） | 整体替换 |
| `C:\ProgramData\AIMS\Config\aims.env` | 配置（SECRET_KEY、数据库地址、端口） | **保留** |
| `C:\ProgramData\AIMS\Config\first-login.txt` | 首次登录凭据（改密后可删除） | **保留** |
| `C:\ProgramData\AIMS\Database\aims.db` | 业务数据库（SQLite） | **保留** |
| `C:\ProgramData\AIMS\Models\` | 用户下载的 GGUF 模型 | **保留** |
| `C:\ProgramData\AIMS\Logs\` | 日志 + `install-report.json` | **保留** |
| `C:\ProgramData\AIMS\Uploads\`、`Backup\` | 上传文件、升级前备份 | **保留** |

与 Python 版安装的差别（有意的）：

- **没有第二个进程**：Python 版是 launcher（托盘）+ `AIMS-Backend`
  两个进程；C++ 版只有一个 `AIMS.exe`，后端跑在同进程的线程里。
- **没有内置 PostgreSQL**：C++ 版默认用 SQLite（`Database\aims.db`）。
  已有 PostgreSQL 部署的迁移见 `migration.md`。
- **没有浏览器前端**：登录在桌面应用内的登录窗口，不再打开
  `http://127.0.0.1:8000/frontend.html`。

## 4. 配置（`Config\aims.env`）

全新安装由安装程序生成（`tools\Write-AimsConfig.ps1`）：

```ini
APP_ENV=production
HOST=127.0.0.1
PORT=8000
DATABASE_URL=sqlite:///C:/ProgramData/AIMS/Database/aims.db
SECRET_KEY=<随机 64 字符>
BOOTSTRAP_ADMIN_USERNAME=admin
BOOTSTRAP_ADMIN_PASSWORD=<随机 16 字符>
AUTO_INIT_DB=true
```

- `SECRET_KEY` 一旦生成就不要改：它签发所有 JWT，也加密已保存的外部
  数据源口令。改了它等于让所有人掉线、让已存口令读不出来。
- 升级/重装时安装程序**不碰**已有的 `aims.env`；`BOOTSTRAP_ADMIN_*`
  只在用户表为空时生效，已有管理员时不起作用。
- `aims.env` 丢了但数据库还在：重装会生成新的 `SECRET_KEY`（并警告），
  会话全部失效，已存的外部数据源口令需重新录入。`first-login.txt`
  此时**不会**重写（管理员已存在，重写会给一个错口令）。

## 5. 卸载

控制面板 → 卸载 AIMS：默认**保留全部数据**（数据库、模型、配置、日志、
上传、备份都在 `C:\ProgramData\AIMS`，下次安装可直接继续使用）。只有
在两次确认后选“是”，才会彻底删除数据目录（不可恢复）。

## 6. 基线（Linux 沙箱实测，Windows 数值待 CI/真机）

> 以下数字在 Linux 沙箱测得，**不是 Windows 数字**；Windows 首启与内存
> 以阶段 7 的 CI/真机实测为准。

| 指标 | C++ 单进程版（Linux） | Python 版（Linux，同条件） |
|---|---|---|
| 冷启动到登录窗出现 | **2.90 秒**（`[bench] login-ready`，3 次实测 2.80–2.90 秒） | 便携版首启约 26 秒（方案 §2 的实测数，指 PyInstaller 便携版） |
| 服务就绪（/health 200） | **3.10 秒**（3 次实测 3.08–3.10 秒） | 源码 uvicorn 同条件 **16.92 秒**（干净复测；并行构建时曾测到 55.6 秒，属负载干扰，不采用） |
| 常驻内存（登录窗闲置） | **63,820 KiB**（约 62 MB，单进程 VmRSS；3 次实测 63,820–65,076 KiB） | **150,516 KiB**（约 147 MB，uvicorn 进程 VmRSS，闲置） |

结论：首启 2.9 秒 < 5 秒目标 ✓；内存约为 Python 版的 42% ✓。
测量方法与脚本见 `~/workspace/aims-qt-stage6/`（`smoke-single-process.sh`、
`run-python-baseline.sh`）；完整数字见阶段 6 报告 §2。

## 7. 故障排查

| 现象 | 原因 / 做法 |
|---|---|
| 安装后报错“数据库初始化没有产生报告” | `--init-only` 没跑完：看 `Logs\install-report.json` 是否存在，再看安装日志；常见原因是 `aims.env` 里的 `DATABASE_URL` 指向不存在的目录或无写权限。 |
| 启动闪退 / 立即退出 | 端口被占（已有 AIMS 在跑，或别的程序占了 8000）：先退出旧 AIMS；或改 `aims.env` 的 `PORT`。 |
| 登录报“首次登录凭据”找不到 | 看 `Config\first-login.txt` 是否存在；全新安装一定有。升级安装不会重写它——用旧口令登录。 |
| 本地 AI 对话/embedding 不可用 | 本地 llama.cpp 运行时未随包附带（阶段 6 已知缺口，见阶段 6 报告 §6）：其余功能不受影响；远端模型（OpenAI 兼容 API）不受影响。 |
| 托盘没有图标 | 托盘图标在登录成功、主窗口打开后出现；登录窗口阶段托盘尚未创建。 |
