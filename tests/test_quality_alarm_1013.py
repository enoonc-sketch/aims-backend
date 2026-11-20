"""AIMS 1.0.13 P1 — 质量标记扩展 + ISA-18.2 报警抑制 + 屏蔽/检修窗口 + 报警统计/责任人。

按 T 的方法：先写测试把缺失复现出来（本文件先失败），再改代码，改完再测。
基线 1.0.12 的已知行为（写进测试里定下来，不静默改）：
- uncertain 读数照常参与报警判定（data_chain.py 的注释与 :233 排除逻辑只排 bad）；
  本批只把 calibrating / maintenance / comm_lost 加入排除，uncertain 保持现状。
- 旧规则（deadband/delay/chatter 全缺省）行为与 1.0.12 一致。
"""
from datetime import datetime, timedelta, timezone

import pytest

from app.models.device import Device
from app.models.measurement import Measurement
from app.services import data_quality
from app.services.data_quality import ComponentAssessor


def _now():
    return datetime.now(timezone.utc)


def _device(client, code, status=None):
    body = {"device_code": code, "name": f"{code} 分析仪"}
    d = client.post("/api/v1/devices", json=body).json()
    assert "id" in d, d
    if status:
        r = client.patch(f"/api/v1/devices/{d['id']}", json={"status": status})
        assert r.status_code == 200, r.text
    return d


def _rule(client, device_id, comp, high=None, low=None, **kw):
    payload = {"device_id": device_id, "component_name": comp, "rule_type": "threshold",
               "severity": "warning"}
    if high is not None:
        payload["high_limit"] = high
    if low is not None:
        payload["low_limit"] = low
    payload.update(kw)
    r = client.post("/api/v1/alarms/rules", json=payload)
    assert r.status_code == 201, r.text
    return r.json()


def _reading(client, device_id, comp, value, time=None, quality="good"):
    payload = {"device_id": device_id, "component_name": comp, "value": value, "quality": quality}
    if time is not None:
        payload["time"] = time.isoformat()
    r = client.post("/api/v1/measurements", json=payload)
    assert r.status_code == 201, r.text
    return r.json()


def _alarms(client, device_id):
    return client.get("/api/v1/alarms", params={"device_id": device_id}).json()


def _resolve(client, alarm_id, resolution=None):
    payload = {} if resolution is None else {"resolution": resolution}
    r = client.post(f"/api/v1/alarms/{alarm_id}/resolve", json=payload)
    assert r.status_code == 200, r.text
    return r.json()


# ---------------------------------------------------------------- 1. 质量扩展
def test_quality_constants_include_new_values():
    assert data_quality.CALIBRATING == "calibrating"
    assert data_quality.MAINTENANCE == "maintenance"
    assert data_quality.COMM_LOST == "comm_lost"
    for q in ("calibrating", "maintenance", "comm_lost"):
        assert q in data_quality.QUALITY_CODES


def test_client_reported_comm_lost_is_kept():
    a = ComponentAssessor(low=0, high=100, tail=[], realtime=True, now=_now())
    assert a.assess(50.0, _now(), "comm_lost").quality == "comm_lost"
    assert a.assess(50.0, _now(), "calibrating").quality == "calibrating"
    assert a.assess(50.0, _now(), "maintenance").quality == "maintenance"


def test_validate_measurement_accepts_new_quality_codes():
    assert data_quality.validate_measurement(value=1.0, quality="calibrating") == []
    assert data_quality.validate_measurement(value=1.0, quality="maintenance") == []
    assert data_quality.validate_measurement(value=1.0, quality="comm_lost") == []


def test_calibrating_device_readings_are_tagged(db_session):
    device = Device(device_code="Q-CAL1", name="标定中设备", status="calibrating")
    db_session.add(device)
    db_session.flush()
    rows = [Measurement(time=_now(), device_id=device.id, component_name="Methane",
                        value=50.0, quality="good")]
    report = data_quality.assess_rows(db_session, device, rows, realtime=True)
    assert rows[0].quality == "calibrating"
    assert report.summary()["calibrating"] == 1


def test_maintenance_device_readings_are_tagged(db_session):
    device = Device(device_code="Q-MNT1", name="维护中设备", status="maintenance")
    db_session.add(device)
    db_session.flush()
    rows = [Measurement(time=_now(), device_id=device.id, component_name="Methane",
                        value=50.0, quality="good")]
    data_quality.assess_rows(db_session, device, rows, realtime=True)
    assert rows[0].quality == "maintenance"


