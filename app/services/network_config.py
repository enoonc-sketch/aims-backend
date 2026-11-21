"""网络配置（补丁 1.0.14-p1）：系统设置 → 网络配置。

管理的都是写在 aims.env、**重启后生效**的网络参数（它们在进程启动时被读取：监听地址/端口由
uvicorn 绑定、跨域与可信主机中间件在启动时构造、出站代理由 httpx/urllib 在进程环境里读取）。
所以这里只做三件事：读出当前值 → 严格校验 → 原地改写 aims.env 里对应的行（保留注释与其他配置），
并明确告诉调用方“需要重启”。不在运行中热改，避免出现“界面显示已改、实际没生效”的假象。

参数：
- HOST              监听范围：127.0.0.1（仅本机，默认）/ 0.0.0.0（局域网，所有网卡）。
                    不允许填具体网卡 IP：托盘、自检都通过 127.0.0.1 访问后端，填具体 IP 会让它们全部连不上。
- PORT              1024–65535；改成别的端口时必须当前空闲。
- ALLOWED_HOSTS     允许的 Host 头（逗号分隔，空 = 不限制）。
- CORS_ORIGINS      允许的跨域来源（scheme://host[:port]，不允许 * / null）。
- TRUSTED_PROXY_IPS 可信反向代理 IP / 网段（只有它们的 X-Forwarded-* 会被采信）。
- HTTP_PROXY / HTTPS_PROXY / NO_PROXY  出站代理（模型/引擎下载、外部数据抓取、外部 AI 接口用）。
                    NO_PROXY 自动保证包含 127.0.0.1,localhost,::1——否则本机自检和托盘会被代理拦下。
"""
from __future__ import annotations

import ipaddress
import re
import socket
from pathlib import Path
from typing import Any, Optional
from urllib.parse import urlparse

LOOPBACK = "127.0.0.1"
LAN = "0.0.0.0"
HOST_CHOICES = (LOOPBACK, LAN)
LOCAL_NO_PROXY = ("127.0.0.1", "localhost", "::1")

KEYS = ("HOST", "PORT", "ALLOWED_HOSTS", "CORS_ORIGINS", "TRUSTED_PROXY_IPS",
        "HTTP_PROXY", "HTTPS_PROXY", "NO_PROXY")
DEFAULTS = {"HOST": LOOPBACK, "PORT": "8000", "ALLOWED_HOSTS": "", "CORS_ORIGINS": "",
            "TRUSTED_PROXY_IPS": "", "HTTP_PROXY": "", "HTTPS_PROXY": "", "NO_PROXY": ""}

_HOSTNAME_RE = re.compile(r"^(?=.{1,253}$)(\*\.)?[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?"
                          r"(?:\.[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?)*$")


class NetworkConfigError(ValueError):
    def __init__(self, errors: dict[str, str]):
        super().__init__("; ".join(f"{k}: {v}" for k, v in errors.items()))
        self.errors = errors


# --------------------------------------------------------------------------- 文件
def env_path() -> Path:
    from app.deploy.paths import load_layout

    return load_layout().env_file


def read_file_values(path: Optional[Path] = None) -> dict[str, str]:
    from app.deploy.conf import parse_env_file

    return parse_env_file(path or env_path())


def write_values(updates: dict[str, str], path: Optional[Path] = None) -> Path:
    """原地改写 KEY=VALUE 行：已有的替换、没有的追加；注释、空行、其他配置一字不动。
    先写临时文件再替换，写一半崩溃不会留下半个配置文件。"""
    path = path or env_path()
    try:
        lines = path.read_text(encoding="utf-8-sig").splitlines()
    except FileNotFoundError:
        lines = []
    seen: set[str] = set()
    out: list[str] = []
    for line in lines:
        stripped = line.strip()
        key = stripped.partition("=")[0].strip() if "=" in stripped and not stripped.startswith("#") else None
        if key in updates:
            if key in seen:
                continue                      # 重复的旧行只保留第一处（已替换）
            seen.add(key)
            out.append(f"{key}={updates[key]}")
        else:
            out.append(line)
    added = [k for k in updates if k not in seen]
    if added:
        out += ["", "# 网络配置（系统设置 → 网络配置 写入）"] + [f"{k}={updates[k]}" for k in added]
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_name(path.name + ".tmp")
    tmp.write_text("\n".join(out).rstrip() + "\n", encoding="utf-8")
    tmp.replace(path)
    try:
        from app.deploy.conf import _harden_acl
        _harden_acl(path)
    except Exception:  # noqa: BLE001
        import logging
        logging.getLogger(__name__).debug("acl harden skipped", exc_info=True)
    return path


