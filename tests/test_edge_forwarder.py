"""采集端存储-转发客户端（tools/edge_forwarder.py）：断网不丢、恢复补传、按时间顺序、坏数据不堵队列。

用一个真实的本地 HTTP 假服务端（线程）模拟 AIMS 的登录与 /communication/ingest。
"""

from __future__ import annotations

import http.server
import importlib.util
import json
import socket
import threading
from datetime import datetime, timedelta, timezone
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]
_spec = importlib.util.spec_from_file_location("edge_forwarder", ROOT / "tools" / "edge_forwarder.py")
ef = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(ef)


class FakeAims:
    def __init__(self):
        self.mode = "ok"                    # ok | 500 | 429
        self.reject_value = None            # 批里含这个值 -> 422
        self.logins = 0
        self.valid_token = None
        self.gateway_key = "gw-secret-key"  # H-03 网关采集密钥
        self.received = []                  # [(time, addr, value)]
        self.batches = 0
        outer = self

        class H(http.server.BaseHTTPRequestHandler):
            def log_message(self, *a):
                pass

            def _send(self, code, obj=None, headers=None):
                out = json.dumps(obj or {}).encode()
                self.send_response(code)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(out)))
                for k, v in (headers or {}).items():
                    self.send_header(k, v)
                self.end_headers()
                self.wfile.write(out)

            def do_POST(self):
                body = json.loads(self.rfile.read(int(self.headers["Content-Length"])) or b"{}")
                if self.path.endswith("/auth/login"):
                    if (body.get("username"), body.get("password")) != ("gw", "pw"):
                        return self._send(401, {"detail": "Incorrect username or password"})
                    outer.logins += 1
                    outer.valid_token = f"tok-{outer.logins}"
                    return self._send(200, {"access_token": outer.valid_token})
                if self.headers.get("X-Gateway-Key") == outer.gateway_key:
                    pass  # H-03：网关密钥直接放行，不需要登录令牌
                elif self.headers.get("Authorization") != f"Bearer {outer.valid_token}":
                    return self._send(401, {"detail": "Not authenticated"})
                if outer.mode in ("403", "404"):
                    return self._send(int(outer.mode), {"detail": "PASSWORD_CHANGE_REQUIRED" if outer.mode == "403" else "Gateway not found"})
                if outer.mode == "500":
                    return self._send(500, {"detail": "boom"})
                if outer.mode == "429":
                    return self._send(429, {"detail": "slow down"}, {"Retry-After": "7"})
                pts = body["points"]
                if outer.reject_value is not None and any(p["value"] == outer.reject_value for p in pts):
                    return self._send(422, {"detail": "bad point"})
                outer.batches += 1
                outer.received += [(p["time"], p["tag_address"], p["value"]) for p in pts]
                return self._send(200, {"accepted": len(pts)})

        self.httpd = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
        self.url = f"http://127.0.0.1:{self.httpd.server_address[1]}"
        threading.Thread(target=self.httpd.serve_forever, daemon=True).start()

    def stop(self):
        self.httpd.shutdown()
        self.httpd.server_close()


@pytest.fixture()
def server():
    s = FakeAims()
    yield s
    s.stop()


def _closed_port_url():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return f"http://127.0.0.1:{port}"


def _pts(n, start=None, step=timedelta(seconds=10), addr="40001", value=lambda i: 1.0 + i * 0.001):
    start = start or datetime.now(timezone.utc) - timedelta(hours=1)
    return [{"tag_address": addr, "value": value(i), "time": (start + i * step).isoformat()} for i in range(n)]


def _fwd(tmp_path, url, **kw):
    kw.setdefault("base_delay", 2.0)
    return ef.Forwarder(url, "gw", "pw", "GW-X", str(tmp_path / "q.db"), **kw)


def test_outage_then_recovery_loses_nothing_and_sends_in_time_order(tmp_path, server):
    f = _fwd(tmp_path, _closed_port_url(), timeout=1)
    pts = _pts(120)
    f.enqueue(reversed(pts))                       # 故意乱序入队
    r = f.flush()                                  # 服务端不可达
    assert r["error"].startswith("network") and r["remaining"] == 120 and r["retry_after"] > 0
    f.base_url = server.url                         # 网络恢复
    r = f.flush()
    assert r["remaining"] == 0 and r["sent"] == 120 and r["error"] is None
    times = [t for t, _, _ in server.received]
    assert times == sorted(times) and len(times) == 120          # 最老的先发


def test_queue_survives_a_restart(tmp_path, server):
    f = _fwd(tmp_path, _closed_port_url(), timeout=1)
    f.enqueue(_pts(30))
    f.close()
    g = _fwd(tmp_path, server.url)                 # 采集程序/整机重启：同一个队列文件
    assert g.status()["queued"] == 30
    assert g.flush()["remaining"] == 0 and len(server.received) == 30


def test_batching(tmp_path, server):
    f = _fwd(tmp_path, server.url, batch_size=100)
    f.enqueue(_pts(250))
    r = f.flush()
    assert r["batches"] == 3 and server.batches == 3 and r["sent"] == 250


