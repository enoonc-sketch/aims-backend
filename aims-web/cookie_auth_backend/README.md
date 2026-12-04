# 后端补丁（1.3）：网页会话改 HttpOnly Cookie

对应工业测试 IND-08 残留风险：令牌存在 localStorage，页面一旦被注入脚本就能被整份偷走。

## 覆盖文件（`files/` → 仓库根目录）
| 文件 | 改动 |
|---|---|
| `app/core/auth_cookies.py`（新） | Cookie 名称、属性、CSRF 双提交校验 |
| `app/api/deps.py` | 没有 Bearer 时读 `aims_at` Cookie；写请求校验 CSRF，失败 403 `csrf_failed` |
| `app/api/v1/auth.py` | 登录/刷新/改密在请求头 `X-AIMS-Cookie-Auth: 1` 时改发 Cookie、响应体令牌置空；刷新可从 Cookie 取令牌（需 CSRF）；退出清 Cookie；`/auth/ui-state` 认 Cookie |
| `app/schemas/auth.py` | `RefreshRequest.refresh_token` 改为可选 |
| `app/core/middleware.py` | 审计中间件从 Cookie 也能识别用户 |
| `tests/test_cookie_auth.py`（新） | 7 个用例 |

`deps.py`、`auth.py` 已同步到 `test_mode_backend/files/`（两份相同）；`retire_legacy/step1`、`step2` 的 `main.py` CORS `allow_headers` 已加 `X-CSRF-Token`、`X-AIMS-Cookie-Auth`。

## Cookie
| 名称 | 内容 | 属性 |
|---|---|---|
| `aims_at` | 访问令牌 | HttpOnly, SameSite=Strict, Path=/api |
| `aims_rt` | 刷新令牌 | HttpOnly, SameSite=Strict, Path=/api/v1/auth |
| `aims_csrf` | 随机值 | 可读, SameSite=Strict, Path=/ |

HTTPS / `REQUIRE_HTTPS` 时都加 `Secure`。

## 兼容性
- Tauri 客户端、脚本、CLI、自检不带 `X-AIMS-Cookie-Auth`，仍用 JSON 令牌 + Bearer，不变。
- 网页界面升级：首次打开时把 localStorage 里的旧刷新令牌换成 Cookie，随即删除明文令牌，不掉线。
- 同时有 Bearer 和 Cookie 时 Bearer 优先；Bearer 请求不检查 CSRF。
- `/legacy` 旧界面（1.1 可选）仍用 localStorage；1.2 删除后只剩 Cookie。

## 限制
- 被注入的脚本仍能在页面打开期间借用会话发请求（所有 Cookie 方案都如此），但拿不走令牌；挡注入本身靠 1.2 的 CSP（去 unsafe-inline）。
- 用“自定义 API 端点”跨源访问时，要把页面来源加进 `CORS_ORIGINS`，且需 HTTPS，否则浏览器不带 SameSite Cookie。
