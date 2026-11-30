"""数据质量评估 (实时数据 -> 数据质量 -> 报警)。

之前 `measurements.quality` 只是一个从来不被计算的字符串: 导入路径一律写 "good",
报警和 AI 诊断也从不看它。这里给每条读数一个真实的质量等级:

    good       正常
    uncertain  存疑 —— 仍会参与报警判断(报警信息里会注明存疑原因), 但要让人知道
    bad        不可信 —— 不触发工艺报警、不进入 AI 诊断的证据; 连续出现则升级为「数据质量报警」
    calibrating 标定中 —— 设备处于标定中，读数不触发工艺报警、不进入 AI 诊断的证据
    maintenance 维护中 —— 设备处于维护中，同上
    comm_lost  通讯中断 —— 网关/设备明确上报通讯中断，同上

设计取舍(重要): 只有**确定不可信**的数据才会被标 bad 并压制工艺报警:
    - 数值不是有限数 (NaN / inf)
    - 时间戳在未来(超过容忍度)
    - 设备/网关自己上报了 bad (对应 OPC 的 Bad 质量码)
统计类判断 —— 尖峰(spike)、冻结(flatline)、超出 TAG 量程、实时数据时间戳过旧 —— 只标 uncertain,
**不**压制报警。原因: 真实的工艺突变从统计上看就是"尖峰", 如果把它标成 bad 并吞掉报警,
就是把最该报的报警漏了。

TAG 的 low_limit/high_limit 在这里被当作**仪表量程**使用(不是报警阈值; 报警阈值在 AlarmRule)。
"""
from __future__ import annotations

import math
import statistics
from collections import Counter, deque
from dataclasses import dataclass, field
from datetime import datetime, timedelta, timezone
from typing import Any, Iterable, Optional

from sqlalchemy import select
from sqlalchemy.orm import Session

from app.models.device import Device, DeviceComponent
from app.models.measurement import Measurement
from app.services import maintenance_window  # fix-3：按时间判定维护窗口（见 assess_rows）

GOOD, UNCERTAIN, BAD = "good", "uncertain", "bad"
# 1.0.13 P1 新增质量值:
#   calibrating  标定中 —— 设备正在标定，读数不参与报警判定与 AI 证据
#   maintenance  维护中 —— 设备正在维护/检修，同上
#   comm_lost    通讯中断 —— 网关/设备明确上报通讯中断（不是推导值，见 device_quality_override）
CALIBRATING, MAINTENANCE, COMM_LOST = "calibrating", "maintenance", "comm_lost"
# 质量劣化顺序: bad（确定不可信）最差；comm_lost 次之；标定/维护中再次之；uncertain 仅存疑。
_RANK = {GOOD: 0, UNCERTAIN: 1, CALIBRATING: 2, MAINTENANCE: 2, COMM_LOST: 3, BAD: 4}
# 不参与工艺报警判定与 AI 证据的质量（uncertain 不在其中：1.0.12 现状是 uncertain
# 照常参与报警、仅在报警信息里注明存疑，本批保持该语义，见 CHANGES_1_0_13_P1.md）。
EXCLUDED_FROM_ALARMS = frozenset({BAD, CALIBRATING, MAINTENANCE, COMM_LOST})

FUTURE_TOLERANCE = timedelta(minutes=5)
STALE_AFTER = timedelta(hours=24)      # 仅实时路径: 时间戳比"现在"旧这么多 -> uncertain
RANGE_TOLERANCE = 0.05                 # 超出 TAG 量程 5% 跨度以上 -> uncertain
FLATLINE_N = 10                        # 连续这么多个完全相同的非零值 -> 疑似冻结
SPIKE_MIN_TAIL = 10
SPIKE_K = 8.0
TAIL_KEEP = 30
DQ_ALARM_CONSECUTIVE_BAD = 3           # 末尾连续 bad 达到这个数 -> 数据质量报警

