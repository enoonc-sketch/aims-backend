# Changelog — 安全加固（2.0.0-c → 2.0.0-c-sec6）

日期：2026-11-26  ·  43 个文件，+1154 / −152 行  ·  ⚠️ 尚未在 CI 编译验证

## 应用方式
补丁路径相对于 C++ 工程根目录（仓库里的 `cpp/`）：
```bash
git checkout qt-fullrewrite
git apply --check --directory=cpp aims-security-hardening.patch
git apply --directory=cpp aims-security-hardening.patch
```

## 升级注意（Breaking / 行为变化）
- **开发账号**：非生产环境下，`HOST` 不是回环地址时，`admin/admin123` 不再可用。
- **安装目录权限**：`ProgramData\AIMS` 和 `Config` 对普通用户只读；`aims.env`、`first-login.txt` 仅管理员/SYSTEM 可读。普通用户在网络设置页保存配置会提示需要管理员权限。
- **随机数失败即报错**：系统随机源不可用时，生成密钥/盐/令牌直接抛异常，不再降级。
- **写接口权限收紧**：外部数据源/数据库/缺口（9 个）需 `communication.write`；设默认模板、收藏模板需 `template.write`。原先只有登录权限的 viewer/operator 会得到 403。
- **只读接口按页面授权**：98 个 GET 接口需对应 `page.*` 权限。内置角色已有全部页面，升级后默认不受影响。
- **编译警告增多**：开启 `/W4`、`-Wextra` 等；`/Qspectre` 需要 MSVC Spectre 库。

## Security
### 密码学 / 随机数
- 新增 `backend/src/secure_random.h`：基于 OpenSSL `RAND_bytes`，拒绝采样（无模偏差），失败即抛异常。
- 修复 **[高]** `config.cpp` 读不到 `/dev/urandom`（Windows 必然）时用 `srand(time)+rand()` 生成开发 `SECRET_KEY` → JWT 可伪造。
- JWT `jti`、首个管理员口令改用 CSPRNG；bcrypt 盐不再降级到 `std::random_device`。
- 网关 `X-Gateway-Key` 改为常量时间比较（`CRYPTO_memcmp`）。

### 认证与授权
- 开发账号仅在回环监听时启用（`config.h`）。
- 新增 `require_page()`，98 个只读接口按页面授权。
- 11 个写接口补上权限码检查（外部数据 9 个、模板 2 个）。

### 安装器
- `Write-AimsConfig.ps1`：随机串无偏差；`icacls` 收紧密钥文件 ACL。
- `AIMS-Qt.iss`：数据根目录与 Config 目录去掉 `users-modify`。

### 构建加固
- CMake `AIMS_HARDENING`（默认 ON）：MSVC `/guard:cf /sdl /GS /Qspectre /DYNAMICBASE /HIGHENTROPYVA /NXCOMPAT /CETCOMPAT`；GCC/Clang 栈保护、`_FORTIFY_SOURCE=3`、`_GLIBCXX_ASSERTIONS`、PIE、full RELRO、noexecstack。
- `AIMS_SANITIZERS`（默认 OFF）：ASan + UBSan。

## Added
- 前端按 `/auth/me` 的 `pages` 隐藏无权页面；403 统一状态栏提示并自动重新同步导航；登录前默认拒绝。
- CI `cpp-security.yml`：ASan/UBSan 全量测试、CodeQL、gitleaks、OSV 依赖扫描、路由权限检查；每周一 02:00（北京时间）定时运行。
- `cpp-stage6-windows.yml`：最小权限、超时、并发取消；“不安全生产配置必须拒绝启动”门禁（5 种）；onnxruntime 包 SHA256 记录/固定（`ORT_NUPKG_SHA256`）；安装包 SHA256。
- `dependabot.yml`：每周更新 Actions。
- `tests/check_route_auth.py`：251 个路由，所有接口必须有权限/页面/超管检查，否则 CI 失败（白名单需写理由）。
- `tests/test_authz.cpp`（`aims_authz_test`）：16 个用例，覆盖 401/403/放行、被拒不改数据、审计 denied、网关密钥、页面权限。
- 前端 Qt 测试：`pagesParse`、`pageIdsMatchNav`。
- `SECURITY.md`：完整审查记录与待办。

## 已知限制 / 待办
- 无对象级（行级）数据隔离：有写权限即可改任何人的工单、资产。
- 页面间数据依赖：只授部分页面时，部分下拉框可能为空。
- 前后端为本机 HTTP；开放局域网需加 TLS。
- 解析器（table_import / pdf_text / modbus）尚未做深入审查和 fuzz。
- 发布包尚未代码签名。

## 首次合并检查清单
- [ ] Windows CI 编译通过、`ctest` 全绿（含 `aims_authz_test`、`frontend_qt_test`）
- [ ] `cpp-security` 各任务通过（CodeQL 需开启 Code scanning）
- [ ] 安全门禁 5 种配置均被拒绝
- [ ] 把日志中的 onnxruntime SHA256 填入仓库变量 `ORT_NUPKG_SHA256`
- [ ] 在安装好的 Windows 上用普通用户验证：无法读取 `aims.env`
- [ ] 建一个只授部分页面的角色，手工验证导航与 403 提示
