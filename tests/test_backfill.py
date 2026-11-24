"""断线补传：采集端断网期间本地缓存，恢复后按时间顺序重发；服务端必须幂等、不误报、不误判。

全部用 prod_client（autoflush=False，与生产一致）。
"""

from __future__ import annotations

from datetime import datetime, timedelta, timezone

from sqlalchemy import select

API = "/api/v1"
GW = "GW-BF"
_GW_KEY = {}  # id(client) -> 明文采集密钥（H-03：建网关/轮换时只返回一次；
# 按 client 对象缓存，每个测试是新库新 client，不会串到上一个测试的密钥）


def _gateway_key(c):
    """建网关时领取一次性密钥；网关已存在（同库复用）则轮换一把新的。"""
    if id(c) in _GW_KEY:
        return _GW_KEY[id(c)]
    r = c.post(f"{API}/gateways", json={"gateway_code": GW, "name": "bf gw"})
    if r.status_code in (200, 201):
        _GW_KEY[id(c)] = r.json()["ingest_key"]
    else:
        gid = [g for g in c.get(f"{API}/gateways").json() if g["gateway_code"] == GW][0]["id"]
        _GW_KEY[id(c)] = c.post(f"{API}/gateways/{gid}/rotate-ingest-key").json()["ingest_key"]
    return _GW_KEY[id(c)]


def _setup(c, code="BF-1", addr="40001", comp="CO2", high=5.0, rule=True):
    did = c.post(f"{API}/devices", json={"device_code": code, "name": code}).json()["id"]
    _gateway_key(c)
    assert c.post(f"{API}/devices/{did}/components", json={
        "component_name": comp, "gateway_code": GW, "tag_address": addr}).status_code == 201
    if rule:
        assert c.post(f"{API}/alarms/rules", json={
            "device_id": did, "component_name": comp, "rule_type": "threshold",
            "low_limit": 0.0, "high_limit": high, "severity": "critical"}).status_code in (200, 201)
    return did


def _ingest(c, addr, values, start, backfill=None, step=timedelta(minutes=1)):
    pts = [{"tag_address": addr, "value": v, "time": (start + i * step).isoformat()} for i, v in enumerate(values)]
    body = {"gateway_code": GW, "points": pts}
    if backfill is not None:
        body["backfill"] = backfill
    r = c.post(f"{API}/communication/ingest", json=body,
               headers={"X-Gateway-Key": _gateway_key(c)})
    assert r.status_code == 200, r.text
    return r.json()


def _alarms(c, did, **kw):
    j = c.get(f"{API}/alarms", params={"device_id": did, **kw}).json()
    return j if isinstance(j, list) else j.get("items", [])


def _rows(c, did, comp="CO2"):
    j = c.get(f"{API}/measurements", params={"device_id": did, "component_name": comp, "hours": 24 * 30, "limit": 10000}).json()
    return j if isinstance(j, list) else j.get("items", [])


def _now():
    return datetime.now(timezone.utc)


# ---------------------------------------------------------------- 自动识别补传 + 质量判断
def test_old_batch_is_detected_as_backfill_and_not_flagged_stale(prod_client):
    did = _setup(prod_client)
    out = _ingest(prod_client, "40001", [1.0, 1.1, 1.2], _now() - timedelta(days=3))
    assert out["backfill"] is True and out["accepted"] == 3
    assert {r["quality"] for r in _rows(prod_client, did)} == {"good"}        # 断网 3 天的数据照样可信


def test_forcing_realtime_keeps_the_stale_timestamp_check(prod_client):
    did = _setup(prod_client, "BF-2", "40002")
    out = _ingest(prod_client, "40002", [1.0], _now() - timedelta(days=3), backfill=False)
    assert out["backfill"] is False
    assert {r["quality"] for r in _rows(prod_client, did)} == {"uncertain"}


def test_live_batch_is_not_backfill(prod_client):
    _setup(prod_client)
    out = _ingest(prod_client, "40001", [1.0], _now() - timedelta(seconds=30))
    assert out["backfill"] is False and out["lag_seconds"] < 120


# ---------------------------------------------------------------- 幂等 / 乱序
def test_replaying_the_same_batch_is_idempotent(prod_client):
    did = _setup(prod_client)
    start = _now() - timedelta(hours=5)
    first = _ingest(prod_client, "40001", [1.0, 9.0, 1.2], start)             # 中间一条越限
    again = _ingest(prod_client, "40001", [1.0, 9.0, 1.2], start)
    assert first["accepted"] == 3 and again["accepted"] == 0 and again["duplicates_skipped"] == 3
    assert len(_rows(prod_client, did)) == 3
    assert len(_alarms(prod_client, did)) == 1                                 # 重发不会重复报警


