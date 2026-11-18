"""Auto-linking pipeline for the relationship chain that every import
endpoint should feed into, instead of writing rows into an isolated table:

    设备(Device) -> TAG(DeviceComponent) -> 通讯(Gateway)
        -> 实时数据(Measurement) -> 数据质量 -> 报警(Alarm) -> AI诊断(AIDiagnosis)
        -> 知识库(KB 摘录 / SOP) -> 工单(WorkOrder) -> 维修结果(MaintenanceRecord)
        -> AI反馈(AIDiagnosisFeedback)
    设备(Device) -> 资产(Asset)
    设备(Device) -> 实验室(LabSample / LabCorrelationResult)
    设备型号(DeviceModel) -> 知识库(MaintenanceSOP / KnowledgeDocument)

Every per-module `/import` endpoint (devices, gateways, analysis/measurements,
lab, assets) calls into this module so that importing data from any one of
those modules doesn't just insert rows into its own table — it also ensures
the device has the TAG it needs, that the TAG is linked to the communication
channel that feeds it, and that a value breaching a configured limit produces
an Alarm and, from that Alarm, a WorkOrder — the same chain a real value
arriving over the wire would go through, whether the value got there via
live polling or a spreadsheet import.
"""
from __future__ import annotations

import logging
from dataclasses import dataclass, field
from datetime import datetime, timedelta, timezone
from typing import Optional

from sqlalchemy import func, select
from sqlalchemy.exc import IntegrityError
from sqlalchemy.orm import Session

from app.models.ai import AIDiagnosis
from app.models.alarm import Alarm, AlarmRule
from app.models.device import Device, DeviceComponent, Gateway, GatewayDevice
from app.models.maintenance import WorkOrder
from app.models.measurement import Measurement
from app.services import data_quality, diagnosis_flow
from app.services.alarms_hooks import maybe_create_work_order_for_alarm

logger = logging.getLogger(__name__)


# ---------------------------------------------------------------- TAG -----
def get_or_create_tag(
    db: Session,
    device: Device,
    component_name: str,
    *,
    gateway: Optional[Gateway] = None,
    unit: Optional[str] = None,
    low_limit: Optional[float] = None,
    high_limit: Optional[float] = None,
    tag_address: Optional[str] = None,
) -> DeviceComponent:
    """设备 -> TAG: get the DeviceComponent (tag) for (device, component_name),
    creating it if this is the first time data/config for that component has
    ever shown up for this device. Any explicitly-given fields (gateway,
    limits, address) are applied even to an existing tag — later imports can
    fill in comms/limits that an earlier one didn't know yet — but never
    clear a value the tag already has."""
    tag = db.scalar(
        select(DeviceComponent).where(
            DeviceComponent.device_id == device.id,
            DeviceComponent.component_name == component_name,
        )
    )
    if tag is None:
        tag = DeviceComponent(
            device_id=device.id,
            component_name=component_name,
            unit=unit or "%",
            low_limit=low_limit,
            high_limit=high_limit,
            gateway_id=gateway.id if gateway else None,
            tag_address=tag_address,
        )
        db.add(tag)
        # 并发安全（审计项 D-6）：两个并发批次（实时推送+导入）可能同时走到这里，
        # 撞 (device_id, component_name) 唯一索引。用 SAVEPOINT 包住插入——失败只
        # 回滚这次插入（保留本事务里已完成的工作），然后采用并发方写入的那一行。
        try:
            with db.begin_nested():
                db.flush()
        except IntegrityError:
            tag = db.scalar(
                select(DeviceComponent).where(
                    DeviceComponent.device_id == device.id,
                    DeviceComponent.component_name == component_name,
                )
            )
            if tag is None:
                raise
        else:
            if gateway is not None:
                link_gateway(db, device, gateway)
            return tag

    if gateway is not None and tag.gateway_id is None:
        tag.gateway_id = gateway.id
        link_gateway(db, device, gateway)
    if unit and tag.unit in (None, "", "%"):
        tag.unit = unit
    if low_limit is not None and tag.low_limit is None:
        tag.low_limit = low_limit
    if high_limit is not None and tag.high_limit is None:
        tag.high_limit = high_limit
    if tag_address and not tag.tag_address:
        tag.tag_address = tag_address
    return tag


