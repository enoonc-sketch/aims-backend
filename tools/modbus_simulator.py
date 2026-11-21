"""Modbus TCP 协议仿真器（1.0.13 P3 交付验证用）。

只做最小范围，不引新依赖（不用 pymodbus 等，只用 Python 标准库 socket）：
- 启动一个 Modbus TCP 服务，响应功能码 03（读保持寄存器）；
- 寄存器值可配（--registers 或 --registers-file），可随时间漂移（--drift）；
- --ingest 模式：把仿真读数以网关 ingest 格式 POST 到本地 AIMS
  /communication/ingest（唯一真正的采集入口），用于“仿真 → ingest → 入库”
  链路验证，不依赖真实设备。

用法示例：
  # 只跑仿真服务（40001=100、40002=250，每 5 秒在 127.0.0.1:5020 上可读）
  python tools/modbus_simulator.py --port 5020 --registers 40001=100,40002=250

  # 40001 带漂移：基值 100、振幅 10、周期 60 秒
  python tools/modbus_simulator.py --port 5020 --registers 40001=100 --drift 40001:10:60

  # 仿真 + 每 10 秒向本地 AIMS 推一次数（须先在 AIMS 里建好同名网关与 TAG，
  # TAG 的 tag_address 与 --map 的值一致，默认 tag_address 就是寄存器号）
  python tools/modbus_simulator.py --port 5020 --registers 40001=100 \\
      --ingest --base-url http://127.0.0.1:8000 --gateway GW-SIM-01 \\
      --username admin --password admin123

  # 只推一次就退出（冒烟用，不起服务）
  python tools/modbus_simulator.py --ingest --once --registers 40001=100 \\
      --base-url http://127.0.0.1:8000 --gateway GW-SIM-01 --gateway-key <KEY>

寄存器编号用 Modbus 习惯写法：40001 对应协议地址 0，40002 对应 1，依此类推。
"""
from __future__ import annotations

import argparse
import json
import math
import os
import socket
import sys
import threading
import time
import urllib.error
import urllib.request
from datetime import datetime, timezone


def _urlopen_no_proxy_for_local(req, timeout):
    """本机地址（127.0.0.1 / localhost / ::1）不走系统代理；其他地址照常（补丁 1.0.14-p1）。"""
    from urllib.parse import urlparse

    url = req.full_url if hasattr(req, "full_url") else str(req)
    host = (urlparse(url).hostname or "").lower()
    if host in ("127.0.0.1", "localhost", "::1"):
        return urllib.request.build_opener(urllib.request.ProxyHandler({})).open(req, timeout=timeout)
    return urllib.request.urlopen(req, timeout=timeout)  # noqa: S310

# --------------------------------------------------------------------------- #
# 寄存器配置解析
# --------------------------------------------------------------------------- #
# 保持寄存器编号习惯：40001..465536（协议地址 0..65535）
DISPLAY_BASE = 40001
MAX_PROTOCOL_ADDRESS = 65535


def display_to_protocol(display_addr: int) -> int:
    return display_addr - DISPLAY_BASE


def protocol_to_display(protocol_addr: int) -> int:
    return protocol_addr + DISPLAY_BASE


def parse_registers_spec(spec: str) -> dict[int, int]:
    """\"40001=100,40002=250\" -> {40001: 100, 40002: 250}（值限 0..65535）。"""
    out: dict[int, int] = {}
    for part in (spec or "").split(","):
        part = part.strip()
        if not part:
            continue
        addr_s, _, value_s = part.partition("=")
        addr, value = int(addr_s), int(value_s)
        if not DISPLAY_BASE <= addr <= DISPLAY_BASE + MAX_PROTOCOL_ADDRESS:
            raise ValueError(f"寄存器地址超出范围：{addr}（应为 {DISPLAY_BASE}..{DISPLAY_BASE + MAX_PROTOCOL_ADDRESS}）")
        if not 0 <= value <= 0xFFFF:
            raise ValueError(f"寄存器值超出范围：{value}（应为 0..65535）")
        out[addr] = value
    return out


