"""Communication test API — used by the Communication Management page to
verify a gateway/device is actually reachable (TCP handshake, or a real
Modbus TCP probe for Modbus devices), on demand.
"""
from __future__ import annotations

from datetime import datetime, timedelta, timezone

from fastapi import APIRouter, Depends, Header, HTTPException, Query, Request
from sqlalchemy import func, select
from sqlalchemy.orm import Session
from starlette.concurrency import run_in_threadpool

from app.api.deps import get_current_user, get_db, require_permission
from app.core.config import settings
from app.models.device import Device, DeviceComponent, Gateway
from app.models.maintenance_window import GatewayIngestLog
from app.models.measurement import Measurement
from app.models.system import User
from app.schemas.communication import (
    CommTestRequest,
    CommTestResult,
    GatewayIngestIn,
    GatewayIngestOut,
    GatewaySyncStatus,
    StaleScanOut,
)
from app.services import comm_test, data_chain, data_health, gateway_keys, ssrf_guard
from app.services.audit import record_audit

router = APIRouter(prefix="/communication", tags=["Communication"])

# 安全报告 H-03：采集入口只认网关密钥，不走用户登录。router.py 里
# communication.router 是挂 _auth 的，所以 ingest 必须单独成一个 router
#（不挂任何依赖），否则路由级 get_current_user 会先拦下它——被标记改密
# 的账号拿 Bearer 来推数也会先被 403，网关密钥反而进不来。
ingest_router = APIRouter(prefix="/communication", tags=["Communication"])


@router.post("/test", response_model=CommTestResult)
async def test_connection(
    payload: CommTestRequest, db: Session = Depends(get_db), user: User = Depends(require_permission("communication.write"))
) -> CommTestResult:
    """Ad-hoc communication test against any host/port — used for gateways
    (and anything else) that aren't necessarily tied to a devices/gateways
    DB row. Runs the blocking socket probe off the event loop.

    Requires auth, plus SSRF guarding (审计项 M-4)：已登记网关/TAG 的地址直接
    放行（AIMS 本来就要探测局域网设备）；未登记的内网目标一律拒绝，防止
    本接口被当成内网端口扫描 oracle。
    """
    try:
        host = ssrf_guard.check_probe_target(db, payload.host, payload.port)
    except ssrf_guard.SSRFError as exc:
        raise HTTPException(status_code=400, detail=str(exc)) from None
    outcome = await run_in_threadpool(
        comm_test.run_test, host, payload.port, payload.protocol, payload.timeout
    )
    return CommTestResult(
        success=outcome.success,
        latency_ms=outcome.latency_ms,
        message=outcome.message,
        detail=outcome.detail,
    )


def _aware(dt):
    if dt is None:
        return None
    return dt if dt.tzinfo else dt.replace(tzinfo=timezone.utc)


