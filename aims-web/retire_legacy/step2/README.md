# 下线旧版前端 · 第 2 步（1.2.0）：删除

**前提**：已经应用第 1 步（1.1），新前端在现场稳定运行过一个周期，CI 全绿，`python aims-web/tools/coverage.py` 显示缺口为 0。
从这一步起**不能再通过开关回退到旧版**，只能整个版本回退（git 切回 1.1 分支，或重装 1.1 的安装包）。

## 一键应用（推荐）
```powershell
cd aims-web\retire_legacy\step2
.\apply_step2.ps1            # 先预览：要删哪些文件、改哪些文件
.\apply_step2.ps1 -Apply     # 执行：删除 → 覆盖 → 扫描残留引用
```
脚本会先确认 git 工作区是干净的、step1 已经应用，保证出问题能用 `git checkout -- .` 回退。
也可以手动操作：删除 `DELETE.txt` 里列出的文件，再用 `files/` 覆盖（或 `git apply step2.patch`，这个 patch 只包含修改，不包含删除）。

## 删除的 11 个文件
| 文件 | 说明 |
|---|---|
| `frontend.html`、`l06-dry-frontend.html` | 旧版单文件界面，以及它的一个演练副本 |
| `cores/vendor/xlsx.full.min.js`、`chart.umd.min.js`、`chartjs-adapter-date-fns.bundle.min.js` | 只有旧版界面用。新前端的 Chart.js 已经打包进 web_dist；Excel 由后端解析，不再需要 SheetJS |
| `tools/check_frontend_escaping.py` | 扫描 frontend.html 的 innerHTML 转义。新前端禁止 `v-html`，由 `guards.spec.ts` 检查 |
| `tests/test_frontend_gating.py`、`test_frontend_i18n.py`、`test_frontend_escaping.py`、`test_frontend_function_test.py` | 全是对 frontend.html 的静态检查，已迁到 aims-web 的 Vitest |
| `tests/test_legacy_ui_switch.py` | 第 1 步的过渡测试，由 `test_web_ui.py` 接替 |

**保留**：`cores/vendor/ai/*.json` 和 `cores/ai/*.json`（AI 规则包）、`tools/full_function_test.py`（后端全接口测试工具，和前端无关）。

## 修改的 36 个文件
| 类别 | 文件 | 改动 |
|---|---|---|
| 后端 | `app/main.py` | 删除 `_find_frontend`、`FRONTEND_PATH`、`AIMS_LEGACY_UI` 开关、`/legacy` 路由。**同时撤掉 `/cores` 静态目录**：它原本只给旧版加载 JS，但也让规则包 JSON 不登录就能下载 |
| | `app/core/middleware.py` | 安全策略 CSP 去掉 `script-src 'unsafe-inline'`。Vite 产物里没有内联脚本（已核对 index.html 和全部 .vue 文件，也没有 eval），从此内联脚本注入会被浏览器直接拒绝。样式仍保留 `unsafe-inline`，Element Plus 的弹层定位需要 |
| | `app/services/ai_cores.py` | 内置清单去掉 3 个 JS 库；下载白名单去掉 `cdn.sheetjs.com` 和 `cdn.jsdelivr.net`，进一步缩小供应链风险 |
| | `app/api/v1/analysis.py` | `/analysis/cores-info` 只报告规则包，不再列 JS 文件 |
| | `app/api/v1/system.py`、`doctor.py`、`paths.py`、`settings_registry.py` | 组件清单只显示新前端；修改注释和配置项说明 |
| 数据 | `cores/manifest.json`、`cores/vendor/index.json` | 去掉 xlsx、chartjs、chartjs-adapter-date 三项（17 项变为 14 项） |
| | `scripts/download_cores.py` | 只改说明文字，逻辑不变（仍复制规则包，可选下载模型） |
| 打包 | `build_exe.spec`、3 个 bat | 去掉 frontend.html 相关逻辑 |
| | `build/build_x64.ps1` | 仓库里**如果再出现** frontend.html 就中止构建，防止合并分支时把它带回来 |
| | `build/dependency_check.ps1` | 必需文件改为 aims-web 的 `package.json` 和 `package-lock.json`，以及规则包；新增 Node.js 20+ 检查 |
| | `build/build_common.ps1` | 修改注释 |
| | `installer/AIMS.iss` | 不再安装 frontend.html 和 `cores\vendor\*.js`。**从 1.0/1.1 升级时**，`[InstallDelete]` 会删掉目标机上的这 4 个旧文件 |
| 部署 | `packaging/linux/install.sh`、`Dockerfile` | 去掉旧版回退；Linux 升级时删掉旧的 frontend.html |
| CI | `.github/workflows/build-exe.yml`、`build-installer.yml` | 加上 Node 环境；build-exe 增加前端构建步骤 |
| 许可证 | `LICENSES.txt` | 第 9 节改为新前端组件。`vite.config.ts` 新增插件，构建时自动生成 `web_dist/THIRD_PARTY_LICENSES.txt`，列出每个组件的版本和许可证全文 |
| 验收 | `tools/Windows-Acceptance.ps1` | 检查 `/legacy` 返回 404，且安装目录里没有 frontend.html |
| 测试 | 9 个测试文件 | 只删掉其中依赖 frontend.html 的 15 个用例，**后端用例全部保留**；同时删掉 `test_network_fix_p1.py` 顶部在模块加载时读取 frontend.html 的代码，否则整个文件会在导入时失败 |
| | `tests/test_ai_cores_download.py` | 示例 URL 换成白名单内的地址 |
| | `tests/test_web_ui.py`（新增） | 12 个用例：`/ui` 跳转；`/legacy`、`/frontend.html`、`/cores/*` 返回 404；旧代码已删除；缓存头；CSP 不含内联脚本；组件清单；doctor 检查；清单和白名单；规则包仍能加载 |

aims-web 本身也有两处改动：
- `index.html` 加了网站图标链接，后端测试 `test_ui_links_the_favicon` 依赖它；
- `vite.config.ts` 加了生成许可证清单的插件。

## 应用后验证
```powershell
pytest -q                                          # 后端：不应再引用 frontend.html
cd aims-web; npm test; npm run build; cd ..        # 前端
python aims-web/tools/coverage.py                  # 缺口为 0
.\build\build_x64.ps1                             # 完整打包
tools\Windows-Acceptance.ps1 -Setup <新安装包>     # 建议同时测全新安装和“从 1.1 升级”两种情况
```

## 风险点
- **升级验收一定要测**：先装 1.1，再装 1.2，确认 `C:\Program Files\AIMS\frontend.html` 和 `cores\vendor\*.js` 已经被删除，而 `cores\vendor\ai\*.json` 还在。
- **CSP 收紧**：如果现场有人往页面里加过自定义内联脚本（比如统计代码），1.2 起会被浏览器拦截。正确做法是写成外部 JS 文件。
- **外部集成**：如果有外部系统直接访问 `http://…/cores/xxx.js` 或 `/cores/ai/*.json`，1.2 起会返回 404。规则包内容请改用需要登录的 `GET /api/v1/ai/cores/{id}/content` 获取。