def parse_drift_spec(spec: str) -> dict[int, dict]:
    """\"40001:10:60\" -> {40001: {\"amplitude\": 10, \"period\": 60}}（振幅，周期秒）。"""
    out: dict[int, dict] = {}
    for part in (spec or "").split(","):
        part = part.strip()
        if not part:
            continue
        addr_s, _, rest = part.partition(":")
        amp_s, _, period_s = rest.partition(":")
        addr, amplitude, period = int(addr_s), float(amp_s), float(period_s)
        if period <= 0:
            raise ValueError(f"漂移周期必须 > 0：{part}")
        out[addr] = {"amplitude": amplitude, "period": period}
    return out


def parse_mapping_spec(spec: str) -> dict[int, str]:
    """\"40001=CH4,40002=N2\" -> {40001: \"CH4\", 40002: \"N2\"}（寄存器 -> ingest tag_address）。"""
    out: dict[int, str] = {}
    for part in (spec or "").split(","):
        part = part.strip()
        if not part:
            continue
        addr_s, _, tag = part.partition("=")
        out[int(addr_s)] = tag.strip()
    return out


def _log(msg: str) -> None:
    print(f"[{datetime.now(timezone.utc).isoformat()}] {msg}", flush=True)


# --------------------------------------------------------------------------- #
# Modbus TCP 服务（FC03 读保持寄存器）
# --------------------------------------------------------------------------- #
class ModbusSimulator:
    """最小 Modbus TCP 服务端：只响应 FC03，其他功能码回异常 0x01。"""

    def __init__(
        self,
        host: str = "127.0.0.1",
        port: int = 0,
        registers: dict[int, int] | None = None,
        drift: dict[int, dict] | None = None,
        clock=None,
    ):
        self.host = host
        self.port = port
        self.registers = dict(registers or {40001: 0})
        self.drift = dict(drift or {})
        self.clock = clock or time.time
        self._t0 = self.clock()
        self._server: socket.socket | None = None
        self._thread: threading.Thread | None = None
        self._stop = threading.Event()

    # -- 读数（含漂移）------------------------------------------------------ #
    def current_values(self) -> dict[int, int]:
        """当前各寄存器值（显示地址 -> 值）。漂移：基值 + 振幅*sin(2πt/周期)，钳在 0..65535。"""
        now = self.clock()
        out: dict[int, int] = {}
        for addr, base in self.registers.items():
            value = float(base)
            spec = self.drift.get(addr)
            if spec:
                value += spec["amplitude"] * math.sin(2 * math.pi * (now - self._t0) / spec["period"])
            out[addr] = max(0, min(0xFFFF, int(round(value))))
        return out

    def build_ingest_payload(
        self, gateway_code: str, mapping: dict[int, str] | None = None
    ) -> dict:
        """仿真读数 -> 网关 ingest 格式（见 app/schemas/communication.py GatewayIngestIn）。
        默认 tag_address 就是寄存器号（如 "40001"）；--map 可改成 TAG 上配的地址。"""
        points = [
            {"tag_address": (mapping or {}).get(addr, str(addr)), "value": float(value)}
            for addr, value in sorted(self.current_values().items())
        ]
        return {"gateway_code": gateway_code, "points": points}

    # -- 服务 ---------------------------------------------------------------- #
    def start(self) -> None:
        self._server = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self._server.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self._server.bind((self.host, self.port))
        self._server.listen(8)
        self._server.settimeout(0.5)
        self.port = self._server.getsockname()[1]
        self._stop.clear()
        self._thread = threading.Thread(target=self._accept_loop, daemon=True)
        self._thread.start()
        _log(f"Modbus 仿真器监听 {self.host}:{self.port}，寄存器：{self.current_values()}")

    def stop(self) -> None:
        self._stop.set()
        if self._server is not None:
            try:
                self._server.close()
            except OSError:
                pass
            self._server = None
        if self._thread is not None:
            self._thread.join(timeout=2)
            self._thread = None

    def _accept_loop(self) -> None:
        while not self._stop.is_set():
            try:
                conn, peer = self._server.accept()
            except socket.timeout:
                continue
            except OSError:
                return
            threading.Thread(target=self._handle_client, args=(conn, peer), daemon=True).start()

    def _handle_client(self, conn: socket.socket, peer) -> None:
        with conn:
            conn.settimeout(10)
            while not self._stop.is_set():
                try:
                    header = self._recv_exact(conn, 7)
                except (ConnectionError, socket.timeout):
                    return
                if header is None:
                    return
                tid, proto, length, unit = header[0:2], header[2:4], int.from_bytes(header[4:6], "big"), header[6]
                if proto != b"\x00\x00" or length < 2:
                    return
                pdu = self._recv_exact(conn, length - 1)
                if pdu is None:
                    return
                try:
                    resp_pdu = self._handle_pdu(pdu)
                except Exception:  # noqa: BLE001 - 仿真器自己不能崩
                    resp_pdu = bytes([pdu[0] | 0x80, 0x04]) if pdu else bytes([0x83, 0x04])
                resp = tid + b"\x00\x00" + (len(resp_pdu) + 1).to_bytes(2, "big") + bytes([unit]) + resp_pdu
                try:
                    conn.sendall(resp)
                except (ConnectionError, socket.timeout):
                    return

    @staticmethod
    def _recv_exact(conn: socket.socket, n: int) -> bytes | None:
        buf = b""
        while len(buf) < n:
            chunk = conn.recv(n - len(buf))
            if not chunk:
                return None
            buf += chunk
        return buf

    def _handle_pdu(self, pdu: bytes) -> bytes:
        """返回响应 PDU。异常：功能码 | 0x80 + 异常码（01 非法功能 / 02 非法地址 / 03 非法值）。"""
        if not pdu:
            return bytes([0x83, 0x04])
        func = pdu[0]
        if func != 0x03:
            return bytes([func | 0x80, 0x01])  # 只支持 FC03
        if len(pdu) != 5:
            return bytes([0x83, 0x03])
        start, qty = int.from_bytes(pdu[1:3], "big"), int.from_bytes(pdu[3:5], "big")
        if not 1 <= qty <= 125:
            return bytes([0x83, 0x03])
        values = self.current_values()
        requested = [protocol_to_display(start + i) for i in range(qty)]
        if any(addr not in values for addr in requested):
            return bytes([0x83, 0x02])
        body = b"".join(values[addr].to_bytes(2, "big") for addr in requested)
        return bytes([0x03, len(body)]) + body