# ------------------------------------------------------------ 通讯 --------
def link_gateway(db: Session, device: Device, gateway: Gateway) -> None:
    """TAG -> 通讯: make sure this device is associated with this gateway
    (the many-to-many join used by the Communication page to show which
    devices ride which gateway)."""
    existing = db.get(GatewayDevice, {"gateway_id": gateway.id, "device_id": device.id})
    if existing is not None:
        return
    # 会话是 autoflush=False：同一事务里前面刚 add 但还没 flush 的关联，db.get() 看不到，
    # 重复 add 会在提交时撞 (gateway_id, device_id) 唯一约束（POST /devices/{id}/components
    # 给新 TAG 绑网关时就是这样返回 500 的）。所以要连"待写入"的对象一起查。
    for obj in db.new:
        if isinstance(obj, GatewayDevice) and obj.gateway_id == gateway.id and obj.device_id == device.id:
            return
    db.add(GatewayDevice(gateway_id=gateway.id, device_id=device.id))


# ------------------------------------------------------- 报警 / 维护 -------
_OPEN_STATUSES = ("active", "acknowledged")


@dataclass
class ChainOutcome:
    """一次入库经过整条链之后, 产出了什么。"""

    quality: dict = field(default_factory=lambda: {"good": 0, "uncertain": 0, "bad": 0,
                                                   "calibrating": 0, "maintenance": 0, "comm_lost": 0})
    suppressed_breaches: dict = field(default_factory=dict)    # fix-3：维护窗口 id -> 窗口内被压制的越限读数次数
    alarms: list[Alarm] = field(default_factory=list)          # 工艺阈值报警
    dq_alarms: list[Alarm] = field(default_factory=list)       # 数据质量报警
    suppressed: list[dict] = field(default_factory=list)       # 被抑制未开的报警（屏蔽/检修窗口/抖动）：记原因，不静默丢
    comm_alarms_resolved: int = 0                              # 数据恢复后自动关闭的通讯中断报警
    diagnoses: list[AIDiagnosis] = field(default_factory=list)
    work_orders: list[WorkOrder] = field(default_factory=list)


def _aware(dt: Optional[datetime]) -> Optional[datetime]:
    if dt is None:
        return None
    return dt if dt.tzinfo else dt.replace(tzinfo=timezone.utc)


def open_alarm_exists(
    db: Session, device_id: int, *, rule_id: Optional[int] = None, component_name: Optional[str] = None,
    alarm_type: str = "process",
) -> bool:
    """同一条规则(或同一点位的同类报警)上是否已有"未结案"的报警。

    「未结案」= active **或 acknowledged**。之前只查 active: 报警被确认(acknowledged)之后
    下一个超限读数会再开一条报警、再开一张工单, 同一个故障两张单。"""
    stmt = select(Alarm.id).where(
        Alarm.device_id == device_id, Alarm.alarm_type == alarm_type, Alarm.status.in_(_OPEN_STATUSES)
    )
    if rule_id is not None:
        stmt = stmt.where(Alarm.rule_id == rule_id)
    else:
        stmt = stmt.where(Alarm.component_name == component_name)
    return db.scalar(stmt.limit(1)) is not None


def on_alarm_created(db: Session, alarm: Alarm) -> tuple[Optional[AIDiagnosis], Optional[WorkOrder]]:
    """报警 -> AI诊断 -> 知识库 -> 工单。所有创建报警的路径(阈值 / 数据质量 / 通讯 / 手动 POST)都走这里,
    所以每条报警都带着诊断和知识库依据进工单, 而不是各路径各建各的。

    诊断失败不能吞掉报警和工单(报警是安全相关的, AI 是辅助): 失败只记日志, 工单照建(不带诊断)。"""
    diagnosis: Optional[AIDiagnosis] = None
    try:
        diagnosis = diagnosis_flow.diagnose_alarm(db, alarm, source="alarm_auto")
    except Exception:  # noqa: BLE001
        logger.exception("auto diagnosis failed for alarm %s; continuing without it", alarm.id)
    wo = maybe_create_work_order_for_alarm(db, alarm, diagnosis=diagnosis)
    if wo is not None:
        db.flush()
    return diagnosis, wo


