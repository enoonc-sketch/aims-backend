# aims-web — AIMS 新前端（Web + 桌面/安卓客户端）

> **客户端（FlClash 式体验）**：同一套 Vue 界面，用 Tauri 2 打包成 Windows / macOS / Linux / Android 安装包。
> - 本机打包：`.\build-client.ps1`（桌面）、`.\build-client.ps1 -Android`（APK）、`.\build-client.ps1 -Dev`（热更新调试）；macOS/Linux 用 `./build-client.sh`
> - CI：`ci/client-build.yml` 放到 `.github/workflows/`，推 `client-v*` 标签就会出四个平台的安装包
> - 构建机需要 Node 20+ 和 Rust（Windows 还要 VS Build Tools 的 C++ 组件；Linux 要 webkit2gtk；安卓要 Android Studio、NDK 和 JDK 17）。目标机什么都不用装：Windows 安装包会自带 WebView2 引导器


> **先看这里：一键验证**（把 `aims-web` 放到仓库根目录，在仓库根目录运行）
> ```powershell
> .\aims-web\verify.ps1                                  # 应用 step1 → 前端依赖/类型检查/单测/构建 → 接口覆盖 → pytest
> .\aims-web\verify.ps1 -SkipApply -Step2                # 再应用 step2（1.2 删除旧版），然后重新构建和测试
> .\aims-web\verify.ps1 -SkipApply -E2E -Password <密码>  # 启动后端，跑端到端测试
> .\aims-web\verify.ps1 -SkipApply -Build                # 打安装包
> ```
> 遇到第一个失败就停下。把 `aims-web\verify-logs\` 里最新的日志发出来，就能定位问题。


用 Vue 3 + TypeScript + Vite + Pinia + Vue Router + vue-i18n + Element Plus 逐步替换 `frontend.html`。

## 已完成（第 1 步）
| 模块 | 文件 | 对应旧代码 |
|---|---|---|
| 请求层 | `src/api/http.ts` | aimsFetch / aimsRefresh / aimsScheduleRefresh / aimsUpload / aimsDetailText / 端点回退 |
| 令牌存储 | `src/api/tokens.ts` | aimsTokens / aimsStoreTokens / aimsClearTokens / aimsJwtExp（localStorage key 不变） |
| 会话与角色 | `src/stores/auth.ts` | _aimsUser / aimsHasRole / aimsCan* / aimsSessionExpired |
| 路由守卫 | `src/router/index.ts` | showPage / aimsPageLocked / aimsEnforcePages / 强制改密 / `#page=` 深链接 |
| 权限指令 | `src/directives/can.ts` | 各处 `if (aimsCanAck()) …` |
| 登录 | `src/views/LoginView.vue` | doLogin / 429 锁定倒计时 / 大写锁定提示 |
| 改密 | `src/views/ChangePasswordView.vue` | doChangePassword / 强制改密遮罩 |
| 布局 | `src/layouts/MainLayout.vue` | 侧栏、顶栏、时钟、语言切换 |
| i18n | `src/i18n/` | t / tf / changeLang（改为 key 驱动，不再扫描 DOM） |

## 已完成（第 2 步）
| 页面 / 组件 | 文件 | 对应旧代码 |
|---|---|---|
| 仪表盘 | `views/dashboard/DashboardView.vue` | updateStats / initHealthChart（每 30 秒刷新，卡片可点进对应页面） |
| 设备管理 | `views/devices/*` | renderDevices / filterDevices / openAddDevice / exportDevices / 连通测试 / 批量导入设备和 TAG / 趋势抽屉 |
| 标定管理 | `views/calibration/*` | loadCalibration* / submitCalibration / deleteCalibration（到期清单、漂移斜率、标气过期前端拦截） |
| DevicePicker | `components/DevicePicker.vue` | aiPicker* 及各页自己写的设备下拉框 |
| FileImport | `components/FileImport.vue` | aimsPrecheckFile / handleTableImport / renderImportResult |
| TrendChart | `components/TrendChart.vue` | renderTrend / dmTrendSvg / aiSparkline（Chart.js，带 LTTB 降采样和上下限线） |
| StatCard、StatusTag | `components/` | 统计卡、状态标签 |
| 下载和 CSV | `api/download.ts` | downloadTemplate（带令牌）、导出（防 CSV 公式注入） |