# --------------------------------------------------------------------------- #
# AIMS ingest（urllib，只用标准库）
# --------------------------------------------------------------------------- #
def _post_json(url: str, payload: dict, headers: dict | None = None, timeout: float = 10) -> tuple[int, str]:
    req = urllib.request.Request(
        url,
        data=json.dumps(payload).encode("utf-8"),
        headers={"Content-Type": "application/json", **(headers or {})},
        method="POST",
    )
    try:
        with _urlopen_no_proxy_for_local(req, timeout) as resp:
            return resp.status, resp.read().decode("utf-8", "replace")
    except urllib.error.HTTPError as exc:
        return exc.code, exc.read().decode("utf-8", "replace")


def login(base_url: str, username: str, password: str, timeout: float = 10) -> str:
    """POST /api/v1/auth/login 换 access_token（与 tools/e2e_smoke.py 同一接口）。"""
    status, body = _post_json(
        base_url.rstrip("/") + "/api/v1/auth/login",
        {"username": username, "password": password},
        timeout=timeout,
    )
    if status != 200:
        raise RuntimeError(f"登录失败（HTTP {status}）：{body[:200]}")
    token = json.loads(body).get("access_token")
    if not token:
        raise RuntimeError(f"登录响应里没有 access_token：{body[:200]}")
    return token


def post_ingest(base_url: str, payload: dict, gateway_key: str | None = None, timeout: float = 10) -> tuple[int, str]:
    """把 ingest 载荷 POST 到 {base_url}/api/v1/communication/ingest，返回 (HTTP 状态, 响应体)。

    安全报告 H-03：ingest 只认每网关的采集密钥（X-Gateway-Key），不再认用户
    Bearer 令牌；gateway_key 是建网关 / 轮换时一次性返回的那个。
    """
    headers = {"X-Gateway-Key": gateway_key} if gateway_key else None
    return _post_json(base_url.rstrip("/") + "/api/v1/communication/ingest", payload,
                      headers=headers, timeout=timeout)


