"""报警 -> AI诊断 -> 知识库。

`/ai/diagnose` 原来是纯手动、且和报警毫无关联: AIDiagnosis 没有 alarm_id、诊断把坏质量数据也算进证据、
知识库引用只在响应里返回不落库、诊断从不知道过去的维修结果。这里把"给一条报警做诊断"抽成一个
同步、确定性(规则包 + 统计 + 可选已训练的异常模型 + 知识库 + SOP + 历史反馈校准)的服务:

- 报警产生时由 data_chain.on_alarm_created 自动调用(不依赖网络 / LLM, 入库路径不会因此变慢或失败)
- /alarms/{id}/diagnose 可重跑
- /ai/diagnose (手动, 带 LLM 润色) 复用同一个 build_draft / persist, 只是多一步 LLM

诊断依据(知识库摘录、建议 SOP、证据统计、校准说明)存进 AIDiagnosis.evidence, 工单据此生成描述。
"""
from __future__ import annotations

import logging
from datetime import datetime, timedelta, timezone
from typing import Any, Optional

from sqlalchemy import func, select
from sqlalchemy.orm import Session

from app.models.ai import AIDiagnosis
from app.models.alarm import Alarm, AlarmRule
from app.models.device import Device
from app.models.industrial import AIModelVersion
from app.models.maintenance import MaintenanceSOP
from app.models.measurement import Measurement
from app.services import ai_cores, repair_feedback
from app.services.symptom_detect import detect_symptom

logger = logging.getLogger(__name__)

AI_DRAFT_VERSION = "AI-draft"  # 与 studio_data.AI_DRAFT_VERSION 一致: 不把 AI 草稿当作已审核 SOP 推荐
EVIDENCE_HOURS = 24
KB_LIMIT = 3
# 诊断写不进版本时用的占位值（不是缺省推断，是明确标出“当时没有可用的版本信息”）
UNKNOWN_VERSION = "unknown"


def get_current_model_version(db: Session) -> str:
    """当前模型版本：ai_model_versions 最新一行（id 最大）的 version。

    来源：POST /industrial/models 登记的模型版本（见 app/api/v1/industrial.py）。
    本批只做字符串快照，不加外键（避免 PG/SQLite 迁移差异）；表里没有
    “诊断专用 model_key”的约定，取最新行——若之后多种模型共用此表，
    应按 task/model_key 过滤后再取最新。
    """
    row = db.scalar(select(AIModelVersion).order_by(AIModelVersion.id.desc()).limit(1))
    if row is None or not (row.version or "").strip():
        return UNKNOWN_VERSION
    return row.version


def get_rule_pack_version() -> str:
    """当前规则包版本：cores/ai/diagnosis_rules.json 顶层的 "version" 字段。

    来源：app/services/ai_cores.load_json_core（同 match_diagnosis 读的同一份包）。
    文件缺失/损坏/无 version 字段时返回 "unknown"，绝不让版本读取拖垮诊断。
    """
    try:
        pack = ai_cores.load_json_core("diagnosis_rules.json") or {}
        version = (pack.get("version") or "").strip() if isinstance(pack, dict) else ""
        return version or UNKNOWN_VERSION
    except Exception:  # noqa: BLE001
        logger.exception("rule pack version lookup failed")
        return UNKNOWN_VERSION