def _new_alarm(
    db: Session, out: ChainOutcome, *, device: Device, component_name: str, alarm_type: str, severity: str,
    message: str, value: Optional[float], rule_id: Optional[int], triggered_at: Optional[datetime],
) -> Alarm:
    alarm = Alarm(
        device_id=device.id, rule_id=rule_id, component_name=component_name, alarm_type=alarm_type,
        severity=severity, message=message, value=value, status="active",
    )
    if triggered_at is not None:
        # 报警发生时间 = 触发它的那条读数的时间(而不是"入库的这一刻"): 诊断取证据窗口要对齐它
        alarm.triggered_at = triggered_at
    db.add(alarm)
    db.flush()
    diagnosis, wo = on_alarm_created(db, alarm)
    if diagnosis is not None:
        out.diagnoses.append(diagnosis)
    if wo is not None:
        out.work_orders.append(wo)
    return alarm


def _breach_direction(rule: AlarmRule, value: float) -> Optional[str]:
    if rule.low_limit is not None and value < float(rule.low_limit):
        return "低于下限"
    if rule.high_limit is not None and value > float(rule.high_limit):
        return "高于上限"
    return None


def _in_recovery_band(rule: AlarmRule, value: float) -> bool:
    """读数是否已回落到死区内（迟滞恢复带）：[low+deadband, high-deadband]。

    deadband=0 时恢复带就是限值内，和 1.0.12 的「回到限值内」同一口径。"""
    db = float(rule.deadband or 0)
    if rule.low_limit is not None and value < float(rule.low_limit) + db:
        return False
    if rule.high_limit is not None and value > float(rule.high_limit) - db:
        return False
    return True


def _breach_run_start(
    db: Session, device_id: int, component_name: str, rule: AlarmRule, before: Optional[datetime],
) -> Optional[datetime]:
    """本批之前、当前这次越限从何时开始：往回找最近一次连续越限的起点。

    往回走、遇到「已回落到死区内」的读数就停（那次越限已经结束）；限值与死区边之间的
    中性区读数、被排除质量（bad/标定中/维护中/通讯中断）的读数不中断也不延长本次越限。
    返回 None = 本批之前没有正在进行的越限（本次越限是新一次，或根本没有历史）。
    只在 delay_seconds > 0（跨批次累计持续越限时间）或 deadband > 0（判断上一次
    读数是否已恢复）时调用。"""
    if before is None:
        return None
    rows = db.scalars(
        select(Measurement).where(
            Measurement.device_id == device_id,
            Measurement.component_name == component_name,
            Measurement.time < before,
        ).order_by(Measurement.time.desc()).limit(200)
    ).all()
    run_start: Optional[datetime] = None
    for r in rows:
        if (r.quality or "") in data_quality.EXCLUDED_FROM_ALARMS:
            continue
        if _breach_direction(rule, float(r.value)) is not None:
            run_start = _aware(r.time)
            continue
        if _in_recovery_band(rule, float(r.value)):
            break
        # 中性区：既不算越限、也不算恢复，继续往回找
    return run_start


def _auto_resolve_on_recovery(
    db: Session, device: Device, rule: AlarmRule, component_name: str, points: list, now: datetime,
) -> int:
    """仅 deadband > 0 的规则：本批最新一条有效读数已回落到死区内，则自动关闭该规则的
    未结案报警（resolution 写明自动恢复）。deadband=0（旧规则缺省）不自动关闭，
    保持 1.0.12「工艺报警须人工解决」的行为。"""
    if float(rule.deadband or 0) <= 0 or not points:
        return 0
    _ts, value, assessment = points[-1]
    if assessment.quality in data_quality.EXCLUDED_FROM_ALARMS:
        return 0
    if not _in_recovery_band(rule, float(value)):
        return 0
    n = 0
    for a in db.scalars(
        select(Alarm).where(
            Alarm.rule_id == rule.id, Alarm.status.in_(_OPEN_STATUSES),
        )
    ).all():
        a.status = "resolved"
        a.resolved_at = now
        a.resolution = "自动恢复：读数回落至死区内"
        n += 1
    return n


