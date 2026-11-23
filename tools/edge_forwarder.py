#!/usr/bin/env python3
"""AIMS 采集端“存储-转发”客户端（断线补传）。

放在网关 / 采集电脑上：采集程序把读数交给它，它先**落盘**到本地 SQLite 队列，再按时间顺序分批推给
AIMS 的 POST /communication/ingest。网络断了、服务重启了、AIMS 暂时 5xx，都不丢数据：
队列里的读数会一直保留，恢复后自动补传。纯标准库，没有第三方依赖。

可靠性约定（和服务端配套）
  * 服务端按 (点位, 时间) 去重，所以**重发是幂等的**：发出去但没收到响应的批次可以放心再发。
  * 始终**最老的先发**，服务端的尖峰/冻结判断和报警才按时间顺序看到数据。
  * 失败分三类：
      - 网络错误 / 5xx / 429  -> 数据留在队列，指数退避（带抖动，遵守 Retry-After），下次再发；
      - 401                    -> 重新登录一次再发（令牌过期）；登录本身失败则停下来报错，不丢数据；
      - 403 / 404 -> 配置或权限问题（账号被要求先改密码、没有权限、gateway_code 填错），**不是数据的错**：
                     停下来报错，数据原样留在队列，改好配置再发。绝不能因此把整个队列丢进死信；
      - 400 / 413 / 422 -> 这批里有“毒数据”：二分拆批，隔离出真正被拒的那几条放进死信表
        （dead_letter），其余照常发送——一条坏数据不能堵住后面成千上万条。
  * 队列有上限（默认 200 万行）：断网时间极长、磁盘要被撑满时丢**最老**的并计数，宁可丢旧的也别把采集机拖垮。

用法（Python 里）
    from edge_forwarder import Forwarder
    fwd = Forwarder("http://aims-server:8000", "gw_user", "gw_password", "GW-001", "queue.db")
    fwd.enqueue([{"tag_address": "40001", "value": 3.2, "time": "2026-11-16T08:00:00Z"}])
    fwd.flush()                      # 能发多少发多少；返回 {"sent":..,"remaining":..,"retry_after":..}

命令行
    python edge_forwarder.py --base-url http://aims:8000 --gateway GW-001 --user gw --password-env AIMS_PW \\
        --queue queue.db enqueue < points.jsonl       # 每行一个 JSON：{"tag_address":..,"value":..,"time":..}
    python edge_forwarder.py ... flush                # 发一轮
    python edge_forwarder.py ... run --interval 5     # 常驻：每 5 秒发一轮（Ctrl-C 退出）
    python edge_forwarder.py ... status               # 队列积压 / 最老读数 / 死信 / 被丢弃数
"""
from __future__ import annotations

import argparse
import json
import os
import random
import sqlite3
import sys
import threading
import time
import urllib.error
import urllib.request
from datetime import datetime, timezone
from typing import Iterable, Optional

__all__ = ["Forwarder", "AuthError"]


class AuthError(RuntimeError):
    """登录失败 / 被拒绝（账号密码错、被锁定、要求先改密码、没有权限、gateway_code 不存在…）。数据仍在队列里，不会丢。"""


class _Backoff(Exception):
    def __init__(self, delay: float, why: str):
        super().__init__(why)
        self.delay, self.why = delay, why


def _iso(t) -> str:
    """把 datetime / 秒级时间戳 / ISO 字符串统一成带时区的 ISO（UTC）。无时区的字符串按 UTC 理解。"""
    if t is None:
        return datetime.now(timezone.utc).isoformat()
    if isinstance(t, (int, float)):
        return datetime.fromtimestamp(float(t), tz=timezone.utc).isoformat()
    if isinstance(t, datetime):
        return (t if t.tzinfo else t.replace(tzinfo=timezone.utc)).astimezone(timezone.utc).isoformat()
    dt = datetime.fromisoformat(str(t).replace("Z", "+00:00"))
    return (dt if dt.tzinfo else dt.replace(tzinfo=timezone.utc)).astimezone(timezone.utc).isoformat()