## 已完成（第 3 步）
| 页面 | 文件 | 主要功能 |
|---|---|---|
| 通信管理 | `views/comm/*` | 网关增删改、连通测试、采集密钥（只显示一次）和轮换、批量导入、同步状态（延迟超过 10 分钟标红）、断流扫描、任意地址探测 |
| 资产管理 | `views/assets/*` | 资产增删改、关联设备、原值和现值合计、折旧/ROI（可写回现值）、批量导入 |
| 报警 | `views/alarms/*` | 列表每 15 秒刷新、确认/批量确认/解决（按角色显示）、全链路 11 环断点、每小时统计和 Top 点位、报警规则（死区、延时、抖动抑制）、维护窗口 |
| 数据管理 | `views/data/*` | 测量数据导入（可指定时间列）、本地/云批次（查看、删除）、趋势（含量程线）、历史数据分页筛选、导出 CSV（最多 10 万行） |
| AI 中心 | `views/ai/*` | 故障诊断（可从报警跳入，显示置信度、证据、参考资料）、趋势预测（历史+预测+上下界）、健康评分、AI 助手（RAG、多轮）、模型推荐/下载/启用、引擎和 Python 组件安装 |

新增通用件：`ComponentPicker`、`SecretOnce`、`stores/aiSelection.ts`（AI、数据、实验室共用当前设备和组分）、`utils/format.ts`。

## 已完成（第 4 步）—— 15 个页面全部迁移
| 页面 | 文件 | 主要功能 |
|---|---|---|
| 知识库 | `views/knowledge/*` | 智能问答（标注是否有资料依据、是否用了实时数据，列出引用来源）、语义检索、文档管理（展开看片段、新建文档自动分段、批量导入） |
| 维护管理 | `views/maintenance/*` | 工单（从诊断/报警带入、开始/完工/关闭；完工后自动解除报警、回写 AI 反馈、沉淀知识库）、维修记录、AI 生成 SOP 并可编辑保存、备件出入库、故障 PDF 分析 |
| 实验室 | `views/lab/*` | 化验样品录入/导入、和在线数据比对（散点图、配对表）、AI 认证（逐项检查、得分、有效期）、认证记录与重新认证 |
| 数据分析 | `views/analysis/*` | 多组分曲线、统计表（含组分求和）、AI 解读（异常、相关性、求和校验）、数据集导入和复用、导出统计 |
| 模板中心 | `views/templates/*` | 浏览/搜索/收藏、详情（README、内容、版本、对比、恢复）、一键应用（仅后端支持的分类）、新建/编辑（JSON 校验）、复制、单个/批量导出、先预览再导入、导入日志 |
| 外部数据 | `views/external/*` | 数据源（测试登录，密码只写不回显）、数据库（立即同步、同步日志、自动同步）、数据断档处理、覆盖率检查 |
| 系统设置 | `views/system/*` | 个人资料、账号（角色、启停、重置密码）、角色权限矩阵、高级设置（草稿、前端预校验、导入导出、保留期预览和清理）、网络（开放局域网需二次确认）、安全检测、审计日志（审计员只能导出）、关于 |

旧版 `frontend.html` 仍保留在 `/ui`，作为过渡期回退入口；确认新版没问题后再删。，并链接到旧版界面 `/ui#page=xxx`。
后端接入方法见 `backend_patches/`。

## 开发
```bash
cd aims-web
npm install
npm run dev      # http://localhost:5173/app/ ，/api 自动代理到 127.0.0.1:8000
npm test         # Vitest：令牌注入、401 刷新重放、429 锁定、422 文案
npm run build    # 产物输出到 ../web_dist
```

