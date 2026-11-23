"""网络配置业务逻辑（阶段 F：自 app/api/v1/system.py 下沉）。

aims.env 的网络项读写、网络诊断、DNS 与网关连通性检测。行为与拆分前一致。
"""
from __future__ import annotations

from fastapi import Depends, HTTPException, Request
from sqlalchemy import select
from sqlalchemy.orm import Session

from app.api.deps import get_current_superuser, get_db
from app.models.system import User
from app.services.audit import record_audit


def net_running() -> dict:
    import os as _os
    from app.core.config import settings as _s

    return {"HOST": _os.environ.get("HOST", "127.0.0.1"), "PORT": _os.environ.get("PORT", "8000"),
            "ALLOWED_HOSTS": _s.ALLOWED_HOSTS or "", "CORS_ORIGINS": _s.CORS_ORIGINS or "",
            "TRUSTED_PROXY_IPS": _s.TRUSTED_PROXY_IPS or "",
            "HTTP_PROXY": _os.environ.get("HTTP_PROXY", _os.environ.get("http_proxy", "")),
            "HTTPS_PROXY": _os.environ.get("HTTPS_PROXY", _os.environ.get("https_proxy", "")),
            "NO_PROXY": _os.environ.get("NO_PROXY", _os.environ.get("no_proxy", ""))}


def get_network_config(_: User = Depends(get_current_superuser)):
    from app.services import network_config as nc

    return nc.snapshot(net_running())


def put_network_config(payload: dict, request: Request, db: Session = Depends(get_db),
                       actor: User = Depends(get_current_superuser)):
    from app.services import network_config as nc

    values = payload.get("values") if isinstance(payload.get("values"), dict) else None
    if not values:
        raise HTTPException(status_code=422, detail="请求体应为 {values: {...}, confirm_lan: bool}")
    try:
        current = nc.read_file_values()
    except Exception:  # noqa: BLE001
        current = {}
    try:
        clean = nc.normalize(values, current={**nc.DEFAULTS, **current},
                             test_admin=bool(getattr(settings_mod(), "TEST_ADMIN_DEFAULT", False)),
                             confirm_lan=bool(payload.get("confirm_lan")))
    except nc.NetworkConfigError as e:
        raise HTTPException(status_code=422, detail={"message": "网络配置不合法，未保存", "errors": e.errors})
    changes = {k: {"old": current.get(k, nc.DEFAULTS[k]), "new": v} for k, v in clean.items()
               if str(current.get(k, nc.DEFAULTS[k])) != v}
    if changes:
        try:
            nc.write_values({k: c["new"] for k, c in changes.items()})
        except PermissionError:
            raise HTTPException(status_code=500, detail="没有权限写配置文件 aims.env：请以管理员身份运行 tools\\Edit-AimsConfig.ps1，"
                                                       "或让后端以执行安装的同一账号运行")
        record_audit(db, user_id=actor.id, action="NETWORK_CONFIG_UPDATE", entity="aims.env",
                     entity_id=",".join(sorted(changes))[:50], detail={"changes": changes},
                     ip_address=request.client.host if request.client else None)
        db.commit()
    snap = nc.snapshot(net_running())
    return {"changed": sorted(changes), "restart_required": bool(snap["pending_restart"]), **snap}


def test_network(payload: dict | None = None, request: Request = None, db: Session = Depends(get_db),
                 actor: User = Depends(get_current_superuser)):
    """网络诊断：本机端口、网卡、DNS、代理可达；可选 target=主机:端口（只做 TCP 握手）。
    target 走与通讯测试同一套校验：已登记的网关/TAG 地址、本机、公网地址才允许，防止被当成内网端口扫描器。"""
    from app.services import network_config as nc
    from app.services.ssrf_guard import SSRFError, check_probe_target

    payload = payload or {}
    vals = {**nc.DEFAULTS, **safe_file_values(nc)}
    vals.update({k: v for k, v in (payload.get("values") or {}).items() if k in nc.KEYS and isinstance(v, str)})
    proxies = {urlparse_host(vals.get("HTTP_PROXY")), urlparse_host(vals.get("HTTPS_PROXY"))} - {None}

    def allowed(host: str, port: int) -> str:
        if host in proxies:
            return host
        try:
            return check_probe_target(db, host, port)
        except SSRFError as e:
            raise ValueError(str(e))
    checks = nc.diagnose(vals, target=payload.get("target"), target_allowed=allowed)
    record_audit(db, user_id=actor.id, action="NETWORK_TEST", entity="network",
                 detail={"target": payload.get("target")},
                 ip_address=request.client.host if request and request.client else None)
    db.commit()
    return {"checks": checks, "ok": not any(c["status"] == "fail" for c in checks)}


def network_dns(payload: dict, _: User = Depends(get_current_superuser)):
    """网络检测工具：DNS 查询（只解析，不连接）。"""
    from app.services import network_config as nc

    names = payload.get("names") if isinstance(payload.get("names"), list) else [payload.get("name")]
    names = [str(n) for n in names if n][:10]
    if not names:
        raise HTTPException(status_code=422, detail="请提供 name 或 names（最多 10 个）")
    return {"results": [nc.dns_lookup(n) for n in names]}


def network_check_gateways(request: Request, db: Session = Depends(get_db),
                           actor: User = Depends(get_current_superuser)):
    """网络检测工具：并发检测全部已登记网关的连通性（TCP 握手，每个最多 2 秒，最多 200 个）。
    目标只来自网关表，不接受任意地址，不构成端口扫描面。"""
    from app.models.device import Gateway
    from app.services import network_config as nc

    rows = db.scalars(select(Gateway).order_by(Gateway.id).limit(200)).all()
    gws = [{"id": g.id, "code": g.gateway_code, "name": g.name, "ip_address": g.ip_address,
            "port": g.port, "protocol": g.protocol, "status": g.status} for g in rows]
    results = nc.check_gateways(gws)
    record_audit(db, user_id=actor.id, action="NETWORK_GATEWAY_CHECK", entity="gateways",
                 detail={"count": len(results), "unreachable": [r["code"] for r in results if not r["ok"]][:50]},
                 ip_address=request.client.host if request.client else None)
    db.commit()
    return {"results": results, "total": len(results), "reachable": sum(1 for r in results if r["ok"])}


def safe_file_values(nc) -> dict:
    try:
        return nc.read_file_values()
    except Exception:  # noqa: BLE001
        return {}


def urlparse_host(v):
    from urllib.parse import urlparse as _u
    return _u(v).hostname if v else None


def settings_mod():
    from app.core.config import settings as _s
    return _s
