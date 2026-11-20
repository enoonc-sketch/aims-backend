"""P3（1.0.13）：Modbus TCP 协议仿真器自测。

按 T 的方法：先写测试把缺失复现出来（测试先失败），再改代码，改完再测。
仿真器本身见 tools/modbus_simulator.py（只用 Python 标准库 socket，
不引 pymodbus 等新依赖；只做 Modbus TCP 读保持寄存器 FC03）。
覆盖：
- FC03 返回可配寄存器值；
- 漂移：同一寄存器读数随时间变化；
- 非法功能码 / 越界地址返回 Modbus 异常帧；
- 仿真读数以网关 ingest 格式 POST 到 AIMS /communication/ingest 后入库
  （用 TestClient，不依赖真实设备）；
- post_ingest 对普通 HTTP 端点能发出正确的 JSON。
"""
from __future__ import annotations

import json
import math
import socket
import struct
import threading
from http.server import BaseHTTPRequestHandler, HTTPServer

import pytest

from app.models.measurement import Measurement


def _fc03_request(tid: int, address: int, quantity: int, unit: int = 1) -> bytes:
    pdu = struct.pack(">BHH", 0x03, address, quantity)
    return struct.pack(">HHHB", tid, 0, len(pdu) + 1, unit) + pdu


def _fc06_request(tid: int, address: int, value: int, unit: int = 1) -> bytes:
    pdu = struct.pack(">BHH", 0x06, address, value)
    return struct.pack(">HHHB", tid, 0, len(pdu) + 1, unit) + pdu


def _read_response(sock: socket.socket) -> bytes:
    header = sock.recv(7)
    assert len(header) == 7
    length = struct.unpack(">H", header[4:6])[0]
    body = sock.recv(length - 1)
    return header + body


def _read_registers(sim, address: int, quantity: int) -> list[int]:
    with socket.create_connection(("127.0.0.1", sim.port), timeout=5) as sock:
        sock.sendall(_fc03_request(1, address, quantity))
        resp = _read_response(sock)
    assert resp[7] == 0x03, f"expected FC03 response, got function {resp[7]:#x}"
    nbytes = resp[8]
    assert nbytes == quantity * 2
    return list(struct.unpack(f">{quantity}H", resp[9:9 + nbytes]))


@pytest.fixture()
def sim_factory():
    sims = []

    def _make(**kwargs):
        from tools.modbus_simulator import ModbusSimulator

        sim = ModbusSimulator(**kwargs)
        sim.start()
        sims.append(sim)
        return sim

    yield _make
    for sim in sims:
        sim.stop()


def test_read_holding_registers_returns_configured_values(sim_factory):
    sim = sim_factory(registers={40001: 1234, 40002: 5678})
    assert _read_registers(sim, 0, 2) == [1234, 5678]
    assert _read_registers(sim, 1, 1) == [5678]


def test_register_values_drift_over_time(sim_factory):
    """漂移：基值 100、振幅 10、周期 10s；t=0 时 100，t=2.5s 时 110。"""
    clock = [1000.0]

    sim = sim_factory(
        registers={40001: 100},
        drift={40001: {"amplitude": 10, "period": 10}},
        clock=lambda: clock[0],
    )
    assert _read_registers(sim, 0, 1) == [100]
    clock[0] = 1002.5
    assert _read_registers(sim, 0, 1) == [110]
    clock[0] = 1005.0
    assert _read_registers(sim, 0, 1) == [100]


def test_illegal_function_returns_exception(sim_factory):
    sim = sim_factory(registers={40001: 1})
    with socket.create_connection(("127.0.0.1", sim.port), timeout=5) as sock:
        sock.sendall(_fc06_request(7, 0, 1))
        resp = _read_response(sock)
    assert resp[7] == 0x86  # 功能码 | 0x80
    assert resp[8] == 0x01  # Illegal Function


