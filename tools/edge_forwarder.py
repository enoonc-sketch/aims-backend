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
      - 401                    -> 网关密钥错 / 被轮换掉了：停下来报错，不丢数据；去服务端轮换出新密钥再发；
      - 403 / 404 -> 配置问题（gateway_code 填错），**不是数据的错**：
                     停下来报错，数据原样留在队列，改好配置再发。绝不能因此把整个队列丢进死信；
      - 400 / 413 / 422 -> 这批里有“毒数据”：二分拆批，隔离出真正被拒的那几条放进死信表
        （dead_letter），其余照常发送——一条坏数据不能堵住后面成千上万条。
  * 队列有上限（默认 200 万行）：断网时间极长、磁盘要被撑满时丢**最老**的并计数，宁可丢旧的也别把采集机拖垮。

用法（Python 里）
    from edge_forwarder import Forwarder
    # 安全报告 H-03：鉴权改用每网关的采集密钥（建网关 / 轮换时一次性返回的那个），
    # 不再用用户账号密码登录。密钥经 X-Gateway-Key 请求头发送。
    fwd = Forwarder("https://aims-server:8000", "gw_key_...", "GW-001", "queue.db")
    fwd.enqueue([{"tag_address": "40001", "value": 3.2, "time": "2026-11-16T08:00:00Z"}])
    fwd.flush()                      # 能发多少发多少；返回 {"sent":..,"remaining":..,"retry_after":..}

    # 安全报告 M-14：base-url 必须是 https；只有回环地址（127.0.0.1 / ::1 / localhost）
    # 可以在显式传 allow_insecure_localhost=True（命令行 --allow-insecure-localhost）
    # 时走 http——密钥走明文 http 发给非本机就是泄露。

命令行
    python edge_forwarder.py --base-url https://aims:8000 --gateway GW-001 --gateway-key-env AIMS_GATEWAY_KEY \\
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
import urllib.parse
import urllib.request
from datetime import datetime, timedelta, timezone
from typing import Iterable, Optional


def _urlopen_no_proxy_for_local(req, timeout):
    """本机地址（127.0.0.1 / localhost / ::1）不走系统代理；其他地址照常（补丁 1.0.14-p1）。"""
    from urllib.parse import urlparse

    url = req.full_url if hasattr(req, "full_url") else str(req)
    host = (urlparse(url).hostname or "").lower()
    if host in ("127.0.0.1", "localhost", "::1"):
        return urllib.request.build_opener(urllib.request.ProxyHandler({})).open(req, timeout=timeout)
    return urllib.request.urlopen(req, timeout=timeout)  # noqa: S310

__all__ = ["Forwarder", "AuthError"]