REASON_TEXT = {
    "not_finite": "数值不是有限数",
    "future_timestamp": "时间戳在未来",
    "client_bad": "设备/网关上报质量为 bad",
    "client_uncertain": "设备/网关上报质量存疑",
    "client_calibrating": "设备上报标定中",
    "client_maintenance": "设备上报维护中",
    "maintenance_window": "处于维护/标定窗口内",  # fix-3：读数落在维护窗口内
    "client_comm_lost": "设备/网关上报通讯中断",
    "device_calibrating": "设备处于标定中状态",
    "device_maintenance": "设备处于维护中状态",
    "out_of_tag_range": "超出 TAG 量程",
    "spike": "孤立尖峰",
    "flatline": "数值疑似冻结",
    "stale_timestamp": "时间戳过旧",
}


def worse(a: str, b: str) -> str:
    return a if _RANK.get(a, 0) >= _RANK.get(b, 0) else b


def _aware(dt: Optional[datetime]) -> Optional[datetime]:
    if dt is None:
        return None
    return dt if dt.tzinfo else dt.replace(tzinfo=timezone.utc)


def describe(reasons: Iterable[str]) -> str:
    return "、".join(REASON_TEXT.get(r, r) for r in reasons)


@dataclass
class Assessment:
    quality: str = GOOD
    reasons: list[str] = field(default_factory=list)
    window_id: Optional[int] = None      # fix-3：命中的维护窗口（quality == maintenance 时）


class ComponentAssessor:
    """有状态地逐条评估同一 (设备, 组分) 的读数, 按时间顺序喂入。"""

    def __init__(
        self,
        *,
        low: Optional[float],
        high: Optional[float],
        tail: list[float],
        realtime: bool,
        now: datetime,
    ) -> None:
        self.low, self.high = low, high
        self.realtime = realtime
        self.now = now
        self.recent: deque[float] = deque(tail[-TAIL_KEEP:], maxlen=TAIL_KEEP)

    def _far(self, value: float, med: float, scale: float) -> bool:
        return abs(value - med) > SPIKE_K * scale

    def assess(self, value: float, ts: Optional[datetime], client_quality: Optional[str]) -> Assessment:
        reasons: list[str] = []
        quality = GOOD

        cq = (client_quality or GOOD).strip().lower()
        if cq == BAD:
            quality, reasons = BAD, reasons + ["client_bad"]
        elif cq == UNCERTAIN:
            quality, reasons = UNCERTAIN, reasons + ["client_uncertain"]
        elif cq in (CALIBRATING, "calibration"):
            # 1.0.14：设备自报 "calibration"（名词拼法，fix-3 的 _CLIENT_MAINTENANCE 覆盖它）
            # 也要当标定中处理；旧代码只认 "calibrating"，漏掉后会按 good 参与报警判定。
            # 标签仍用 1.0.13 的 calibrating（与 maintenance 区分更细），不是 fix-3 的 maintenance。
            quality, reasons = CALIBRATING, reasons + ["client_calibrating"]
        elif cq == MAINTENANCE:
            quality, reasons = MAINTENANCE, reasons + ["client_maintenance"]
        elif cq == COMM_LOST:
            quality, reasons = COMM_LOST, reasons + ["client_comm_lost"]

        if value is None or not math.isfinite(value):
            return Assessment(BAD, reasons + ["not_finite"])

        ts = _aware(ts)
        if ts is not None:
            if ts > self.now + FUTURE_TOLERANCE:
                quality = worse(quality, BAD)
                reasons.append("future_timestamp")
            elif self.realtime and ts < self.now - STALE_AFTER:
                quality = worse(quality, UNCERTAIN)
                reasons.append("stale_timestamp")

        if self.low is not None and self.high is not None and self.high > self.low:
            span = self.high - self.low
            margin = RANGE_TOLERANCE * span
            if value < self.low - margin or value > self.high + margin:
                quality = worse(quality, UNCERTAIN)
                reasons.append("out_of_tag_range")

        if quality != BAD:
            # 冻结: 最近 N-1 个 + 当前 全部相同且非零 (零常见于"该组分不存在", 不算冻结)
            if len(self.recent) >= FLATLINE_N - 1 and value != 0:
                window = list(self.recent)[-(FLATLINE_N - 1):] + [value]
                if max(window) == min(window):
                    quality = worse(quality, UNCERTAIN)
                    reasons.append("flatline")
            # 尖峰: 只标"孤立"的单点; 连续两点都远离基线说明是水平跃迁(可能是真实工艺变化), 不标
            if len(self.recent) >= SPIKE_MIN_TAIL:
                med = statistics.median(self.recent)
                mad = statistics.median(abs(x - med) for x in self.recent)
                scale = max(1.4826 * mad, 0.02 * abs(med), 1e-9)
                if self._far(value, med, scale) and not self._far(self.recent[-1], med, scale):
                    quality = worse(quality, UNCERTAIN)
                    reasons.append("spike")
            self.recent.append(value)

        return Assessment(quality, reasons)


