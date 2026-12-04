"""测试账号的请求级闸门（复测报告：test_admin_active 只看配置里的 HOST）。

settings.test_admin_active 只检查配置项 HOST。EXE / 托盘启动器（run_standalone.py）确实用 HOST 作绑定地址，
Linux 服务也写死 127.0.0.1，这两种都安全；但 Dockerfile 写死 --host 0.0.0.0，手工 `uvicorn --host 0.0.0.0` 也一样——
这时 HOST 仍是默认的 127.0.0.1，配置校验放行，服务却监听在所有网卡上。

所以在请求层再加一道：测试模式开着时，**测试账号只接受来自回环地址、且本机地址也是回环的连接**。
  - 判断依据是 ASGI scope 里真实的 client / server 地址，不看 X-Forwarded-For（反代后面的请求一律当作非本机）；
  - 不满足就当这个账号不存在：登录返回和"用户名或密码错误"一样的 401；已签发令牌的请求返回 401。
  - 同时 /auth/test-mode 对非本机请求一律报告 enabled=false，局域网里的人连按钮都看不到。
"""
from __future__ import annotations

import ipaddress
from typing import Any

TEST_USERNAMES = frozenset({"admin", "operator", "maintainer", "engineer", "viewer"})


def _is_loopback(host: str | None) -> bool:
    if not host:
        return False
    h = host.strip().lower().strip("[]")
    if h in ("localhost", "testclient", "testserver"):   # Starlette TestClient 的占位地址
        return True
    try:
        return ipaddress.ip_address(h).is_loopback
    except ValueError:
        return False


def scope_is_local(scope: dict[str, Any]) -> bool:
    """连接两端都是回环地址才算本机。经过反向代理（有 X-Forwarded-For / Forwarded）一律不算。"""
    client = (scope.get("client") or (None, None))[0]
    server = (scope.get("server") or (None, None))[0]
    for k, _v in scope.get("headers") or []:
        if k.lower() in (b"x-forwarded-for", b"forwarded", b"x-real-ip"):
            return False
    return _is_loopback(client) and _is_loopback(server)


def test_account_allowed(request, username: str | None) -> bool:
    """测试账号（密码=用户名的那几个）在这次请求里能不能用。非测试用户名恒为 True。"""
    from app.core.config import settings

    if not username or username.lower() not in TEST_USERNAMES:
        return True
    if not settings.test_admin_active:
        return True          # 测试模式关：这些账号走正常账号逻辑（弱口令的已被启动时停用）
    return scope_is_local(request.scope)