class AuthError(RuntimeError):
    """鉴权失败 / 被拒绝（网关密钥错或已被轮换、gateway_code 不存在…）。数据仍在队列里，不会丢。"""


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
        gateway_key: str,
        gateway_code: str,
        queue_path: str = "edge_queue.db",
        *,
        batch_size: int = 1000,          # 服务端单次上限 5000；1000 一批在慢链路上更稳
        timeout: float = 15.0,
        base_delay: float = 2.0,
        max_delay: float = 300.0,
        max_queue_rows: int = 2_000_000,
        allow_insecure_localhost: bool = False,
    ):
        # 安全报告 M-14：密钥只走 https。回环地址例外，但必须显式 opt-in，
        # 否则一个 http://内网地址 的误配会把网关密钥明文发出去。
        parsed = urllib.parse.urlparse(base_url)
        if parsed.scheme not in ("http", "https"):
            raise ValueError(f"base_url 必须是 http(s):// 开头：{base_url!r}")
        if parsed.scheme == "http":
            host = (parsed.hostname or "").lower()
            if host not in ("127.0.0.1", "::1", "localhost") or not allow_insecure_localhost:
                raise ValueError(
                    "base_url 用 http 时只允许回环地址且须显式 allow_insecure_localhost=True；"
                    "其它地址请用 https（网关密钥不能走明文）")
        if not gateway_key:
            raise ValueError("gateway_key 不能为空：建网关 / 轮换时一次性返回的采集密钥")
        self.base_url = base_url.rstrip("/")
        self.gateway_key, self.gateway_code = gateway_key, gateway_code
        self.batch_size = max(1, min(int(batch_size), 5000))
        self.timeout, self.base_delay, self.max_delay = timeout, base_delay, max_delay
        self.max_queue_rows = int(max_queue_rows)
        self._fails = 0
        self._lock = threading.Lock()
        self._db = sqlite3.connect(queue_path, check_same_thread=False, isolation_level=None)
        # 安全报告 M-14：队列文件只允许属主读写（里面是待发送的读数；WAL 模式
        # 还会产生 -wal / -shm，同样收紧；Windows 下 chmod 只是 best-effort）。
        for _f in (queue_path, queue_path + "-wal", queue_path + "-shm"):
            try:
                os.chmod(_f, 0o600)
            except OSError:
                pass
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
        if auth:
            # 安全报告 H-03：每网关采集密钥，不再用用户 Bearer 令牌。
            req.add_header("X-Gateway-Key", self.gateway_key)
        try:
            with _urlopen_no_proxy_for_local(req, self.timeout) as resp:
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

    # ------------------------------------------------------------------ 发送
    def _post_batch(self, rows: list) -> int:
        """发一批。成功返回 200 并删除这些行；返回其它状态码交给调用方分类。"""
        # 1.0.14 修复：补传要显式打 backfill=true。旧代码只发 {gateway_code, points}，
        # 服务端只能靠"最新点位比现在早 15 分钟以上"猜——断线刚恢复、补传批次的最新点
        # 已接近现在时会被当成实时数据：旧数据能把设备置在线、能关通讯中断报警。
        # 与服务端同口径（INGEST_LIVE_WINDOW_MINUTES=15 分钟）：批内最新点位早于
        # 15 分钟前即为补传；其余情况不发该字段，沿用服务端自动判定。
        backfill = False
        try:
            newest = max(
                datetime.fromisoformat(str(r[1]).replace("Z", "+00:00")) for r in rows
            )
            if newest.tzinfo is None:
                newest = newest.replace(tzinfo=timezone.utc)
            backfill = newest < datetime.now(timezone.utc) - timedelta(minutes=15)
        except Exception:
            backfill = False
        body = {
            "gateway_code": self.gateway_code,
            **({"backfill": True} if backfill else {}),
            "points": [
                {"tag_address": r[2], "value": r[3], "time": r[1], **({"quality": r[4]} if r[4] else {})}
                for r in rows
            ],
        }
        status, headers, text = self._request("POST", "/api/v1/communication/ingest", body)
        if status == 200:
            self._fails = 0
            return 200
        if status == 401:       # 网关密钥错 / 已被轮换：重发也没用，停下来等人工换密钥；数据留在队列
            raise AuthError("server rejected the gateway key (401) — rotate a new key, data kept")
        if status in (403, 404):       # 配置问题，不是数据问题：停下来，数据留在队列
            detail = text[:200]
            raise AuthError(f"server refused the request ({status}) — fix the gateway_code, data kept: {detail}")
        if status == 429 or status >= 500:
            ra = None
            try:
                ra = float(headers.get("Retry-After") or headers.get("retry-after") or 0) or None
            except ValueError:
                pass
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
        # 1.0.14 修复：max_batches 按"尝试的批次数"算。旧代码只在 HTTP 200 时
        # 加 result["batches"]，死信隔离的批不算——队列里全是毒数据时 flush
        # 会一直二分、把整个队列清空，max_batches 形同虚设。
        attempts = 0
        try:
            while max_batches is None or attempts < max_batches:
                with self._lock:
                    rows = self._db.execute(
                        "SELECT id, ts, addr, value, quality FROM q ORDER BY ts, id LIMIT ?", (self.batch_size,)
                    ).fetchall()
                if not rows:
                    break
                attempts += 1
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
    ap.add_argument("--gateway-key-env", default="AIMS_GATEWAY_KEY",
                    help="存放网关采集密钥的环境变量名（不要把密钥写在命令行里）")
    ap.add_argument("--allow-insecure-localhost", action="store_true",
                    help="仅回环 http 允许：对非本机地址无效，密钥仍须走 https")
    ap.add_argument("--queue", default="edge_queue.db")
    ap.add_argument("--batch-size", type=int, default=1000)
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("enqueue", help="从标准输入读 JSON Lines 入队")
    sub.add_parser("flush")
    sub.add_parser("status")
    r = sub.add_parser("run")
    r.add_argument("--interval", type=float, default=5.0)
    args = ap.parse_args(argv)
    key = os.environ.get(args.gateway_key_env)
    if key is None:
        ap.error(f"环境变量 {args.gateway_key_env} 未设置（建网关 / 轮换时一次性返回的采集密钥）")
    f = Forwarder(args.base_url, key, args.gateway, args.queue, batch_size=args.batch_size,
                  allow_insecure_localhost=args.allow_insecure_localhost)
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