# 规则包(diagnosis_rules.json)是分析仪读数类的, 没有通讯/数据质量类故障, 这两类用内置模板。
_BUILTIN = {
    "comm": {
        "rule_id": "builtin_comm_loss",
        "confidence": 0.7,
        "diagnosis": "该点位长时间没有新数据: 采集通讯链路中断的可能性最大（网关掉电/断网、协议转换或采集程序停止、"
                     "tag 地址或从站号被改动），也可能是分析仪本身停止输出。",
        "recommendation": "1) 在通讯管理里对该网关/设备做连接测试，区分「网络不通」与「协议无响应」。"
                          "2) 现场检查网关供电、网线与交换机端口。3) 核对 TAG 的 tag_address 与设备侧寄存器/节点是否一致。"
                          "4) 若通讯正常但仍无数据，检查分析仪是否处于停机/校准/报警锁定状态。",
    },
    "quality": {
        "rule_id": "builtin_bad_quality",
        "confidence": 0.65,
        "diagnosis": "该点位连续收到质量为 bad 的读数: 设备/网关自己判定数据不可信（传感器故障、信号线路或采集配置异常），"
                     "在恢复前这些读数不参与工艺报警与诊断。",
        "recommendation": "1) 在设备本体查看该通道的故障/质量标志。2) 检查传感器与信号线路。"
                          "3) 核对采集配置（量程、缩放系数、地址）。4) 修复后观察质量是否恢复为 good。",
    },
}

_SOP_TYPE_BY_FAMILY = {"drift": "Calibration", "sum": "Calibration"}
_SOURCE_CN = {"alarm_auto": "报警自动诊断", "alarm_manual": "手动重跑", "manual": "手动诊断"}


def _aware(dt: Optional[datetime]) -> Optional[datetime]:
    if dt is None:
        return None
    return dt if dt.tzinfo else dt.replace(tzinfo=timezone.utc)


# --------------------------------------------------------------- evidence ----
def gather_evidence(
    db: Session, device_id: int, component_name: str, *, as_of: Optional[datetime] = None, hours: int = EVIDENCE_HOURS
) -> tuple[list[float], int, int]:
    """(有效读数, 被剔除的 bad 读数条数, 被剔除的标定中/维护中/通讯中断读数条数)。

    bad / calibrating / maintenance / comm_lost 质量的读数都不是证据。
    uncertain 保持 1.0.12 语义：仍是证据（只在报警信息里注明存疑）。"""
    from app.services import data_quality

    end = _aware(as_of) or datetime.now(timezone.utc)
    start = end - timedelta(hours=hours)
    base = (
        Measurement.device_id == device_id,
        Measurement.component_name == component_name,
        Measurement.time >= start,
        Measurement.time <= end,
    )
    values = db.scalars(
        select(Measurement.value).where(
            *base,
            Measurement.quality.not_in(
                ("bad", data_quality.CALIBRATING, data_quality.MAINTENANCE, data_quality.COMM_LOST)
            ),
        ).order_by(Measurement.time.asc())
    ).all()
    bad = db.scalar(select(func.count()).select_from(Measurement).where(*base, Measurement.quality == "bad")) or 0
    quality_excluded = db.scalar(
        select(func.count()).select_from(Measurement).where(
            *base,
            Measurement.quality.in_(
                (data_quality.CALIBRATING, data_quality.MAINTENANCE, data_quality.COMM_LOST)
            ),
        )
    ) or 0
    return list(values), int(bad), int(quality_excluded)


def _direction_symptom(db: Session, alarm: Alarm) -> str:
    rule = db.get(AlarmRule, alarm.rule_id) if alarm.rule_id else None
    if rule is None or alarm.value is None:
        return ""
    v = float(alarm.value)
    if rule.low_limit is not None and v < float(rule.low_limit):
        return "low_reading low"
    if rule.high_limit is not None and v > float(rule.high_limit):
        return "high_reading high"
    return ""


# -------------------------------------------------------------- knowledge ----
def kb_lookup(db: Session, query: str, limit: int = KB_LIMIT, *, device_id: Optional[int] = None) -> list[dict]:
    """同步的知识库检索(阶段 B 混合引擎)。永不抛异常: 索引坏了不能拖垮诊断。

    阶段 C：改走 search_hybrid 以拿到 rag_trace_id（每条命中带同一 trace，
    供 DiagnosisResult 契约的 KNOWLEDGE_BASE 证据溯源）；返回形态与旧版
    一致（多 rag_trace_id 一个键），旧调用方无感。
    """
    from app.services.rag import search_hybrid
    from app.services.studio_data import excerpt

    try:
        hits, trace_id = search_hybrid(db, query, limit=limit, device_id=device_id)
    except Exception:  # noqa: BLE001
        logger.exception("knowledge lookup failed")
        return []
    return [
        {
            "document_id": c.document_id,
            "document_title": title,
            "chunk_id": c.id,
            "score": round(float(score), 4),
            "excerpt": excerpt(c.content),
            "rag_trace_id": trace_id,
        }
        for c, title, score in hits
        if score and float(score) > 0
    ]


