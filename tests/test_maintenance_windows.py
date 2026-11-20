"""维护窗口（报警屏蔽）：标定 / 维护期间读数不触发工艺报警、不进入 AI 分析，且屏蔽可追溯。

全部用 prod_client（autoflush=False，与生产一致）。
"""

from __future__ import annotations

from datetime import datetime, timedelta, timezone

import pytest
from sqlalchemy import select

from app.models.system import AuditLog

API = "/api/v1"


def _dev(c, code="MW-1", comps=("O2",)):
    did = c.post(f"{API}/devices", json={"device_code": code, "name": code}).json()["id"]
    for comp in comps:
        assert c.post(f"{API}/devices/{did}/components", json={"component_name": comp}).status_code == 201
        assert c.post(f"{API}/alarms/rules", json={
            "device_id": did, "component_name": comp, "rule_type": "threshold",
            "low_limit": 0.5, "high_limit": 5.0, "severity": "critical",
        }).status_code in (200, 201)
    return did


def _window(c, did, **kw):
    body = {"device_id": did, "reason": "季度标定", "duration_minutes": 60}
    body.update(kw)
    return c.post(f"{API}/maintenance/windows", json=body)


def _read(c, did, comp, value, ts=None):
    body = {"device_id": did, "component_name": comp, "value": value}
    if ts is not None:
        body["time"] = ts.isoformat()
    r = c.post(f"{API}/measurements", json=body)
    assert r.status_code in (200, 201), r.text
    return r.json()


def _alarms(c, did):
    j = c.get(f"{API}/alarms", params={"device_id": did}).json()
    return j if isinstance(j, list) else j.get("items", [])


def _quality(c, did, comp):
    j = c.get(f"{API}/measurements", params={"device_id": did, "component_name": comp, "limit": 50}).json()
    j = j if isinstance(j, list) else j.get("items", [])
    return [m["quality"] for m in j]


# ---------------------------------------------------------------- 创建的约束
def test_window_requires_reason_and_an_expiry(prod_client):
    did = _dev(prod_client)
    assert prod_client.post(f"{API}/maintenance/windows", json={"device_id": did, "duration_minutes": 30}).status_code == 422
    assert prod_client.post(f"{API}/maintenance/windows", json={"device_id": did, "reason": "x y"}).status_code == 422   # 没有到期时间
    assert _window(prod_client, did, reason="  ").status_code == 422
    both = _window(prod_client, did, end_time=(datetime.now(timezone.utc) + timedelta(hours=1)).isoformat())
    assert both.status_code == 422                                  # end_time 与 duration_minutes 只能给一个


def test_window_limits(prod_client):
    did = _dev(prod_client)
    assert _window(prod_client, did, duration_minutes=7 * 24 * 60 + 1).status_code == 422
    past = (datetime.now(timezone.utc) - timedelta(hours=1)).isoformat()
    assert _window(prod_client, did, start_time=past).status_code == 422          # 不回溯
    assert _window(prod_client, 999999).status_code == 404
    assert _window(prod_client, did, component_name="NOPE").status_code == 422


def test_create_and_end_are_audited(prod_client, db_session):
    did = _dev(prod_client)
    w = _window(prod_client, did, kind="calibration").json()
    assert w["status"] == "active" and w["kind"] == "calibration"
    assert prod_client.post(f"{API}/maintenance/windows/{w['id']}/end").json()["status"] == "ended"
    assert prod_client.post(f"{API}/maintenance/windows/{w['id']}/end").status_code == 409
    actions = [a.action for a in db_session.scalars(select(AuditLog)).all()]
    assert "maintenance_window.create" in actions and "maintenance_window.end" in actions


# ---------------------------------------------------------------- 屏蔽行为
def test_breach_inside_window_raises_no_alarm_but_is_counted(prod_client):
    did = _dev(prod_client)
    w = _window(prod_client, did).json()
    out = _read(prod_client, did, "O2", 50.0)          # 远超上限 5.0
    assert out["quality"] == "maintenance"
    assert _alarms(prod_client, did) == []
    assert _quality(prod_client, did, "O2") == ["maintenance"]
    _read(prod_client, did, "O2", 60.0, datetime.now(timezone.utc) + timedelta(seconds=1))
    got = [x for x in prod_client.get(f"{API}/maintenance/windows", params={"device_id": did}).json() if x["id"] == w["id"]][0]
    assert got["suppressed_breaches"] == 2 and got["readings_flagged"] == 2     # 屏蔽可追溯：压制了什么