def test_bad_still_wins_over_device_override(db_session):
    """设备标定中但数值本身不是有限数：bad（确定不可信）优先于 calibrating。"""
    device = Device(device_code="Q-CAL2", name="标定中设备", status="calibrating")
    db_session.add(device)
    db_session.flush()
    rows = [Measurement(time=_now(), device_id=device.id, component_name="Methane",
                        value=float("nan"), quality="good")]
    data_quality.assess_rows(db_session, device, rows, realtime=True)
    assert rows[0].quality == "bad"


def test_calibrating_reading_does_not_raise_alarm(client):
    device = _device(client, "Q-CAL-API", status="calibrating")
    _rule(client, device["id"], "Methane", high=50)
    _reading(client, device["id"], "Methane", 75.0)
    assert _alarms(client, device["id"]) == []


def test_maintenance_reading_does_not_raise_alarm(client):
    device = _device(client, "Q-MNT-API", status="maintenance")
    _rule(client, device["id"], "Methane", high=50)
    _reading(client, device["id"], "Methane", 75.0)
    assert _alarms(client, device["id"]) == []


def test_comm_lost_reading_does_not_raise_alarm(client):
    device = _device(client, "Q-COMM-API")
    _rule(client, device["id"], "Methane", high=50)
    _reading(client, device["id"], "Methane", 75.0, quality="comm_lost")
    assert _alarms(client, device["id"]) == []


def test_uncertain_reading_still_raises_alarm(client):
    """uncertain 保持 1.0.12 现状：照常参与报警判定（只在报警信息里注明存疑）。"""
    device = _device(client, "Q-UNC-API")
    _rule(client, device["id"], "Methane", high=50)
    _reading(client, device["id"], "Methane", 75.0, quality="uncertain")
    alarms = _alarms(client, device["id"])
    assert len(alarms) == 1


def test_device_back_online_readings_alarm_again(client):
    device = _device(client, "Q-CAL-API2", status="calibrating")
    _rule(client, device["id"], "Methane", high=50)
    _reading(client, device["id"], "Methane", 75.0)
    assert _alarms(client, device["id"]) == []
    client.patch(f"/api/v1/devices/{device['id']}", json={"status": "online"})
    _reading(client, device["id"], "Methane", 75.0)
    assert len(_alarms(client, device["id"])) == 1


def test_ai_evidence_excludes_new_qualities(db_session):
    """AI 证据只取 good/uncertain 读数；calibrating/maintenance/comm_lost 与 bad 一样被剔除。"""
    from app.services.diagnosis_flow import gather_evidence

    device = Device(device_code="Q-EV1", name="证据设备", status="online")
    db_session.add(device)
    db_session.flush()
    now = _now()
    for i, q in enumerate(("good", "uncertain", "bad", "calibrating", "maintenance", "comm_lost")):
        db_session.add(Measurement(time=now - timedelta(minutes=10 - i), device_id=device.id,
                                   component_name="Methane", value=10.0 + i, quality=q))
    db_session.flush()
    values, bad_excluded, quality_excluded = gather_evidence(db_session, device.id, "Methane", as_of=now)
    assert values == [10.0, 11.0]
    assert bad_excluded == 1
    assert quality_excluded == 3


# ---------------------------------------------------------------- 2. ISA-18.2
def test_rule_schema_accepts_isa_fields(client):
    device = _device(client, "Q-ISA-SCHEMA")
    rule = _rule(client, device["id"], "Methane", high=50,
                 deadband=2.5, delay_seconds=30, chatter_window_seconds=300, chatter_limit=3)
    assert rule["deadband"] == 2.5
    assert rule["delay_seconds"] == 30
    assert rule["chatter_window_seconds"] == 300
    assert rule["chatter_limit"] == 3


def test_rule_defaults_keep_1012_behavior(client):
    device = _device(client, "Q-ISA-DEF")
    rule = _rule(client, device["id"], "Methane", high=50)
    assert rule["deadband"] == 0
    assert rule["delay_seconds"] == 0
    assert rule["chatter_limit"] == 0
    _reading(client, device["id"], "Methane", 75.0)
    assert len(_alarms(client, device["id"])) == 1


def test_delay_boundary(client):
    """越限持续满 delay_seconds 才开报警：59 秒不够，60 秒整够。"""
    device = _device(client, "Q-DELAY")
    _rule(client, device["id"], "Methane", high=50, delay_seconds=60)
    t0 = _now() - timedelta(seconds=120)
    _reading(client, device["id"], "Methane", 60.0, time=t0)
    assert _alarms(client, device["id"]) == []
    _reading(client, device["id"], "Methane", 61.0, time=t0 + timedelta(seconds=59))
    assert _alarms(client, device["id"]) == []
    _reading(client, device["id"], "Methane", 62.0, time=t0 + timedelta(seconds=60))
    alarms = _alarms(client, device["id"])
    assert len(alarms) == 1
    assert alarms[0]["value"] == 62.0