@dataclass
class QualityReport:
    counts: Counter = field(default_factory=Counter)
    by_row: dict[int, Assessment] = field(default_factory=dict)   # id(row) -> Assessment
    trailing_bad: dict[str, int] = field(default_factory=dict)    # 组分 -> 本批末尾连续 bad 数
    all_bad: dict[str, bool] = field(default_factory=dict)        # 组分 -> 本批是否全部 bad
    reasons: dict[str, Counter] = field(default_factory=dict)     # 组分 -> 原因计数

    def summary(self) -> dict:
        return {k: int(self.counts.get(k, 0)) for k in (GOOD, UNCERTAIN, BAD, CALIBRATING, MAINTENANCE, COMM_LOST)}


def device_quality_override(device: Device) -> Optional[str]:
    """设备整机质量覆盖（标定中 / 维护中），判定来源写死在这里：

    只认 Device.status == "calibrating" / "maintenance"（操作员/检修流程在设备页显式置位，
    状态字段是自由字符串，无需新增表或字段）。

    刻意不用「有未结案维护工单」作判定：报警自动建的工单（process 报警 -> repair、
    comm/data_quality 报警 -> inspection，status=open）会让任何报过警的设备永远被当作
    维护中，形成「报过一次警就再也不报警」的反馈回路。

    comm_lost 不在这里推导：设备默认状态就是 offline，从 offline 推导会把所有新设备
    的读数都标 comm_lost；comm_lost 只认网关/设备明确上报的质量码（见 assess 的
    client_quality 分支）。
    """
    status = (getattr(device, "status", None) or "").strip().lower()
    if status == CALIBRATING:
        return CALIBRATING
    if status == MAINTENANCE:
        return MAINTENANCE
    return None


def _load_tail(db: Session, device_id: int, component: str, before: Optional[datetime]) -> list[float]:
    stmt = select(Measurement.value).where(
        Measurement.device_id == device_id,
        Measurement.component_name == component,
        # fix-3：维护期读数不能污染尖峰/冻结的基线（1.0.13 的 EXCLUDED_FROM_ALARMS 含
        # bad/calibrating/maintenance/comm_lost，比 fix-3 的 NOT_USABLE 更全）
        Measurement.quality.notin_(EXCLUDED_FROM_ALARMS),
    )
    if before is not None:
        stmt = stmt.where(Measurement.time < before)
    stmt = stmt.order_by(Measurement.time.desc()).limit(TAIL_KEEP)
    return list(reversed(db.scalars(stmt).all()))


def prior_bad_run(db: Session, device_id: int, component: str, before: Optional[datetime], cap: int = 10) -> int:
    """在 `before` 之前, 该点位连续 bad 的条数 (从最近往回数)。"""
    stmt = select(Measurement.quality).where(
        Measurement.device_id == device_id, Measurement.component_name == component
    )
    if before is not None:
        stmt = stmt.where(Measurement.time < before)
    n = 0
    for q in db.scalars(stmt.order_by(Measurement.time.desc()).limit(cap)).all():
        if q != BAD:
            break
        n += 1
    return n


