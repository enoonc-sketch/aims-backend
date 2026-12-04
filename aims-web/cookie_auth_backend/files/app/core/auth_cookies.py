"""浏览器会话改用 HttpOnly Cookie（1.3，测试报告 IND-08 残留风险）。

为什么：令牌放在 localStorage 里，页面一旦被注入脚本（XSS）就能把令牌整个偷走、拿到别的机器上用。
放进 HttpOnly Cookie 后脚本读不到令牌，只能在本页内借用会话，关掉页面就没了。

约定
- 只有请求头带 ``X-AIMS-Cookie-Auth: 1`` 的登录 / 刷新 / 改密才改发 Cookie（网页界面会带）；
  不带的调用方（Tauri 客户端、脚本、CLI、旧版界面、自检）照旧拿 JSON 里的令牌、用 Bearer，行为不变。
- 发 Cookie 时响应体里的 access_token 置空、refresh_token 置 null，令牌不再出现在 JS 可见的地方。
- 三个 Cookie：
    aims_at   访问令牌   HttpOnly  Path=/api           SameSite=Strict
    aims_rt   刷新令牌   HttpOnly  Path=/api/v1/auth   SameSite=Strict（只有认证接口收得到）
    aims_csrf 防 CSRF    可读       Path=/              SameSite=Strict
  HTTPS（或 REQUIRE_HTTPS 生效）时加 Secure。
- 防 CSRF：用 Cookie 认证的**写请求**（非 GET/HEAD/OPTIONS）必须带请求头 ``X-CSRF-Token``，值等于 aims_csrf
  （双提交）。再加上 SameSite=Strict，别的网站无法替用户发写请求。Bearer 请求不受影响。
- 两种凭据同时出现时 Bearer 优先。
"""
from __future__ import annotations

import hmac
import secrets
from http.cookies import SimpleCookie

from app.core.config import settings

ACCESS = "aims_at"
REFRESH = "aims_rt"
CSRF = "aims_csrf"
OPT_IN_HEADER = "x-aims-cookie-auth"
CSRF_HEADER = "x-csrf-token"
CSRF_FAILED = "csrf_failed"
ACCESS_PATH = "/api"
REFRESH_PATH = "/api/v1/auth"
SAFE_METHODS = {"GET", "HEAD", "OPTIONS"}


def wants_cookies(request) -> bool:
    return request.headers.get(OPT_IN_HEADER) == "1"


def _secure(request) -> bool:
    return bool(settings.https_required) or request.url.scheme == "https"


def access_from_cookie(request) -> str | None:
    return request.cookies.get(ACCESS) or None


def refresh_from_cookie(request) -> str | None:
    return request.cookies.get(REFRESH) or None


def csrf_ok(request) -> bool:
    if request.method.upper() in SAFE_METHODS:
        return True
    cookie = request.cookies.get(CSRF) or ""
    header = request.headers.get(CSRF_HEADER) or ""
    return bool(cookie) and hmac.compare_digest(cookie, header)


def set_auth_cookies(response, request, tokens):
    """把令牌写进 Cookie，返回去掉令牌的响应体（保留 expires_in、must_change_password）。"""
    sec = _secure(request)
    rt_age = int(tokens.refresh_expires_in or 0) or None
    response.set_cookie(ACCESS, tokens.access_token, max_age=int(tokens.expires_in), path=ACCESS_PATH,
                        httponly=True, secure=sec, samesite="strict")
    if tokens.refresh_token:
        response.set_cookie(REFRESH, tokens.refresh_token, max_age=rt_age, path=REFRESH_PATH,
                            httponly=True, secure=sec, samesite="strict")
    response.set_cookie(CSRF, secrets.token_urlsafe(32), max_age=rt_age, path="/",
                        httponly=False, secure=sec, samesite="strict")
    return tokens.model_copy(update={"access_token": "", "refresh_token": None})


def clear_auth_cookies(response, request=None) -> None:
    sec = _secure(request) if request is not None else False
    for name, path, http_only in ((ACCESS, ACCESS_PATH, True), (REFRESH, REFRESH_PATH, True), (CSRF, "/", False)):
        response.delete_cookie(name, path=path, secure=sec, httponly=http_only, samesite="strict")


def access_from_scope(scope) -> str | None:
    """ASGI 中间件（审计）用：从原始 Cookie 头取访问令牌。"""
    for k, v in scope.get("headers", []):
        if k == b"cookie":
            try:
                c = SimpleCookie()
                c.load(v.decode("latin-1"))
                if ACCESS in c:
                    return c[ACCESS].value or None
            except Exception:  # noqa: BLE001 - 畸形 Cookie 头当作没有
                return None
    return None
