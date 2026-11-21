"""全功能测试模式自身的冒烟：在 TestClient 上跑联通性与安全性（不压测、不暴破）。"""
import httpx
import pytest

from tools import full_function_test as fft


def test_runner_against_testclient(client, monkeypatch):
    spec = client.get("/openapi.json").json()
    assert spec["paths"], "openapi 未开启"
    args = fft.main.__globals__["argparse"].Namespace(
        base="http://testserver", user="x", password="x", normal_user=None, normal_password=None,
        mode="connectivity", spec=None, include_writes=False, concurrency=1, rounds=1,
        max_targets=5, p95_ms=1e9, max_error_rate=1, brute=0, big_mb=1, timeout=30,
        insecure=False, report=None)
    r = fft.Runner(args)
    r.c = client
    r.token = "dummy"   # conftest 已覆盖 get_current_user
    r.spec = spec
    r.connectivity()
    failed = [x for x in r.results if not x["ok"]]
    assert not failed, failed[:10]