def assess_rows(db: Session, device: Device, rows: list[Measurement], *, realtime: bool) -> QualityReport:
    """给 `rows` (尚未写入数据库的 Measurement) 逐条定级, 就地修改 row.quality。

    必须在这些行被写库**之前**调用: 它要读取库里已有的历史作为基线, 不能把本批数据自己读进去。
    """
    report = QualityReport()
    if not rows:
        return report
    now = datetime.now(timezone.utc)
    # fix-3：本批读数时间跨度内生效的维护窗口（一次查询）。窗口内的读数直接定级
    # maintenance（带 window_id，供 data_chain 记 suppressed_breaches），不交给
    # assessor——它的基线不能被这段读数污染。设备自报维护/标定仍走 assessor 的
    # client 质量映射（1.0.13 的 calibrating / maintenance 区分更细，保留）。
    stamps = [_aware(r.time) or now for r in rows]
    windows = maintenance_window.load_windows(db, device.id, min(stamps), max(stamps))
    # 设备级覆盖：标定/维护中的设备，本批所有读数都先按对应质量标（再与逐条评估结果取较差者，
    # 所以数值本身不可信时仍是 bad，见 worse() 的劣化顺序）。
    override = device_quality_override(device)
    override_reason = (
        "device_calibrating" if override == CALIBRATING
        else "device_maintenance" if override == MAINTENANCE else None
    )

    tags = {
        t.component_name: t
        for t in db.scalars(select(DeviceComponent).where(DeviceComponent.device_id == device.id)).all()
    }

    by_comp: dict[str, list[Measurement]] = {}
    for r in rows:
        by_comp.setdefault(r.component_name, []).append(r)

    for comp, comp_rows in by_comp.items():
        comp_rows.sort(key=lambda r: _aware(r.time) or now)
        first_ts = _aware(comp_rows[0].time)
        tag = tags.get(comp)
        assessor = ComponentAssessor(
            low=float(tag.low_limit) if tag is not None and tag.low_limit is not None else None,
            high=float(tag.high_limit) if tag is not None and tag.high_limit is not None else None,
            tail=_load_tail(db, device.id, comp, first_ts),
            realtime=realtime,
            now=now,
        )
        run = 0
        n_bad = 0
        reason_counter: Counter = Counter()
        for r in comp_rows:
            win = windows.match(comp, _aware(r.time) or now)
            if win is not None:
                # 维护/标定窗口内：直接定级，不交给 assessor（见上方注释）。
                # 设备级覆盖（标定中）让位于更具体的时间窗口：两者报警行为相同
                #（都在 EXCLUDED_FROM_ALARMS 里），窗口的 window_id 必须保留以便追溯。
                a = Assessment(MAINTENANCE, ["maintenance_window"], window_id=win.id)
                r.quality = MAINTENANCE
                report.by_row[id(r)] = a
                report.counts[MAINTENANCE] += 1
                reason_counter.update(a.reasons)
                run = 0
                continue
            a = assessor.assess(r.value, r.time, r.quality)
            if override is not None:
                a = Assessment(worse(override, a.quality),
                               a.reasons + [override_reason] if a.quality != override else a.reasons)
            r.quality = a.quality
            report.by_row[id(r)] = a
            report.counts[a.quality] += 1
            reason_counter.update(a.reasons)
            if a.quality == BAD:
                run += 1
                n_bad += 1
            else:
                run = 0
        report.trailing_bad[comp] = run
        report.all_bad[comp] = n_bad == len(comp_rows)
        report.reasons[comp] = reason_counter
    return report


# ---------------------------------------------------------------------------
# Acquisition-event rule check (industrial core, POST /industrial/acquisition-events).
# Independent of the reading assessor above: it validates ONE raw acquisition event and
# returns issue dicts that are stored as DataQualityEvent rows.
# ---------------------------------------------------------------------------
QUALITY_GOOD = "good"
QUALITY_CODES = {"good", "uncertain", "bad", "stale", "estimated", "manual",
                 "calibrating", "maintenance", "comm_lost"}

def validate_measurement(*, value: Any, quality: str, low: float | None = None, high: float | None = None,
                         source_timestamp: datetime | None = None, received_at: datetime | None = None) -> list[dict]:
    issues = []
    q = (quality or QUALITY_GOOD).lower()
    if q not in QUALITY_CODES:
        issues.append({"rule_code":"QUALITY_CODE_INVALID","severity":"error","details":{"quality":quality}})
    try:
        v = float(value)
        if low is not None and v < float(low):
            issues.append({"rule_code":"OUT_OF_RANGE_LOW","severity":"warning","details":{"value":v,"low":float(low)}})
        if high is not None and v > float(high):
            issues.append({"rule_code":"OUT_OF_RANGE_HIGH","severity":"warning","details":{"value":v,"high":float(high)}})
    except (TypeError, ValueError):
        issues.append({"rule_code":"VALUE_NOT_NUMERIC","severity":"error","details":{"value":str(value)}})
    if source_timestamp and received_at:
        delay = (received_at - source_timestamp).total_seconds()
        if delay > 300:
            issues.append({"rule_code":"STALE_SOURCE","severity":"warning","details":{"delay_seconds":delay}})
    return issues


