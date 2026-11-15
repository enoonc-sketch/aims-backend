"""AIMS 1.0.13 P2 — 标定流程 (calibration flow).

Reproduction-first tests (T's method): these were written BEFORE the
implementation existed, so they failed first (404 / missing function /
missing columns) and only pass after the P2 code lands.

Decisions pinned down by these tests:
- Expired calibration gas is REJECTED (HTTP 400) at create time, not merely
  warned about: an expired reference gas invalidates the calibration result,
  and a warning that can be ignored would let bad data into a regulated
  workflow. (PATCH that moves gas_expires_at into the past is rejected too.)
- Drift trend slope is an ordinary least-squares regression of deviation
  against days since the first record; with < 2 points the slope is null
  and first_last_diff is 0. The algorithm is spelled out in the endpoint
  docstring, not hidden.
- calibration_link conclusions: instrument_drift / process_change / unknown
  only — never guessed when there is no calibration record or no
  post-calibration pair to judge from.
"""
from __future__ import annotations

from datetime import date, datetime, timedelta, timezone

import pytest

from app.services import lab_analysis as la


def _create_device(client, code="Analyzer-CAL1"):
    resp = client.post("/api/v1/devices", json={"device_code": code, "name": code})
    assert resp.status_code == 201, resp.text
    return resp.json()


def _payload(device_id, **over):
    now = datetime.now(timezone.utc)
    p = {
        "device_id": device_id,
        "component_name": "CH4",
        "calibrated_at": (now - timedelta(days=1)).isoformat(),
        "calibration_gas": "CH4 1000ppm",
        "gas_batch": "B-2026-001",
        "gas_concentration": 1000.0,
        "gas_expires_at": (date.today() + timedelta(days=180)).isoformat(),
        "deviation_before": 2.5,
        "deviation_after": 0.2,
        "deviation": 0.2,
        "result": "pass",
        "operator": "op1",
        "notes": "routine calibration",
    }
    p.update(over)
    return p


def _make_record(client, device_id, **over):
    resp = client.post("/api/v1/calibration/", json=_payload(device_id, **over))
    assert resp.status_code == 201, resp.text
    return resp.json()


# ------------------------------------------------------------------ CRUD ----
def test_create_and_get_record(client):
    device = _create_device(client)
    rec = _make_record(client, device["id"])
    assert rec["gas_batch"] == "B-2026-001"
    assert rec["gas_concentration"] == 1000.0
    assert rec["deviation_before"] == 2.5
    assert rec["deviation_after"] == 0.2
    assert rec["result"] == "pass"

    resp = client.get(f"/api/v1/calibration/{rec['id']}")
    assert resp.status_code == 200
    assert resp.json()["device_id"] == device["id"]
    assert resp.json()["operator"] == "op1"


def test_create_unknown_device_404(client):
    resp = client.post("/api/v1/calibration/", json=_payload(999999))
    assert resp.status_code == 404


def test_expired_gas_rejected_on_create(client):
    """Expired standard gas must be rejected (400), not warned-and-stored."""
    device = _create_device(client, "Analyzer-CAL-EXP")
    resp = client.post(
        "/api/v1/calibration/",
        json=_payload(device["id"], gas_expires_at=(date.today() - timedelta(days=1)).isoformat()),
    )
    assert resp.status_code == 400
    # and nothing was stored
    assert client.get("/api/v1/calibration/", params={"device_id": device["id"]}).json() == []


def test_expired_gas_rejected_on_update(client):
    device = _create_device(client, "Analyzer-CAL-EXP2")
    rec = _make_record(client, device["id"])
    resp = client.patch(
        f"/api/v1/calibration/{rec['id']}",
        json={"gas_expires_at": (date.today() - timedelta(days=5)).isoformat()},
    )
    assert resp.status_code == 400


def test_list_filter_and_desc_order(client):
    device = _create_device(client, "Analyzer-CAL-LIST")
    base = datetime.now(timezone.utc)
    for i, days_ago in enumerate([5, 3, 1]):
        _make_record(
            client, device["id"],
            calibrated_at=(base - timedelta(days=days_ago)).isoformat(),
            component_name="CH4" if i < 2 else "CO2",
            deviation_after=0.1 * (i + 1),
        )
    resp = client.get("/api/v1/calibration/", params={"device_id": device["id"]})
    assert resp.status_code == 200
    rows = resp.json()
    assert len(rows) == 3
    times = [r["calibrated_at"] for r in rows]
    assert times == sorted(times, reverse=True), "list must be newest first"

    resp = client.get("/api/v1/calibration/", params={"device_id": device["id"], "component_name": "CO2"})
    assert [r["component_name"] for r in resp.json()] == ["CO2"]