# --------------------------------------------------------------------------- 校验
def _split(v: str) -> list[str]:
    return [x.strip() for x in str(v or "").split(",") if x.strip()]


def port_free(port: int) -> bool:
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    try:
        s.settimeout(0.3)
        return s.connect_ex(("127.0.0.1", port)) != 0
    finally:
        s.close()


def _proxy_url(v: str, key: str, errors: dict[str, str]) -> str:
    v = (v or "").strip()
    if not v:
        return ""
    p = urlparse(v if "://" in v else "http://" + v)
    if p.scheme not in ("http", "https", "socks5", "socks5h"):
        errors[key] = "只支持 http:// https:// socks5://"
    elif not p.hostname or not p.port:
        errors[key] = "需要写成 地址:端口，例如 http://10.0.0.1:8080"
    elif p.username or p.password:
        errors[key] = "不支持在代理地址里写账号密码（会明文落盘）；请使用不需要认证的代理或在代理侧放行本机"
    else:
        return f"{p.scheme}://{p.hostname}:{p.port}"
    return v


def normalize(values: dict[str, Any], *, current: dict[str, str], test_admin: bool = False,
              confirm_lan: bool = False, check_port: bool = True) -> dict[str, str]:
    """校验并规范化；有错误抛 NetworkConfigError（errors 为 {字段: 原因}）。只返回本次提交的字段。"""
    errors: dict[str, str] = {}
    out: dict[str, str] = {}
    unknown = [k for k in values if k not in KEYS]
    if unknown:
        errors["_"] = "不支持的配置项：" + ", ".join(unknown)
    for k, raw in values.items():
        if k not in KEYS:
            continue
        v = "" if raw is None else str(raw).strip()
        if any(ord(c) < 32 for c in v) or len(v) > 1000:
            errors[k] = "包含非法字符或过长"
            continue
        if k == "HOST":
            if v not in HOST_CHOICES:
                errors[k] = "只能是 127.0.0.1（仅本机）或 0.0.0.0（局域网）"
            elif v == LAN and current.get("HOST", LOOPBACK) != LAN and not confirm_lan:
                errors[k] = "开放到局域网需要确认风险（confirm_lan）：局域网内的其他电脑都能访问登录页，未配 HTTPS 时口令明文传输"
            elif v == LAN and test_admin:
                errors[k] = "已开启测试默认账号（TEST_ADMIN_DEFAULT），不能开放到局域网；请先关闭它"
            out[k] = v
        elif k == "PORT":
            if not v.isdigit() or not (1024 <= int(v) <= 65535):
                errors[k] = "端口必须是 1024–65535 的整数"
            elif check_port and v != str(current.get("PORT", "8000")) and not port_free(int(v)):
                errors[k] = f"端口 {v} 已被其他程序占用"
            out[k] = v
        elif k == "ALLOWED_HOSTS":
            bad = [h for h in _split(v) if not (_HOSTNAME_RE.match(h) or _is_ip(h))]
            if bad:
                errors[k] = "不是合法的主机名/IP：" + ", ".join(bad)
            out[k] = ",".join(_split(v))
        elif k == "CORS_ORIGINS":
            bad = []
            for o in _split(v):
                p = urlparse(o)
                if o in ("*", "null") or p.scheme not in ("http", "https") or not p.netloc or p.path not in ("", "/"):
                    bad.append(o)
            if bad:
                errors[k] = "必须是 http(s)://主机[:端口]，不能是 * / null：" + ", ".join(bad)
            out[k] = ",".join(o.rstrip("/") for o in _split(v))
        elif k == "TRUSTED_PROXY_IPS":
            bad = []
            for x in _split(v):
                try:
                    ipaddress.ip_network(x, strict=False)
                except ValueError:
                    bad.append(x)
            if bad:
                errors[k] = "不是合法的 IP 或网段：" + ", ".join(bad)
            out[k] = ",".join(_split(v))
        elif k in ("HTTP_PROXY", "HTTPS_PROXY"):
            out[k] = _proxy_url(v, k, errors)
        elif k == "NO_PROXY":
            items = _split(v)
            for loc in LOCAL_NO_PROXY:              # 本机永远不走代理
                if loc not in items:
                    items.append(loc)
            out[k] = ",".join(items)
    # 设了代理却没提交 NO_PROXY：自动补上本机例外
    if (out.get("HTTP_PROXY") or out.get("HTTPS_PROXY")) and "NO_PROXY" not in out:
        items = _split(current.get("NO_PROXY", ""))
        out["NO_PROXY"] = ",".join(items + [x for x in LOCAL_NO_PROXY if x not in items])
    if errors:
        raise NetworkConfigError(errors)
    return out


