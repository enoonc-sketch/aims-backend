# 下线旧版前端 frontend.html

**前提**：新前端在现场跑过至少一个完整周期（建议 2 周），CI 全绿，`python aims-web/tools/coverage.py` 缺口为 0。

## 分两步，可随时回退

**第 1 步：切换（发一个版本，例如 1.1.0）**
1. 打 `01-main.py.patch`：`/ui` 改为 307 跳到 `/app/`。托盘、安装说明、网络设置、局域网地址里的 `http://…/ui` 都不用改。
2. 旧版暂时保留在 `/legacy`，但默认关闭；现场需要回退时，在 `aims.env` 里加 `AIMS_LEGACY_UI=1` 后重启服务即可。
3. 托盘的深链接 `#dev/<编号>`、`#alarm`、`#sys/advanced` 由新前端自动改写（`tests/legacy-route.spec.ts` 覆盖）。

**第 2 步：删除（下一个版本，例如 1.2.0）**
1. 删除 `frontend.html`、`l06-dry-frontend.html`、`cores/vendor/chart*.js` 和 `xlsx.full.min.js`。确认 `/cores` 下没有其他使用方后再删，AI 规则包仍在 `cores/vendor/ai/`，不要删。
2. 删掉 `main.py` 里 `/legacy` 那段代码，以及 `FRONTEND_PATH` / `_find_frontend()`。
3. 按 `02-other-code.md` 修改打包和部署脚本。
4. 按 `03-tests.md` 处理旧测试。

## 风险点
- **升级安装**：`AIMS.iss` 要保留清理 `{app}\frontend.html` 的卸载项，否则旧文件残留在安装目录，doctor 检查可能误报。
- **浏览器缓存**：旧版是单个 HTML，没有缓存问题；新版的 `assets/*.js` 文件名带哈希，`index.html` 需要加 `Cache-Control: no-cache`。在 `StaticFiles` 外面包一层中间件，或在 `main.py` 里给 `/app/` 和 `/app/index.html` 单独加响应头。
- **离线环境**：Vite 产物不引用外部资源（字体、CDN 都没有），可以用 `build_x64.ps1` 已有的外链检查对 `web_dist` 复核一遍。


---
**已就绪**：`step1/`（1.1 切换，可回退）和 `step2/`（1.2 删除，含 `apply_step2.ps1` 一键脚本）。各自目录下的 README 写了具体步骤。