def _chatter_count(db: Session, rule: AlarmRule, window_seconds: int, now: datetime) -> int:
    """窗口内该规则已开过的报警数（suppressed 标记行不计入）。"""
    start = now - timedelta(seconds=window_seconds)
    return db.scalar(
        select(func.count()).select_from(Alarm).where(
            Alarm.rule_id == rule.id,
            Alarm.triggered_at >= start,
            Alarm.status != "suppressed",
        )
    ) or 0


def _suppressed_marker_exists(db: Session, rule: AlarmRule, window_seconds: int, now: datetime) -> bool:
    start = now - timedelta(seconds=window_seconds)
    return db.scalar(
        select(Alarm.id).where(
            Alarm.rule_id == rule.id,
            Alarm.triggered_at >= start,
            Alarm.status == "suppressed",
        ).limit(1)
    ) is not None


def _record_chatter_suppression(
    db: Session, out: ChainOutcome, *, device: Device, component_name: str, rule: AlarmRule,
    count: int, now: datetime,
) -> None:
    """抖动抑制：只记一次。本窗口内已有 suppressed 标记行时不再重复记。"""
    window = int(rule.chatter_window_seconds or 60)
    if _suppressed_marker_exists(db, rule, window, now):
        return
    limit = int(rule.chatter_limit or 0)
    message = (
        f"{device.device_code} {component_name} 抖动抑制：规则 #{rule.id} 在 {window} 秒内"
        f"已触发 {count} 次报警（上限 {limit} 次），本窗口内后续触发被抑制"
    )
    marker = Alarm(
        device_id=device.id, rule_id=rule.id, component_name=component_name, alarm_type="process",
        severity=rule.severity, message=message, value=None, status="suppressed", triggered_at=now,
    )
    db.add(marker)
    db.flush()
    out.suppressed.append({"rule_id": rule.id, "component_name": component_name,
                           "reason": "chatter", "message": message})
    logger.info("chatter suppressed rule=%s component=%s count=%s limit=%s", rule.id, component_name, count, limit)


def _count_window_breaches(out: ChainOutcome, counted: set, rule: AlarmRule, points: list,
                         *, window_id: Optional[int] = None) -> None:
    """把窗口内越限的读数记到窗口上（suppressed_breaches，可追溯）。

    1.0.14 修复：同一条读数只记一次。_evaluate_component 是按规则循环的，
    全局规则 + 设备规则同时命中同一测点时，旧代码会在每条规则里各记一次，
    一条越限读数会被记成 2 次（甚至更多）。用 (window_id, assessment 对象)
    去重——同一批读数的 Assessment 实例在各规则循环里是同一个对象。
    window_id 给定时只记该窗口的读数（规则层短路分支用）；不给时按读数
    自身的 window_id 记（逐点循环用）。"""
    for _ts, _value, _a in points:
        if _a.quality != data_quality.MAINTENANCE or _a.window_id is None:
            continue
        if window_id is not None and _a.window_id != window_id:
            continue
        if _breach_direction(rule, _value) is None:
            continue
        key = (_a.window_id, id(_a))
        if key in counted:
            continue
        counted.add(key)
        out.suppressed_breaches[_a.window_id] = out.suppressed_breaches.get(_a.window_id, 0) + 1


def _persist_suppressed_breaches(db: Session, out: ChainOutcome) -> None:
    """把 out.suppressed_breaches 写回窗口行（可追溯：屏蔽了什么）。

    process_readings 与 evaluate_alarm_rules 共用——后者以前直接丢掉
    ChainOutcome，窗口内越限次数永远落不了盘。"""
    if not out.suppressed_breaches:
        return
    from app.models.maintenance_window import MaintenanceWindow

    for wid, n in out.suppressed_breaches.items():
        w = db.get(MaintenanceWindow, wid)
        if w is not None:
            w.suppressed_breaches = int(w.suppressed_breaches or 0) + n


_LATE_AFTER = timedelta(minutes=15)     # fix-3：读数时间比"现在"早过这么久，报警信息里注明是补传/历史数据


