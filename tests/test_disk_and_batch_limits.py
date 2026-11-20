"""批量上限与磁盘熔断（安全报告 M-04 / M-05）+ data_quality_events 保留清理（S-05a）。"""
from datetime import datetime, timedelta, timezone

import pytest
from fastapi import HTTPException

from app.models.device import Device
from app.models.industrial import DataQualityEvent
from app.models.measurement import Measurement
from app.services import retention


def _mk_device(client, code="DISK-DEV-1"):
    return client.post(
        "/api/v1/devices", json={"device_code": code, "name": f"{code} 分析仪"}
    ).json()


# --- M-04：批量接口上限 5000 行 -------------------------------------------

def test_batch_over_5000_readings_rejected(client):
    device = _mk_device(client)
    readings = [
        {"device_id": device["id"], "component_name": "Methane", "value": 1.0}
        for _ in range(5001)
    ]
    resp = client.post(
        "/api/v1/measurements/batch",
        json={"device_id": device["id"], "readings": readings},
    )
    assert resp.status_code == 422, resp.text


def test_batch_exactly_5000_readings_accepted(client):
    device = _mk_device(client)
    readings = [
        {"device_id": device["id"], "component_name": "Methane", "value": 1.0}
        for _ in range(5000)
    ]
    resp = client.post(
        "/api/v1/measurements/batch",
        json={"device_id": device["id"], "readings": readings},
    )
    assert resp.status_code in (200, 201), resp.text
    assert resp.json()["inserted"] == 5000


# --- M-05：磁盘熔断 -------------------------------------------------------

def test_disk_fuse_blocks_below_1gib(monkeypatch):
    monkeypatch.setattr(retention, "disk_free_bytes", lambda path=None: 500 * 1024 * 1024)
    with pytest.raises(HTTPException) as exc:
        retention.ensure_disk_room_for_bulk_write()
    assert exc.value.status_code == 429


def test_disk_fuse_allows_when_room(monkeypatch):
    monkeypatch.setattr(retention, "disk_free_bytes", lambda path=None: 5 * 1024 ** 3)
    retention.ensure_disk_room_for_bulk_write()  # 不抛异常


def test_disk_fuse_fails_open_when_check_fails(monkeypatch):
    # 检查本身失败（路径解析异常等）不能反过来堵住正常采集。
    monkeypatch.setattr(retention, "disk_free_bytes", lambda path=None: -1)
    retention.ensure_disk_room_for_bulk_write()


def test_batch_ingest_returns_429_when_disk_full(client, monkeypatch):
    device = _mk_device(client, "DISK-DEV-2")

    def _raise():
        raise HTTPException(status_code=429, detail="磁盘剩余空间不足 1 GB")

    monkeypatch.setattr(
        retention, "ensure_disk_room_for_bulk_write", _raise
    )
    resp = client.post(
        "/api/v1/measurements/batch",
        json={"device_id": device["id"], "readings": [
            {"device_id": device["id"], "component_name": "Methane", "value": 1.0}
        ]},
    )
    assert resp.status_code == 429, resp.text


# --- M-05：水位触发保留清理 -----------------------------------------------

def test_retention_runs_early_when_disk_low(db_session, monkeypatch):
    dev = Device(device_code="DISK-DEV-3", name="disk dev", protocol="Modbus TCP")
    db_session.add(dev)
    db_session.flush()
    now = datetime.now(timezone.utc)
    db_session.add(Measurement(
        time=now - timedelta(days=400), device_id=dev.id,
        component_name="CH4", value=1.0,
    ))
    db_session.commit()
    monkeypatch.setattr(retention, "disk_free_bytes", lambda path=None: 1_500 * 1024 * 1024)
    assert retention.run_retention_if_disk_low(db_session) is True
    assert db_session.query(Measurement).count() == 0


def test_retention_not_triggered_when_disk_room(db_session, monkeypatch):
    dev = Device(device_code="DISK-DEV-4", name="disk dev", protocol="Modbus TCP")
    db_session.add(dev)
    db_session.flush()
    now = datetime.now(timezone.utc)
    db_session.add(Measurement(
        time=now - timedelta(days=400), device_id=dev.id,
        component_name="CH4", value=1.0,
    ))
    db_session.commit()
    monkeypatch.setattr(retention, "disk_free_bytes", lambda path=None: 5 * 1024 ** 3)
    assert retention.run_retention_if_disk_low(db_session) is False
    assert db_session.query(Measurement).count() == 1


# --- S-05a：data_quality_events 按读数保留天数清理 -------------------------

def test_retention_purges_old_data_quality_events(db_session):
    dev = Device(device_code="DISK-DEV-5", name="disk dev", protocol="Modbus TCP")
    db_session.add(dev)
    db_session.flush()
    now = datetime.now(timezone.utc)
    old = now - timedelta(days=400)
    recent = now - timedelta(days=10)
    db_session.add_all([
        DataQualityEvent(measurement_time=old, device_id=dev.id,
                         component_name="CH4", quality_code="bad",
                         rule_code="flatline", severity="warning"),
        DataQualityEvent(measurement_time=recent, device_id=dev.id,
                         component_name="CH4", quality_code="uncertain",
                         rule_code="spike", severity="warning"),
    ])
    db_session.commit()
    out = retention.run_retention(db_session, now=now)
    assert out["data_quality_events"] == 1
    remaining = db_session.query(DataQualityEvent).all()
    assert len(remaining) == 1 and remaining[0].rule_code == "spike"
