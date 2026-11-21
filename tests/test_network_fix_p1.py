"""网络连接修复（补丁 1.0.14-p1）。"""
import re
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
HTML = (ROOT / "frontend.html").read_text(encoding="utf-8")


def _func(name):
    a = HTML.index("function " + name + "(")
    b = HTML.index("\nfunction ", a + 10)
    return HTML[a:b]


def test_frontend_default_timeout_not_4s():
    f = _func("aimsFetch")
    assert "options.timeout || 15000" in f and "options.timeout || 4000" not in f


def test_frontend_falls_back_from_stale_endpoint_and_retries_get_only():
    f = _func("aimsFetch")
    assert "_aimsEndpointFallback = true" in f
    assert "if (method === 'GET')" in f, "只自动重试 GET，写请求不重放"
    assert "_netRetried: true" in f
    assert "!_aimsEndpointFallback" in _func("apiBase")


def test_frontend_net_banner_and_online_event():
    assert "function aimsShowNetBanner(on)" in HTML
    assert "window.addEventListener('online'" in HTML
    assert "netBannerReset" in HTML and "localStorage.removeItem('aims_api_endpoint')" in HTML


def test_launcher_local_requests_bypass_system_proxy(monkeypatch):
    src = (ROOT / "app" / "launcher" / "main.py").read_text(encoding="utf-8")
    assert "urllib.request.urlopen(" not in src, "本机请求必须走 _local_open（绕过系统代理）"
    from app.launcher import main as lm
    seen = []

    class _Opener:
        def open(self, req, timeout):
            seen.append((req, timeout))
            return "resp"

    def fake_build(*handlers):
        assert any(isinstance(h, urllib.request.ProxyHandler) and h.proxies == {} for h in handlers)
        return _Opener()
    monkeypatch.setattr(urllib.request, "build_opener", fake_build)
    assert lm._local_open("http://127.0.0.1:8000/health", 1) == "resp" and seen


def test_tools_bypass_proxy_only_for_loopback(monkeypatch):
    from tools import edge_forwarder as ef
    used = []
    monkeypatch.setattr(urllib.request, "build_opener",
                        lambda *h: type("O", (), {"open": lambda self, r, timeout: used.append("direct")})())
    monkeypatch.setattr(urllib.request, "urlopen", lambda r, timeout: used.append("system"))
    ef._urlopen_no_proxy_for_local(urllib.request.Request("http://127.0.0.1:8000/x"), 1)
    ef._urlopen_no_proxy_for_local(urllib.request.Request("http://10.0.0.5:8000/x"), 1)
    assert used == ["direct", "system"]