def _evaluate_component(
    db: Session, device: Device, component_name: str, points: list, out: ChainOutcome,
) -> None:
    """points: [(time, value, Assessment)] 按时间升序。规则只查一次(而不是每行一次)。

    - bad / calibrating / maintenance / comm_lost 质量的读数不参与阈值判断
      （坏数据与标定/维护/通讯中断期间的数据不该产生工艺报警）；
    - maintenance(维护/标定窗口内)的读数同样不报警, 但越限次数会记到窗口上(屏蔽必须可追溯)；
    - uncertain 的读数照常判断，报警信息里注明存疑原因（1.0.12 现状，保持不变）；
    - 延时（delay_seconds）：越限持续满延时才开报警；持续时间跨批次按库里历史回溯，
      限值与死区边之间的中性区读数不中断计时，回落到死区内才清零；
    - 死区（deadband）：deadband > 0 时，上一次已知读数未回落到死区内，本次越限
      不算新一次（迟滞）；最新读数回落到死区内则自动关闭该规则未结案报警。
      deadband=0 的旧规则不走这两条，与 1.0.12 一致；
    - 抖动（chatter_limit > 0）：窗口内开报警数达到上限后抑制后续触发，只记一条
      suppressed 记录；chatter_limit=0 不启用；
    - 屏蔽/检修窗口：判定前查抑制，被抑制的不开报警，但记进 out.suppressed（不静默丢）；
    - 每条规则只在还没有未结案报警时才开新报警，报警值是**第一条**满足延时的越限读数。"""
    from app.services import alarm_suppression

    rules = db.scalars(
        select(AlarmRule).where(
            AlarmRule.component_name == component_name,
            AlarmRule.is_enabled.is_(True),
            (AlarmRule.device_id == device.id) | (AlarmRule.device_id.is_(None)),
        )
    ).all()
    now = datetime.now(timezone.utc)
    # 1.0.14 修复：窗口内越限读数的去重集合（见 _count_window_breaches）——
    # 同一批读数在多条规则下只记一次，不按规则数翻倍。
    counted_breaches: set = set()
    for rule in rules:
        deadband = float(rule.deadband or 0)
        delay = float(rule.delay_seconds or 0)
        # 恢复自动关闭（只对 deadband > 0 的规则）：先处理，再看是否还有未结案报警
        _auto_resolve_on_recovery(db, device, rule, component_name, points, now)
        if open_alarm_exists(db, device.id, rule_id=rule.id):
            # 1.0.14 修复：已有未结案报警时不开新报警，但窗口内的越限读数仍要
            # 计数——旧代码直接 continue，故障持续期间窗口的屏蔽记录是瞎的。
            win_open = alarm_suppression.active_maintenance_window(
                db, device=device, component_name=component_name, now=now)
            if win_open is not None:
                _count_window_breaches(out, counted_breaches, rule, points, window_id=win_open.id)
            continue
        # 屏蔽 / 检修窗口：不新开报警，但要记一条 suppressed（不静默丢）
        reason = alarm_suppression.check_suppression(
            db, device=device, component_name=component_name, rule=rule, now=now)
        if reason is not None:
            out.suppressed.append({"rule_id": rule.id, "component_name": component_name,
                                   "reason": reason})
            logger.info("alarm suppressed rule=%s component=%s reason=%s", rule.id, component_name, reason)
            # fix-3：当前正处维护窗口内时规则层直接跳过，下面的逐点循环跑不到——但窗口内
            # 越限的读数仍要记到窗口上（suppressed_breaches，可追溯），否则
            # test_breach_inside_window_raises_no_alarm_but_is_counted 会得 0。
            # 1.0.14 修复：只在"窗口抑制"时记——reason 以"检修窗口内"开头才是窗口
            # 压的；屏蔽（shelf）压制的越限不算在窗口头上（旧代码只要此刻有窗口
            # 在生效就记，屏蔽期间的越限也被算到窗口上）。
            if reason.startswith("检修窗口内"):
                win_now = alarm_suppression.active_maintenance_window(
                    db, device=device, component_name=component_name, now=now)
                if win_now is not None:
                    _count_window_breaches(out, counted_breaches, rule, points, window_id=win_now.id)
            continue
        first_ts = points[0][0] if points else None
        # 延时要跨批次累计持续时间、死区要知道上一次读数是否已恢复：两者都要回溯历史
        need_history = delay > 0 or deadband > 0
        breach_start = _breach_run_start(db, device.id, component_name, rule, first_ts) if need_history else None
        # fresh = 本次越限是否新一次（之前已恢复、或无历史）；非新一次时 deadband>0 的规则不开新报警
        fresh = breach_start is None
        for ts, value, assessment in points:
            if assessment.quality == data_quality.MAINTENANCE:
                # fix-3：维护窗口内被压制的越限读数记到窗口上（可追溯），但不报警。
                # 注意：1.0.13 的 check_suppression 已在规则层拦住"当前生效中"的窗口；
                # 这里补的是 data_quality 按时间判定出的窗口内读数（窗口可能已过期）。
                # 1.0.14：经 _count_window_breaches 去重，同一读数在多条规则下只记一次。
                _count_window_breaches(out, counted_breaches, rule, [(ts, value, assessment)])
            if assessment.quality in data_quality.EXCLUDED_FROM_ALARMS:
                continue
            direction = _breach_direction(rule, value)
            if direction is None:
                if _in_recovery_band(rule, value):
                    breach_start = None
                    fresh = True
                continue
            if deadband > 0 and not fresh:
                continue
            if breach_start is None:
                breach_start = ts
            if delay > 0 and ts is not None and breach_start is not None:
                if (ts - breach_start).total_seconds() < delay:
                    continue
            # 抖动抑制：窗口内已开报警达到上限，只记一次 suppressed，不开新报警
            if int(rule.chatter_limit or 0) > 0:
                window = int(rule.chatter_window_seconds or 60)
                count = _chatter_count(db, rule, window, now)
                if count >= int(rule.chatter_limit):
                    _record_chatter_suppression(
                        db, out, device=device, component_name=component_name, rule=rule, count=count, now=now)
                    break
            note = (
                f"（数据质量存疑：{data_quality.describe(assessment.reasons)}）"
                if assessment.quality == data_quality.UNCERTAIN else ""
            )
            if ts is not None and ts < datetime.now(timezone.utc) - _LATE_AFTER:
                # 断线补传 / 历史导入：这条越限发生在过去，别让人以为是此刻正在发生
                note += f"（补传/历史数据，读数时间 {ts:%Y-%m-%d %H:%M} UTC）"
            out.alarms.append(
                _new_alarm(
                    db, out, device=device, component_name=component_name, alarm_type="process",
                    severity=rule.severity,
                    message=f"{device.device_code} {component_name} 读数 {value:g} {direction}（规则 #{rule.id}）{note}",
                    value=value, rule_id=rule.id, triggered_at=ts,
                )
            )
            break


