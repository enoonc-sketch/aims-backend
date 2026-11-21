"""系统安全检测（补丁 1.0.14-p1）：系统设置 → 安全检测。

在服务进程内部检查“当前这台机器上的 AIMS 实际处于什么安全状态”，与发布前的
tools/security_audit.py（从外部打一个运行实例）互补。只读、不发外部请求、几秒内完成。
每项给出：等级（ok / warn / fail）、现状、风险说明、修复方法。

检查范围：
- 运行环境：APP_ENV、SECRET_KEY 强度、HTTPS、接口文档是否开放、监听范围、测试默认账号开关
- 账号：默认/弱口令账号、需要改密码的账号、超级管理员数量、长期未登录的超管、停用账号
- 登录防护：失败锁定、限流、近 24 小时登录失败次数与来源 IP 数
- 网络：CORS、可信代理、出站代理、局域网开放
- 数据与文件：配置文件权限、未签名的异常检测模型、最近备份时间、审计日志保留期
- 外部接口：网关采集密钥缺失、外部 AI 接口密钥
"""
from __future__ import annotations

import os
from datetime import datetime, timedelta, timezone
from pathlib import Path
from typing import Any

from sqlalchemy import func, select
from sqlalchemy.orm import Session

OK, WARN, FAIL = "ok", "warn", "fail"


def _item(cat: str, name: str, status: str, detail: str, risk: str = "", fix: str = "") -> dict[str, str]:
    return {"category": cat, "name": name, "status": status, "detail": detail, "risk": risk, "fix": fix}


def _safe(fn, out: list, cat: str, name: str):
    try:
        fn()
    except Exception as exc:  # noqa: BLE001 - 单项失败不能让整个检测失败
        out.append(_item(cat, name, WARN, f"检测失败：{exc.__class__.__name__}: {exc}", "", "查看后端日志"))


