#!/usr/bin/env python
"""AIMS 全功能测试模式（补丁 1.0.14-p1 新增）

对一个**正在运行**的 AIMS 实例做全接口测试，覆盖三类：
  connectivity : 从 /openapi.json 自动发现全部接口，登录后逐个调用 GET 接口，
                 检查不出现 5xx，并记录耗时
  security     : 不带令牌 / 伪造令牌 / alg=none 令牌访问所有受保护接口必须 401/403；
                 普通用户访问超管接口必须 403；常见注入载荷不得引发 5xx；安全响应头检查
  stability    : 对 GET 接口做并发压测 + 重复请求，统计错误率与 P50/P95/P99
  all          : 依次执行以上全部（默认）

只发 GET 请求和故意被拒的请求，不会修改业务数据（--include-writes 才会测写接口的鉴权，
即使那样也只用无效令牌，预期全部被拒，不落库）。

用法：
  python tools/full_function_test.py --base https://127.0.0.1:8000 \
      --user admin --password '***' [--normal-user u --normal-password p] \
      [--mode all|connectivity|security|stability] [--concurrency 20 --rounds 5] \
      [--insecure] [--report report.json]
需要服务端开启 /openapi.json（开发环境默认开启；生产用 DOCS_ENABLED=true 临时打开，
或用 --spec 指定离线导出的 openapi.json）。
"""
from __future__ import annotations

import argparse
import base64
import json
import re
import statistics
import sys
import time
from concurrent.futures import ThreadPoolExecutor

import httpx

API = "/api/v1"
PUBLIC = {f"{API}/auth/login", f"{API}/auth/refresh", f"{API}/auth/ui-state",
          f"{API}/communication/ingest"}
INJECTIONS = ["' OR '1'='1", "1;DROP TABLE users--", "<script>alert(1)</script>",
              "../../../../etc/passwd", "${jndi:ldap://x}", "%00", "A" * 5000]
REQ_HEADERS = ["x-content-type-options", "x-frame-options", "content-security-policy"]