def _is_ip(v: str) -> bool:
    try:
        ipaddress.ip_address(v)
        return True
    except ValueError:
        return False


# --------------------------------------------------------------------------- 状态 / 诊断
def local_addresses() -> list[str]:
    """本机 IPv4 地址（去掉回环），用于显示局域网访问地址。"""
    addrs: set[str] = set()
    try:
        for info in socket.getaddrinfo(socket.gethostname(), None, socket.AF_INET):
            ip = info[4][0]
            if not ip.startswith("127."):
                addrs.add(ip)
    except OSError:
        pass
    try:                                       # 默认路由所在网卡（不真正发包）
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.connect(("192.0.2.1", 9))
        ip = s.getsockname()[0]
        s.close()
        if not ip.startswith("127."):
            addrs.add(ip)
    except OSError:
        pass
    return sorted(addrs)


def snapshot(running: dict[str, Any]) -> dict[str, Any]:
    """running：进程当前实际生效的值（settings / os.environ），与文件里的值对比出“待重启”。"""
    try:
        path = env_path()
        file_vals = read_file_values(path)
        path_s, writable_hint = str(path), None
    except Exception as exc:  # noqa: BLE001
        file_vals, path_s, writable_hint = {}, None, str(exc)
    values = {k: file_vals.get(k, DEFAULTS[k]) for k in KEYS}
    pending = sorted(k for k in KEYS if str(values.get(k, "")) != str(running.get(k, DEFAULTS[k]) or ""))
    port = values["PORT"] or "8000"
    urls = [f"http://127.0.0.1:{port}/ui"]
    if values["HOST"] == LAN:
        urls += [f"http://{ip}:{port}/ui" for ip in local_addresses()]
    return {"values": values, "running": {k: str(running.get(k, DEFAULTS[k]) or "") for k in KEYS},
            "pending_restart": pending, "env_file": path_s, "env_error": writable_hint,
            "access_urls": urls, "local_addresses": local_addresses(), "host_choices": list(HOST_CHOICES)}


def _tcp(host: str, port: int, timeout: float = 3.0) -> tuple[bool, str]:
    import time
    t0 = time.perf_counter()
    try:
        with socket.create_connection((host, port), timeout=timeout):
            return True, f"{(time.perf_counter() - t0) * 1000:.0f} ms"
    except socket.timeout:
        return False, "连接超时"
    except ConnectionRefusedError:
        return False, "连接被拒绝"
    except socket.gaierror:
        return False, "无法解析地址"
    except OSError as exc:
        return False, str(exc)


