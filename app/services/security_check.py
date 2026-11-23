"""内部安全自检（只读）：配置 / 账号 / 登录防护 / 网络 / 文件 / 外部接口。

第 9 处断裂补齐（2026-11-24）：``app/services/system/config_service.py``
的 ``run_security_check`` 调用 ``security_check.run(db)``，模块从未存在，
POST /system/security-check 一直 500。

返回结构与旧前端「Security Check」页签及 Vue SecurityPanel 的期望一致：
``{score, fail, warn, ok, items:[{name, category, status, detail, risk, fix}]}``，
status ∈ ok/warn/fail。评分：100 起，fail 每项 −15、warn 每项 −5，下限 0。

全部检查只读：读 settings、查用户/网关表、stat 本地文件，不改任何状态。
"""
from __future__ import annotations

import os
import stat
from pathlib import Path

from sqlalchemy import func, select
from sqlalchemy.orm import Session

_WEAK_SECRETS = {
    "secret", "secretkey", "secret-key", "changeme", "change-me", "default",
    "aims", "aims-secret", "dev", "development", "test", "password",
    "12345678901234567890123456789012",
}


def _item(name: str, category: str, status: str, detail: str,
          risk: str = "", fix: str = "") -> dict:
    return {"name": name, "category": category, "status": status,
            "detail": detail, "risk": risk, "fix": fix}