def test_delay_reset_by_in_limit_reading(client):
    device = _device(client, "Q-DELAY-RST")
    _rule(client, device["id"], "Methane", high=50, delay_seconds=60)
    t0 = _now() - timedelta(seconds=120)
    _reading(client, device["id"], "Methane", 60.0, time=t0)
    _reading(client, device["id"], "Methane", 40.0, time=t0 + timedelta(seconds=30))
    _reading(client, device["id"], "Methane", 61.0, time=t0 + timedelta(seconds=59))
    assert _alarms(client, device["id"]) == []


def test_deadband_hysteresis_no_realarm_until_recovered(client):
    """死区=5、上限=50：报警解决后，读数 52（越限但未回落到 45 以下）不算新一次越限，
    只有先回落到死区内（40），再越限（55）才开新报警。"""
    device = _device(client, "Q-DB")
    _rule(client, device["id"], "Methane", high=50, deadband=5)
    _reading(client, device["id"], "Methane", 60.0)
    alarms = _alarms(client, device["id"])
    assert len(alarms) == 1
    _resolve(client, alarms[0]["id"])
    _reading(client, device["id"], "Methane", 52.0)
    assert len(_alarms(client, device["id"])) == 1
    _reading(client, device["id"], "Methane", 40.0)
    _reading(client, device["id"], "Methane", 55.0)
    assert len(_alarms(client, device["id"])) == 2


def test_deadband_zero_realarm_matches_1012(client):
    """deadband=0（缺省）：解决后再次越限立即开新报警，与 1.0.12 一致。"""
    device = _device(client, "Q-DB0")
    _rule(client, device["id"], "Methane", high=50)
    _reading(client, device["id"], "Methane", 60.0)
    alarms = _alarms(client, device["id"])
    assert len(alarms) == 1
    _resolve(client, alarms[0]["id"])
    _reading(client, device["id"], "Methane", 55.0)
    assert len(_alarms(client, device["id"])) == 2


def test_chatter_suppression_records_once(client):
    """窗口 3600 秒、上限 2 次：第 3 次触发被抑制，只记一条 suppressed，不再多记。"""
    device = _device(client, "Q-CHAT")
    _rule(client, device["id"], "Methane", high=50,
          chatter_window_seconds=3600, chatter_limit=2)
    for value in (60.0, 61.0, 62.0, 63.0):
        _reading(client, device["id"], "Methane", value)
        alarms = _alarms(client, device["id"])
        # 解决最新一条未结案报警（列表按 triggered_at 倒序，取第一条 active 的）
        for a in alarms:
            if a["status"] in ("active", "acknowledged"):
                _resolve(client, a["id"])
                break
    alarms = _alarms(client, device["id"])
    active = [a for a in alarms if a["status"] != "suppressed"]
    suppressed = [a for a in alarms if a["status"] == "suppressed"]
    assert len(active) == 2
    assert len(suppressed) == 1
    assert "抖动" in suppressed[0]["message"] or "抑制" in suppressed[0]["message"]


# ---------------------------------------------------------------- 3. 屏蔽/检修窗口
def test_shelf_crud_and_suppression(client):
    device = _device(client, "Q-SHELF")
    rule = _rule(client, device["id"], "Methane", high=50)
    r = client.post("/api/v1/alarms/shelves", json={
        "rule_id": rule["id"], "reason": "检修屏蔽",
        "expires_at": (_now() + timedelta(hours=1)).isoformat()})
    assert r.status_code == 201, r.text
    shelf = r.json()
    assert shelf["reason"] == "检修屏蔽"
    _reading(client, device["id"], "Methane", 75.0)
    assert _alarms(client, device["id"]) == []
    rows = client.get("/api/v1/alarms/shelves").json()
    assert any(s["id"] == shelf["id"] for s in rows)
    r = client.delete(f"/api/v1/alarms/shelves/{shelf['id']}")
    assert r.status_code in (200, 204), r.text
    _reading(client, device["id"], "Methane", 75.0)
    assert len(_alarms(client, device["id"])) == 1