def ingest_once(
    sim: ModbusSimulator, base_url: str, gateway_key: str | None, gateway_code: str,
    mapping: dict[int, str] | None = None,
) -> tuple[int, str]:
    payload = sim.build_ingest_payload(gateway_code, mapping)
    status, body = post_ingest(base_url, payload, gateway_key=gateway_key)
    _log(f"ingest -> {base_url}：{payload} => HTTP {status} {body[:200]}")
    return status, body


# --------------------------------------------------------------------------- #
# CLI
# --------------------------------------------------------------------------- #
def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Modbus TCP 仿真器（1.0.13 P3）：读保持寄存器 + 可选 ingest 推送")
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=5020, help="仿真服务端口（--once 时不起服务，可不填）")
    parser.add_argument("--registers", default="40001=100", help="如 40001=100,40002=250")
    parser.add_argument("--registers-file", help="JSON 文件：{\"40001\": 100}（优先于 --registers）")
    parser.add_argument("--drift", default="", help="如 40001:10:60（振幅 10、周期 60 秒）")
    parser.add_argument("--ingest", action="store_true", help="把仿真读数推给 AIMS /communication/ingest")
    parser.add_argument("--once", action="store_true", help="只推一次就退出（不起仿真服务）")
    parser.add_argument("--interval", type=float, default=10, help="ingest 间隔秒（默认 10）")
    parser.add_argument("--duration", type=float, default=0, help="运行秒数（默认 0 = 直到 Ctrl-C）")
    parser.add_argument("--base-url", default="http://127.0.0.1:8000", help="AIMS 地址")
    parser.add_argument("--gateway", default="GW-SIM-01", help="网关代码（须与 AIMS 里建好的网关一致）")
    parser.add_argument("--map", default="", help="寄存器 -> tag_address，如 40001=CH4,40002=N2（默认与寄存器号相同）")
    # 安全报告 H-03：ingest 只认网关采集密钥；用户账号密码登录已不再用于推数据。
    parser.add_argument("--gateway-key", default="", help="网关采集密钥（优先于 --gateway-key-env）")
    parser.add_argument("--gateway-key-env", default="AIMS_GATEWAY_KEY", help="存放网关采集密钥的环境变量名")
    args = parser.parse_args(argv)

    try:
        if args.registers_file:
            registers = {int(k): int(v) for k, v in json.loads(open(args.registers_file, encoding="utf-8").read()).items()}
        else:
            registers = parse_registers_spec(args.registers)
        drift = parse_drift_spec(args.drift)
        mapping = parse_mapping_spec(args.map) or None
    except (ValueError, OSError, json.JSONDecodeError) as exc:
        print(f"参数错误：{exc}", file=sys.stderr)
        return 2

    sim = ModbusSimulator(host=args.host, port=args.port, registers=registers, drift=drift)

    gateway_key = args.gateway_key or os.environ.get(args.gateway_key_env) or None
    if args.ingest and not gateway_key:
        print("提示：--ingest 推数据需要网关采集密钥（--gateway-key 或环境变量 "
              f"{args.gateway_key_env}）；建网关 / 轮换时一次性返回", file=sys.stderr)
        return 2

    if args.once:
        if not args.ingest:
            print("提示：--once 不带 --ingest 时无事可做；请加 --ingest", file=sys.stderr)
            return 2
        status, _ = ingest_once(sim, args.base_url, gateway_key, args.gateway, mapping)
        return 0 if status == 200 else 1

    sim.start()
    try:
        started = time.time()
        while True:
            if args.ingest:
                ingest_once(sim, args.base_url, gateway_key, args.gateway, mapping)
                if args.duration and time.time() - started >= args.duration:
                    break
                time.sleep(args.interval)
            else:
                if args.duration and time.time() - started >= args.duration:
                    break
                time.sleep(0.5)
    except KeyboardInterrupt:
        _log("收到 Ctrl-C，退出")
    finally:
        sim.stop()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
