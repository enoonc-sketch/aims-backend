"""高级设置注册表（补丁 1.0.14-p1）。

以前 system_settings 是一张"任意 key/任意字符串"的表：保留天数写成 "abc" 或 -5
也能存进去，retention.get_retention_days 再悄悄回退成默认值——管理员以为改了，
实际没生效。这里把**代码里真正有读取方**的设置项登记成带类型、范围和默认值的
条目，写入前校验，读出时给出生效值。

只登记有消费方的 key，不加"看起来能配、其实没人读"的开关：
- ui.*            —— frontend.html 的 loadSettings / saveSettings
- *_retention_days —— app/services/retention.py 的每日保留任务
没有登记的 key 仍可通过 PUT /system/settings/{key} 存取（行为不变）。
"""
from __future__ import annotations

from dataclasses import dataclass, field
from typing import Any, Optional
from urllib.parse import urlparse

from app.services.retention import RETENTION_KEYS


class SettingError(ValueError):
    def __init__(self, key: str, msg: str):
        super().__init__(f"{key}: {msg}")
        self.key = key
        self.msg = msg


@dataclass(frozen=True)
class SettingDef:
    key: str
    group: str
    label: str
    label_en: str
    type: str                     # int | bool | str | url
    default: Any
    min: Optional[int] = None
    max: Optional[int] = None
    max_len: int = 500
    unit: str = ""
    help: str = ""
    consumer: str = ""
    restart_required: bool = False
    choices: tuple = field(default_factory=tuple)

    def parse(self, raw: Any) -> str:
        """校验并规范化成存储用字符串；不合法抛 SettingError。"""
        if raw is None or (isinstance(raw, str) and raw.strip() == ""):
            if self.type in ("str", "url"):
                return ""
            raise SettingError(self.key, "不能为空")
        if self.type == "int":
            s = str(raw).strip()
            if isinstance(raw, bool) or not s.lstrip("-").isdigit():
                raise SettingError(self.key, "必须是整数")
            v = int(s)
            if self.min is not None and v < self.min:
                raise SettingError(self.key, f"不能小于 {self.min}")
            if self.max is not None and v > self.max:
                raise SettingError(self.key, f"不能大于 {self.max}")
            return str(v)
        if self.type == "bool":
            s = str(raw).strip().lower()
            if s in ("true", "1", "yes", "on"):
                return "true"
            if s in ("false", "0", "no", "off"):
                return "false"
            raise SettingError(self.key, "必须是 true/false")
        s = str(raw).strip()
        if len(s) > self.max_len:
            raise SettingError(self.key, f"长度不能超过 {self.max_len}")
        if any(ord(c) < 32 for c in s):
            raise SettingError(self.key, "不能包含控制字符")
        if self.choices and s not in self.choices:
            raise SettingError(self.key, f"只能是 {', '.join(self.choices)}")
        if self.type == "url":
            p = urlparse(s)
            if p.scheme not in ("http", "https") or not p.netloc:
                raise SettingError(self.key, "必须是 http(s):// 开头的完整地址")
            s = s.rstrip("/")
        return s

    def effective(self, stored: Optional[str]) -> Any:
        """存储值 -> 生效值（类型化）。存储值缺失/不合法时用默认值，与消费方的回退一致。"""
        try:
            v = self.parse(stored) if stored not in (None, "") else None
        except SettingError:
            v = None
        if v is None:
            return self.default
        if self.type == "int":
            return int(v)
        if self.type == "bool":
            return v == "true"
        return v

    def normalize(self, value: Any) -> str:
        """兼容 main 调用方的别名：校验并规范化成入库字符串。"""
        return self.parse(value)


_RET_LIMITS = {
    # 审计日志合规上不宜太短；登录失败/入库记录只是排障用，允许很短
    "audit_log_retention_days": (90, 3650),
    "data_retention_days": (7, 3650),
    "login_failure_retention_days": (1, 365),
    "ingest_log_retention_days": (1, 365),
}

_DEFS: list[SettingDef] = [
    SettingDef("ui.refresh_interval", "ui", "界面自动刷新间隔", "Auto refresh interval", "int", 60,
               min=5, max=3600, unit="秒",
               help="仪表盘等页面自动重新取数的间隔。太短会加重后端负载。",
               consumer="frontend.html saveSettings/loadSettings"),
    SettingDef("ui.api_endpoint", "ui", "API 端点", "API endpoint", "url", "",
               max_len=300, help="留空表示使用当前页面所在地址。只在前后端分开部署时需要填写。",
               consumer="frontend.html apiBase()"),
]
for _k, (_desc, _default) in RETENTION_KEYS.items():
    _lo, _hi = _RET_LIMITS.get(_k, (7, 3650))
    _DEFS.append(SettingDef(_k, "retention", _desc, _k.replace("_", " "), "int", _default,
                            min=_lo, max=_hi, unit="天",
                            help="每日 03:30 的保留任务删除早于该天数的记录；磁盘剩余低于 2 GiB 时会提前执行。",
                            consumer="app/services/retention.py run_retention"))