def test_update_and_delete_record(client):
    device = _create_device(client, "Analyzer-CAL-UD")
    rec = _make_record(client, device["id"])
    resp = client.patch(
        f"/api/v1/calibration/{rec['id']}",
        json={"result": "fail", "notes": "out of tolerance", "next_due": (date.today() + timedelta(days=30)).isoformat()},
    )
    assert resp.status_code == 200
    assert resp.json()["result"] == "fail"
    assert resp.json()["notes"] == "out of tolerance"

    resp = client.delete(f"/api/v1/calibration/{rec['id']}")
    assert resp.status_code == 200
    assert client.get(f"/api/v1/calibration/{rec['id']}").status_code == 404
    assert client.delete(f"/api/v1/calibration/{rec['id']}").status_code == 404


def test_get_unknown_record_404(client):
    assert client.get("/api/v1/calibration/999999").status_code == 404


# ------------------------------------------------- next_due / due list ----
def test_next_due_set_on_create_and_due_list(client):
    soon = _create_device(client, "Analyzer-CAL-DUE1")
    later = _create_device(client, "Analyzer-CAL-DUE2")
    overdue = _create_device(client, "Analyzer-CAL-DUE3")
    _make_record(client, soon["id"], next_due=(date.today() + timedelta(days=3)).isoformat())
    _make_record(client, later["id"], next_due=(date.today() + timedelta(days=30)).isoformat())
    _make_record(client, overdue["id"], next_due=(date.today() - timedelta(days=2)).isoformat())

    resp = client.get("/api/v1/calibration/due")
    assert resp.status_code == 200
    rows = resp.json()
    codes = {r["device_code"] for r in rows}
    assert "Analyzer-CAL-DUE1" in codes
    assert "Analyzer-CAL-DUE2" not in codes, "30 days out must not be in the 7-day list"
    assert "Analyzer-CAL-DUE3" in codes, "overdue devices must still be listed"
    by_code = {r["device_code"]: r for r in rows}
    assert by_code["Analyzer-CAL-DUE1"]["days_left"] == 3
    assert by_code["Analyzer-CAL-DUE3"]["overdue"] is True
    assert by_code["Analyzer-CAL-DUE3"]["days_left"] == -2


# ------------------------------------------------------------ trend --------
def test_trend_order_and_slope(client):
    device = _create_device(client, "Analyzer-CAL-TR")
    base = datetime.now(timezone.utc)
    for i, dev in enumerate([0.1, 0.5, 0.9]):
        _make_record(
            client, device["id"],
            calibrated_at=(base - timedelta(days=2 - i)).isoformat(),
            deviation_after=dev, deviation=dev,
        )
    resp = client.get(f"/api/v1/calibration/{device['id']}/trend")
    assert resp.status_code == 200
    body = resp.json()
    assert [p["deviation"] for p in body["points"]] == [0.1, 0.5, 0.9], "points must be time-ascending"
    assert body["first_last_diff"] == pytest.approx(0.8)
    # 0.4/day linear rise: regression slope must be ~0.4, clearly positive
    assert body["slope_per_day"] == pytest.approx(0.4, abs=0.05)
    assert body["direction"] == "increasing"
    assert body["n"] == 3


def test_trend_single_point_has_no_slope(client):
    device = _create_device(client, "Analyzer-CAL-TR1")
    _make_record(client, device["id"])
    body = client.get(f"/api/v1/calibration/{device['id']}/trend").json()
    assert body["n"] == 1
    assert body["slope_per_day"] is None
    assert body["first_last_diff"] == 0


def test_trend_unknown_device_404(client):
    assert client.get("/api/v1/calibration/999999/trend").status_code == 404


# ------------------------------------------- calibration_link (pure) -------
def _pairs(before_pct, after_pct, calib_at):
    """Pairs straddling `calib_at`: before pairs carry before_pct deviation,
    after pairs carry after_pct. sampled_at is ISO text, as lab_compare emits."""
    out = []
    for i, pct in enumerate(before_pct):
        out.append({"sampled_at": (calib_at - timedelta(days=10 - i)).isoformat(), "diff_pct": pct})
    for i, pct in enumerate(after_pct):
        out.append({"sampled_at": (calib_at + timedelta(days=1 + i)).isoformat(), "diff_pct": pct})
    return out


def test_link_after_calibration_zeroed_is_instrument_drift():
    calib_at = datetime(2026, 11, 1, tzinfo=timezone.utc)
    pairs = _pairs([5.0, 5.2, 4.8], [0.1, -0.2, 0.0], calib_at)
    link = la.link_calibration(pairs, {"calibrated_at": calib_at, "deviation": 0.1})
    assert link["conclusion"] == "instrument_drift"
    assert link["after_mean_abs_pct"] == pytest.approx(0.1, abs=0.05)
    assert link["before_mean_abs_pct"] == pytest.approx(5.0, abs=0.1)


def test_link_still_off_after_calibration_is_process_change():
    calib_at = datetime(2026, 11, 1, tzinfo=timezone.utc)
    pairs = _pairs([5.0, 5.1, 4.9], [4.6, 4.8, 5.0], calib_at)
    link = la.link_calibration(pairs, {"calibrated_at": calib_at, "deviation": 0.2})
    assert link["conclusion"] == "process_change"