class Forwarder:
    def __init__(
        self,
        base_url: str,
        username: str,
        password: str,
        gateway_code: str,
        queue_path: str = "edge_queue.db",
        *,
        gateway_key: Optional[str] = None,  # H-03 网关采集密钥；给了就走 X-Gateway-Key，不再登录
        batch_size: int = 1000,          # 服务端单次上限 5000；1000 一批在慢链路上更稳
        timeout: float = 15.0,
        base_delay: float = 2.0,
        max_delay: float = 300.0,
        max_queue_rows: int = 2_000_000,
    ):
        self.base_url = base_url.rstrip("/")
        self.username, self.password, self.gateway_code = username, password, gateway_code
        self.gateway_key = gateway_key
        self.batch_size = max(1, min(int(batch_size), 5000))
        self.timeout, self.base_delay, self.max_delay = timeout, base_delay, max_delay
        self.max_queue_rows = int(max_queue_rows)
        self._token: Optional[str] = None
        self._fails = 0
        self._lock = threading.Lock()
        self._db = sqlite3.connect(queue_path, check_same_thread=False, isolation_level=None)
        self._db.execute("PRAGMA journal_mode=WAL")
        self._db.execute("PRAGMA synchronous=FULL")      # 断电也不丢已入队的读数
        self._db.executescript(
            """
            CREATE TABLE IF NOT EXISTS q (
                id INTEGER PRIMARY KEY AUTOINCREMENT, ts TEXT NOT NULL, addr TEXT NOT NULL,
                value REAL NOT NULL, quality TEXT);
            CREATE INDEX IF NOT EXISTS q_ts ON q(ts, id);
            CREATE TABLE IF NOT EXISTS dead_letter (
                id INTEGER PRIMARY KEY AUTOINCREMENT, at TEXT NOT NULL, reason TEXT, point TEXT NOT NULL);
            CREATE TABLE IF NOT EXISTS meta (k TEXT PRIMARY KEY, v INTEGER NOT NULL);
            """
        )

    # ------------------------------------------------------------------ 入队
    def enqueue(self, points: Iterable[dict]) -> int:
        """把读数写进本地队列（落盘后才返回）。point: {tag_address, value, time?, quality?}。"""
        rows = []
        for p in points:
            rows.append((_iso(p.get("time")), str(p["tag_address"]), float(p["value"]), p.get("quality")))
        if not rows:
            return 0
        with self._lock:
            self._db.execute("BEGIN")
            self._db.executemany("INSERT INTO q(ts, addr, value, quality) VALUES (?,?,?,?)", rows)
            self._enforce_cap()
            self._db.execute("COMMIT")
        return len(rows)

    def _enforce_cap(self) -> None:
        n = self._db.execute("SELECT COUNT(*) FROM q").fetchone()[0]
        over = n - self.max_queue_rows
        if over > 0:     # 丢最老的，保住采集机的磁盘
            self._db.execute(
                "DELETE FROM q WHERE id IN (SELECT id FROM q ORDER BY ts, id LIMIT ?)", (over,))
            self._db.execute(
                "INSERT INTO meta(k,v) VALUES('dropped',?) ON CONFLICT(k) DO UPDATE SET v=v+excluded.v", (over,))

    # ------------------------------------------------------------------ 状态
    def status(self) -> dict:
        with self._lock:
            n, oldest = self._db.execute("SELECT COUNT(*), MIN(ts) FROM q").fetchone()
            dead = self._db.execute("SELECT COUNT(*) FROM dead_letter").fetchone()[0]
            dropped = self._db.execute("SELECT v FROM meta WHERE k='dropped'").fetchone()
        lag = None
        if oldest:
            lag = max(0, int((datetime.now(timezone.utc) - datetime.fromisoformat(oldest)).total_seconds()))
        return {"queued": n, "oldest": oldest, "backlog_seconds": lag, "dead_letter": dead,
                "dropped": dropped[0] if dropped else 0}

    # ------------------------------------------------------------------ HTTP
    def _request(self, method: str, path: str, body: Optional[dict], auth: bool = True):
        data = json.dumps(body).encode() if body is not None else None
        req = urllib.request.Request(self.base_url + path, data=data, method=method)
        req.add_header("Content-Type", "application/json")
        if auth and self.gateway_key:
            req.add_header("X-Gateway-Key", self.gateway_key)  # H-03：ingest 只认网关密钥
        elif auth and self._token:
            req.add_header("Authorization", "Bearer " + self._token)
        try:
            with urllib.request.urlopen(req, timeout=self.timeout) as resp:
                return resp.status, dict(resp.headers), resp.read().decode("utf-8", "replace")
        except urllib.error.HTTPError as e:                       # 4xx / 5xx 也是正常的 HTTP 响应
            return e.code, dict(e.headers or {}), e.read().decode("utf-8", "replace")
        except (urllib.error.URLError, OSError, TimeoutError) as e:   # 断网 / 拒绝连接 / 超时
            raise _Backoff(self._next_delay(), f"network: {e}") from e

    def _next_delay(self, retry_after: Optional[float] = None) -> float:
        self._fails += 1
        d = min(self.max_delay, self.base_delay * (2 ** (self._fails - 1)))
        d *= random.uniform(0.8, 1.2)                             # 抖动：避免一群网关同时重连把服务压垮
        return max(d, retry_after or 0.0)

    def _login(self) -> None:
        status, _, text = self._request(
            "POST", "/api/v1/auth/login", {"username": self.username, "password": self.password}, auth=False)
        if status == 200:
            self._token = json.loads(text)["access_token"]
            return
        if status in (429, 500, 502, 503, 504):
            raise _Backoff(self._next_delay(), f"login temporarily unavailable ({status})")
        raise AuthError(f"login failed ({status}): {text[:200]}")

    # ------------------------------------------------------------------ 发送
    def _post_batch(self, rows: list) -> int:
        """发一批。成功返回 200 并删除这些行；返回其它状态码交给调用方分类。"""
        body = {
            "gateway_code": self.gateway_code,
            "points": [
                {"tag_address": r[2], "value": r[3], "time": r[1], **({"quality": r[4]} if r[4] else {})}
                for r in rows
            ],
        }
        if self.gateway_key:
            status, headers, text = self._request("POST", "/api/v1/communication/ingest", body)
            if status == 401:                                     # 密钥不对/被轮换：重登也没用，停下来
                raise AuthError("gateway key rejected (401) — check/rotate the gateway ingest key, data kept")
        else:
            if self._token is None:
                self._login()
            status, headers, text = self._request("POST", "/api/v1/communication/ingest", body)
            if status == 401:                                     # 令牌过期：重登一次再发
                self._token = None
                self._login()
                status, headers, text = self._request("POST", "/api/v1/communication/ingest", body)
        if status == 200:
            self._fails = 0
            return 200
        if status in (403, 404):       # 权限/配置问题，不是数据问题：停下来，数据留在队列
            detail = text[:200]
            raise AuthError(f"server refused the request ({status}) — fix the account/gateway_code, data kept: {detail}")
        if status == 429 or status >= 500 or status == 401:
            ra = None
            try:
                ra = float(headers.get("Retry-After") or headers.get("retry-after") or 0) or None
            except ValueError:
                pass
            if status == 401:
                raise AuthError("server keeps answering 401 after re-login")
            raise _Backoff(self._next_delay(ra), f"server answered {status}")
        self._last_reject = (status, text[:300])
        return status

    def _delete(self, ids: list[int]) -> None:
        with self._lock:
            self._db.execute("BEGIN")
            self._db.executemany("DELETE FROM q WHERE id=?", [(i,) for i in ids])
            self._db.execute("COMMIT")

    def _dead_letter(self, row: tuple, reason: str) -> None:
        with self._lock:
            self._db.execute("BEGIN")
            self._db.execute(
                "INSERT INTO dead_letter(at, reason, point) VALUES (?,?,?)",
                (datetime.now(timezone.utc).isoformat(), reason,
                 json.dumps({"tag_address": row[2], "value": row[3], "time": row[1], "quality": row[4]})))
            self._db.execute("DELETE FROM q WHERE id=?", (row[0],))
            self._db.execute("COMMIT")

    def _send(self, rows: list, result: dict) -> None:
        status = self._post_batch(rows)
        if status == 200:
            self._delete([r[0] for r in rows])
            result["sent"] += len(rows)
            result["batches"] += 1
            return
        # 被服务端以 4xx 拒收：这批里有毒数据。单条就隔离，多条就二分，别让一条坏数据堵住整个队列
        if len(rows) == 1:
            self._dead_letter(rows[0], f"HTTP {status}: {self._last_reject[1]}")
            result["dead"] += 1
            return
        mid = len(rows) // 2
        self._send(rows[:mid], result)
        self._send(rows[mid:], result)

    def flush(self, max_batches: Optional[int] = None) -> dict:
        """能发多少发多少（最老的先发）。不阻塞等待重试：遇到需要退避的错误就带着 retry_after 返回。"""
        result = {"sent": 0, "batches": 0, "dead": 0, "remaining": 0, "retry_after": None, "error": None}
        try:
            while max_batches is None or result["batches"] < max_batches:
                with self._lock:
                    rows = self._db.execute(
                        "SELECT id, ts, addr, value, quality FROM q ORDER BY ts, id LIMIT ?", (self.batch_size,)
                    ).fetchall()
                if not rows:
                    break
                self._send(rows, result)
        except _Backoff as b:
            result["retry_after"], result["error"] = round(b.delay, 2), b.why
        except AuthError as e:
            result["error"] = f"auth: {e}"
            result["retry_after"] = self.max_delay
        result["remaining"] = self.status()["queued"]
        return result

    def run(self, interval: float = 5.0, stop: Optional[threading.Event] = None) -> None:
        """常驻循环：每轮 flush，失败就按 retry_after 退避。"""
        stop = stop or threading.Event()
        while not stop.is_set():
            r = self.flush()
            if r["error"]:
                print(f"[edge_forwarder] {r['error']} — {r['remaining']} queued, retry in {r['retry_after']}s",
                      file=sys.stderr)
            stop.wait(r["retry_after"] or interval)

    def close(self) -> None:
        self._db.close()


