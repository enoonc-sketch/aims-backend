"""网络配置（aims.env 网络项）读写与网络诊断工具。

第 9 处断裂补齐（2026-11-24）：阶段 F 拆出的
``app/services/system/network_service.py`` 引用本模块
（DEFAULTS/KEYS/NetworkConfigError/snapshot/read_file_values/normalize/
write_values/diagnose/dns_lookup/check_gateways），但模块从未存在，
导致 GET/PUT /system/network、/system/network/test|dns|gateways 全部 500。

设计口径（与旧前端 17-system 网络页签 + Vue NetworkPanel 的期望结构一致）：
  * 只管理 8 个网络键，写入 aims.env，重启后生效；
  * snapshot 给出「文件值（重启后生效）+ 待重启键 + 访问地址 + 文件路径」；
  * normalize 做逐项校验，错误以 {键: 说明} 形式经 NetworkConfigError.errors
    返回给前端逐项展示；HOST 改 0.0.0.0 必须 confirm_lan，测试管理员模式
    下禁止非回环监听（与 core.config 的启动校验口径一致）；
  * diagnose/dns_lookup/check_gateways 只做 TCP 握手与 DNS 解析，
    任意目标必须先过调用方注入的 target_allowed（SSRF 守卫），
    网关检测的目标只来自网关表，不构成端口扫描面。
"""
from __future__ import annotations

import ipaddress
import os
import re
import socket
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from urllib.parse import urlparse

KEYS = (
    "HOST",
    "PORT",
    "ALLOWED_HOSTS",
    "CORS_ORIGINS",
    "TRUSTED_PROXY_IPS",
    "HTTP_PROXY",
    "HTTPS_PROXY",
    "NO_PROXY",
)

DEFAULTS = {
    "HOST": "127.0.0.1",
    "PORT": "8000",
    "ALLOWED_HOSTS": "",
    "CORS_ORIGINS": "",
    "TRUSTED_PROXY_IPS": "",
    "HTTP_PROXY": "",
    "HTTPS_PROXY": "",
    "NO_PROXY": "",
}

_LOOPBACK_HOSTS = {"127.0.0.1", "localhost", "::1"}
_HOSTNAME_RE = re.compile(r"^[A-Za-z0-9._-]+$")
_PROXY_SCHEMES = {"http", "https", "socks5", "socks5h"}


class NetworkConfigError(ValueError):
    """网络配置校验失败；errors 为 {键: 说明}，供前端逐项展示。"""

    def __init__(self, errors: dict[str, str]):
        self.errors = errors
        super().__init__("; ".join(f"{k}: {v}" for k, v in errors.items()))


# ------------------------------------------------------------------ 文件定位
def env_file_path() -> Path:
    """aims.env 路径：AIMS_ENV_FILE 覆盖优先，否则按安装布局取。"""
    override = os.environ.get("AIMS_ENV_FILE", "").strip()
    if override:
        return Path(override).expanduser()
    from app.deploy.paths import load_layout

    return load_layout().env_file


def _parse_env_text(text: str) -> dict[str, str]:
    out: dict[str, str] = {}
    for line in text.splitlines():
        line = line.strip()
        if not line or line.startswith("#") or "=" not in line:
            continue
        key, _, value = line.partition("=")
        key, value = key.strip(), value.strip()
        if len(value) >= 2 and value[0] == value[-1] and value[0] in "\"'":
            value = value[1:-1]
        if key:
            out[key] = value
    return out


def read_file_values() -> dict[str, str]:
    """读 aims.env 中已落盘的网络键（文件不存在返回空 dict）。"""
    try:
        text = env_file_path().read_text(encoding="utf-8-sig")
    except FileNotFoundError:
        return {}
    parsed = _parse_env_text(text)
    return {k: parsed[k] for k in KEYS if k in parsed}


def write_values(values: dict[str, str]) -> Path:
    """把网络键写回 aims.env：原位替换已有行、追加缺失行，其余内容原样保留。

    不重写整文件（render_env 会丢注释与顺序）；权限不足时 PermissionError
    自然上抛，由路由层转成 500 提示。
    """
    path = env_file_path()
    path.parent.mkdir(parents=True, exist_ok=True)
    try:
        lines = path.read_text(encoding="utf-8-sig").splitlines()
    except FileNotFoundError:
        lines = []
    remaining = dict(values)
    for i, line in enumerate(lines):
        stripped = line.strip()
        if not stripped or stripped.startswith("#") or "=" not in stripped:
            continue
        key = stripped.partition("=")[0].strip()
        if key in remaining:
            lines[i] = f"{key}={remaining.pop(key)}"
    for key, value in remaining.items():
        lines.append(f"{key}={value}")
    path.write_text("\n".join(lines).rstrip() + "\n", encoding="utf-8")
    try:
        os.chmod(path, 0o640)
    except OSError:
        pass
    return path


# ------------------------------------------------------------------ 校验
def _split_list(value: str) -> list[str]:
    return [p.strip() for p in value.split(",") if p.strip()]