# --- 运行时参数（补丁 1.0.14-p1 第二批）------------------------------------
# 以前只能改环境变量 + 重启。这里登记"读取方每次都现读"的参数：没存值时用环境变量
# （settings.*）作为默认，存了就覆盖。只收不需要重启就能生效的项；上传字节上限的
# 请求体闸门在启动时固定（main.py RequestSizeLimitMiddleware），所以运行时只能调低、
# 不能超过环境变量值。
def _env(name: str, fallback):
    try:
        from app.core.config import settings
        return getattr(settings, name)
    except Exception:  # noqa: BLE001  导入期/测试期拿不到 settings 时用硬编码值
        return fallback


_RUNTIME = [
    # key, group, 中文, 英文, 环境变量, 硬回退, min, max, unit, help
    ("security.login_max_failures", "security", "账号连续失败锁定次数", "Failed logins before lockout",
     "LOGIN_MAX_FAILURES", 5, 3, 20, "次", "同一账号 + 同一 IP 在锁定时长内失败达到该次数即锁定。"),
    ("security.login_max_failures_per_ip", "security", "单 IP 失败上限", "Failed logins per IP",
     "LOGIN_MAX_FAILURES_PER_IP", 20, 5, 500, "次", "同一 IP 对任意账号的失败总数上限，防撞库。"),
    ("security.login_lockout_minutes", "security", "锁定时长", "Lockout duration",
     "LOGIN_LOCKOUT_MINUTES", 15, 1, 1440, "分钟", "也是失败次数的统计窗口。"),
    ("security.access_token_minutes", "security", "访问令牌有效期", "Access token lifetime",
     "ACCESS_TOKEN_EXPIRE_MINUTES", 15, 1, 60, "分钟", "只影响之后签发的令牌；前端会在到期前自动续期。"),
    ("security.refresh_token_days", "security", "登录保持天数", "Stay signed in for",
     "REFRESH_TOKEN_EXPIRE_DAYS", 7, 1, 90, "天", "刷新令牌有效期，超过需要重新登录。只影响之后签发的令牌。"),
    ("upload.max_mb", "upload", "上传文件大小上限", "Max upload size",
     None, 20, 1, None, "MB", "只能调低：上限不能超过环境变量 MAX_UPLOAD_BYTES（调高需改环境变量并重启）。"),
    ("upload.max_rows", "upload", "导入最大行数", "Max import rows",
     "MAX_UPLOAD_ROWS", 500_000, 100, 5_000_000, "行", "表格导入超过该行数直接拒绝。"),
    ("upload.max_columns", "upload", "导入最大列数", "Max import columns",
     "MAX_UPLOAD_COLUMNS", 500, 5, 5000, "列", ""),
    ("ingest.live_window_minutes", "ingest", "断线补传判定窗口", "Backfill detection window",
     "INGEST_LIVE_WINDOW_MINUTES", 15, 1, 1440, "分钟",
     "网关一批读数里最新一条也早于该时间，按断线补传处理（不关闭通讯中断报警、不把设备置为在线）。"),
    ("ai.local_max_tokens", "ai", "本地模型最大生成长度", "Local LLM max new tokens",
     "AI_LOCAL_LLM_MAX_TOKENS", 512, 32, 4096, "tokens", "仍受模型上下文长度限制，超出会自动截短。"),
]
_ENV_OF: dict[str, tuple[Optional[str], Any]] = {}
for (_k, _g, _l, _le, _envn, _fb, _lo, _hi, _u, _h) in _RUNTIME:
    if _k == "upload.max_mb":
        _envmax = int(_env("MAX_UPLOAD_BYTES", 20 * 1024 * 1024)) // (1024 * 1024) or 1
        _d = SettingDef(_k, _g, _l, _le, "int", _envmax, min=_lo, max=_envmax, unit=_u, help=_h,
                        consumer="app/services/upload_security.py default_limits")
    else:
        _d = SettingDef(_k, _g, _l, _le, "int", int(_env(_envn, _fb)), min=_lo, max=_hi, unit=_u, help=_h,
                        consumer=f"settings.{_envn}（运行时覆盖）")
    _DEFS.append(_d)
    _ENV_OF[_k] = (_envn, _fb)