def pick_sop(db: Session, device: Device, family: str) -> Optional[dict]:
    if not device.model_id:
        return None
    wanted = _SOP_TYPE_BY_FAMILY.get(family, "Maintenance")
    for sop_type in dict.fromkeys([wanted, "Maintenance"]):
        sop = db.scalar(
            select(MaintenanceSOP)
            .where(
                MaintenanceSOP.device_model_id == device.model_id,
                MaintenanceSOP.sop_type == sop_type,
                (MaintenanceSOP.version.is_(None)) | (MaintenanceSOP.version != AI_DRAFT_VERSION),
            )
            .order_by(MaintenanceSOP.id)
        )
        if sop is not None:
            return {"id": sop.id, "title": sop.title, "sop_type": sop.sop_type, "version": sop.version}
    return None


# ------------------------------------------------------------------ draft ----
def build_draft(
    db: Session,
    device: Device,
    component_name: str,
    *,
    symptom: Optional[str] = None,
    alarm: Optional[Alarm] = None,
    kb_hits: Optional[list[dict]] = None,
) -> dict[str, Any]:
    """确定性地生成一份诊断草稿(尚未落库)。kb_hits 传入则不再检索(异步路径可预先用向量检索)。"""
    alarm_type = (alarm.alarm_type if alarm is not None else None) or "process"
    as_of = _aware(alarm.triggered_at) if alarm is not None else None
    recent, bad_excluded, quality_excluded = gather_evidence(db, device.id, component_name, as_of=as_of)

    symptom_text = (symptom or "").strip()
    auto_detected = False
    builtin = _BUILTIN.get("comm" if alarm_type == "comm" else "quality" if alarm_type == "data_quality" else "")

    if builtin is not None:
        symptom_text = symptom_text or ("comm loss" if alarm_type == "comm" else "data quality bad")
        matched = dict(builtin)
    else:
        if not symptom_text:
            detected, _info = detect_symptom(recent)
            direction = _direction_symptom(db, alarm) if alarm is not None else ""
            merged = " ".join(dict.fromkeys(f"{detected or ''} {direction}".split()))
            symptom_text = merged or "unknown"
            auto_detected = bool(merged)
        matched = ai_cores.match_diagnosis(symptom_text, component_name)

    family = repair_feedback.symptom_family(symptom_text)
    confidence = float(matched["confidence"])
    diagnosis = matched["diagnosis"]
    recommendation = matched["recommendation"]
    if auto_detected:
        diagnosis = f"[Symptom auto-detected as '{symptom_text}' from recent data] " + diagnosis

    # 历史维修复盘校准置信度 (维修结果 -> AI反馈 回路)
    confidence, feedback_note = repair_feedback.calibrate_confidence(db, component_name, family, confidence)

    # 已训练的异常模型(若有)交叉验证 —— 只对读数类诊断有意义
    anomaly_info = None
    if builtin is None and recent:
        from app.services import anomaly

        res = anomaly.score(device.id, component_name, recent)
        if res:
            anomaly_info = {"is_anomaly": bool(res["is_anomaly"]), "anomaly_ratio": float(res["anomaly_ratio"])}
            if res["is_anomaly"]:
                confidence = min(0.97, confidence + 0.15)
                diagnosis += (
                    f" (Confirmed by trained anomaly model: {res['anomaly_ratio']*100:.0f}%"
                    " of recent readings are statistically unusual for this component.)"
                )
            else:
                confidence = max(0.15, confidence - 0.1)
                diagnosis += " (Note: trained anomaly model finds recent readings statistically normal for this component.)"

    if kb_hits is None:
        q = (
            f"{component_name} 通讯 网关 {symptom_text}" if alarm_type == "comm"
            else f"{component_name} 数据质量 传感器 {symptom_text}" if alarm_type == "data_quality"
            else f"{component_name} {symptom_text} analyzer"
        )
        kb_hits = kb_lookup(db, q, device_id=device.id)

    # 1.0.13 P3：诊断可追溯——写诊断时把当时的模型版本与规则包版本快照下来，
    # 之后模型/规则包再升级，旧诊断仍能说清自己是哪个版本产出的。只查一次，
    # 草稿顶层与 evidence 快照用同一份值。
    model_version = get_current_model_version(db)
    rule_pack_version = get_rule_pack_version()

    return {
        "device_id": device.id,
        "component_name": component_name,
        "symptom": symptom_text,
        "symptom_auto_detected": auto_detected,
        "diagnosis": diagnosis,
        "confidence": confidence,
        "recommendation": recommendation,
        "model_version": model_version,
        "rule_pack_version": rule_pack_version,
        "evidence": {
            "alarm_type": alarm_type,
            "rule_id": matched.get("rule_id"),
            "model_version": model_version,
            "rule_pack_version": rule_pack_version,
            "window_hours": EVIDENCE_HOURS,
            "points": len(recent),
            "bad_excluded": bad_excluded,
            "quality_excluded": quality_excluded,
            "as_of": as_of.isoformat() if as_of else None,
            "anomaly": anomaly_info,
            "feedback_note": feedback_note,
            "knowledge": kb_hits,
            # 阶段 C：本次知识检索的 trace（无命中时为 None），供契约溯源
            "rag_trace_id": (kb_hits[0].get("rag_trace_id") if kb_hits else None),
            "sop": pick_sop(db, device, family),
        },
    }