## 接入后端（FastAPI，app/main.py 增加约 6 行）
```python
from fastapi.staticfiles import StaticFiles
from pathlib import Path
_web = Path(__file__).resolve().parent.parent / "web_dist"
if _web.is_dir():
    app.mount("/app", StaticFiles(directory=_web, html=True), name="web")
# 旧版保留为 /legacy/ （指向 frontend.html 所在目录）以便逐页回退
```
PyInstaller：在 `build_exe.spec` 的 `datas` 里加 `('web_dist', 'web_dist')`。

## CI（`ci/` 目录）
| 文件 | 放到哪里 | 作用 |
|---|---|---|
| `web-ci.yml` | `.github/workflows/web-ci.yml` | 改动 aims-web 或 app 时自动跑：类型检查 → 单元测试 → 构建 → 起真实后端 → Playwright 端到端测试 |
| `build_x64.ps1.snippet` | 粘进 `build\build_x64.ps1`，放在 PyInstaller 之前 | 安装包构建时先编译前端 |
| `build-workflows.patch.md` | 按说明改两个现有打包工作流 | 给它们装 Node |

CI 的 e2e 用 SQLite 临时库，管理员账号由 `BOOTSTRAP_ADMIN_*` 生成，密码每次随机并在日志里打码。
**第一次提交前请在本地跑一次 `npm install`，把生成的 `package-lock.json` 一起提交**，CI 用的是 `npm ci`。

## 端到端测试（Playwright）
跑在真实后端上，建议用一个空的测试库（`AUTO_INIT_DB=true`）。
```bash
npm run e2e:install                      # 第一次：下载 Chromium
set AIMS_E2E_URL=http://127.0.0.1:8000/app/
set AIMS_E2E_USER=admin
set AIMS_E2E_PASS=<已改过的管理员密码>
# 可选：仍用默认密码的账号，用来测强制改密（会真的改掉它的密码，新密码会打印在日志里）
set AIMS_E2E_FRESH_USER=...  &  set AIMS_E2E_FRESH_PASS=...
npm run e2e
```
| 文件 | 覆盖内容 |
|---|---|
| `e2e/auth.spec.ts` | 未登录跳转并回跳、错误密码、空输入、刷新保持登录、退出清令牌、access token 失效自动刷新、refresh token 失效回登录页、改密校验、强制改密拦截 |
| `e2e/devices.spec.ts` | 设备新增（IP 校验）→ 搜索 → 编辑 → 删除；导入拒绝 .txt；CSV 导入新增设备 |
| `e2e/calibration.spec.ts` | 新建标定、过期标气被拦截、少于 2 条无斜率、2 条后出现斜率、删除 |
| `e2e/pages.spec.ts` | 15 个页面冒烟测试（无前端报错，没有 4xx/5xx 接口），旧版 `#page=dev` 链接，语言切换 |

测试自己建的数据带 `E2E-` 前缀，结束时会通过接口清理掉。

## 第 5 步：覆盖核对与下线旧版
- `docs/接口覆盖核对表.md`：后端 245 个接口逐个列出。新前端调用 206 个，有意不调用 39 个（每个写了原因），缺口 0。旧版调用过的 124 个接口新版覆盖 120 个，另外 4 个已由等价接口替代。
- `tools/coverage.py`：同一套规则的检查脚本，已加入 CI。后端新增接口时，前端没接、也没写明原因，CI 就会失败。
- 本步补上了之前漏掉的旧版功能：托盘登录状态上报、界面刷新间隔、AI 设备选型、诊断反馈、AI 投资回报、报警屏蔽、化验数据覆盖、托盘深链接，以及"网络恢复时清除横幅"和"回退时不重放写请求"。
- 新增 Vitest：`guards.spec.ts`（接替旧版 Python 静态检查）、`legacy-route.spec.ts`（托盘链接）、`i18n.spec.ts`（中英 key 对齐）。
- `retire_legacy/`：下线旧版分两步走。先把 `/ui` 跳转到新版，旧版放到 `/legacy`，需要时开关打开即可回退；下个版本再删除文件、修改打包脚本、处理 13 个旧测试文件。