@ingest_router.post("/ingest", response_model=GatewayIngestOut)
def gateway_ingest(
    request: Request,
    payload: GatewayIngestIn,
    db: Session = Depends(get_db),
    x_gateway_key: str | None = Header(default=None),
) -> GatewayIngestOut:
    """通讯 -> 实时数据: 网关/采集程序把读数推进来的**唯一真正的采集入口**。

    安全报告 H-03：只认每网关的采集密钥（请求头 X-Gateway-Key，与 body 里的
    gateway_code 对应）；用户的登录令牌（Bearer）不再能推数据，网关密钥
    在建网关 / 轮换时一次性返回，服务端只存哈希。
    以前"通讯"只能被 ping(见 /test), 数据只能靠手工 POST 或文件导入进库, TAG 上配的
    gateway_id / tag_address 在整条链里从没被用来解析过任何一条数据。这里按
    (网关, tag_address) 找到 TAG -> 设备+组分, 然后走 data_chain.process_readings
    (数据质量 -> 报警 -> AI诊断 -> 知识库 -> 工单)。

    - 网关下没有 TAG 绑定的地址不会静默丢弃: 逐个列在 unmapped_addresses 里返回;
    - 重复的 (点位, 时间) 跳过(采集端重传是常态), 数量在 duplicates_skipped;
    - 收到数据即证明链路通: 网关置 online 并刷新心跳, 离线的设备置 online,
      该点位上的「通讯中断」报警自动关闭。
    - **断线补传**: 采集端断网期间应在本地缓存读数、恢复后按时间顺序分批重发（见 tools/edge_forwarder.py）。
      服务端按 (点位, 时间) 去重, 所以重发是幂等的。一批读数里最新一条也早于 INGEST_LIVE_WINDOW_MINUTES
      (或请求里 backfill=true) 就按补传处理: 不做"时间戳过旧"判断(断网超过 24 小时的数据照样可信)、
      不会因为收到旧数据就关闭通讯中断报警、也不会把离线设备置为在线(它现在可能还是断的)。
      补传期间的越限读数照常报警, 报警时间取读数自己的时间, 信息里注明"补传"。
      每次推送在 gateway_ingest_log 留一行, 见 GET /communication/sync-status。
    """
    from app.models.measurement import Measurement as M

    # Security report H-03: ingest is authenticated with the PER-GATEWAY key
    # (X-Gateway-Key header), not with a user's Bearer token — any logged-in
    # user used to be able to forge readings for any gateway. Unknown gateway
    # and wrong key both answer 401 so the response never reveals whether a
    # gateway code exists; the presented key is never logged. Failed attempts
    # are written to the audit log (committed before the 401 goes out).
    gw = db.scalar(select(Gateway).where(Gateway.gateway_code == payload.gateway_code))
    if gw is None or not gateway_keys.verify_ingest_key(x_gateway_key, gw.ingest_secret_hash):
        record_audit(
            db, user_id=None, action="INGEST_AUTH_FAILED", entity="gateways",
            entity_id=payload.gateway_code,
            detail={"reason": "unknown gateway" if gw is None else "key mismatch"},
            ip_address=request.client.host if request.client else None,
        )
        db.commit()
        raise HTTPException(status_code=401, detail="Invalid gateway key")

    # 安全报告 M-05：批量写入的磁盘熔断。网关推送是最大写入源，鉴权通过后、
    # 写库前检查剩余空间；不足 1 GiB 直接 429，数据留在网关本地队列等下次重发。
    from app.services.retention import ensure_disk_room_for_bulk_write

    ensure_disk_room_for_bulk_write()

    tags = db.scalars(select(DeviceComponent).where(DeviceComponent.gateway_id == gw.id)).all()
    by_addr = {(t.tag_address or "").strip(): t for t in tags if (t.tag_address or "").strip()}

    now = datetime.now(timezone.utc)
    unmapped: list[str] = []
    keyed: dict[tuple, M] = {}  # (device_id, component, time) -> row; 同键后到的覆盖先到的
    for pt in payload.points:
        tag = by_addr.get(pt.tag_address.strip())
        if tag is None:
            if pt.tag_address not in unmapped:
                unmapped.append(pt.tag_address)
            continue
        ts = _aware(pt.time) or now
        keyed[(tag.device_id, tag.component_name, ts)] = M(
            time=ts, device_id=tag.device_id, component_name=tag.component_name, value=pt.value, quality=pt.quality,
        )
    accepted_total = len(keyed)
    all_ts = [k[2] for k in keyed]                      # 去重前所有映射成功的读数时间（记录/判断补传用）
    newest_ts, oldest_ts = (max(all_ts), min(all_ts)) if all_ts else (None, None)
    if payload.backfill is None:
        is_backfill = newest_ts is not None and newest_ts < now - timedelta(minutes=__import__("app.services.settings_registry", fromlist=["runtime"]).runtime("ingest.live_window_minutes"))
    else:
        is_backfill = bool(payload.backfill)

    # 跳过库里已有的 (点位, 时间)
    dup = 0
    by_series: dict[tuple, list[datetime]] = {}
    for (dev_id, comp, ts) in keyed:
        by_series.setdefault((dev_id, comp), []).append(ts)
    for (dev_id, comp), times in by_series.items():
        existing = set(
            _aware(t) for t in db.scalars(
                select(M.time).where(M.device_id == dev_id, M.component_name == comp, M.time.in_(times))
            ).all()
        )
        for ts in existing:
            if keyed.pop((dev_id, comp, ts), None) is not None:
                dup += 1

    rows_by_device: dict[int, list[M]] = {}
    for (dev_id, _c, _t), row in keyed.items():
        rows_by_device.setdefault(dev_id, []).append(row)

    result = GatewayIngestOut(
        gateway_code=gw.gateway_code, accepted=accepted_total - dup, duplicates_skipped=dup,
        unmapped_addresses=unmapped, quality={"good": 0, "uncertain": 0, "bad": 0},
        backfill=is_backfill, oldest_point_time=oldest_ts, newest_point_time=newest_ts,
        lag_seconds=max(0, int((now - newest_ts).total_seconds())) if newest_ts else None,
    )
    # 阶段 F 数据链加固：按设备用 savepoint 隔离——某台设备的处理失败只回滚
    # 该设备这一段，读数转入本地缓冲队列（ingest_spool）等主库恢复后重放，
    # 不连累同批其它设备，也不静默丢数据。报警/AI 触发在 process_readings
    # 内部已与诊断失败隔离（on_alarm_created），这里再隔离到设备粒度。
    import logging as _logging

    from app.services import ingest_spool

    _log = _logging.getLogger("aims.communication")
    spooled_rows: list[M] = []
    for dev_id, rows in rows_by_device.items():
        device = db.get(Device, dev_id)
        try:
            with db.begin_nested():
                out = data_chain.process_readings(db, device, rows, realtime=not is_backfill)
                if device.status == "offline" and not is_backfill:
                    device.status = "online"      # 补传的是旧数据，不能证明设备"现在"在线
        except Exception:  # noqa: BLE001
            _log.exception("ingest 设备 %s 处理失败，%d 条读数转入本地缓冲", dev_id, len(rows))
            spooled_rows.extend(rows)
            continue
        for k, v in out.quality.items():
            result.quality[k] = result.quality.get(k, 0) + v
        result.alarms_created += len(out.alarms)
        result.data_quality_alarms_created += len(out.dq_alarms)
        result.comm_alarms_resolved += out.comm_alarms_resolved
        result.work_orders_created += len(out.work_orders)

    if rows_by_device:  # 真的收到了有效数据才算链路通（网关此刻在向我们推数据，所以补传时网关本身也算在线）
        gw.status = "online"
        gw.last_heartbeat = now
    db.add(GatewayIngestLog(
        gateway_id=gw.id, received_at=now, points_received=len(payload.points), accepted=result.accepted,
        duplicates_skipped=dup, unmapped=len(unmapped), oldest_point_time=oldest_ts, newest_point_time=newest_ts,
        is_backfill=is_backfill,
    ))
    try:
        db.commit()
    except Exception:  # noqa: BLE001
        # 整批提交失败：已映射读数全部转入本地缓冲，服务端接管不丢数
        db.rollback()
        _log.exception("ingest 整批提交失败，全部读数转入本地缓冲 (gateway=%s)", gw.gateway_code)
        spooled_rows = [r for rows in rows_by_device.values() for r in rows]
        result.alarms_created = 0
        result.data_quality_alarms_created = 0
        result.comm_alarms_resolved = 0
        result.work_orders_created = 0
        result.quality = {"good": 0, "uncertain": 0, "bad": 0}
    if spooled_rows:
        try:
            result.spooled = ingest_spool.spool_rows(gw.gateway_code, spooled_rows, backfill=is_backfill)
        except Exception:  # noqa: BLE001
            _log.exception("ingest 本地缓冲写入也失败，拒绝假装接收 (gateway=%s)", gw.gateway_code)
            raise HTTPException(status_code=503, detail="数据落库与本地缓冲均失败，请稍后重发") from None
        result.accepted = max(0, result.accepted - result.spooled)
    return result