class Runner:
    def __init__(self, a):
        self.a = a
        self.c = httpx.Client(base_url=a.base, verify=not a.insecure, timeout=a.timeout)
        self.results: list[dict] = []
        self.token = None
        self.normal_token = None
        self.spec = None

    # ------------------------------------------------------------ helpers
    def rec(self, cat, name, ok, detail=""):
        self.results.append({"category": cat, "name": name, "ok": bool(ok), "detail": detail})
        print(f"  [{'PASS' if ok else 'FAIL'}] {cat:<12} {name} {detail}")

    def login(self, u, p):
        r = self.c.post(f"{API}/auth/login", json={"username": u, "password": p})
        if r.status_code != 200:
            r = self.c.post(f"{API}/auth/login", data={"username": u, "password": p})
        if r.status_code != 200:
            return None, r
        j = r.json()
        return j.get("access_token") or (j.get("data") or {}).get("access_token"), r

    def h(self, tok):
        return {"Authorization": f"Bearer {tok}"} if tok else {}

    def load_spec(self):
        if self.a.spec:
            self.spec = json.load(open(self.a.spec, encoding="utf-8"))
        else:
            r = self.c.get("/openapi.json", headers=self.h(self.token))
            r.raise_for_status()
            self.spec = r.json()

    def endpoints(self, methods=("get",)):
        out = []
        for path, ops in (self.spec.get("paths") or {}).items():
            for m, op in ops.items():
                if m in methods:
                    out.append((m.upper(), path, op))
        return out

    def fill(self, path, value="1"):
        return re.sub(r"\{[^}]+\}", value, path)

    def get_params(self, op):
        q = {}
        for p in op.get("parameters", []):
            if p.get("in") == "query" and p.get("required"):
                sch = p.get("schema", {})
                t = sch.get("type")
                q[p["name"]] = sch.get("default", 1 if t in ("integer", "number") else
                                       True if t == "boolean" else "test")
        return q

    # ------------------------------------------------------------ modes
    def connectivity(self):
        print("\n== 联通性：全部 GET 接口 ==")
        r = self.c.get("/health")
        self.rec("connectivity", "GET /health", r.status_code == 200, str(r.status_code))
        for m, path, op in self.endpoints():
            if path in PUBLIC:
                continue
            url = self.fill(path)
            t = time.perf_counter()
            try:
                r = self.c.get(url, headers=self.h(self.token), params=self.get_params(op))
                ms = (time.perf_counter() - t) * 1000
                # 404/422 对 id=1 的占位请求是正常业务结果；只有 5xx 和超时算失败
                self.rec("connectivity", f"{m} {path}", r.status_code < 500,
                         f"{r.status_code} {ms:.0f}ms")
            except httpx.HTTPError as e:
                self.rec("connectivity", f"{m} {path}", False, type(e).__name__)

    def security(self):
        print("\n== 安全性 ==")
        protected = [(m, p, o) for m, p, o in self.endpoints(
            ("get", "post", "put", "patch", "delete") if self.a.include_writes else ("get",))
            if p.startswith(API) and p not in PUBLIC]
        bad_tokens = {
            "no-token": None,
            "garbage": "abc.def.ghi",
            "alg-none": base64.urlsafe_b64encode(b'{"alg":"none","typ":"JWT"}').decode().rstrip("=")
                        + "." + base64.urlsafe_b64encode(b'{"sub":"1","type":"access"}').decode().rstrip("=") + ".",
        }
        for label, tok in bad_tokens.items():
            leaks = []
            for m, p, o in protected:
                r = self.c.request(m, self.fill(p), headers=self.h(tok))
                if r.status_code not in (401, 403, 404, 405):
                    leaks.append(f"{m} {p}->{r.status_code}")
            self.rec("security", f"无效令牌被拒（{label}，{len(protected)} 个接口）",
                     not leaks, "; ".join(leaks[:5]))

        # 越权：普通用户访问超管接口
        if self.normal_token:
            admin_paths = [f"{API}/system/users", f"{API}/system/audit-logs",
                           f"{API}/system/metrics", f"{API}/external-data/sources"]
            for p in admin_paths:
                r = self.c.get(p, headers=self.h(self.normal_token))
                self.rec("security", f"普通用户越权 GET {p}", r.status_code in (403, 404), str(r.status_code))
        else:
            self.rec("security", "越权测试", True, "跳过（未提供 --normal-user）")

        # 注入载荷：查询参数 + 路径参数，不得 5xx
        bad = []
        for m, p, o in self.endpoints():
            if p in PUBLIC:
                continue
            for inj in INJECTIONS[:4]:
                qp = {x["name"]: inj for x in o.get("parameters", []) if x.get("in") == "query"}
                r = self.c.get(self.fill(p, "1"), headers=self.h(self.token), params=qp or {"q": inj})
                if r.status_code >= 500:
                    bad.append(f"{p} q={inj[:15]}")
            if "{" in p:
                r = self.c.get(self.fill(p, "1%27%20OR%201=1"), headers=self.h(self.token))
                if r.status_code >= 500:
                    bad.append(f"{p} path-inj")
        self.rec("security", "注入载荷不导致 5xx", not bad, "; ".join(bad[:8]))

        # 登录暴力破解限流/锁定
        codes = [self.c.post(f"{API}/auth/login", json={"username": "__probe__", "password": "x"}).status_code
                 for _ in range(self.a.brute)]
        self.rec("security", f"登录暴破 {self.a.brute} 次触发 429/锁定", 429 in codes or 423 in codes,
                 f"codes={sorted(set(codes))}")

        # 安全响应头
        r = self.c.get(f"{API}/dashboard/stats", headers=self.h(self.token))
        miss = [k for k in REQ_HEADERS if k not in {x.lower() for x in r.headers}]
        self.rec("security", "安全响应头", not miss, f"缺少 {miss}" if miss else "")
        # 跨域：随机 Origin 不得被回显
        r = self.c.options(f"{API}/dashboard/stats", headers={
            "Origin": "https://evil.example", "Access-Control-Request-Method": "GET"})
        acao = r.headers.get("access-control-allow-origin")
        self.rec("security", "CORS 不放行未知来源", acao not in ("*", "https://evil.example"), str(acao))
        # 超大请求体
        r = self.c.post(f"{API}/auth/login", content=b"x" * (self.a.big_mb * 1024 * 1024),
                        headers={"Content-Type": "application/json"})
        self.rec("security", f"{self.a.big_mb}MB 请求体被拒", r.status_code in (400, 413, 422, 429), str(r.status_code))

    def stability(self):
        print(f"\n== 稳定性：并发 {self.a.concurrency} × {self.a.rounds} 轮 ==")
        targets = [self.fill(p) for m, p, o in self.endpoints()
                   if p not in PUBLIC and "{" not in p and not o.get("parameters")
                   and "template" not in p][:self.a.max_targets]
        lat, errs = [], []

        def one(url):
            t = time.perf_counter()
            try:
                r = self.c.get(url, headers=self.h(self.token))
                return url, r.status_code, (time.perf_counter() - t) * 1000
            except httpx.HTTPError as e:
                return url, type(e).__name__, (time.perf_counter() - t) * 1000

        t0 = time.perf_counter()
        with ThreadPoolExecutor(self.a.concurrency) as ex:
            for url, code, ms in ex.map(one, targets * self.a.rounds):
                lat.append(ms)
                if not isinstance(code, int) or code >= 500:
                    errs.append(f"{url}:{code}")
        dur = time.perf_counter() - t0
        n = len(lat)
        if not n:
            self.rec("stability", "压测", False, "没有可用的无参 GET 接口")
            return
        q = statistics.quantiles(lat, n=100) if n > 1 else [lat[0]] * 99
        rate = len(errs) / n
        self.rec("stability", f"{n} 次请求错误率", rate <= self.a.max_error_rate, f"{rate:.2%} {errs[:3]}")
        self.rec("stability", "P95 延迟", q[94] <= self.a.p95_ms,
                 f"P50={q[49]:.0f}ms P95={q[94]:.0f}ms P99={q[98]:.0f}ms 吞吐={n/dur:.1f}req/s")
        r = self.c.get("/health")
        self.rec("stability", "压测后服务健康", r.status_code == 200, str(r.status_code))

    # ------------------------------------------------------------ main
    def run(self):
        print(f"目标：{self.a.base}  模式：{self.a.mode}")
        self.token, r = self.login(self.a.user, self.a.password)
        self.rec("connectivity", "管理员登录", bool(self.token), str(r.status_code))
        if not self.token:
            return self.finish()
        if self.a.normal_user:
            self.normal_token, _ = self.login(self.a.normal_user, self.a.normal_password)
        self.load_spec()
        print(f"发现接口 {sum(len(v) for v in self.spec['paths'].values())} 个")
        modes = ["connectivity", "security", "stability"] if self.a.mode == "all" else [self.a.mode]
        for m in modes:
            getattr(self, m)()
        return self.finish()

    def finish(self):
        cats = {}
        for x in self.results:
            c = cats.setdefault(x["category"], [0, 0])
            c[0 if x["ok"] else 1] += 1
        print("\n== 汇总 ==")
        for k, (p, f) in cats.items():
            print(f"  {k:<12} 通过 {p}  失败 {f}")
        if self.a.report:
            json.dump({"base": self.a.base, "summary": cats, "results": self.results},
                      open(self.a.report, "w", encoding="utf-8"), ensure_ascii=False, indent=2)
            print(f"报告已写入 {self.a.report}")
        return 1 if any(not x["ok"] for x in self.results) else 0