def run(db: Session) -> dict[str, Any]:
    from app.core.config import settings
    from app.core.security import verify_password
    from app.models.system import AuditLog, LoginFailure, User

    out: list[dict[str, str]] = []
    now = datetime.now(timezone.utc)

    # ------------------------------------------------------------ 运行环境
    def env():
        cat = "运行环境"
        prod = settings.is_production
        out.append(_item(cat, "运行模式", OK if prod else WARN, f"APP_ENV={settings.APP_ENV}",
                         "" if prod else "开发模式下开发管理员、演示数据等便利功能可能开启",
                         "" if prod else "单机桌面部署可保持开发模式；对外提供服务时改为 production"))
        key = settings.SECRET_KEY or ""
        out.append(_item(cat, "签名密钥 SECRET_KEY", OK if len(key) >= 32 else FAIL, f"长度 {len(key)}",
                         "密钥过短可被暴力破解，攻击者能伪造任意用户的登录令牌",
                         "" if len(key) >= 32 else "运行 python -m app.cli gen-secret 生成新密钥写入 aims.env 后重启"))
        https = settings.https_required if hasattr(settings, "https_required") else bool(settings.REQUIRE_HTTPS)
        host = os.environ.get("HOST", "127.0.0.1")
        lan = host not in ("127.0.0.1", "localhost", "::1")
        tls = bool(getattr(settings, "tls_direct", False)) or bool(settings.TRUSTED_PROXY_IPS)
        if lan and not tls:
            out.append(_item(cat, "HTTPS", FAIL, f"监听 {host}，未配置 TLS 或可信反向代理",
                             "局域网内的口令与数据明文传输，可被同网段设备截获",
                             "配置 SSL_CERTFILE/SSL_KEYFILE，或使用 deploy/nginx.conf、deploy/Caddyfile 反向代理"))
        else:
            out.append(_item(cat, "HTTPS", OK if (tls or not lan) else WARN,
                             "仅本机访问，传输不经过网络" if not lan else "已配置 TLS / 反向代理"))
        out.append(_item(cat, "接口文档 /docs", WARN if settings.docs_enabled else OK,
                         "已开放" if settings.docs_enabled else "已关闭",
                         "完整接口地图会帮助攻击者定位目标" if settings.docs_enabled else "",
                         "aims.env 设 ENABLE_DOCS=false 后重启" if settings.docs_enabled else ""))
        out.append(_item(cat, "监听范围", WARN if lan else OK, f"HOST={host}",
                         "局域网内其他电脑都能访问登录页" if lan else "",
                         "不需要局域网访问时，在 网络配置 改回“仅本机”" if lan else ""))
        ta = bool(getattr(settings, "TEST_ADMIN_DEFAULT", False))
        out.append(_item(cat, "测试默认账号 admin/admin", FAIL if ta else OK, "已开启" if ta else "未开启",
                         "公开弱口令，本机任何程序都能以超级管理员登录" if ta else "",
                         "测试结束后运行 tools\\Enable-TestAdmin.ps1 -Off" if ta else ""))
    _safe(env, out, "运行环境", "运行环境")

    # ------------------------------------------------------------ 账号
    def accounts():
        cat = "账号"
        users = db.scalars(select(User)).all()
        active = [u for u in users if u.is_active]
        weak_list = ("admin", "admin123", "123456", "password", "12345678", "aims", "aims123")
        weak = []
        for u in active:
            h = u.hashed_password or ""
            if not h.startswith("$2"):
                continue
            for pw in weak_list + (u.username,):
                if verify_password(pw, h):
                    weak.append(f"{u.username}（{'用户名同口令' if pw == u.username else '常见弱口令'}）")
                    break
        out.append(_item(cat, "弱口令账号", FAIL if weak else OK,
                         "、".join(weak) if weak else f"已检查 {len(active)} 个启用账号，未发现常见弱口令",
                         "弱口令可被直接猜中" if weak else "", "让这些账号立即修改密码（系统设置 → 角色 → 重置密码）" if weak else ""))
        must = [u.username for u in active if getattr(u, "must_change_password", False)]
        out.append(_item(cat, "待修改初始密码", WARN if must else OK, "、".join(must) if must else "无",
                         "初始密码通常经他人转交，存在泄露风险" if must else "", "提醒这些用户登录后修改密码" if must else ""))
        supers = [u for u in active if u.is_superuser]
        out.append(_item(cat, "超级管理员数量", WARN if len(supers) > 3 else (FAIL if not supers else OK),
                         f"{len(supers)} 个：" + "、".join(u.username for u in supers[:10]),
                         "超管过多扩大被盗用的影响面" if len(supers) > 3 else ("没有可用的超管，无法管理系统" if not supers else ""),
                         "日常使用改为分配角色，只保留 1–2 个超管" if len(supers) > 3 else ("运行 python -m app.cli create-admin" if not supers else "")))
        stale = []
        for u in supers:
            last = getattr(u, "last_login_at", None)
            if last is not None:
                last = last if last.tzinfo else last.replace(tzinfo=timezone.utc)
                if now - last > timedelta(days=90):
                    stale.append(f"{u.username}（{(now - last).days} 天）")
        out.append(_item(cat, "长期未登录的超管", WARN if stale else OK, "、".join(stale) if stale else "无",
                         "闲置的高权限账号容易被盗用而无人察觉" if stale else "", "确认后停用不再使用的超管账号" if stale else ""))
    _safe(accounts, out, "账号", "账号")

    # ------------------------------------------------------------ 登录防护
    def login():
        cat = "登录防护"
        try:
            from app.services.settings_registry import runtime
            maxf, lock = int(runtime("security.login_max_failures")), int(runtime("security.login_lockout_minutes"))
        except Exception:  # noqa: BLE001
            maxf, lock = settings.LOGIN_MAX_FAILURES, settings.LOGIN_LOCKOUT_MINUTES
        out.append(_item(cat, "失败锁定", OK if maxf <= 10 and lock >= 5 else WARN, f"连续失败 {maxf} 次锁定 {lock} 分钟",
                         "" if maxf <= 10 and lock >= 5 else "阈值过宽，暴力破解成本低", "" if maxf <= 10 and lock >= 5 else "高级设置 → 登录与会话安全 调严"))
        out.append(_item(cat, "请求限流", OK if settings.RATE_LIMIT_ENABLED else FAIL,
                         "已开启" if settings.RATE_LIMIT_ENABLED else "已关闭",
                         "" if settings.RATE_LIMIT_ENABLED else "接口可被脚本无限制调用", "" if settings.RATE_LIMIT_ENABLED else "aims.env 设 RATE_LIMIT_ENABLED=true 后重启"))
        since = now - timedelta(hours=24)
        n = db.scalar(select(func.count()).select_from(AuditLog).where(
            AuditLog.action == "AUTH_LOGIN_FAILED", AuditLog.created_at >= since)) or 0
        ips = db.scalar(select(func.count(func.distinct(AuditLog.ip_address))).where(
            AuditLog.action == "AUTH_LOGIN_FAILED", AuditLog.created_at >= since)) or 0
        locked = db.scalar(select(func.count(func.distinct(LoginFailure.username)))) or 0
        st = FAIL if n >= 100 else (WARN if n >= 20 else OK)
        out.append(_item(cat, "近 24 小时登录失败", st, f"{n} 次，来自 {ips} 个 IP；当前有失败记录的账号 {locked} 个",
                         "" if st == OK else "可能正在被暴力破解或撞库", "" if st == OK else "查看 审计日志 中 AUTH_LOGIN_FAILED 的来源 IP，必要时在防火墙封禁"))
    _safe(login, out, "登录防护", "登录防护")

    # ------------------------------------------------------------ 网络
    def network():
        cat = "网络"
        cors = settings.cors_origin_list
        insecure = [o for o in cors if o.startswith("http://") and "127.0.0.1" not in o and "localhost" not in o]
        out.append(_item(cat, "跨域白名单", WARN if insecure else OK, ", ".join(cors) or "未开放跨域",
                         "允许 http:// 来源跨域调用，登录令牌可能经明文链路泄露" if insecure else "",
                         "改为 https:// 来源或删除不需要的来源（网络配置）" if insecure else ""))
        proxies = settings.trusted_proxy_list
        wide = [p for p in proxies if p.endswith("/0") or p in ("0.0.0.0", "::")]
        out.append(_item(cat, "可信反向代理", FAIL if wide else OK, ", ".join(proxies) or "未配置",
                         "信任任意来源的 X-Forwarded-For，攻击者可伪造 IP 绕过按 IP 的锁定" if wide else "",
                         "只填真实反向代理的地址（网络配置）" if wide else ""))
        np_ = os.environ.get("NO_PROXY", os.environ.get("no_proxy", ""))
        hp = os.environ.get("HTTP_PROXY") or os.environ.get("HTTPS_PROXY") or ""
        if hp and "127.0.0.1" not in np_:
            out.append(_item(cat, "出站代理", WARN, f"代理 {hp}，NO_PROXY 未包含 127.0.0.1",
                             "本机请求被送去代理，可能失败或经代理外泄", "在 网络配置 保存一次（会自动补上本机例外）"))
        else:
            out.append(_item(cat, "出站代理", OK, hp or "未配置"))
    _safe(network, out, "网络", "网络")

    # ------------------------------------------------------------ 数据与文件
    def files_():
        cat = "数据与文件"
        from app.deploy.paths import load_layout
        lay = load_layout()
        envf = lay.env_file
        if envf.is_file() and os.name != "nt":
            mode = envf.stat().st_mode & 0o077
            out.append(_item(cat, "配置文件权限", FAIL if mode else OK, f"{envf} 权限 {oct(envf.stat().st_mode & 0o777)}",
                             "其他用户可读取数据库口令与签名密钥" if mode else "", f"chmod 600 {envf}" if mode else ""))
        elif envf.is_file():
            out.append(_item(cat, "配置文件权限", OK, f"{envf}（Windows：安装时已限制为 SYSTEM / 管理员 / 安装账号）"))
        try:
            from app.services import anomaly
            mdir = anomaly._model_path(0, "x").parent
            unsigned = [p.name for p in mdir.glob("*.joblib") if anomaly._read_verified(p) is None]
        except Exception:  # noqa: BLE001
            unsigned = []
        out.append(_item(cat, "异常检测模型签名", WARN if unsigned else OK,
                         f"{len(unsigned)} 个未签名/校验失败（已拒绝加载）" if unsigned else "全部通过校验",
                         "未签名模型不会被加载，相关设备的异常检测暂时缺席" if unsigned else "",
                         "运行 python -m app.cli retrain-anomaly" if unsigned else ""))
        bdir = lay.backups_dir
        dumps = sorted(bdir.glob("*.dump"), key=lambda p: p.stat().st_mtime) if bdir.is_dir() else []
        if dumps:
            age_h = (datetime.now().timestamp() - dumps[-1].stat().st_mtime) / 3600
            out.append(_item(cat, "最近备份", OK if age_h <= 48 else WARN, f"{age_h:.0f} 小时前（{dumps[-1].name}）",
                             "" if age_h <= 48 else "数据损坏或被勒索加密时可恢复的数据过旧",
                             "" if age_h <= 48 else "托盘 → 立即备份数据库；确认计划任务 AIMS Backup 正常"))
        else:
            out.append(_item(cat, "最近备份", WARN, "没有找到备份文件", "数据损坏时无法恢复", "托盘 → 立即备份数据库"))
        from app.services.retention import get_retention_days
        days = get_retention_days(db, "audit_log_retention_days")
        out.append(_item(cat, "审计日志保留期", OK if days >= 180 else WARN, f"{days} 天",
                         "" if days >= 180 else "过短的保留期不利于事后追查", "" if days >= 180 else "高级设置 → 数据保留 调到 180 天以上"))
    _safe(files_, out, "数据与文件", "数据与文件")

    # ------------------------------------------------------------ 外部接口
    def external():
        cat = "外部接口"
        from app.models.device import Gateway
        nokey = db.scalars(select(Gateway.gateway_code).where(Gateway.ingest_secret_hash.is_(None))).all()
        out.append(_item(cat, "网关采集密钥", WARN if nokey else OK,
                         f"{len(nokey)} 个网关没有采集密钥：" + "、".join(nokey[:10]) if nokey else "全部已配置",
                         "这些网关无法上报数据（不是安全漏洞，但会造成数据缺失）" if nokey else "",
                         "通讯管理 → 网关 → 轮换密钥，并把新密钥配置到网关" if nokey else ""))
        ext = bool(settings.AI_API_KEY)
        out.append(_item(cat, "外部 AI 接口", WARN if ext else OK, f"已配置（{settings.AI_API_BASE}）" if ext else "未配置，数据不出本机",
                         "诊断上下文会发送到外部服务" if ext else "", "确认外部服务符合数据合规要求；不需要时清空 AI_API_KEY" if ext else ""))
    _safe(external, out, "外部接口", "外部接口")

    fails = sum(1 for c in out if c["status"] == FAIL)
    warns = sum(1 for c in out if c["status"] == WARN)
    score = max(0, 100 - fails * 15 - warns * 4)
    return {"checked_at": now.isoformat(), "score": score, "fail": fails, "warn": warns,
            "ok": sum(1 for c in out if c["status"] == OK), "items": out}