@router.get("/sync-status", response_model=list[GatewaySyncStatus])
def gateway_sync_status(
    hours: int = Query(24, ge=1, le=720),
    gateway_code: str | None = None,
    db: Session = Depends(get_db),
) -> list[GatewaySyncStatus]:
    """每个网关最近 N 小时的推送/补传情况：推了几批、补传了多少点、最老的补传点位是什么时候、
    以及"数据滞后" lag_seconds（现在 - 最新一条读数的时间）——它持续偏大就说明采集端还有数据没补上来。"""
    now = datetime.now(timezone.utc)
    since = now - timedelta(hours=hours)
    stmt = select(Gateway).order_by(Gateway.gateway_code)
    if gateway_code:
        stmt = stmt.where(Gateway.gateway_code == gateway_code)
    out: list[GatewaySyncStatus] = []
    for gw in db.scalars(stmt).all():
        logs = db.scalars(
            select(GatewayIngestLog).where(GatewayIngestLog.gateway_id == gw.id, GatewayIngestLog.received_at >= since)
            .order_by(GatewayIngestLog.received_at.desc())
        ).all()
        last_any = logs[0] if logs else db.scalar(
            select(GatewayIngestLog).where(GatewayIngestLog.gateway_id == gw.id).order_by(GatewayIngestLog.received_at.desc()).limit(1)
        )
        newest = max((_aware(l.newest_point_time) for l in logs if l.newest_point_time), default=None) \
            or (_aware(last_any.newest_point_time) if last_any is not None else None)
        bf = [l for l in logs if l.is_backfill]
        out.append(GatewaySyncStatus(
            gateway_code=gw.gateway_code, gateway_status=gw.status, last_heartbeat=_aware(gw.last_heartbeat), hours=hours,
            batches=len(logs), backfill_batches=len(bf),
            points_accepted=sum(l.accepted for l in logs), points_backfilled=sum(l.accepted for l in bf),
            duplicates_skipped=sum(l.duplicates_skipped for l in logs),
            last_ingest_at=_aware(last_any.received_at) if last_any is not None else None,
            newest_point_time=newest, lag_seconds=max(0, int((now - newest).total_seconds())) if newest else None,
            oldest_backfilled_point=min((_aware(l.oldest_point_time) for l in bf if l.oldest_point_time), default=None),
        ))
    return out


@router.post("/scan-stale", response_model=StaleScanOut)
def scan_stale_tags_endpoint(
    stale_minutes: int = Query(15, ge=1, le=7 * 24 * 60, description="超过多少分钟没新数据视为通讯中断"),
    db: Session = Depends(get_db),
    user: User = Depends(require_permission("communication.write")),
) -> StaleScanOut:
    """通讯 -> 数据质量: 找出绑定了网关、但已经很久没有新数据的 TAG(采集断了)。

    对每个中断的点位开一条「通讯中断」报警(同一点位未结案时不重复开), 报警同样走
    AI诊断 -> 知识库 -> 工单; 若一个网关(或设备)下所有曾有数据的 TAG 都中断了, 网关/设备置 offline。
    数据恢复(网关再次 /ingest)时该报警自动关闭。

    从没上报过任何数据的 TAG 不算"中断"(更可能是配置问题), 只计数在 never_reported_tags。
    逻辑实现在 app/services/data_health.scan_stale_tags —— 同一个函数也被后台
    调度器每 5 分钟自动调用一次(审计项 F-6: 以前没有任何调度者调用它)。
    """
    return data_health.scan_stale_tags(db, stale_minutes)