def test_shelf_by_tag_suppresses_component(client):
    device = _device(client, "Q-SHELF-TAG")
    _rule(client, device["id"], "Methane", high=50)
    r = client.post("/api/v1/alarms/shelves", json={
        "component_name": "Methane", "reason": "按点位屏蔽",
        "expires_at": (_now() + timedelta(hours=1)).isoformat()})
    assert r.status_code == 201, r.text
    _reading(client, device["id"], "Methane", 75.0)
    assert _alarms(client, device["id"]) == []


def test_expired_shelf_auto_recovers(client):
    device = _device(client, "Q-SHELF-EXP")
    rule = _rule(client, device["id"], "Methane", high=50)
    r = client.post("/api/v1/alarms/shelves", json={
        "rule_id": rule["id"], "reason": "已过期",
        "expires_at": (_now() - timedelta(minutes=1)).isoformat()})
    assert r.status_code == 201, r.text
    _reading(client, device["id"], "Methane", 75.0)
    assert len(_alarms(client, device["id"])) == 1
    rows = client.get("/api/v1/alarms/shelves").json()
    assert all(s["id"] != r.json()["id"] for s in rows)


def test_maintenance_window_suppresses_new_alarms(client):
    device = _device(client, "Q-MW")
    _rule(client, device["id"], "Methane", high=50)
    now = _now()
    r = client.post("/api/v1/alarms/maintenance-windows", json={
        "device_id": device["id"], "reason": "计划检修",
        "starts_at": (now - timedelta(minutes=10)).isoformat(),
        "ends_at": (now + timedelta(hours=2)).isoformat()})
    assert r.status_code == 201, r.text
    _reading(client, device["id"], "Methane", 75.0)
    assert _alarms(client, device["id"]) == []
    window_id = r.json()["id"]
    client.delete(f"/api/v1/alarms/maintenance-windows/{window_id}")
    _reading(client, device["id"], "Methane", 75.0)
    assert len(_alarms(client, device["id"])) == 1


def test_future_maintenance_window_does_not_suppress(client):
    device = _device(client, "Q-MW-FUT")
    _rule(client, device["id"], "Methane", high=50)
    now = _now()
    client.post("/api/v1/alarms/maintenance-windows", json={
        "device_id": device["id"], "reason": "下周检修",
        "starts_at": (now + timedelta(days=7)).isoformat(),
        "ends_at": (now + timedelta(days=7, hours=2)).isoformat()})
    _reading(client, device["id"], "Methane", 75.0)
    assert len(_alarms(client, device["id"])) == 1


# ---------------------------------------------------------------- 4. 统计/责任人
def test_resolve_records_resolver_and_resolution(client, test_user):
    device = _device(client, "Q-RES")
    _rule(client, device["id"], "Methane", high=50)
    _reading(client, device["id"], "Methane", 75.0)
    alarm = _alarms(client, device["id"])[0]
    resolved = _resolve(client, alarm["id"], resolution="已更换传感器，复测正常")
    assert resolved["resolved_by"] == test_user.id
    assert resolved["resolution"] == "已更换传感器，复测正常"
    assert resolved["status"] == "resolved"


def test_alarm_stats_hourly_and_top(client):
    device = _device(client, "Q-STATS")
    _rule(client, device["id"], "Methane", high=50)
    _rule(client, device["id"], "Ethane", high=50)
    now = _now()
    # Methane 在 2 小时前、1 小时前各报 1 次（中间解决，才能再开）；Ethane 现在报 1 次
    _reading(client, device["id"], "Methane", 60.0, time=now - timedelta(hours=2))
    _resolve(client, _alarms(client, device["id"])[0]["id"])
    _reading(client, device["id"], "Methane", 61.0, time=now - timedelta(hours=1))
    _reading(client, device["id"], "Ethane", 60.0)
    r = client.get("/api/v1/alarms/stats", params={"limit": 10})
    assert r.status_code == 200, r.text
    stats = r.json()
    assert sum(b["count"] for b in stats["hourly"]) >= 3
    top = {t["component_name"]: t["count"] for t in stats["top_components"]}
    assert top.get("Methane") == 2
    assert top.get("Ethane") == 1
    assert stats["top_components"][0]["component_name"] == "Methane"


def test_alarm_stats_limit_param(client):
    device = _device(client, "Q-STATS-LIM")
    _rule(client, device["id"], "Methane", high=50)
    _rule(client, device["id"], "Ethane", high=50)
    _reading(client, device["id"], "Methane", 60.0)
    _reading(client, device["id"], "Ethane", 60.0)
    r = client.get("/api/v1/alarms/stats", params={"limit": 1})
    assert r.status_code == 200, r.text
    assert len(r.json()["top_components"]) == 1