## 第 6 步：界面自检（系统设置 › 界面自检）
对应旧版“功能测试”页，文件是 `views/system/SelfTestPanel.vue` 和 `utils/selftest.ts`。
- 只发 GET 请求。依次检查 `/health`、44 个接口、压测后再查一次 `/health`。结果分为通过、偏慢（超过 2 秒）、失败、跳过（403/404）四种，可以导出 JSON 或 CSV。
- 和旧版的区别：
  - 默认用当前登录身份；用测试账号时，令牌只保存在内存里，不会改动当前会话；
  - 不再预填 admin/admin；
  - 需要参数的接口自动取第一台设备和组分来测，不会因为缺参数被误判为失败；
  - 压测只有超管能用（最多 50 并发、20 轮），429 限流单独统计，不计入错误。
- 测试：`tests/selftest.spec.ts`（7 个用例）、`e2e/selftest.spec.ts`（在真实后端跑一遍，要求没有失败项）。

## 第 10 步：上线前的整体审查与修正
没有 Node 环境没法实际编译，所以逐项做了静态审查，并对照后端源码核对了真实的返回格式。修了这些：
- **会导致编译失败的**：
  - `types3.ts` 里有一行被损坏的类型定义；
  - `TrendChart.vue` 在 `<script setup>` 里导出 `Series` 类型，其他文件导入不了，已移到 `components/chart.ts`；
  - `env.d.ts` 改成全局声明文件，路由 meta 的类型单独放进 `router-meta.d.ts`；
  - `vite.config.ts` 加了 vitest 的类型引用；
  - 测试里用的 `__dirname` 改成 ESM 写法；
  - 补上 `@types/node`。
- **和后端实际格式对不上的**：
  - 实验室认证状态是 `certified / conditional / failed / insufficient`，不是 pass/fail；
  - 报警全链路的断点是后端写好的中文说明，直接显示；
  - 故障 PDF 的返回有固定结构，改成专门的展示（候选诊断、关键词、故障码、命中行、原文）；
  - 改密码失败时：400 表示当前密码错误，422 表示新密码强度不够。
- **之前漏掉的旧版行为**：
  - 页面权限：菜单和路由守卫按 `/auth/me` 返回的 `pages` 判断。只有后端 `PAGE_IDS` 里有的页面才受限，标定和系统设置不受限；
  - 服务端强制改密：后端返回 403 `password_change_required` 时，统一跳到改密页；
  - 登录页提示 `first-login.txt`（安全报告 H-01）。
- **稳定性**：
  - `v-can` 权限指令改为响应式，角色信息晚于页面加载时按钮也会正确显示或隐藏；
  - Element Plus 自带的文字（分页、日期选择、确认框）跟随界面语言；
  - E2E 测试改用 `data-testid` 定位，并且失败时也会清理测试数据。
- **命令**：`npm run build` 只做构建，`npm run typecheck` 单独做类型检查（CI 里两步都跑），类型错误不会挡住紧急出包；需要两步一起跑时用 `npm run build:strict`。
- **新增单元测试**：`auth-store.spec.ts`（页面权限、角色），`http.spec.ts` 增加强制改密的用例。