def main(argv=None):
    ap = argparse.ArgumentParser(description="AIMS 全功能测试模式")
    ap.add_argument("--base", default="https://127.0.0.1:8000")
    ap.add_argument("--user", required=True)
    ap.add_argument("--password", required=True)
    ap.add_argument("--normal-user")
    ap.add_argument("--normal-password")
    ap.add_argument("--mode", default="all", choices=["all", "connectivity", "security", "stability"])
    ap.add_argument("--spec", help="离线 openapi.json 路径")
    ap.add_argument("--include-writes", action="store_true", help="安全测试也覆盖写接口（只用无效令牌）")
    ap.add_argument("--concurrency", type=int, default=20)
    ap.add_argument("--rounds", type=int, default=5)
    ap.add_argument("--max-targets", type=int, default=40)
    ap.add_argument("--p95-ms", type=float, default=1500)
    ap.add_argument("--max-error-rate", type=float, default=0.01)
    ap.add_argument("--brute", type=int, default=30)
    ap.add_argument("--big-mb", type=int, default=25)
    ap.add_argument("--timeout", type=float, default=30)
    ap.add_argument("--insecure", action="store_true", help="跳过 TLS 证书校验（自签证书）")
    ap.add_argument("--report")
    return Runner(ap.parse_args(argv)).run()


if __name__ == "__main__":
    sys.exit(main())