def diagnose(values: dict[str, str], *, target: Optional[str] = None,
             target_allowed=None) -> list[dict[str, str]]:
    """网络诊断：本机端口、DNS、代理可达、可选的目标 host:port。只做 DNS 解析和 TCP 握手，不发业务数据。"""
    checks: list[dict[str, str]] = []

    def add(name, ok, detail, level=None):
        checks.append({"name": name, "status": level or ("ok" if ok else "fail"), "detail": detail})

    port = int(values.get("PORT") or 8000)
    ok, d = _tcp("127.0.0.1", port, 1.5)
    add("本机服务端口", ok, f"127.0.0.1:{port} " + ("可连接 " + d if ok else "不可连接：" + d))
    ips = local_addresses()
    add("本机网卡地址", bool(ips), ", ".join(ips) or "未取得局域网 IPv4 地址（只能本机访问）", None if ips else "warn")
    if values.get("HOST") == LAN:
        add("局域网访问", True, "已开放：" + ", ".join(f"http://{ip}:{port}/ui" for ip in ips)
            + "（Windows 需放行防火墙：tools\\Set-AimsFirewall.ps1）", "warn")
    try:
        socket.getaddrinfo("github.com", 443)
        add("DNS 解析", True, "github.com 可解析")
    except OSError as exc:
        add("DNS 解析", False, f"github.com 无法解析（离线环境属正常）：{exc}", "warn")
    for key in ("HTTP_PROXY", "HTTPS_PROXY"):
        v = values.get(key)
        if v:
            p = urlparse(v)
            ok, d = _tcp(p.hostname or "", p.port or 80)
            add(f"代理 {key}", ok, f"{p.hostname}:{p.port} " + (d if ok else "不可达：" + d))
    if target:
        host, _, prt = target.strip().rpartition(":")
        if not host or not prt.isdigit():
            add("目标连通性", False, "目标格式应为 主机:端口，例如 192.168.1.10:502")
        else:
            try:
                if target_allowed is not None:
                    host = target_allowed(host, int(prt))
                ok, d = _tcp(host, int(prt))
                add("目标连通性", ok, f"{host}:{prt} " + (d if ok else "不可达：" + d))
            except ValueError as exc:
                add("目标连通性", False, f"不允许探测该目标：{exc}")
    return checks


# --------------------------------------------------------------------------- 网络检测工具
def dns_lookup(name: str) -> dict[str, Any]:
    """解析主机名，返回全部地址与耗时。只做解析，不连接。"""
    import time
    name = (name or "").strip()
    if not name or len(name) > 253 or not (_HOSTNAME_RE.match(name) or _is_ip(name)):
        return {"name": name, "ok": False, "error": "不是合法的主机名或 IP", "addresses": []}
    t0 = time.perf_counter()
    try:
        infos = socket.getaddrinfo(name, None)
    except OSError as exc:
        return {"name": name, "ok": False, "error": f"无法解析：{exc}", "addresses": [],
                "ms": round((time.perf_counter() - t0) * 1000)}
    addrs = sorted({i[4][0] for i in infos})
    kinds = []
    for a in addrs:
        ip = ipaddress.ip_address(a)
        kinds.append("回环" if ip.is_loopback else ("内网" if ip.is_private else "公网"))
    return {"name": name, "ok": True, "addresses": addrs, "kinds": kinds,
            "ms": round((time.perf_counter() - t0) * 1000)}


def check_gateways(gateways: list[dict[str, Any]], *, timeout: float = 2.0, max_workers: int = 16) -> list[dict[str, Any]]:
    """并发检测已登记网关的 TCP 连通性（只做握手，不发协议数据）。"""
    from concurrent.futures import ThreadPoolExecutor

    def one(g):
        host, port = (g.get("ip_address") or "").strip(), g.get("port")
        if not host:
            return {**g, "ok": False, "detail": "未配置 IP 地址"}
        if host.count(":") == 1:
            h, _, p = host.rpartition(":")
            if p.isdigit():
                host, port = h, port or int(p)
        if not port:
            from app.services.comm_test import default_port_for
            port = default_port_for(g.get("protocol"))
        ok, d = _tcp(host, int(port), timeout)
        return {**g, "host": host, "port": int(port), "ok": ok, "detail": d}

    if not gateways:
        return []
    with ThreadPoolExecutor(max_workers=min(max_workers, len(gateways))) as ex:
        return list(ex.map(one, gateways))