def test_after_early_end_alarms_work_again(prod_client):
    did = _dev(prod_client)
    w = _window(prod_client, did).json()
    _read(prod_client, did, "O2", 50.0)
    assert _alarms(prod_client, did) == []
    prod_client.post(f"{API}/maintenance/windows/{w['id']}/end")
    _read(prod_client, did, "O2", 51.0, datetime.now(timezone.utc) + timedelta(seconds=2))
    assert len(_alarms(prod_client, did)) == 1


def test_component_scoped_window_only_covers_that_component(prod_client):
    did = _dev(prod_client, "MW-2", comps=("O2", "H2S"))
    _window(prod_client, did, component_name="O2")
    _read(prod_client, did, "O2", 50.0)
    assert _alarms(prod_client, did) == []
    _read(prod_client, did, "H2S", 50.0)
    assert [a["component_name"] for a in _alarms(prod_client, did)] == ["H2S"]


def test_future_window_does_not_apply_yet(prod_client):
    did = _dev(prod_client)
    start = (datetime.now(timezone.utc) + timedelta(hours=2)).isoformat()
    w = _window(prod_client, did, start_time=start).json()
    assert w["status"] == "scheduled"
    _read(prod_client, did, "O2", 50.0)
    assert len(_alarms(prod_client, did)) == 1
    assert prod_client.post(f"{API}/maintenance/windows/{w['id']}/end").json()["status"] == "ended"   # 取消预约


def test_instrument_reported_calibration_state_is_treated_as_maintenance(prod_client):
    # 1.0.14 改编：fix-3 原版断言 quality == "maintenance"；合并版沿用 1.0.13 更细的标签，
    # 设备自报 calibration（名词拼法）定级为 "calibrating"。处理结果相同：不报警、不进入 AI 证据
    #（都在 EXCLUDED_FROM_ALARMS 里），只是标签不同。见 CHANGES_1_0_14.md 对照表。
    did = _dev(prod_client)
    r = prod_client.post(f"{API}/measurements", json={"device_id": did, "component_name": "O2", "value": 50.0, "quality": "calibration"})
    assert r.status_code in (200, 201), r.text
    assert _alarms(prod_client, did) == []
    assert _quality(prod_client, did, "O2") == ["calibrating"]


def test_maintenance_readings_are_excluded_from_ai_evidence(prod_client, db_session):
    from app.api.v1.ai import _recent_values

    did = _dev(prod_client)
    _read(prod_client, did, "O2", 2.0, datetime.now(timezone.utc) - timedelta(minutes=10))
    _window(prod_client, did)
    _read(prod_client, did, "O2", 99.0)
    assert _recent_values(db_session, did, "O2") == [2.0]          # 维护期的 99.0 不进诊断/预测/健康


def test_stale_scan_does_not_open_comm_alarm_during_a_window(prod_client):
    did = _dev(prod_client, "MW-3")
    gw = prod_client.post(f"{API}/gateways", json={"gateway_code": "GW-MW", "name": "gw"}).json()["gateway_code"]
    prod_client.post(f"{API}/devices/{did}/components", json={"component_name": "CO2", "gateway_code": gw, "tag_address": "1"})
    _read(prod_client, did, "CO2", 3.0, datetime.now(timezone.utc) - timedelta(hours=3))     # 3 小时前最后一次有数据
    w = _window(prod_client, did).json()
    scan = prod_client.post(f"{API}/communication/scan-stale", params={"stale_minutes": 15}).json()
    assert scan["comm_alarms_created"] == 0 and scan["comm_alarms_suppressed"] >= 1
    prod_client.post(f"{API}/maintenance/windows/{w['id']}/end")
    scan = prod_client.post(f"{API}/communication/scan-stale", params={"stale_minutes": 15}).json()
    assert scan["comm_alarms_created"] >= 1                          # 窗口结束后恢复报警


def test_maintenance_values_do_not_poison_the_spike_baseline(prod_client, db_session):
    """维护期的离谱读数不能进入尖峰/冻结判断的基线。"""
    from app.models.device import Device
    from app.models.measurement import Measurement
    from app.services import data_quality

    did = _dev(prod_client)
    _window(prod_client, did)
    _read(prod_client, did, "O2", 1234.5)
    tail = data_quality._load_tail(db_session, did, "O2", None)
    assert tail == []
    assert db_session.get(Device, did) is not None and db_session.scalar(select(Measurement.quality)) == "maintenance"