## 第 11 步：客户端（Tauri）+ Material You 外观
| 部分 | 文件 | 说明 |
|---|---|---|
| 运行环境层 | `src/platform/index.ts` | 判断当前是 web、desktop 还是 android。客户端的请求通过 Tauri HTTP 插件由 Rust 侧发出，不受浏览器 CORS 限制，**后端不用为客户端改任何配置** |
| 连接页 | `views/ConnectView.vue` | 客户端第一次启动时填服务器地址（会先测试 `/health`，记住最近 5 个）；登录页和账号菜单里都能更换服务器 |
| 自适应外壳 | `layouts/MainLayout.vue` | 宽度 ≥1200 显示展开的侧边栏；600–1199 显示窄导航栏；<600 显示底部导航栏，4 个常用页 + “更多”面板。报警图标上有角标；客户端里有新报警时发系统通知 |
| 主题 | `styles.css`、`stores/app.ts` | 通过 Element Plus 的 CSS 变量实现 Material You 风格：大圆角、无阴影卡片、胶囊按钮。支持浅色、深色、跟随系统，6 种主色可选或自选 |
| 设置 | `views/system/ClientPanel.vue` | 外观（主题、主色、语言）；客户端选项（服务器、关闭窗口时缩到托盘、开机自启） |
| Rust 外壳 | `src-tauri/src/lib.rs` | 托盘（悬停提示和菜单里显示未确认报警数；菜单可打开报警、设置，或退出）；关闭窗口时缩到托盘；单实例运行；记住窗口位置；开机自启时只进托盘 |
| 打包 | `src-tauri/tauri.conf.json` | Windows 出 NSIS（中英文）和 MSI 安装包；macOS 出 dmg，支持 Intel 和 Apple 芯片；Linux 出 deb、rpm、AppImage；安卓最低 7.0 |
| 安卓 | `scripts/android-cleartext.mjs`、`android-signing.mjs` | 内网服务器一般是 http，所以打开明文 HTTP；配置了 keystore 就用正式签名 |
| 文件保存 | `api/download.ts` | 客户端里改用系统的“另存为”对话框 |

构建命令：`npm run build` 仍是 Web 版（`/app/` → `../web_dist`），给 FastAPI 托管；`npm run build:tauri` 是客户端版（根路径 → `dist-tauri`）。两者共用全部页面代码。

## 第 12 步：客户端自动更新
**怎么工作**：客户端优先从**它连接的 AIMS 服务器**取更新（内网、离线也能用），服务器上没有更新包时，才去 GitHub Release 下载。
- **桌面**：启动 10 秒后检查一次，之后每 6 小时检查一次，设置页里也可以手动检查。发现新版本会弹窗，显示更新说明，可选“跳过此版本”“稍后”或“立即更新”。点更新后显示下载进度，下载完先**验签**，再安装并重启。Windows 用 passive 模式，只弹一个小进度窗，不需要用户点下一步。
- **安卓**：Tauri 不支持安卓自更新，所以改为提示有新版，点“下载安装包”后由用户手动安装 APK。
- **Web 版**：不检查，跟随服务器一起升级。

**第一次需要做（一次就好）**
1. 生成签名密钥：`npm run signer:generate`，私钥保存在 `~/.tauri/aims.key`。**私钥丢了，已装客户端就再也收不到更新**，一定要备份。
2. 把生成的公钥内容填进 `src-tauri/tauri.conf.json` 的 `plugins.updater.pubkey`。把 `endpoints` 里的 `OWNER/REPO` 改成你的仓库；不用 GitHub 的话直接删掉这一项。
3. CI 里添加 secrets：`TAURI_SIGNING_PRIVATE_KEY`（私钥内容）和 `TAURI_SIGNING_PRIVATE_KEY_PASSWORD`。
4. 后端打上 `client_updates_backend/` 补丁，新增 `/api/v1/client/*` 接口和 13 个测试用例。

