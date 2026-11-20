"""1.0.14 合并版 bugfix 的回归测试（每条测试对应 BUGFIX-REPORT 里的一项）。

跑法：pytest tests/test_bugfix_1_0_14.py -q
"""
from __future__ import annotations

import http.server
import importlib.util
import json
import re
import threading
from datetime import datetime, timedelta, timezone
from pathlib import Path

import pytest

from app.core import security
from app.core.config import settings
from app.models.alarm import AlarmRule, MaintenanceWindow
from app.models.system import User
from app.services import alarm_suppression

ROOT = Path(__file__).resolve().parents[1]
API = "/api/v1"
STRONG = "Str0ng-Passw0rd!2026"


def _now():
    return datetime.now(timezone.utc)


def _dev(c, code="BF-1", comps=("O2",)):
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


def _windows(c, did):
    j = c.get(f"{API}/maintenance/windows", params={"device_id": did}).json()
    return j if isinstance(j, list) else j.get("items", [])


# ---------------------------------------------------------------- B1：屏蔽计数去重
def test_global_and_device_rules_count_one_breach(prod_client, db_session):
    """全局规则 + 设备规则同时命中同一测点：一条越限读数只记 1 次（旧代码记 2 次）。"""
    did = _dev(prod_client, "BF-DEDUP")
    db_session.add(AlarmRule(device_id=None, component_name="O2", rule_type="threshold",
                             low_limit=0.5, high_limit=5.0, severity="critical", is_enabled=True))
    db_session.commit()
    w = _window(prod_client, did)
    assert w.status_code == 201, w.text
    _read(prod_client, did, "O2", 75.0)
    ws = _windows(prod_client, did)
    assert len(ws) == 1
    assert ws[0]["suppressed_breaches"] == 1, ws[0]
    alarms = prod_client.get(f"{API}/alarms", params={"device_id": did}).json()
    alarms = alarms if isinstance(alarms, list) else alarms.get("items", [])
    assert alarms == []


# ---------------------------------------------------------------- B5：窗口右端半开
def test_window_boundary_is_half_open(prod_client, db_session):
    """now == ends_at 时窗口已失效：报警不抑制（旧代码 inclusive，报警被压、计数却不加）。"""
    did = _dev(prod_client, "BF-BOUNDARY")
    now = _now()
    db_session.add(MaintenanceWindow(device_id=did, component_name="O2", reason="边界测试",
                                     kind="maintenance", starts_at=now - timedelta(minutes=10),
                                     ends_at=now))
    db_session.commit()
    from app.models.device import Device

    device = db_session.get(Device, did)
    assert alarm_suppression.active_maintenance_window(
        db_session, device=device, component_name="O2", now=now) is None
    # 边界前一秒仍生效（左闭）
    assert alarm_suppression.active_maintenance_window(
        db_session, device=device, component_name="O2",
        now=now - timedelta(seconds=1)) is not None


# ---------------------------------------------------------------- F13：旧令牌 /auth/me 报新鲜值
@pytest.fixture()
def default_admin(db_session, monkeypatch):
    monkeypatch.setattr(settings, "ALLOW_DEV_ADMIN", True)
    u = User(username="admin", hashed_password=security.hash_password("admin"),
             is_superuser=True, is_active=True)
    db_session.add(u)
    db_session.commit()
    return u


def _login(c, user="admin", pw="admin"):
    r = c.post("/api/v1/auth/login", json={"username": user, "password": pw})
    assert r.status_code == 200, r.text
    return r.json()


def _h(tok):
    return {"Authorization": "Bearer " + tok["access_token"]}


def test_stale_token_me_reports_fresh_flag(anon_client, default_admin):
    """改密后旧令牌调 /auth/me：must_change_password 应为 False（旧代码 OR 令牌快照，
    一直谎报 True）；旧令牌调 /devices 也不应再 403。"""
    old = _login(anon_client)
    assert old["must_change_password"] is True
    r = anon_client.post("/api/v1/auth/change-password", headers=_h(old),
                         json={"current_password": "admin", "new_password": STRONG})
    assert r.status_code == 200, r.text
    me = anon_client.get("/api/v1/auth/me", headers=_h(old))
    assert me.status_code == 200
    assert me.json()["must_change_password"] is False, me.json()
    assert anon_client.get("/api/v1/devices", headers=_h(old)).status_code == 200