def test_out_of_order_batches_are_all_stored(prod_client):
    did = _setup(prod_client)
    t0 = _now() - timedelta(hours=4)
    _ingest(prod_client, "40001", [1.0, 1.1], t0 + timedelta(hours=2))        # 先到的是较新的一批
    _ingest(prod_client, "40001", [1.2, 1.3], t0)                               # 后补的较老一批
    times = sorted(r["time"] for r in _rows(prod_client, did))
    assert len(times) == 4 and times == sorted(times)


# ---------------------------------------------------------------- 报警语义
def test_breach_during_the_outage_still_alarms_at_the_reading_time_with_a_note(prod_client):
    did = _setup(prod_client)
    t_breach = _now() - timedelta(hours=3)
    _ingest(prod_client, "40001", [1.0, 50.0, 1.0], t_breach - timedelta(minutes=1))
    al = _alarms(prod_client, did)
    assert len(al) == 1
    assert "补传" in al[0]["message"]
    trig = datetime.fromisoformat(al[0]["triggered_at"].replace("Z", "+00:00"))
    trig = trig if trig.tzinfo else trig.replace(tzinfo=timezone.utc)
    assert abs((trig - t_breach).total_seconds()) < 5                          # 报警时间=读数时间，不是"现在"


def test_backfill_does_not_close_comm_alarm_or_set_device_online_but_live_data_does(prod_client):
    did = _setup(prod_client, rule=False)
    _ingest(prod_client, "40001", [1.0], _now() - timedelta(hours=3), backfill=False)      # 曾经在线
    scan = prod_client.post(f"{API}/communication/scan-stale", params={"stale_minutes": 30}).json()
    assert scan["comm_alarms_created"] == 1
    comm = [a for a in _alarms(prod_client, did) if a["alarm_type"] == "comm"][0]
    assert comm["status"] != "resolved"
    # 补传更早的数据：不能证明"现在"通了
    out = _ingest(prod_client, "40001", [1.0, 1.1], _now() - timedelta(hours=2, minutes=50))
    assert out["backfill"] is True
    assert [a for a in _alarms(prod_client, did) if a["alarm_type"] == "comm"][0]["status"] != "resolved"
    assert prod_client.get(f"{API}/devices/{did}").json()["status"] == "offline"
    # 实时数据到了：关闭报警、设备在线
    _ingest(prod_client, "40001", [1.0], _now() - timedelta(seconds=10))
    assert [a for a in _alarms(prod_client, did) if a["alarm_type"] == "comm"][0]["status"] == "resolved"
    assert prod_client.get(f"{API}/devices/{did}").json()["status"] == "online"


def test_large_replay_batch(prod_client):
    did = _setup(prod_client)
    start = _now() - timedelta(days=2)
    out = _ingest(prod_client, "40001", [1.0 + (i % 7) * 0.01 for i in range(3000)], start, step=timedelta(seconds=30))
    assert out["accepted"] == 3000 and out["backfill"] is True
    assert len(_rows(prod_client, did)) == 3000
    first = _ingest(prod_client, "40001", [1.0] * 3000, start, step=timedelta(seconds=30))
    assert first["accepted"] == 0 and first["duplicates_skipped"] == 3000


# ---------------------------------------------------------------- 同步状态
def test_sync_status_shows_backlog_and_catch_up(prod_client):
    _setup(prod_client)
    _ingest(prod_client, "40001", [1.0, 1.1], _now() - timedelta(hours=2))      # 补传
    st = [g for g in prod_client.get(f"{API}/communication/sync-status").json() if g["gateway_code"] == GW][0]
    assert st["batches"] == 1 and st["backfill_batches"] == 1 and st["points_backfilled"] == 2
    assert 7000 < st["lag_seconds"] < 7400 and st["oldest_backfilled_point"] is not None   # 数据滞后约 2 小时
    _ingest(prod_client, "40001", [1.2], _now() - timedelta(seconds=5))         # 追上了
    st = [g for g in prod_client.get(f"{API}/communication/sync-status").json() if g["gateway_code"] == GW][0]
    assert st["batches"] == 2 and st["lag_seconds"] < 60 and st["points_accepted"] == 3
    assert prod_client.get(f"{API}/communication/sync-status", params={"gateway_code": "NOPE"}).json() == []


def test_ingest_log_is_pruned_by_retention(prod_client, db_session):
    from app.models.maintenance_window import GatewayIngestLog
    from app.services.retention import run_retention

    _setup(prod_client)
    _ingest(prod_client, "40001", [1.0], _now() - timedelta(seconds=5))
    row = db_session.scalar(select(GatewayIngestLog))
    row.received_at = _now() - timedelta(days=40)
    db_session.commit()
    assert run_retention(db_session)["ingest_log_retention_days"] == 1