def test_server_errors_keep_data_and_back_off_exponentially(tmp_path, server):
    server.mode = "500"
    f = _fwd(tmp_path, server.url)
    f.enqueue(_pts(10))
    d1 = f.flush()["retry_after"]
    d2 = f.flush()["retry_after"]
    assert f.status()["queued"] == 10 and d2 > d1          # 2s*[0.8,1.2] -> 4s*[0.8,1.2]
    server.mode = "ok"
    assert f.flush()["remaining"] == 0
    server.mode = "500"
    f.enqueue(_pts(1))
    assert f.flush()["retry_after"] < 3.5                   # 成功之后退避从头算


def test_rate_limit_honours_retry_after(tmp_path, server):
    server.mode = "429"
    f = _fwd(tmp_path, server.url)
    f.enqueue(_pts(5))
    r = f.flush()
    assert r["retry_after"] >= 7 and r["remaining"] == 5


def test_expired_token_triggers_one_relogin(tmp_path, server):
    f = _fwd(tmp_path, server.url, batch_size=50)
    f.enqueue(_pts(100))
    assert f.flush(max_batches=1)["sent"] == 50 and server.logins == 1
    server.valid_token = "expired-elsewhere"               # 服务端令牌作废
    r = f.flush()
    assert r["remaining"] == 0 and server.logins == 2


def test_wrong_credentials_stop_without_losing_data(tmp_path, server):
    f = ef.Forwarder(server.url, "gw", "WRONG", "GW-X", str(tmp_path / "q.db"))
    f.enqueue(_pts(20))
    r = f.flush()
    assert r["error"].startswith("auth") and r["remaining"] == 20 and server.received == []


def test_poison_point_is_isolated_and_does_not_block_the_queue(tmp_path, server):
    server.reject_value = -999.0
    f = _fwd(tmp_path, server.url, batch_size=100)
    pts = _pts(40)
    pts[17]["value"] = -999.0
    f.enqueue(pts)
    r = f.flush()
    assert r["remaining"] == 0 and r["sent"] == 39 and r["dead"] == 1
    assert f.status()["dead_letter"] == 1 and len(server.received) == 39
    assert -999.0 not in [v for _, _, v in server.received]


@pytest.mark.parametrize("mode", ["403", "404"])
def test_permission_or_config_errors_never_dead_letter_the_queue(tmp_path, server, mode):
    """账号被要求先改密码(403) / gateway_code 填错(404)：停下来报错，数据一条不丢、不进死信。"""
    server.mode = mode
    f = _fwd(tmp_path, server.url)
    f.enqueue(_pts(30))
    r = f.flush()
    assert r["error"].startswith("auth") and r["remaining"] == 30 and f.status()["dead_letter"] == 0
    server.mode = "ok"                                      # 配置改好之后原样补发
    assert f.flush()["remaining"] == 0 and len(server.received) == 30


def test_queue_cap_drops_the_oldest_and_counts_them(tmp_path):
    f = _fwd(tmp_path, _closed_port_url(), max_queue_rows=50, timeout=1)
    pts = _pts(80)
    f.enqueue(pts)
    st = f.status()
    assert st["queued"] == 50 and st["dropped"] == 30
    assert st["oldest"] == ef._iso(pts[30]["time"])           # 留下的是最新的 50 条


def test_cli_status(tmp_path, monkeypatch, capsys, server):
    monkeypatch.setenv("AIMS_PASSWORD", "pw")
    q = str(tmp_path / "cli.db")
    base = ["--base-url", server.url, "--gateway", "GW-X", "--user", "gw", "--queue", q]
    monkeypatch.setattr("sys.stdin", __import__("io").StringIO(json.dumps(_pts(3)[0]) + "\n"))
    assert ef._main(base + ["enqueue"]) == 0
    assert json.loads(capsys.readouterr().out)["enqueued"] == 1
    assert ef._main(base + ["status"]) == 0
    assert json.loads(capsys.readouterr().out)["queued"] == 1


def test_gateway_key_mode_never_logs_in(tmp_path, server):
    """H-03：给了网关密钥就走 X-Gateway-Key，全程不登录、数据照常送达。"""
    f = ef.Forwarder(server.url, "", "", "GW-X", str(tmp_path / "q.db"),
                     base_delay=2.0, gateway_key=server.gateway_key)
    f.enqueue(_pts(10))
    r = f.flush()
    assert r["sent"] == 10 and r["remaining"] == 0
    assert server.logins == 0
    assert len(server.received) == 10


def test_wrong_gateway_key_stops_without_losing_data(tmp_path, server):
    f = ef.Forwarder(server.url, "", "", "GW-X", str(tmp_path / "q.db"),
                     base_delay=2.0, gateway_key="WRONG-KEY")
    f.enqueue(_pts(5))
    r = f.flush(max_batches=1)
    assert r["sent"] == 0 and r["remaining"] == 5
    assert "gateway key" in (r.get("error") or "")