def _main(argv=None) -> int:
    ap = argparse.ArgumentParser(description="AIMS edge store-and-forward client")
    ap.add_argument("--base-url", required=True)
    ap.add_argument("--gateway", required=True, help="gateway_code")
    ap.add_argument("--user", default="", help="登录用户名（给了网关密钥时可不填）")
    ap.add_argument("--password-env", default="AIMS_PASSWORD", help="存放密码的环境变量名（不要把密码写在命令行里）")
    ap.add_argument("--gateway-key-env", default="AIMS_GATEWAY_KEY",
                    help="存放网关采集密钥的环境变量名（H-03；设置了就走 X-Gateway-Key，不再登录）")
    ap.add_argument("--queue", default="edge_queue.db")
    ap.add_argument("--batch-size", type=int, default=1000)
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("enqueue", help="从标准输入读 JSON Lines 入队")
    sub.add_parser("flush")
    sub.add_parser("status")
    r = sub.add_parser("run")
    r.add_argument("--interval", type=float, default=5.0)
    args = ap.parse_args(argv)
    gw_key = os.environ.get(args.gateway_key_env) or None
    pw = os.environ.get(args.password_env)
    if pw is None and not gw_key:
        ap.error(f"环境变量 {args.password_env} 未设置（或设置 {args.gateway_key_env} 走网关密钥）")
    if not gw_key and not args.user:
        ap.error("未设置网关密钥时必须给 --user 登录")
    f = Forwarder(args.base_url, args.user, pw or "", args.gateway, args.queue,
                  batch_size=args.batch_size, gateway_key=gw_key)
    if args.cmd == "enqueue":
        n = f.enqueue(json.loads(line) for line in sys.stdin if line.strip())
        print(json.dumps({"enqueued": n}))
    elif args.cmd == "flush":
        print(json.dumps(f.flush(), ensure_ascii=False))
    elif args.cmd == "status":
        print(json.dumps(f.status(), ensure_ascii=False))
    elif args.cmd == "run":
        try:
            f.run(args.interval)
        except KeyboardInterrupt:
            pass
    f.close()
    return 0


if __name__ == "__main__":
    sys.exit(_main())