def evaluate_alarm_rules(db: Session, device: Device, component_name: str, value: float) -> list[Alarm]:
    """实时数据 -> 报警 -> AI诊断 -> 工单 (单个读数的兼容入口, 假定质量 good)。
    新代码请用 process_readings, 它会先做数据质量评估。"""
    out = ChainOutcome()
    _evaluate_component(db, device, component_name, [(None, value, data_quality.Assessment())], out)
    # 1.0.14 修复：以前直接丢掉 ChainOutcome，窗口内越限次数（suppressed_breaches）
    # 永远落不了盘——分析导入走这条兼容入口时屏蔽不可追溯。
    _persist_suppressed_breaches(db, out)
    return out.alarms


# 超过这个行数走 PostgreSQL 的 execute_values（多值 INSERT），否则用 SQLAlchemy 的
# executemany。单条/小批（实时上报）保持原路径，语义与以前完全一致。
_PG_EXECUTE_VALUES_THRESHOLD = 2_000


def _pg_upsert_execute_values(db: Session, rows: list) -> None:
    """PostgreSQL 批量 upsert：一条多值 INSERT，比逐行 executemany 快数倍。

    executemany 在 psycopg2 下是"每行一次 Execute"的协议往返（60k 行实测 1.85 s，
    约 31 µs/行）；execute_values 把 1000 行拼成一条语句（多值 VALUES），
    往返次数降到 1/1000。冲突语义、目标列与 SQLAlchemy 版本完全一致：
    以 (time, device_id, component_name) 为主键做 DO UPDATE。

    刻意不用 COPY：COPY 无法携带 ON CONFLICT，只能先灌临时表再 INSERT ... SELECT，
    对 1 万行量级来说收益不如复杂度大；这里优先"简单且能对得上账"。

    直接拿 DBAPI 游标执行，事务仍由 Session 管理（不 commit），所以外部同步等
    调用方依赖的"中途失败整体回滚"不受影响。
    """
    from psycopg2.extras import execute_values

    table = Measurement.__table__
    cols = ("time", "device_id", "component_name", "value", "quality", "import_id")
    sql = (
        f"INSERT INTO {table.name} ({', '.join(cols)}) VALUES %s "
        "ON CONFLICT (time, device_id, component_name) DO UPDATE SET "
        "value = EXCLUDED.value, quality = EXCLUDED.quality, import_id = EXCLUDED.import_id"
    )
    payload = [(r.time, r.device_id, r.component_name, r.value, r.quality, r.import_id) for r in rows]
    # 先把 session 里待写的对象刷出去，避免 DBAPI 游标绕过 ORM 时丢写
    db.flush()
    cur = db.connection().connection.cursor()
    try:
        execute_values(cur, sql, payload, page_size=1000)
    finally:
        cur.close()