_DEFS.extend([
    SettingDef(
        "download.mirror_mode", "download", "下载镜像模式", "Download mirror mode", "str", "mirror_first",
        choices=("auto", "mirror_first", "primary_only"),
        help="模型/核心包/引擎下载时先试谁：mirror_first（镜像优先，国内推荐）、auto（官方源优先，失败切镜像）、primary_only（仅官方源）。改完立即生效，下次下载起用。",
        consumer="app.services.download_mirrors",
    ),
    SettingDef(
        "download.ghproxy_base", "download", "GitHub 镜像代理地址", "GitHub mirror proxy base", "str", "https://ghproxy.cn",
        help="GitHub 发布/文件下载走的代理前缀（格式：{代理}/{原始地址}，如 https://ghproxy.cn/https://github.com/…）。默认值 https://ghproxy.cn。",
        consumer="app.services.download_mirrors",
    ),
    SettingDef(
        "download.hf_mirror_base", "download", "HuggingFace 镜像地址", "HuggingFace mirror base", "str", "https://hf-mirror.com",
        help="HuggingFace 模型下载的镜像站（与官方同站同路径）。默认值 https://hf-mirror.com。",
        consumer="app.services.download_mirrors",
    ),
])

REGISTRY: dict[str, SettingDef] = {d.key: d for d in _DEFS}

GROUPS = {
    "security": ("登录与会话安全", "Sign-in & sessions"),
    "upload": ("导入与上传", "Imports & uploads"),
    "ingest": ("数据采集", "Data acquisition"),
    "ai": ("AI", "AI"),
    "ui": ("界面", "Interface"),
    "retention": ("数据保留", "Data retention"),
    "download": ("下载镜像", "Download mirrors"),
}

# --- 运行时读取（带短缓存）-------------------------------------------------
import threading as _threading
import time as _time

_CACHE: dict[str, Any] = {}
_CACHE_AT = 0.0
_CACHE_TTL = 10.0          # 秒；写入时立即失效，其他进程/实例最多 10 秒后生效
_LOCK = _threading.Lock()


def invalidate() -> None:
    global _CACHE_AT
    with _LOCK:
        _CACHE.clear()
        _CACHE_AT = 0.0


def _load_all() -> dict[str, Optional[str]]:
    from sqlalchemy import select

    from app.db.session import get_session_factory
    from app.models.system import SystemSetting

    db = get_session_factory()()
    try:
        rows = db.execute(select(SystemSetting.key, SystemSetting.value)
                          .where(SystemSetting.key.in_(list(REGISTRY)))).all()
        return {k: v for k, v in rows}
    finally:
        db.close()


def _live_default(key: str, d: SettingDef) -> Any:
    """实时读取环境变量 / settings 当前值作为默认，避免导入期冻结导致运行时覆盖或 monkeypatch 失效。"""
    if key not in _ENV_OF:
        return d.default
    env_name, fallback = _ENV_OF[key]
    if key == "upload.max_mb":
        return int(_env("MAX_UPLOAD_BYTES", 20 * 1024 * 1024)) // (1024 * 1024) or 1
    if env_name:
        return int(_env(env_name, fallback))
    return d.default


def runtime(key: str) -> Any:
    """读取方调用：数据库里存了合法值就用它，否则实时读取环境变量/settings 默认。
    任何异常都回退默认，绝不因为设置表读不到而让登录/上传/采集失败。"""
    global _CACHE_AT
    d = REGISTRY[key]
    now = _time.monotonic()
    if now - _CACHE_AT > _CACHE_TTL:
        try:
            stored = _load_all()
        except Exception:  # noqa: BLE001
            import logging
            logging.getLogger(__name__).debug("settings table unavailable; using env defaults", exc_info=True)
            stored = {}
        with _LOCK:
            _CACHE.clear()
            _CACHE.update(stored)
            _CACHE_AT = now
    raw = _CACHE.get(key)
    if raw in (None, ""):
        return _live_default(key, d)
    try:
        parsed = d.parse(raw)
    except SettingError:
        return _live_default(key, d)
    if d.type == "int":
        return int(parsed)
    if d.type == "bool":
        return parsed == "true"
    return parsed


def get(key: str) -> Optional[SettingDef]:
    return REGISTRY.get(key)


def validate(key: str, value: Any) -> str:
    """已登记的 key 返回规范化值；未登记的原样返回（保持旧行为）。"""
    d = REGISTRY.get(key)
    if d is None:
        return value
    return d.parse(value)


def validate_many(values: dict[str, Any]) -> tuple[dict[str, str], dict[str, str], list[str]]:
    """返回 (规范化后的值, 错误 {key: msg}, 未登记被忽略的 key)。"""
    ok, errors, ignored = {}, {}, []
    for k, v in (values or {}).items():
        d = REGISTRY.get(k)
        if d is None:
            ignored.append(k)
            continue
        try:
            ok[k] = d.parse(v)
        except SettingError as e:
            errors[k] = e.msg
    return ok, errors, ignored
