# 后端接入补丁

1. `main.py.patch`：在 `/app/` 挂载新前端（找不到 `web_dist` 就跳过，旧版 `/ui` 不变），`GET /` 里多返回一个 `app` 字段。
2. `build_exe.spec.patch`：把 `web_dist/` 打进 EXE。
3. 构建顺序：`cd aims-web && npm ci && npm run build` → 回到仓库根目录 → 原有的 `build\build_x64.ps1`。
   建议在 `build_x64.ps1` 打包前加一步：
   ```powershell
   Push-Location aims-web; npm ci; npm run build; Pop-Location
   if (-not (Test-Path web_dist\index.html)) { throw "web_dist missing" }
   ```
4. Inno Setup（`installer/AIMS.iss`）的 `[Files]` 要加一行：
   `Source: "..\web_dist\*"; DestDir: "{app}\web_dist"; Flags: recursesubdirs ignoreversion`
5. 如果启用了 CSP 中间件：Element Plus 用到内联样式，`style-src` 要允许 `'unsafe-inline'`（脚本不需要）。

验证：启动后访问 `http://127.0.0.1:8000/app/`。旧版 `/ui` 继续可用，没迁移的页面占位页会链接过去。