# ---------------------------------------------------------------- F19：aiJump 唯一
def test_frontend_has_single_ai_jump():
    """frontend.html 里 function aiJump 只能有一个（旧代码有两个定义，滚动版覆盖了
    菜单版，AI 中心的 ↗ 跳转全部失效）。"""
    html = (ROOT / "frontend.html").read_text(encoding="utf-8")
    code = "\n".join(l for l in html.splitlines() if not l.strip().startswith("//"))
    defs = re.findall(r"function aiJump\s*\(", code)
    assert len(defs) == 1, defs
    assert "gotoPage(menu)" in html


# ---------------------------------------------------------------- B10：旧接口与新接口同约束
def test_legacy_window_requires_reason_and_max_7_days(prod_client):
    did = _dev(prod_client, "BF-LEGACY")
    now = _now()
    base = {"device_id": did, "starts_at": (now - timedelta(minutes=10)).isoformat(),
            "ends_at": (now + timedelta(hours=2)).isoformat()}
    assert prod_client.post(f"{API}/alarms/maintenance-windows", json=base).status_code == 422  # 无 reason
    assert prod_client.post(f"{API}/alarms/maintenance-windows",
                            json={**base, "reason": "x"}).status_code == 422  # reason 太短
    long_span = {"device_id": did, "reason": "大修",
                 "starts_at": (now - timedelta(minutes=10)).isoformat(),
                 "ends_at": (now + timedelta(days=8)).isoformat()}
    assert prod_client.post(f"{API}/alarms/maintenance-windows", json=long_span).status_code == 422
    ok = prod_client.post(f"{API}/alarms/maintenance-windows", json={**base, "reason": "计划检修"})
    assert ok.status_code == 201, ok.text


# ---------------------------------------------------------------- B8：edge_forwarder 显式 backfill
_spec = importlib.util.spec_from_file_location("edge_forwarder", ROOT / "tools" / "edge_forwarder.py")
ef = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(ef)


class _FakeAims:
    """只记 ingest 请求体、登录永远成功的最小假服务端。"""

    def __init__(self):
        self.bodies = []
        outer = self

        class H(http.server.BaseHTTPRequestHandler):
            def log_message(self, *a):
                pass

            def do_POST(self):
                body = json.loads(self.rfile.read(int(self.headers["Content-Length"])) or b"{}")
                if self.path.endswith("/auth/login"):
                    return self._send(200, {"access_token": "t"})
                outer.bodies.append(body)
                return self._send(200, {"accepted": len(body.get("points", []))})

            def _send(self, code, obj=None):
                out = json.dumps(obj or {}).encode()
                self.send_response(code)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(out)))
                self.end_headers()
                self.wfile.write(out)

        self.httpd = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
        self.url = f"http://127.0.0.1:{self.httpd.server_address[1]}"
        threading.Thread(target=self.httpd.serve_forever, daemon=True).start()

    def stop(self):
        self.httpd.shutdown()
        self.httpd.server_close()


@pytest.fixture()
def fake_aims():
    s = _FakeAims()
    yield s
    s.stop()


def test_forwarder_marks_old_batches_as_backfill(tmp_path, fake_aims):
    """断线 1 小时的补传批次必须带 backfill=true；实时批次不带（旧代码从不发该字段，
    服务端只能靠最新点位猜，刚恢复时可能把补传当实时）。"""
    f = ef.Forwarder(fake_aims.url, "gwkey-test", "GW-BF", str(tmp_path / "q.db"),
                     base_delay=0.01, allow_insecure_localhost=True)
    old = [{"tag_address": "40001", "value": 1.0,
            "time": (datetime.now(timezone.utc) - timedelta(hours=1)).isoformat()}]
    f.enqueue(old)
    assert f.flush()["sent"] == 1
    assert fake_aims.bodies[-1].get("backfill") is True, fake_aims.bodies[-1]
    fresh = [{"tag_address": "40001", "value": 2.0,
              "time": datetime.now(timezone.utc).isoformat()}]
    f.enqueue(fresh)
    assert f.flush()["sent"] == 1
    assert "backfill" not in fake_aims.bodies[-1], fake_aims.bodies[-1]