def persist(
    db: Session, draft: dict[str, Any], *, alarm: Optional[Alarm], source: str, user_id: Optional[int] = None
) -> AIDiagnosis:
    row = AIDiagnosis(
        device_id=draft["device_id"],
        component_name=draft["component_name"],
        symptom=draft["symptom"],
        diagnosis=draft["diagnosis"],
        confidence=draft["confidence"],
        recommendation=draft["recommendation"],
        requested_by=user_id,
        alarm_id=alarm.id if alarm is not None else None,
        source=source,
        evidence=draft["evidence"],
        # 1.0.13 P3：版本快照列。旧草稿（无此键，如其他调用方直接拼的 draft）
        # 用 .get 回退到 "unknown"，不让缺键把落库拖垮。
        model_version=draft.get("model_version") or UNKNOWN_VERSION,
        rule_pack_version=draft.get("rule_pack_version") or UNKNOWN_VERSION,
    )
    db.add(row)
    db.flush()
    return row


def diagnose_alarm(
    db: Session, alarm: Alarm, *, source: str = "alarm_auto", user_id: Optional[int] = None,
    kb_hits: Optional[list[dict]] = None,
) -> Optional[AIDiagnosis]:
    device = db.get(Device, alarm.device_id)
    if device is None or not alarm.component_name:
        return None
    draft = build_draft(db, device, alarm.component_name, alarm=alarm, kb_hits=kb_hits)
    return persist(db, draft, alarm=alarm, source=source, user_id=user_id)