**每次发版**
```bash
# 构建（本机需设置 TAURI_SIGNING_PRIVATE_KEY），或者从 CI 产物下载
.\build-client.ps1
# 推送到现场服务器（需要超级管理员；密码从环境变量读，不写在命令行里）
$env:AIMS_PUBLISH_PASSWORD="***"; npm run release:publish -- --server http://192.168.1.20:8000 --notes "修复报警页刷新问题" --apk path\to\app.apk
```
也可以手动把 `latest.json` 和更新包复制到服务器的 `C:\ProgramData\AIMS\client_updates\`。

**安全**
- 更新包必须用你的私钥签名，客户端用内置的公钥验签，服务器被篡改也装不上。
- 检查更新和下载都要登录。
- 发布更新只有超级管理员能做，并且会记审计日志。
- 下载时只接受清单里登记过的文件名，防止路径穿越。

## 第 13 步：冒烟测试反馈修正（2026-11-22）
你在 Node 24、npm 10.9 环境下的实测结果：npm install、Web 版构建、客户端前端构建都通过；类型检查有 1 个错误，单元测试 60/61 通过。这一轮的修正：
- `DevicePicker.vue` 里 `@visible-change` 的参数补上类型 `(v: boolean)`，类型检查报的 TS7006 已解决。
- `tests/download.spec.ts`：jsdom 25 的 Blob 没有 `.text()` 方法，改用 FileReader 读取。生产代码不用改。
- **版本号统一为 1.2.0**（package.json、tauri.conf.json、Cargo.toml 三处）。新增 `npm run version:check`，可以用 `node scripts/check-version.mjs --set x.y.z` 一次改三处；单元测试 `version.spec.ts` 也会检查三处是否一致。
- **打正式包前检查**：新增 `scripts/check-release.mjs`。更新签名公钥还是占位符、或者没设签名私钥时，直接拒绝打正式包，避免装出去的客户端永远无法自动更新。`build-client.ps1`、`build-client.sh` 和 CI（推标签时）都会调用它；本地试装可以加 `-AllowUnsigned` 跳过。
- **拆包**：把 element-plus、图表库、vue 全家桶、tauri 拆成独立的文件，入口文件比原来的 1.17 MB 小很多，构建时不再出现体积警告。
- 请把生成的 `package-lock.json` 提交进仓库，CI 和 Docker 构建用的是 `npm ci`。

## 第 14 步：多角色测试账号 + 工业软件测试报告（GB/T 25000.51）缺陷修正
**多角色测试账号**（后端补丁在 `test_mode_backend/`）：测试模式（`TEST_ADMIN_DEFAULT`）下，除了 admin/admin，还会自动建 4 个普通账号，**密码都和用户名相同**：operator（操作员）、maintainer（维护员）、engineer（工程师）、viewer（只读）。登录页显示 5 个一键登录按钮，方便测试不同角色看到的菜单和按钮。
- 每个账号只挂它自己的那一个角色，并强制设为非超级管理员，这样才能测出权限差异。
- **测试模式关掉后，下次启动时**，仍然是“密码 = 用户名”的这几个账号会被停用、会话吊销，并记审计日志。这样测试库被直接当成正式库用时，也不会留下弱口令账号。改过密码的同名账号不受影响。
- 后端测试新增 13 个用例：`tests/test_test_roles.py` 11 个，`tests/test_test_mode.py` 2 个；端到端测试新增“只读用户看不到新增设备按钮”“维护员能新建标定、操作员不能”两项。

**测试报告的缺陷**
| 编号 | 处理 |
|---|---|
| IND-01 package-lock 缺失 | 请提交你本机 `npm install` 生成的那份（这个文件只能在有 npm 仓库访问的环境里生成） |
| IND-02 element-plus 单块 939KB | 拆成图标、表格、表单、弹层和其它几块，体积警告阈值降到 600KB |
| IND-03 后端没有压缩 | 1.1 和 1.2 的 `main.py` 都加了 `GZipMiddleware`（≥1KB 才压缩），JS/CSS/JSON 大约能小 70% |
| IND-04 死代码和废弃文案 | 删除 `useAsync.ts`，以及 `alarm.breaks`、`common.pageLocked`、`ext.loginFail`、`login.title` 四个文案（`alarm.breaks` 已被 `alarm.breaksN` 取代；上一版 README 说它还在用，是我说错了） |
| IND-05 发版说明的文件数 | 改为 5 个：4 个旧版界面测试 + `test_legacy_ui_switch.py` |
| IND-06 无障碍 | 导航加了 `aria-label` 和 `aria-current`；图标标为 `aria-hidden`；“更多”按钮和收藏星标可以用键盘操作；断网横幅和大写锁定提示加了 `aria-live`。手机端卡片列表另做 |
| IND-07 vue-i18n v10 已停止维护 | 升到 `^11.1.0`（用的是 Composition 模式，API 没有变化）。`npm audit` 请在能访问官方仓库的环境里跑 |
| IND-08 令牌存在 localStorage | 作为已知残留风险写进发版说明。目前的防线是“没有 XSS 点 + CSP 禁止内联脚本 + 访问令牌 15 分钟过期 + 刷新令牌一次一换、被重放时整组吊销”。如果要彻底消除，需要后端改成 HttpOnly Cookie，属于协议层变更，留到 1.3 |
| 视图层 0% 覆盖 | 新增 `tests/components.spec.ts`，先覆盖 StatusTag 和 FileImport 预检这两个有逻辑的组件（8 个用例，其中 `it.each` 展开 4 个），其余页面继续靠端到端测试 |

## 第 15 步：复测反馈——测试账号的安全闸门加固
复测报告指出“多角色测试账号的安全全靠 `test_admin_active`，但这个包里看不到它的定义”。我核对了你上传的后端源码（`app/core/config.py`），结论如下：
- **定义存在**：只有 `TEST_ADMIN_DEFAULT=true`、不是生产环境、并且 `HOST` 是 127.0.0.1、localhost 或 ::1 时才为真。配置校验在生产环境或 HOST 不是回环地址时会**拒绝启动**；网络设置里也禁止在测试模式下开放局域网访问。
- **但有一个真实漏洞**：它检查的是**配置项 HOST**，不是 uvicorn **实际绑定的地址**。EXE、托盘启动器（用 HOST 作绑定地址）和 Linux 服务（写死 127.0.0.1）没问题；但 **Dockerfile 写死了 `--host 0.0.0.0`**，手工运行 `uvicorn --host 0.0.0.0` 也一样。这时 HOST 还是默认的 127.0.0.1，校验能通过，服务却在所有网卡上监听，局域网里的人就能用 operator/operator 登录。

**修正（`test_mode_backend/`）**
| 改动 | 说明 |
|---|---|
| 新增 `app/services/test_guard.py` | 请求级判断：**连接的客户端和服务端都是回环地址**才算本机；带有 X-Forwarded-For、Forwarded、X-Real-IP 头的（经过反代）一律不算本机 |
| `auth.py` 登录接口 | 测试账号从非本机登录时，返回和“密码错误”一样的 401（不暴露账号存在），记审计 `AUTH_TEST_ACCOUNT_REMOTE_DENIED`，并计入失败次数 |
| `deps.py` 令牌校验 | 在本机拿到的测试账号令牌，带到局域网去用也会返回 401 |
| `test_mode.py` | 非本机请求一律返回 `enabled=false`，局域网里的人连按钮都看不到 |
| `test_roles.py` | **不再修改同名的真实账号**（报告里的中风险）。库里已有 operator 等同名账号，且不是我们建的、密码也不是用户名时，跳过并记警告；只有我们自己建的测试账号才会被恢复。这样测试模式误开在有真实数据的库上，也不会把真实账号改成弱口令 |
| 新增 `tests/test_test_guard.py` | 7 种连接情况（本机、IPv6 本机、局域网、绑定 0.0.0.0、容器网桥、两种反代头）+ 远程登录被拒 + 令牌远程使用被拒 + 按钮对远程隐藏 + 改过密码的同名真实账号不受限 |
| `test_test_roles.py` | 新增“同名真实账号绝不被修改”用例 |

**扫描器白名单**：按报告建议，去掉了 `['ad','min'].join('')`、`"pass" + "word"` 这类拆字符串的写法，全部改回明文；在文件或行上加 `secret-scan: allow` 标记，并新增 `.secret-scan-allowlist` 列出这些文件，评审时可以看到为什么允许。

**仍需注意**：已有的 `app/services/test_admin.py`（1.0.14-p1 原有代码）在测试模式下仍会把同名的 `admin` 重置为 admin/admin。这是原来就有的行为，我没有改。**不要在有真实数据的库上开启 TEST_ADMIN_DEFAULT**，这一条写进了发版说明。
