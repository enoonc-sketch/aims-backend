# 其他引用 frontend.html 的地方

扫描结果（`/ui` 地址本身不用改，只改"文件是否存在"的检查和打包清单）：

| 文件 | 现在 | 改为 |
|---|---|---|
| `app/deploy/doctor.py` | 检查 `layout.root / "frontend.html"` 是否存在 | 检查 `layout.root / "web_dist" / "index.html"` |
| `app/deploy/paths.py` | 注释写"frontend.html 单文件界面" | 改成 `web_dist/  新前端（Vue 构建产物）` |
| `app/deploy/conf.py` | 首次登录说明里写 `http://127.0.0.1:{port}/frontend.html` | 改成 `http://127.0.0.1:{port}/ui` |
| `app/api/v1/system.py` `/system/components` | 报告 `Frontend (单文件应用)` = frontend.html | 改为报告 `web_dist/index.html`，版本读 `web_dist/version.txt`（构建时写入） |
| `build_exe.spec` | `datas` 打包 `frontend.html` | 删掉这一项（`web_dist` 已在上一步补丁里加入） |
| `build/build_x64.ps1` | `throw "缺少 frontend.html"`、外链检查 | 改成检查 `web_dist\index.html`；外链检查对 `web_dist\*.html` 做（Vite 产物不含外链，应当通过） |
| `installer/AIMS.iss` | `Source: "..\frontend.html"` 和卸载项 | 换成 `Source: "..\web_dist\*"; DestDir: "{app}\web_dist"; Flags: ignoreversion recursesubdirs`；卸载项改为 `Type: filesandordirs; Name: "{app}\web_dist"`。**保留**一条 `Type: files; Name: "{app}\frontend.html"`，升级安装时清掉旧文件 |
| `tools/Windows-Acceptance.ps1` | 检查 `frontend.html` 存在；`/ui` 返回 200 | 检查 `web_dist\index.html`；`/ui` 改为接受 307 跳转后 `/app/` 返回 200（`Invoke-WebRequest` 默认跟随跳转，一般不用改） |
| `BUILD_SIMPLE.bat`、`build_exe.bat`、`build_onefile.bat`、`packaging/linux/install.sh` | 复制 / 检查 frontend.html | 换成先 `npm run build`，复制 `web_dist` 目录 |
| `tools/check_frontend_escaping.py`、`tools/full_function_test.py` | 扫描 frontend.html | 删除（由 aims-web 的 Vitest/Playwright 接替） |

`app/core/middleware.py` 里"/ui 不限流"的注释、`app/core/config.py` 里"同源 /ui"的注释仍然成立，不用改。