def test_out_of_range_address_returns_exception(sim_factory):
    sim = sim_factory(registers={40001: 1})
    with socket.create_connection(("127.0.0.1", sim.port), timeout=5) as sock:
        sock.sendall(_fc03_request(9, 100, 1))
        resp = _read_response(sock)
    assert resp[7] == 0x83
    assert resp[8] == 0x02  # Illegal Data Address


def test_build_ingest_payload_maps_registers_to_tag_addresses(sim_factory):
    sim = sim_factory(registers={40001: 1234, 40002: 5678})
    payload = sim.build_ingest_payload("GW-SIM-01")
    assert payload["gateway_code"] == "GW-SIM-01"
    by_addr = {p["tag_address"]: p["value"] for p in payload["points"]}
    assert by_addr == {"40001": 1234.0, "40002": 5678.0}

    payload = sim.build_ingest_payload("GW-SIM-01", mapping={40001: "CH4", 40002: "N2"})
    by_addr = {p["tag_address"]: p["value"] for p in payload["points"]}
    assert by_addr == {"CH4": 1234.0, "N2": 5678.0}


def test_simulator_to_ingest_to_measurements_chain(client, db_session, sim_factory):
    """仿真 → ingest → 入库链路：仿真器读数经网关 ingest 格式进库，不依赖真实设备。"""
    gw = client.post("/api/v1/gateways", json={"gateway_code": "GW-SIM-01", "name": "仿真网关"}).json()
    assert gw.get("gateway_code") == "GW-SIM-01", gw
    device = client.post("/api/v1/devices", json={"device_code": "Analyzer-SIM1", "name": "仿真分析仪"}).json()
    r = client.post(
        f"/api/v1/devices/{device['id']}/components",
        json={"component_name": "Methane", "gateway_code": "GW-SIM-01", "tag_address": "40001"},
    )
    assert r.status_code in (200, 201), r.text

    sim = sim_factory(registers={40001: 1234})
    # 仿真器实际读回自己的寄存器，再按 ingest 格式推给 AIMS
    assert _read_registers(sim, 0, 1) == [1234]
    payload = sim.build_ingest_payload("GW-SIM-01")

    resp = client.post("/api/v1/communication/ingest", json=payload,
                       headers={"X-Gateway-Key": gw["ingest_key"]})
    assert resp.status_code == 200, resp.text
    assert resp.json()["accepted"] == 1

    rows = db_session.query(Measurement).filter(
        Measurement.device_id == device["id"], Measurement.component_name == "Methane"
    ).all()
    assert len(rows) == 1
    assert float(rows[0].value) == 1234.0


def test_post_ingest_posts_json_to_http_stub(sim_factory):
    """post_ingest 对普通 HTTP 端点发出正确的 JSON（不依赖 AIMS 服务本身）。"""
    seen: dict = {}

    class Handler(BaseHTTPRequestHandler):
        def do_POST(self):
            seen["path"] = self.path
            seen["body"] = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
            seen["auth"] = self.headers.get("Authorization")
            seen["gwkey"] = self.headers.get("X-Gateway-Key")
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.end_headers()
            self.wfile.write(b'{"accepted": 2}')

        def log_message(self, *args):
            pass

    server = HTTPServer(("127.0.0.1", 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        from tools.modbus_simulator import post_ingest

        status, body = post_ingest(
            f"http://127.0.0.1:{server.server_address[1]}",
            {"gateway_code": "GW-SIM-01", "points": [{"tag_address": "40001", "value": 1.0}]},
            gateway_key="k",
        )
        assert status == 200
        assert json.loads(body)["accepted"] == 2
        assert seen["path"] == "/api/v1/communication/ingest"
        # 安全报告 H-03：post_ingest 改发 X-Gateway-Key，不再发 Bearer。
        assert seen["auth"] is None
        assert seen["gwkey"] == "k"
        assert seen["body"]["points"][0]["tag_address"] == "40001"
    finally:
        server.shutdown()