def normalize(values: dict, current: dict | None = None, *,
              test_admin: bool = False, confirm_lan: bool = False) -> dict[str, str]:
    """校验并清洗待写入的网络键；全部合法才返回清洗后的 dict。

    current 为「默认值+文件值」合并后的现行生效值（用于局域网确认判断）。
    """
    current = current or {}
    errors: dict[str, str] = {}
    clean: dict[str, str] = {}

    for key, raw in (values or {}).items():
        if key not in KEYS:
            errors[str(key)] = "未知配置项"
            continue
        value = "" if raw is None else str(raw).strip()

        if key == "HOST":
            if value not in ("127.0.0.1", "0.0.0.0"):
                errors[key] = "监听地址只能是 127.0.0.1（仅本机）或 0.0.0.0（局域网）"
            elif value == "0.0.0.0" and current.get("HOST") != "0.0.0.0" and not confirm_lan:
                errors[key] = "改为局域网监听（0.0.0.0）需要确认"
            elif test_admin and value not in _LOOPBACK_HOSTS:
                errors[key] = "测试管理员模式下只能监听本机地址"
            else:
                clean[key] = value

        elif key == "PORT":
            if not value.isdigit() or not (1024 <= int(value) <= 65535):
                errors[key] = "端口须为 1024–65535 的整数"
            else:
                clean[key] = str(int(value))

        elif key == "ALLOWED_HOSTS":
            bad = [h for h in _split_list(value)
                   if h == "*" or not _HOSTNAME_RE.match(h)]
            if bad:
                errors[key] = f"主机名不合法：{', '.join(bad)}（逗号分隔，不带协议与端口，不允许 *）"
            else:
                clean[key] = ",".join(_split_list(value))

        elif key == "CORS_ORIGINS":
            bad = []
            for origin in _split_list(value):
                parsed = urlparse(origin)
                if origin == "*" or parsed.scheme not in ("http", "https") or not parsed.hostname:
                    bad.append(origin)
            if bad:
                errors[key] = f"跨域来源不合法：{', '.join(bad)}（形如 https://ui.example.com，不允许 *）"
            else:
                clean[key] = ",".join(_split_list(value))

        elif key == "TRUSTED_PROXY_IPS":
            bad = []
            for entry in _split_list(value):
                try:
                    ipaddress.ip_network(entry, strict=False)
                except ValueError:
                    bad.append(entry)
            if bad:
                errors[key] = f"IP/CIDR 不合法：{', '.join(bad)}"
            else:
                clean[key] = ",".join(_split_list(value))

        elif key in ("HTTP_PROXY", "HTTPS_PROXY"):
            if not value:
                clean[key] = ""
            else:
                parsed = urlparse(value)
                if parsed.scheme not in _PROXY_SCHEMES or not parsed.hostname:
                    errors[key] = "代理须为完整 URL，形如 http://10.0.0.1:8080"
                else:
                    try:
                        _ = parsed.port
                    except ValueError:
                        errors[key] = "代理端口不合法"
                    else:
                        clean[key] = value

        elif key == "NO_PROXY":
            clean[key] = ",".join(_split_list(value))

    if errors:
        raise NetworkConfigError(errors)
    return clean


# ------------------------------------------------------------------ 快照
def local_ipv4_addresses() -> list[str]:
    """本机非回环 IPv4 地址（尽力而为，失败返回空）。"""
    addrs: list[str] = []
    try:
        for info in socket.getaddrinfo(socket.gethostname(), None, socket.AF_INET):
            ip = info[4][0]
            if ip not in addrs and not ip.startswith("127."):
                addrs.append(ip)
    except OSError:
        pass
    if not addrs:
        try:
            with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
                s.connect(("8.8.8.8", 80))
                ip = s.getsockname()[0]
                if not ip.startswith("127."):
                    addrs.append(ip)
        except OSError:
            pass
    return addrs


def snapshot(running: dict | None = None) -> dict:
    """当前网络配置快照：文件值优先展示，pending_restart 标出与运行值不一致的键。"""
    running = running or {}
    try:
        file_values = read_file_values()
    except Exception:  # noqa: BLE001 —— 快照是只读展示，文件异常不应 500
        file_values = {}
    values = {k: file_values.get(k, running.get(k, DEFAULTS[k])) for k in KEYS}
    pending = [k for k in KEYS
               if k in file_values and file_values[k] != str(running.get(k, DEFAULTS[k]))]
    port = str(running.get("PORT") or values["PORT"])
    host = str(running.get("HOST") or values["HOST"])
    urls = [f"http://127.0.0.1:{port}/ui"]
    if host == "0.0.0.0":
        urls += [f"http://{ip}:{port}/ui" for ip in local_ipv4_addresses()]
    return {
        "values": values,
        "pending_restart": pending,
        "access_urls": urls,
        "env_file": str(env_file_path()),
    }


# ------------------------------------------------------------------ 诊断工具
def _tcp_connect(host: str, port: int, timeout: float = 2.0) -> tuple[bool, str]:
    started = time.monotonic()
    try:
        with socket.create_connection((host, port), timeout=timeout):
            ms = int((time.monotonic() - started) * 1000)
            return True, f"TCP 握手成功（{ms} ms）"
    except OSError as e:
        return False, f"{type(e).__name__}: {e}"


