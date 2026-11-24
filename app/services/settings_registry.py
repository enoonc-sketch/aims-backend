"""高级设置登记表（补丁 1.0.14-p1）：带类型 / 范围 / 默认值的运行时设置项。

system_settings 表只存字符串，这里登记哪些键是「受管」的：类型、范围、
默认值、分组与消费方。system.py 的高级设置接口（/system/advanced*）据此
渲染、校验、批量写、恢复默认、导入导出；运行时代码用 ``runtime(key)``
读生效值（存了就用存的，没存/非法就用默认值），写后 ``invalidate()``
清缓存立即生效。

未登记的键不受管：``validate`` 原样放行（site_name、ui.* 之外的历史键
仍可经 PUT /system/settings/{key} 自由读写），``validate_many`` 把它们
列进 ignored——批量高级设置只写登记项，免得导入文件把未知键灌进库。
"""
from __future__ import annotations

import logging
import threading
from dataclasses import dataclass
from typing import Any, Optional

logger = logging.getLogger("aims.settings_registry")


class SettingError(Exception):
    """设置值不合法（类型不对 / 超出范围）。``msg`` 供接口拼 422 文案。"""

    def __init__(self, msg: str):
        super().__init__(msg)
        self.msg = msg


@dataclass(frozen=True)
class SettingDef:
    key: str
    group: str
    label: str
    label_en: str
    type: str  # "int" | "float" | "bool" | "str"
    default: Any
    min: Optional[float] = None
    max: Optional[float] = None
    unit: str = ""
    help: str = ""
    consumer: str = ""
    restart_required: bool = False
    choices: Optional[tuple] = None  # str 型可选值白名单（如下载镜像模式）；None 表示不限

    def parse(self, stored: Any) -> Any:
        """把存着的字符串（或导入文件里的 JSON 值）解析成类型化值并校验范围。"""
        if stored is None or (isinstance(stored, str) and stored.strip() == ""):
            raise SettingError(f"{self.key} 为空")
        try:
            if self.type == "int":
                if isinstance(stored, bool):
                    raise ValueError("bool is not int")
                value = int(str(stored).strip()) if isinstance(stored, str) else int(stored)
                if isinstance(stored, float) and stored != value:
                    raise ValueError("not an integer")
            elif self.type == "float":
                value = float(str(stored).strip()) if isinstance(stored, str) else float(stored)
            elif self.type == "bool":
                if isinstance(stored, bool):
                    value = stored
                elif str(stored).strip().lower() in ("true", "1", "yes", "on"):
                    value = True
                elif str(stored).strip().lower() in ("false", "0", "no", "off"):
                    value = False
                else:
                    raise ValueError("not a boolean")
            else:  # str
                value = str(stored)
                if self.choices is not None and value not in self.choices:
                    raise SettingError(f"{self.key} 只能是以下之一：{' / '.join(self.choices)}（收到 {value!r}）")
        except (TypeError, ValueError):
            raise SettingError(f"{self.key} 不是合法的 {self.type} 值：{stored!r}") from None
        if self.type in ("int", "float"):
            if self.min is not None and value < self.min:
                raise SettingError(f"{self.key} 不能小于 {self.min:g}（收到 {value:g}）")
            if self.max is not None and value > self.max:
                raise SettingError(f"{self.key} 不能大于 {self.max:g}（收到 {value:g}）")
        return value

    def effective(self, stored: Any) -> Any:
        """生效值：存了且合法用存的，否则用默认值（非法存值由接口另行标记）。"""
        if stored is None or (isinstance(stored, str) and stored.strip() == ""):
            return self.default
        try:
            return self.parse(stored)
        except SettingError:
            return self.default

    def normalize(self, value: Any) -> str:
        """校验并规范化成入库的字符串形式。"""
        parsed = self.parse(value)
        if self.type == "bool":
            return "true" if parsed else "false"
        return str(parsed)


GROUPS: dict[str, tuple[str, str]] = {
    "retention": ("数据保留", "Data retention"),
    "ingest": ("数据采集", "Data ingest"),
    "ui": ("界面", "User interface"),
    "download": ("下载镜像", "Download mirrors"),
}


def _retention_defs() -> list[SettingDef]:
    # 与 retention.RETENTION_KEYS 的键和默认天数一一对应（那边是清理的执行方）
    rows = [
        ("data_retention_days", "测量读数保留天数", "Measurement retention", 365),
        ("audit_log_retention_days", "审计日志保留天数", "Audit log retention", 730),
        ("snapshot_retention_days", "看板快照保留天数", "Dashboard snapshot retention", 180),
        ("sync_log_retention_days", "外部同步日志保留天数", "External sync log retention", 180),
        ("acquisition_event_retention_days", "采集事件保留天数", "Acquisition event retention", 365),
        ("login_failure_retention_days", "登录失败记录保留天数", "Login failure retention", 30),
        ("ingest_log_retention_days", "网关入库记录保留天数", "Gateway ingest log retention", 30),
        ("maintenance_window_retention_days", "维护窗口记录保留天数", "Maintenance window retention", 730),
    ]
    return [
        SettingDef(
            key=k, group="retention", label=label, label_en=label_en, type="int",
            default=days, min=1, max=3650, unit="天",
            help="超过保留期的记录由每日保留清理删除；改短前可先在高级设置里预览影响行数。",
            consumer="retention.run_retention",
        )
        for k, label, label_en, days in rows
    ]