# ------------------------------------------------------------ work order -----
def work_order_brief(alarm: Optional[Alarm], diagnosis: AIDiagnosis) -> str:
    ev = diagnosis.evidence or {}
    lines = []
    if alarm is not None:
        lines.append(f"【报警 #{alarm.id}】{alarm.message}")
    lines.append(
        f"【AI诊断 #{diagnosis.id}｜{_SOURCE_CN.get(diagnosis.source or 'manual', diagnosis.source)}】"
        f"症状: {diagnosis.symptom}；置信度 {float(diagnosis.confidence or 0):.0%}"
    )
    # 1.0.13 P3：工单摘要也带版本快照，事后复盘不用再反查诊断行。
    lines.append(
        f"模型版本: {diagnosis.model_version or UNKNOWN_VERSION}；"
        f"规则包版本: {diagnosis.rule_pack_version or UNKNOWN_VERSION}"
    )
    lines.append(f"诊断: {diagnosis.diagnosis}")
    lines.append(f"建议: {diagnosis.recommendation}")
    basis = f"近 {ev.get('window_hours', EVIDENCE_HOURS)}h 有效读数 {ev.get('points', 0)} 条"
    if ev.get("bad_excluded"):
        basis += f"（已剔除 bad 质量 {ev['bad_excluded']} 条）"
    if ev.get("quality_excluded"):
        basis += f"（已剔除标定中/维护中/通讯中断 {ev['quality_excluded']} 条）"
    if ev.get("feedback_note"):
        basis += f"；{ev['feedback_note']}"
    lines.append(f"【诊断依据】{basis}")
    kb = ev.get("knowledge") or []
    if kb:
        lines.append("【知识库参考】")
        for i, h in enumerate(kb, 1):
            lines.append(f"{i}. 《{h.get('document_title') or '-'}》{h.get('excerpt') or ''}")
    sop = ev.get("sop")
    if sop:
        lines.append(f"【建议 SOP】《{sop['title']}》（{sop['sop_type']}，v{sop.get('version') or '-'}）")
    return "\n".join(lines)


# ------------------------------------------------- DiagnosisResult 契约 ------
def evidence_items_from_snapshot(evidence: Optional[dict], *, component_name: str = "") -> list[dict]:
    """把落库的 evidence 快照分类成 DiagnosisResult 契约的证据条目。

    分类口径（阶段 C，任务书 3.4 节）：
    - 有效读数统计（points>0）→ RAW_MEASUREMENT
    - 异常模型交叉验证（anomaly）→ STATISTICAL_METRIC
    - 规则包/内置模板命中（rule_id）→ RULE_MATCH
    - 知识库命中 / 建议 SOP → KNOWLEDGE_BASE（带 chunk_id 与 rag_trace_id）
    - 以上皆无 → 一条 AI_INFERENCE，显式标注「无测量/规则/知识库依据」，
      绝不把纯推理伪装成手册事实。
    """
    from app.schemas.ai import EvidenceSourceType

    ev = evidence or {}
    items: list[dict] = []

    points = int(ev.get("points") or 0)
    if points > 0:
        items.append(
            {
                "source_type": EvidenceSourceType.RAW_MEASUREMENT.value,
                "reference_id": component_name or "measurement",
                "description": (
                    f"近 {ev.get('window_hours', EVIDENCE_HOURS)}h 有效读数 {points} 条"
                    f"（已剔除 bad {ev.get('bad_excluded', 0)} 条、标定/维护/通讯中断 "
                    f"{ev.get('quality_excluded', 0)} 条）"
                ),
                "observed_value": f"{points} points",
                "timestamp": ev.get("as_of"),
            }
        )

    anomaly = ev.get("anomaly")
    if anomaly:
        items.append(
            {
                "source_type": EvidenceSourceType.STATISTICAL_METRIC.value,
                "reference_id": "isolation_forest",
                "description": (
                    "已训练异常模型交叉验证："
                    + ("近期读数统计异常" if anomaly.get("is_anomaly") else "近期读数统计正常")
                ),
                "observed_value": f"anomaly_ratio={anomaly.get('anomaly_ratio')}",
                "timestamp": None,
            }
        )

    if ev.get("rule_id"):
        items.append(
            {
                "source_type": EvidenceSourceType.RULE_MATCH.value,
                "reference_id": str(ev["rule_id"]),
                "description": f"诊断规则包/内置模板命中：{ev['rule_id']}",
                "observed_value": None,
                "timestamp": None,
            }
        )

    for hit in ev.get("knowledge") or []:
        items.append(
            {
                "source_type": EvidenceSourceType.KNOWLEDGE_BASE.value,
                "reference_id": f"chunk_{hit.get('chunk_id')}",
                "description": f"《{hit.get('document_title') or '-'}》{hit.get('excerpt') or ''}",
                "observed_value": f"score={hit.get('score')}",
                "timestamp": None,
            }
        )

    sop = ev.get("sop")
    if sop:
        items.append(
            {
                "source_type": EvidenceSourceType.KNOWLEDGE_BASE.value,
                "reference_id": f"sop_{sop.get('id')}",
                "description": f"建议 SOP《{sop.get('title')}》（{sop.get('sop_type')}，v{sop.get('version') or '-'}）",
                "observed_value": None,
                "timestamp": None,
            }
        )

    if not items:
        items.append(
            {
                "source_type": EvidenceSourceType.AI_INFERENCE.value,
                "reference_id": "ai_inference",
                "description": "无测量数据、规则命中或知识库依据，本结论为 AI 推理（非手册事实），须人工核实后方可处置",
                "observed_value": None,
                "timestamp": None,
            }
        )
    return items