def run(db: Session) -> dict:
    from app.core.config import settings
    from app.models.device import Gateway
    from app.models.system import User

    items: list[dict] = []

    # ---------------------------------------------------------------- 配置
    key = (settings.SECRET_KEY or "").strip()
    if len(key) >= 32 and key.lower() not in _WEAK_SECRETS:
        items.append(_item("SECRET_KEY 强度", "配置", "ok",
                           f"已配置 {len(key)} 位随机密钥"))
    else:
        items.append(_item("SECRET_KEY 强度", "配置", "fail",
                           "SECRET_KEY 缺失、过短或为弱口令",
                           risk="令牌可被伪造，任意账号可被冒充登录",
                           fix="在 aims.env 注入 ≥32 位随机 SECRET_KEY 后重启"))

    if settings.is_production:
        items.append(_item("运行环境", "配置", "ok", "production 模式"))
    else:
        items.append(_item("运行环境", "配置", "warn",
                           f"当前为 {settings.APP_ENV} 模式（桌面单机安装的默认形态）",
                           risk="开发模式不强制 HTTPS 与强密钥校验",
                           fix="对外提供服务时改 APP_ENV=production 并置于反向代理之后"))

    if settings.TEST_ADMIN_DEFAULT:
        items.append(_item("测试管理员口令", "配置", "fail",
                           "TEST_ADMIN_DEFAULT 已开启（默认口令账号可用）",
                           risk="已知默认口令可直接登录",
                           fix="关闭 TEST_ADMIN_DEFAULT 并重启"))
    else:
        items.append(_item("测试管理员口令", "配置", "ok", "未开启"))

    if (settings.PREVIOUS_SECRET_KEY or "").strip():
        items.append(_item("密钥轮换窗口", "配置", "warn",
                           "PREVIOUS_SECRET_KEY 仍保留，旧密钥签发的令牌仍有效",
                           risk="旧密钥泄露后仍可伪造令牌",
                           fix="轮换窗口结束后清空 PREVIOUS_SECRET_KEY 并重启"))
    else:
        items.append(_item("密钥轮换窗口", "配置", "ok", "无旧密钥残留"))

    # ---------------------------------------------------------------- 账号
    must_change = db.scalars(
        select(User).where(User.must_change_password.is_(True))).all()
    if must_change:
        names = ", ".join(u.username for u in must_change[:10])
        items.append(_item("默认口令账号", "账号", "fail",
                           f"{len(must_change)} 个账号仍在使用初始口令：{names}",
                           risk="初始口令泄露或被猜测即可接管账号",
                           fix="让这些账号立即登录改密，或由管理员重置"))
    else:
        items.append(_item("默认口令账号", "账号", "ok", "无账号使用初始口令"))

    super_count = db.scalar(
        select(func.count()).select_from(User).where(User.is_superuser.is_(True))) or 0
    if super_count == 0:
        items.append(_item("超级管理员", "账号", "fail", "系统中没有超级管理员账号",
                           risk="系统级设置无人可维护",
                           fix="用 CLI 提升一个账号为超级管理员"))
    elif super_count > 3:
        items.append(_item("超级管理员", "账号", "warn",
                           f"超级管理员共 {super_count} 个，偏多",
                           risk="任一超管账号被盗即全系统失守",
                           fix="收敛到 1–2 个超管，其余降为普通角色"))
    else:
        items.append(_item("超级管理员", "账号", "ok", f"超级管理员 {super_count} 个"))

    inactive = db.scalar(
        select(func.count()).select_from(User).where(User.is_active.is_(False))) or 0
    items.append(_item("停用账号", "账号", "ok", f"已停用账号 {inactive} 个"))

    # ------------------------------------------------------------ 登录防护
    if settings.LOGIN_MAX_FAILURES <= 10 and settings.LOGIN_LOCKOUT_MINUTES >= 5:
        items.append(_item("登录失败锁定", "登录防护", "ok",
                           f"同账号失败 {settings.LOGIN_MAX_FAILURES} 次锁定 "
                           f"{settings.LOGIN_LOCKOUT_MINUTES} 分钟（单 IP 上限 "
                           f"{settings.LOGIN_MAX_FAILURES_PER_IP} 次）"))
    else:
        items.append(_item("登录失败锁定", "登录防护", "warn",
                           f"阈值偏松：失败 {settings.LOGIN_MAX_FAILURES} 次 / "
                           f"锁定 {settings.LOGIN_LOCKOUT_MINUTES} 分钟",
                           risk="口令爆破成本降低",
                           fix="LOGIN_MAX_FAILURES ≤10、LOGIN_LOCKOUT_MINUTES ≥5"))

    if settings.RATE_LIMIT_ENABLED:
        items.append(_item("接口限流", "登录防护", "ok",
                           f"已开启（普通 API {settings.RATE_LIMIT_API_PER_WINDOW}/分钟，"
                           f"登录 {settings.RATE_LIMIT_AUTH_PER_WINDOW}/分钟）"))
    else:
        items.append(_item("接口限流", "登录防护", "warn", "RATE_LIMIT_ENABLED 未开启",
                           risk="接口可被高频刷取与撞库",
                           fix="开启 RATE_LIMIT_ENABLED 后重启"))

    if settings.REFRESH_TOKEN_EXPIRE_DAYS > 30:
        items.append(_item("令牌有效期", "登录防护", "warn",
                           f"访问令牌 {settings.ACCESS_TOKEN_EXPIRE_MINUTES} 分钟、"
                           f"刷新令牌 {settings.REFRESH_TOKEN_EXPIRE_DAYS} 天（偏长）",
                           risk="刷新令牌泄露后可用窗口长",
                           fix="REFRESH_TOKEN_EXPIRE_DAYS 降到 30 天以内"))
    else:
        items.append(_item("令牌有效期", "登录防护", "ok",
                           f"访问令牌 {settings.ACCESS_TOKEN_EXPIRE_MINUTES} 分钟、"
                           f"刷新令牌 {settings.REFRESH_TOKEN_EXPIRE_DAYS} 天"))

    # ---------------------------------------------------------------- 网络
    host = os.environ.get("HOST", "127.0.0.1")
    if host == "0.0.0.0":
        items.append(_item("监听地址", "网络", "warn",
                           "监听 0.0.0.0，局域网内设备可访问",
                           risk="同网段未授权设备可尝试登录与攻击",
                           fix="不需要局域网访问时在网络配置改回 127.0.0.1"))
    else:
        items.append(_item("监听地址", "网络", "ok", f"监听 {host}（仅本机）"))

    cors = [o.strip() for o in (settings.CORS_ORIGINS or "").split(",") if o.strip()]
    if "*" in cors:
        items.append(_item("跨域来源", "网络", "fail", "CORS_ORIGINS 含通配 *",
                           risk="任意站点可跨域调用接口",
                           fix="改为明确的来源白名单"))
    elif cors:
        items.append(_item("跨域来源", "网络", "ok", f"白名单 {len(cors)} 个来源"))
    else:
        items.append(_item("跨域来源", "网络", "ok", "未开放跨域"))

    allowed_hosts = [h.strip() for h in (settings.ALLOWED_HOSTS or "").split(",") if h.strip()]
    if host == "0.0.0.0" and not allowed_hosts:
        items.append(_item("Host 白名单", "网络", "warn",
                           "局域网监听但 ALLOWED_HOSTS 未设置",
                           risk="Host 头伪造类攻击面变大",
                           fix="在网络配置填写本机 IP/主机名白名单"))
    else:
        items.append(_item("Host 白名单", "网络", "ok",
                           f"白名单 {len(allowed_hosts)} 项" if allowed_hosts else "本机监听，无需白名单"))

    trusted = [t.strip() for t in (settings.TRUSTED_PROXY_IPS or "").split(",") if t.strip()]
    if any(t in ("0.0.0.0/0", "::/0") for t in trusted):
        items.append(_item("可信代理", "网络", "fail",
                           "TRUSTED_PROXY_IPS 含全网段，任意来源可伪造转发头",
                           risk="可伪造客户端 IP 绕过登录锁定与审计",
                           fix="只填真实反向代理的 IP/CIDR"))
    else:
        items.append(_item("可信代理", "网络", "ok",
                           f"可信代理 {len(trusted)} 项" if trusted else "未配置（不信任转发头）"))

    # ---------------------------------------------------------------- 文件
    from app.deploy.paths import load_layout

    layout = load_layout()
    first_login = layout.config_dir / "first-login.txt"
    if first_login.is_file():
        items.append(_item("首次登录口令文件", "文件", "warn",
                           f"{first_login} 仍存在",
                           risk="文件含初始管理员口令，本机其他用户可读",
                           fix="首次登录改密后删除该文件"))
    else:
        items.append(_item("首次登录口令文件", "文件", "ok", "不存在"))

    if os.name == "nt":
        items.append(_item("配置文件权限", "文件", "ok",
                           "Windows 由安装程序 ACL 控制（管理员 + Users）"))
    else:
        loose = []
        for label, path in (("aims.env", layout.env_file),
                            ("secrets.json", layout.config_dir / "secrets.json")):
            try:
                mode = stat.S_IMODE(path.stat().st_mode)
            except OSError:
                continue
            if mode & 0o077:
                loose.append(f"{label}（{oct(mode)}）")
        if loose:
            items.append(_item("配置文件权限", "文件", "warn",
                               "以下文件对组/其他用户可读：" + ", ".join(loose),
                               risk="口令与密钥可被本机其他账号读取",
                               fix="chmod 640 收紧权限"))
        else:
            items.append(_item("配置文件权限", "文件", "ok", "权限已收紧（640）或文件不存在"))

    data_dir = layout.data_dir
    if data_dir.is_dir() and os.access(data_dir, os.W_OK):
        items.append(_item("数据目录", "文件", "ok", f"{data_dir} 可写"))
    else:
        items.append(_item("数据目录", "文件", "fail",
                           f"{data_dir} 不存在或不可写",
                           risk="日志、备份、缓冲队列无法落盘",
                           fix="检查目录权限或 AIMS_DATA_DIR 配置"))

    # ------------------------------------------------------------ 外部接口
    gw_total = db.scalar(select(func.count()).select_from(Gateway)) or 0
    gw_no_key = db.scalar(
        select(func.count()).select_from(Gateway)
        .where(Gateway.ingest_secret_hash.is_(None))) or 0
    if gw_total and gw_no_key:
        items.append(_item("网关采集密钥", "外部接口", "warn",
                           f"{gw_no_key}/{gw_total} 个网关未设置采集密钥",
                           risk="未设密钥的网关上报会被拒绝，或旧固件无鉴权上报",
                           fix="在通讯页为网关发放/轮换采集密钥并更新边缘端配置"))
    else:
        items.append(_item("网关采集密钥", "外部接口", "ok",
                           f"网关 {gw_total} 个，均已设密钥" if gw_total else "暂无网关"))

    if (settings.AI_API_KEY or "").strip():
        items.append(_item("云端 AI 接口", "外部接口", "warn",
                           "已配置 AI_API_KEY，AI 请求会出网到云端服务商",
                           risk="设备与报警数据可能随提示词外发",
                           fix="不需要云端 AI 时清空 AI_API_KEY，走本地模型"))
    else:
        items.append(_item("云端 AI 接口", "外部接口", "ok", "未配置（本地模型，无数据出网）"))

    fail = sum(1 for i in items if i["status"] == "fail")
    warn = sum(1 for i in items if i["status"] == "warn")
    ok = sum(1 for i in items if i["status"] == "ok")
    score = max(0, 100 - 15 * fail - 5 * warn)
    return {"score": score, "fail": fail, "warn": warn, "ok": ok, "items": items}