def dns_lookup(name: str) -> dict:
    """DNS 解析（只解析不连接）：{name, ok, addresses, kinds, ms, error}。"""
    started = time.monotonic()
    try:
        infos = socket.getaddrinfo(name, None)
    except OSError as e:
        return {"name": name, "ok": False, "addresses": [], "kinds": [],
                "ms": int((time.monotonic() - started) * 1000), "error": str(e)}
    addresses: list[str] = []
    kinds: list[str] = []
    for family, _type, _proto, _canon, sockaddr in infos:
        addr = str(sockaddr[0])
        if addr in addresses:
            continue
        addresses.append(addr)
        kinds.append("IPv6" if family == socket.AF_INET6 else "IPv4")
    return {"name": name, "ok": bool(addresses), "addresses": addresses, "kinds": kinds,
            "ms": int((time.monotonic() - started) * 1000), "error": ""}


def diagnose(vals: dict, target: str | None = None, target_allowed=None) -> list[dict]:
    """一键诊断：本机端口 / 网卡 IP / DNS / 代理 / 可选目标，逐项 {name,status,detail}。"""
    checks: list[dict] = []

    port_raw = str(vals.get("PORT") or DEFAULTS["PORT"])
    port = int(port_raw) if port_raw.isdigit() else 8000
    ok, detail = _tcp_connect("127.0.0.1", port, timeout=2.0)
    checks.append({"name": f"本机服务端口 {port}", "status": "ok" if ok else "fail",
                   "detail": detail if ok else f"本机 {port} 端口无响应（{detail}）"})

    ips = local_ipv4_addresses()
    host = str(vals.get("HOST") or DEFAULTS["HOST"])
    if host == "0.0.0.0":
        checks.append({"name": "网卡与局域网 IP",
                       "status": "ok" if ips else "warn",
                       "detail": ("局域网地址：" + ", ".join(ips)) if ips
                                 else "监听 0.0.0.0 但未发现非回环 IPv4 地址"})
    else:
        checks.append({"name": "网卡与局域网 IP", "status": "ok",
                       "detail": "仅本机监听（127.0.0.1）" + (f"；本机局域网地址：{', '.join(ips)}" if ips else "")})

    dns = dns_lookup("github.com")
    checks.append({"name": "DNS 解析（github.com）",
                   "status": "ok" if dns["ok"] else "fail",
                   "detail": (f"{', '.join(dns['addresses'])}（{dns['ms']} ms）" if dns["ok"]
                              else f"解析失败：{dns['error']}")})

    proxies = {k: str(vals.get(k) or "") for k in ("HTTP_PROXY", "HTTPS_PROXY")}
    configured = {k: v for k, v in proxies.items() if v}
    if not configured:
        checks.append({"name": "代理", "status": "ok", "detail": "未配置代理（直连）"})
    else:
        for key, url in configured.items():
            parsed = urlparse(url)
            pport = parsed.port or (443 if parsed.scheme == "https" else 80)
            ok, detail = _tcp_connect(parsed.hostname or "", pport, timeout=3.0)
            checks.append({"name": f"代理可达（{key}）", "status": "ok" if ok else "fail",
                           "detail": f"{parsed.hostname}:{pport} {detail}"})

    if target:
        checks.append(_check_target(str(target), target_allowed))
    return checks


def _check_target(target: str, target_allowed) -> dict:
    name = f"目标连通性（{target}）"
    host, sep, port_raw = target.rpartition(":")
    if not sep or not port_raw.isdigit():
        return {"name": name, "status": "fail", "detail": "目标格式应为 主机:端口"}
    port = int(port_raw)
    if target_allowed is not None:
        try:
            host = target_allowed(host, port)
        except ValueError as e:
            return {"name": name, "status": "fail", "detail": f"目标未通过校验：{e}"}
    ok, detail = _tcp_connect(host, port, timeout=3.0)
    return {"name": name, "status": "ok" if ok else "fail", "detail": detail}


def check_gateways(gateways: list[dict]) -> list[dict]:
    """并发 TCP 握手检测已登记网关（每个最多 2 秒）；目标只来自网关表。"""
    def one(gw: dict) -> dict:
        host = str(gw.get("ip_address") or "").strip()
        port = gw.get("port")
        base = {"id": gw.get("id"), "code": gw.get("code"), "name": gw.get("name"),
                "host": host, "ip_address": host, "port": port,
                "protocol": gw.get("protocol"), "status": gw.get("status")}
        if not host:
            return {**base, "ok": False, "detail": "未登记 IP 地址"}
        if not isinstance(port, int) or not (0 < port < 65536):
            return {**base, "ok": False, "detail": f"端口不合法：{port}"}
        ok, detail = _tcp_connect(host, port, timeout=2.0)
        return {**base, "ok": ok, "detail": detail}

    if not gateways:
        return []
    with ThreadPoolExecutor(max_workers=min(32, len(gateways))) as pool:
        return list(pool.map(one, gateways))