def has_grounding_evidence(diagnosis: AIDiagnosis) -> bool:
    """诊断是否有「依据类」证据（测量/统计/规则/知识库任一）。

    只有 AI_INFERENCE（纯推理）不算有依据——data_chain 的工单守卫据此
    决定无依据诊断只落库、不建工单。
    """
    from app.schemas.ai import EvidenceSourceType

    items = evidence_items_from_snapshot(diagnosis.evidence, component_name=diagnosis.component_name or "")
    return any(it["source_type"] != EvidenceSourceType.AI_INFERENCE.value for it in items)


def assemble_diagnosis_result(db: Session, diagnosis: AIDiagnosis) -> dict:
    """把落库诊断组装成 DiagnosisResultSchema 契约（dict 形态，可直接校验/返回）。"""
    from app.schemas.ai import DiagnosisResultSchema

    ev = diagnosis.evidence or {}
    device = db.get(Device, diagnosis.device_id)
    alarm = db.get(Alarm, diagnosis.alarm_id) if diagnosis.alarm_id else None
    items = evidence_items_from_snapshot(ev, component_name=diagnosis.component_name or "")
    kb_refs = [f"chunk_{h.get('chunk_id')}" for h in (ev.get("knowledge") or [])]
    steps = [s.strip() for s in (diagnosis.recommendation or "").split("\n") if s.strip()]
    if not steps and diagnosis.recommendation:
        steps = [diagnosis.recommendation]
    confidence = float(diagnosis.confidence) if diagnosis.confidence is not None else 0.0
    payload = {
        "diagnosis_id": str(diagnosis.id),
        "device_id": diagnosis.device_id,
        "device_name": (device.name if device is not None else "") or "",
        "tag": diagnosis.component_name or "",
        "diagnosed_at": _aware(diagnosis.created_at) or datetime.now(timezone.utc),
        "anomaly_category": diagnosis.symptom or "unknown",
        "severity": ((alarm.severity if alarm is not None else None) or "warning").upper(),
        "probable_causes": [diagnosis.diagnosis] if diagnosis.diagnosis else [],
        "evidences": items,
        "rag_trace_id": ev.get("rag_trace_id"),
        "related_knowledge_refs": kb_refs,
        "recommended_steps": steps,
        "confidence": max(0.0, min(1.0, confidence)),
        "model_version": diagnosis.model_version or UNKNOWN_VERSION,
        "confirm_status": diagnosis.confirm_status or "PENDING_REVIEW",
        "confirmed_by": diagnosis.confirmed_by,
        "confirmed_cause": diagnosis.confirmed_cause,
        "repair_verification_result": diagnosis.repair_verification_result,
    }
    # 过一遍契约校验（evidences min_length=1 等），校验失败说明组装有 bug，宁可抛错暴露
    return DiagnosisResultSchema(**payload).model_dump(mode="json")