def _bulk_upsert_measurements(db: Session, rows: list[Measurement], chunk: int = 5_000) -> None:
    """写入读数；主键冲突时更新，而不是抛 IntegrityError。

    (time, device_id, component_name) 是 measurements 的主键。同一时刻同一测点被
    重复上报/重复导入，在工业现场是常态：网关断线重连会重发缓存数据、现场补录会
    重导同一份 CSV、外部云同步会重叠时间窗。原来的 `bulk_save_objects` 遇到冲突
    直接抛 UniqueViolation，用户看到 HTTP 500 + 一整页堆栈，而数据其实只是重复。

    这里改成幂等写入：已存在则用本次的值/质量覆盖（这正符合"重导是为了修正"的
    现场语义），行数统计仍按本次提交的行数返回。

    分块仍保留（默认 5000 行/批，避免超参数上限与峰值内存翻倍），单事务语义不变。
    """
    if not rows:
        return
    bind = db.get_bind() if hasattr(db, "get_bind") else None
    dialect = getattr(getattr(bind, "dialect", None), "name", "")

    def as_dict(r: Measurement) -> dict:
        return {
            "time": r.time,
            "device_id": r.device_id,
            "component_name": r.component_name,
            "value": r.value,
            "quality": r.quality,
            "import_id": r.import_id,
        }

    for i in range(0, len(rows), chunk):
        part = rows[i:i + chunk]
        if dialect == "postgresql" and len(part) >= _PG_EXECUTE_VALUES_THRESHOLD:
            try:
                _pg_upsert_execute_values(db, part)
                continue
            except ImportError:  # pragma: no cover - psycopg2 是硬依赖，防御性回退
                logger.warning("psycopg2.extras 不可用，回退到 executemany 写入")
        if dialect in ("postgresql", "sqlite"):
            if dialect == "postgresql":
                from sqlalchemy.dialects.postgresql import insert as dialect_insert
            else:
                from sqlalchemy.dialects.sqlite import insert as dialect_insert
            # 用 executemany（把参数字典列表交给 execute）而不是 insert().values([...])：
            # 后者会编译成一条几万个参数的巨型 SQL，PG 解析/绑定开销随行数非线性上升，
            # 实测 2 万行从 ~1.9s 退化到 ~10s。executemany 走 psycopg2 的批量执行，
            # 单行语义不变（冲突仍按 ON CONFLICT DO UPDATE 处理）。
            stmt = dialect_insert(Measurement)
            stmt = stmt.on_conflict_do_update(
                index_elements=["time", "device_id", "component_name"],
                set_={
                    "value": stmt.excluded.value,
                    "quality": stmt.excluded.quality,
                    "import_id": stmt.excluded.import_id,
                },
            )
            db.execute(stmt, [as_dict(r) for r in part])
        else:
            # 其它方言（理论上不会走到）保持原行为，至少不静默丢数据
            db.bulk_save_objects(part)