REGISTRY: dict[str, SettingDef] = {
    d.key: d
    for d in [
        *_retention_defs(),
        SettingDef(
            key="ingest.live_window_minutes", group="ingest",
            label="实时数据判定窗口", label_en="Live-data window",
            type="int", default=15, min=1, max=10080, unit="分钟",
            help="一批读数里最新一条也早于这么多分钟，就按断线补传处理（不判时间戳过旧、"
                 "不关通讯中断报警、不把离线设备置在线）。对应 config.INGEST_LIVE_WINDOW_MINUTES 的运行时覆盖。",
            consumer="communication.gateway_ingest",
        ),
        SettingDef(
            key="ui.refresh_interval", group="ui",
            label="自动刷新间隔", label_en="Auto refresh interval",
            type="int", default=60, min=5, max=3600, unit="秒",
            help="前端页面自动刷新的间隔秒数。",
            consumer="frontend",
        ),
        SettingDef(
            key="ui.api_endpoint", group="ui",
            label="API 端点", label_en="API endpoint",
            type="str", default="",
            help="前端调用后端的地址；留空表示与页面同源。",
            consumer="frontend",
        ),
        SettingDef(
            key="download.mirror_mode", group="download",
            label="下载镜像模式", label_en="Download mirror mode",
            type="str", default="mirror_first",
            choices=("auto", "mirror_first", "primary_only"),
            help="模型/核心包/引擎下载时先试谁：mirror_first（镜像优先，国内推荐）、auto（官方源优先，失败切镜像）、primary_only（仅官方源）。改完立即生效，下次下载起用。",
            consumer="app.services.download_mirrors",
        ),
        SettingDef(
            key="download.ghproxy_base", group="download",
            label="GitHub 镜像代理地址", label_en="GitHub mirror proxy base",
            type="str", default="https://ghproxy.cn",
            help="GitHub 发布/文件下载走的代理前缀（格式：{代理}/{原始地址}，如 https://ghproxy.cn/https://github.com/…）。默认值 https://ghproxy.cn。",
            consumer="app.services.download_mirrors",
        ),
        SettingDef(
            key="download.hf_mirror_base", group="download",
            label="HuggingFace 镜像地址", label_en="HuggingFace mirror base",
            type="str", default="https://hf-mirror.com",
            help="HuggingFace 模型下载的镜像站（与官方同站同路径）。默认值 https://hf-mirror.com。",
            consumer="app.services.download_mirrors",
        ),
    ]
}


def validate(key: str, value: Any) -> Any:
    """单键校验（PUT /system/settings/{key} 用）：登记项规范化，未登记原样放行。"""
    d = REGISTRY.get(key)
    if d is None:
        return value
    return d.normalize(value)


def validate_many(values: dict) -> tuple[dict[str, str], dict[str, str], list[str]]:
    """批量校验：返回 (ok 规范化值, errors 键->原因, ignored 未登记键)。"""
    ok: dict[str, str] = {}
    errors: dict[str, str] = {}
    ignored: list[str] = []
    for key, value in (values or {}).items():
        d = REGISTRY.get(key)
        if d is None:
            ignored.append(key)
            continue
        try:
            ok[key] = d.normalize(value)
        except SettingError as e:
            errors[key] = e.msg
    return ok, errors, ignored


# ---------------------------------------------------------------------------
# 运行时读取（带进程内缓存；写设置后 invalidate() 立即生效）
# ---------------------------------------------------------------------------
_cache: dict[str, Any] = {}
_cache_lock = threading.Lock()


def invalidate() -> None:
    with _cache_lock:
        _cache.clear()


def runtime(key: str) -> Any:
    """登记项的当前生效值（类型化）。未登记的键抛 KeyError——调用方拼错键
    应该当场暴露，而不是静默拿到一个假默认值。"""
    d = REGISTRY[key]
    with _cache_lock:
        if key in _cache:
            return _cache[key]
    stored: Optional[str] = None
    try:
        from sqlalchemy import select

        from app.db.session import get_session_factory
        from app.models.system import SystemSetting

        SessionLocal = get_session_factory()
        db = SessionLocal()
        try:
            row = db.scalar(select(SystemSetting).where(SystemSetting.key == key))
            stored = row.value if row is not None else None
        finally:
            db.close()
    except Exception:
        logger.warning("settings_registry.runtime(%s): DB read failed, using default", key, exc_info=True)
    value = d.effective(stored)
    with _cache_lock:
        _cache[key] = value
    return value