def test_link_no_calibration_record_is_unknown():
    calib_at = datetime(2026, 11, 1, tzinfo=timezone.utc)
    pairs = _pairs([5.0, 5.1], [4.9, 5.0], calib_at)
    link = la.link_calibration(pairs, None)
    assert link["conclusion"] == "unknown"
    assert link["reason"] == "no_calibration_record"


def test_link_no_post_calibration_pairs_is_unknown():
    calib_at = datetime(2026, 11, 1, tzinfo=timezone.utc)
    pairs = _pairs([5.0, 5.1, 4.9], [], calib_at)
    link = la.link_calibration(pairs, {"calibrated_at": calib_at, "deviation": 0.1})
    assert link["conclusion"] == "unknown"
    assert link["reason"] == "no_post_calibration_pairs"


# --------------------------------- lab_compare integration (via API) -------
def _seed_lab_compare(db_session, device_id, calib_at, after_online_factor):
    """Lab samples + online measurements straddling `calib_at`.
    Before calibration the analyzer reads 5% high; after, it reads
    `after_online_factor` x lab (1.0 = zeroed, 1.05 = still off)."""
    from app.models.maintenance import LabSample
    from app.models.measurement import Measurement

    base = calib_at - timedelta(days=10)
    for i in range(6):
        sampled = base + timedelta(days=i * 3)  # days -10, -7, -4, -1, +2, +5
        lab_value = 100.0 + i
        factor = 1.05 if sampled < calib_at else after_online_factor
        db_session.add(LabSample(device_id=device_id, component_name="CH4",
                                 sample_no=f"S{i}", lab_value=lab_value, sampled_at=sampled))
        db_session.add(Measurement(time=sampled, device_id=device_id,
                                   component_name="CH4", value=lab_value * factor))
    db_session.flush()


def test_lab_compare_link_drift_via_api(client, db_session):
    device = _create_device(client, "Analyzer-CAL-LINK1")
    calib_at = datetime.now(timezone.utc) - timedelta(days=6)
    _seed_lab_compare(db_session, device["id"], calib_at, after_online_factor=1.0)
    _make_record(client, device["id"], calibrated_at=calib_at.isoformat())
    resp = client.post("/api/v1/lab/analysis-compare", json={
        "device_id": device["id"], "component_name": "CH4", "window_minutes": 30, "aggregate": "mean"})
    assert resp.status_code == 200, resp.text
    link = resp.json()["calibration_link"]
    assert link["conclusion"] == "instrument_drift"


def test_lab_compare_link_process_change_via_api(client, db_session):
    device = _create_device(client, "Analyzer-CAL-LINK2")
    calib_at = datetime.now(timezone.utc) - timedelta(days=6)
    _seed_lab_compare(db_session, device["id"], calib_at, after_online_factor=1.05)
    _make_record(client, device["id"], calibrated_at=calib_at.isoformat())
    resp = client.post("/api/v1/lab/analysis-compare", json={
        "device_id": device["id"], "component_name": "CH4", "window_minutes": 30, "aggregate": "mean"})
    assert resp.status_code == 200, resp.text
    assert resp.json()["calibration_link"]["conclusion"] == "process_change"


def test_lab_compare_link_unknown_without_calibration(client, db_session):
    device = _create_device(client, "Analyzer-CAL-LINK3")
    calib_at = datetime.now(timezone.utc) - timedelta(days=6)
    _seed_lab_compare(db_session, device["id"], calib_at, after_online_factor=1.0)
    resp = client.post("/api/v1/lab/analysis-compare", json={
        "device_id": device["id"], "component_name": "CH4", "window_minutes": 30, "aggregate": "mean"})
    assert resp.status_code == 200, resp.text
    assert resp.json()["calibration_link"]["conclusion"] == "unknown"


# ------------------------------------------------- frontend -------------
def test_frontend_calibration_page_markers():
    from pathlib import Path

    html = (Path(__file__).resolve().parents[1] / "frontend.html").read_text(encoding="utf-8")
    assert "showPage('calib'" in html
    assert 'id="page-calib"' in html
    assert "loadCalibrationPage" in html
    assert "loadCalibrationDue" in html
    assert "loadCalibrationTrend" in html
    assert "'calib'" in html  # locked pages + page list
    assert "/calibration/due" in html
    assert "/calibration/' + devId + '/trend" in html or "/calibration/\" + devId + \"/trend" in html


# ------------------------------------------------- scheduler scan ----------
def test_scheduler_scan_due(db_session):
    from app.models.device import Device
    from app.services.external_scheduler import scan_calibration_due

    due = Device(device_code="Analyzer-CAL-SCAN1", name="scan1",
                 next_due=date.today() + timedelta(days=2))
    far = Device(device_code="Analyzer-CAL-SCAN2", name="scan2",
                 next_due=date.today() + timedelta(days=90))
    db_session.add_all([due, far])
    db_session.flush()
    rows = scan_calibration_due(db_session, days=7)
    codes = {r["device_code"] for r in rows}
    assert "Analyzer-CAL-SCAN1" in codes
    assert "Analyzer-CAL-SCAN2" not in codes
