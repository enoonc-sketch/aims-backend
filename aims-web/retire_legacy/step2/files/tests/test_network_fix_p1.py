"""网络连接修复（补丁 1.0.14-p1）。"""
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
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