def process_readings(
    db: Session, device: Device, rows: list[Measurement], *, realtime: bool,
) -> ChainOutcome:
    """把一批尚未写库的读数送过整条链:

        数据质量评估(就地改 row.quality) -> 写库 -> TAG(确保存在)
        -> 报警(阈值 / 连续坏数据) -> AI诊断 -> 知识库 -> 工单
        -> (仅 realtime) 数据恢复则自动关闭该点位的「通讯中断」报警

    所有入库路径(单条 / 批量 / 文件导入 / 外部云数据 / 网关推送)都必须走这里,
    而不是各自 add 行再各自判断阈值。`realtime=False` 表示历史回填: 不做"时间戳过旧"判断,
    也不因此关闭通讯中断报警。调用方负责 commit。"""
    out = ChainOutcome()
    if not rows:
        return out

    report = data_quality.assess_rows(db, device, rows, realtime=realtime)
    out.quality = report.summary()
    # 审计项 D-2：分块写入降低峰值内存（10 万行一次 bulk_save_objects 会临时
    # 翻倍占用），仍保持单事务语义——外部同步等调用方依赖"中途失败整体回滚"，
    # 这里不能中途提交；孤儿 processing 批次由启动时的
    # retention.recover_orphan_imports 回收。
    _bulk_upsert_measurements(db, rows)

    now = datetime.now(timezone.utc)
    by_comp: dict[str, list[Measurement]] = {}
    for r in rows:
        by_comp.setdefault(r.component_name, []).append(r)

    for comp, comp_rows in by_comp.items():
        comp_rows.sort(key=lambda r: _aware(r.time) or now)
        get_or_create_tag(db, device, comp)
        points = [(_aware(r.time), r.value, report.by_row[id(r)]) for r in comp_rows]
        _evaluate_component(db, device, comp, points, out)

        # 数据质量报警: 本批末尾连续 bad; 若本批全 bad, 再加上本批之前已连续的 bad
        run = report.trailing_bad.get(comp, 0)
        if report.all_bad.get(comp):
            run += data_quality.prior_bad_run(db, device.id, comp, _aware(comp_rows[0].time))
        if run >= data_quality.DQ_ALARM_CONSECUTIVE_BAD and not open_alarm_exists(
            db, device.id, component_name=comp, alarm_type="data_quality"
        ):
            why = data_quality.describe(report.reasons.get(comp, {}).keys())
            out.dq_alarms.append(
                _new_alarm(
                    db, out, device=device, component_name=comp, alarm_type="data_quality", severity="warning",
                    message=f"{device.device_code} {comp} 连续 {run} 条读数质量为 bad（{why or '设备上报'}）",
                    value=None, rule_id=None, triggered_at=_aware(comp_rows[-1].time),
                )
            )

        # 通讯中断报警在数据恢复后自动关闭 (工艺报警不会: 它们需要人确认); 工单仍留给人处理
        if realtime and report.trailing_bad.get(comp, 0) == 0:
            for a in db.scalars(
                select(Alarm).where(
                    Alarm.device_id == device.id, Alarm.component_name == comp,
                    Alarm.alarm_type == "comm", Alarm.status.in_(_OPEN_STATUSES),
                )
            ).all():
                a.status = "resolved"
                a.resolved_at = now
                out.comm_alarms_resolved += 1

    _persist_suppressed_breaches(db, out)
    return out


def raise_alarm(
    db: Session, device: Device, component_name: str, *, alarm_type: str, severity: str, message: str,
    value: Optional[float] = None, rule_id: Optional[int] = None, triggered_at: Optional[datetime] = None,
) -> tuple[Alarm, ChainOutcome]:
    """非读数触发的报警(如通讯中断扫描)的入口: 与阈值报警走同一条 报警->AI诊断->知识库->工单 链。"""
    out = ChainOutcome()
    alarm = _new_alarm(
        db, out, device=device, component_name=component_name, alarm_type=alarm_type, severity=severity,
        message=message, value=value, rule_id=rule_id, triggered_at=triggered_at,
    )
    return alarm, out
