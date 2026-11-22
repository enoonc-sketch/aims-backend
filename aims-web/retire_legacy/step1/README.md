# 下线旧版前端 · 第 1 步（1.1.0）：完整文件

`files/` 里是改好的**完整文件**，按仓库原路径存放，直接覆盖即可。`step1.patch` 是同样内容的统一 diff，可以用 `git apply` 应用。
两种方式选一种，**不要两种都用**。

## 改了什么
| 文件 | 改动 |
|---|---|
| `app/main.py` | 新增 `WEB_DIST` 查找（规则和 frontend.html 一样，支持 `AIMS_ROOT`、EXE 目录、`_MEIPASS`），挂载到 `/app/`。`index.html` 不缓存，`assets/*` 长缓存。`/ui` 改为 307 跳到 `/app/`。`/legacy` 只在 `AIMS_LEGACY_UI=1` 时注册。启动日志会写明用的是哪套界面 |
| `build_exe.spec` | 打包 `web_dist/`，**缺少就直接报错**，避免打出一打开就 404 的 EXE。过渡期 frontend.html 继续一起打包 |
| `installer/AIMS.iss` | 安装 `{app}\web_dist`。升级前用 `[InstallDelete]` 清掉旧的带哈希资源，卸载时一并删除。frontend.html 加了 `skipifsourcedoesntexist` |
| `build/build_x64.ps1` | 第 4 步改为：检查 Node 和 `package-lock.json` → `npm ci` → `npm test` → `npm run build` → 写入 `web_dist/version.txt` → 外链检查（发现外链就中止构建）→ 接口覆盖检查。构建报告加了 `web_dist_size_mb`。旧的 `cores/vendor/*.js` 不再是必需文件 |
| `app/deploy/doctor.py` | “安装文件”检查从 frontend.html 改成 `web_dist/index.html` |
| `app/deploy/conf.py` | 首次登录说明里的地址从 `/frontend.html` 改为 `/ui` |
| `app/deploy/paths.py` | 目录布局注释同步更新 |
| `app/api/v1/system.py` | `/system/components` 报告 `Web UI (aims-web)`，版本号读取 `version.txt`；旧版另列一项，显示“已启用”或“已关闭” |
| `tools/Windows-Acceptance.ps1` | 检查 `web_dist\index.html` 和 assets 里的 JS。“主界面可访问”改为：跟随跳转 → 找到入口脚本 → 下载入口脚本（≥20 KB）→ 检查 `no-cache`。旧规则是页面大于 5 KB，新 index.html 只有约 1 KB，会被误判失败。另新增“`/legacy` 默认返回 404”一项 |
| `tests/test_external_data.py`、`tests/test_robustness.py` | 原来断言 `/ui` 返回旧 HTML，改成断言跳转到新版，以及 index.html 引用了 favicon |
| `tests/test_legacy_ui_switch.py`（新增） | 6 个用例：根路径返回、`/legacy` 默认 404、开关的取值解析、缓存头、组件清单、doctor 检查项 |

### 简易打包脚本、Linux、Docker（补充）
| 文件 | 改动 |
|---|---|
| `build_web.bat`（新增） | 公共前端构建：检查 Node → `npm ci`（没有锁文件时用 `npm install`）→ `npm run build` → 确认 `web_dist\index.html` 存在。构建机没有 Node 但已有 `web_dist\` 时，设 `AIMS_SKIP_WEB_BUILD=1` 跳过。为了 GBK 环境下的 cmd，**整个文件只用 ASCII 字符** |
| `build_exe.bat` | 第 3 步从“找一个 *.html 改名成 frontend.html”改为调用 `build_web.bat`，失败就停止。命令行兜底打包时改带 `web_dist`；frontend.html 只在存在时才带上 |
| `build_onefile.bat` | 同上。单文件 EXE 运行时 web_dist 解压到 `_MEIPASS`，`_find_web_dist` 已经覆盖这个位置；也不再把 frontend.html 复制到 dist 目录 |
| `BUILD_SIMPLE.bat` | 同上 |
| `installer/AIMS-Backend.iss` | 只改了一行注释（它打包的是整个 dist 目录，web_dist 已经在里面） |
| `packaging/linux/install.sh` | 复制 `web_dist/` 到安装目录；源码包里没有 web_dist 时，如果装了 Node 就现场构建（`AIMS_REBUILD_WEB=1` 强制重建），否则报错退出。frontend.html 改为可选 |
| `Dockerfile` | 多阶段构建：先在 `node:20-slim` 里编译前端，最终镜像只复制 `web_dist/`，不含 Node；不再复制 frontend.html |
| `.dockerignore` | 忽略 `aims-web/node_modules`、测试报告和本地 `web_dist` |
| `packaging/README.md` | 补充上面几种打包方式的说明 |

`START_BUILD.bat`、`build_exe_lite.bat`、`build_installer.bat` 都是调用 `build_exe.bat`，自动生效，不用改。

**不用改的地方**：托盘（`/ui` 和深链接都不变）、`network_config.py` 生成的访问地址、`run_standalone.py`、`app/cli/setup.py`、`middleware.py` 里关于不限流的注释。

## 应用步骤
```powershell
# 在仓库根目录
Copy-Item -Recurse -Force aims-web\retire_legacy\step1\files\* .      # 或：git apply aims-web\retire_legacy\step1\step1.patch
cd aims-web; npm install; cd ..                                           # 生成 package-lock.json 并提交
cd aims-web; npm run build; cd ..                                         # 生成 web_dist/
pytest -q                                                                 # 后端测试（旧前端静态测试此时仍在，仍应通过）
.\build\build_x64.ps1                                                    # 完整打安装包
```

## 回退
现场遇到问题时，在 `C:\ProgramData\AIMS\Config\aims.env` 里加一行 `AIMS_LEGACY_UI=1`，然后在托盘里重启服务，再打开 `http://127.0.0.1:<端口>/legacy` 就能用旧版。
`/ui` 仍然跳新版，避免两套界面混用。

## 注意
- 构建机需要装 **Node.js 20+**，目标机不需要。CI 里 `build-installer.yml` 要加 `actions/setup-node`，见 `ci/build-workflows.patch.md`。
- 所有打包方式（`build_x64.ps1`、三个 bat、Linux、Docker）现在都会自动编译前端，不需要手动先跑 `npm run build`。
- 13 个旧前端静态测试这一步**不删**，因为 frontend.html 还在。等第 2 步删除文件时，按 `../03-tests.md` 一起处理。