# ---------------------------------------------------------------------------
# 单一批次质量校验入口（导入管线收口）
# ---------------------------------------------------------------------------
@dataclass
class BatchQualityResult:
    """单一批量质量校验入口的返回结构。"""
    accepted: list[Any] = field(default_factory=list)
    received: int = 0
    abnormal: int = 0
    blocked: int = 0
    duplicates: int = 0
    report: QualityReport = field(default_factory=QualityReport)
    blocked_reasons: Counter = field(default_factory=Counter)

    def stats(self) -> dict[str, Any]:
        return {
            "received": self.received,
            "accepted": len(self.accepted),
            "abnormal": self.abnormal,
            "blocked": self.blocked,
            "duplicates": self.duplicates,
            "quality": self.report.summary(),
            "blocked_reasons": dict(self.blocked_reasons),
        }


def validate_batch_readings(
    db: Session,
    device: Device,
    rows: list[Any],
    *,
    realtime: bool,
    deduplicate: bool = True,
) -> BatchQualityResult:
    """单一批量质量校验入口：缺失值/非法数值、时间戳合法性、重复幂等拦截 + 量程/统计定级。

    必须在写库（及 data_chain.process_readings）之前调用。
    - 拦截（blocked）：缺组分名、缺时间戳、时间戳超前未来容忍度、数值为 None/NaN/Inf、重复数据；
    - 异常（abnormal）：通过拦截但定级非 good（uncertain/bad/calibrating/maintenance/comm_lost）。
    """
    res = BatchQualityResult(received=len(rows))
    if not rows:
        return res

    now = datetime.now(timezone.utc)
    seen_keys: set[tuple[int, str, datetime]] = set()
    candidates: list[Any] = []

    for r in rows:
        comp = (getattr(r, "component_name", None) or "").strip()
        if not comp:
            res.blocked += 1
            res.blocked_reasons["missing_component"] += 1
            continue

        val = getattr(r, "value", None)
        if val is None or not isinstance(val, (int, float)) or not math.isfinite(val):
            res.blocked += 1
            res.blocked_reasons["not_finite"] += 1
            continue

        ts = _aware(getattr(r, "time", None))
        if ts is None:
            res.blocked += 1
            res.blocked_reasons["missing_timestamp"] += 1
            continue
        if ts > now + FUTURE_TOLERANCE:
            res.blocked += 1
            res.blocked_reasons["future_timestamp"] += 1
            continue

        key = (device.id, comp, ts)
        if deduplicate and key in seen_keys:
            res.blocked += 1
            res.duplicates += 1
            res.blocked_reasons["duplicate_in_batch"] += 1
            continue
        seen_keys.add(key)
        candidates.append(r)

    if deduplicate and candidates:
        times = [_aware(r.time) for r in candidates]
        comps = {r.component_name for r in candidates}
        existing = set(
            db.execute(
                select(Measurement.device_id, Measurement.component_name, Measurement.time).where(
                    Measurement.device_id == device.id,
                    Measurement.component_name.in_(comps),
                    Measurement.time >= min(times),
                    Measurement.time <= max(times),
                )
            ).all()
        )
        existing_norm = {(d_id, c_name, _aware(t)) for d_id, c_name, t in existing}
        deduped: list[Any] = []
        for r in candidates:
            if (device.id, r.component_name, _aware(r.time)) in existing_norm:
                res.blocked += 1
                res.duplicates += 1
                res.blocked_reasons["duplicate_in_db"] += 1
                continue
            deduped.append(r)
        candidates = deduped

    res.accepted = candidates
    if candidates:
        res.report = assess_rows(db, device, candidates, realtime=realtime)
        res.abnormal = sum(cnt for q, cnt in res.report.counts.items() if q != GOOD)
    return res
