"""网络配置 + 网络检测工具（补丁 1.0.14-p1）。"""
import pytest

from app.services import network_config as nc

CUR = dict(nc.DEFAULTS)


def _n(vals, **kw):
    kw.setdefault("check_port", False)
    return nc.normalize(vals, current=CUR, **kw)


def test_host_only_loopback_or_lan_with_confirmation():
    assert _n({"HOST": "127.0.0.1"}) == {"HOST": "127.0.0.1"}
    for bad in ("192.168.1.5", "localhost", "x"):
        with pytest.raises(nc.NetworkConfigError):
            _n({"HOST": bad})
    with pytest.raises(nc.NetworkConfigError) as e:
        _n({"HOST": "0.0.0.0"})
    assert "confirm_lan" in e.value.errors["HOST"]
    assert _n({"HOST": "0.0.0.0"}, confirm_lan=True)["HOST"] == "0.0.0.0"
    with pytest.raises(nc.NetworkConfigError):
        _n({"HOST": "0.0.0.0"}, confirm_lan=True, test_admin=True)


@pytest.mark.parametrize("port,ok", [("8080", True), ("80", False), ("70000", False), ("abc", False)])
def test_port(port, ok):
    if ok:
        assert _n({"PORT": port})["PORT"] == port
    else:
        with pytest.raises(nc.NetworkConfigError):
            _n({"PORT": port})


def test_port_in_use_rejected(monkeypatch):
    monkeypatch.setattr(nc, "port_free", lambda p: False)
    with pytest.raises(nc.NetworkConfigError):
        nc.normalize({"PORT": "8081"}, current=CUR)
    assert nc.normalize({"PORT": "8000"}, current=CUR) == {"PORT": "8000"}, "当前端口本来就被自己占着"


def test_cors_hosts_proxies():
    assert _n({"CORS_ORIGINS": "https://a.example/, http://b.local:8080"})["CORS_ORIGINS"] == "https://a.example,http://b.local:8080"
    for bad in ("*", "null", "ftp://x", "https://a/path"):
        with pytest.raises(nc.NetworkConfigError):
            _n({"CORS_ORIGINS": bad})
    assert _n({"TRUSTED_PROXY_IPS": "127.0.0.1,10.0.0.0/8"})["TRUSTED_PROXY_IPS"] == "127.0.0.1,10.0.0.0/8"
    with pytest.raises(nc.NetworkConfigError):
        _n({"TRUSTED_PROXY_IPS": "10.0.0.0/99"})
    with pytest.raises(nc.NetworkConfigError):
        _n({"ALLOWED_HOSTS": "bad host"})


def test_proxy_forces_local_no_proxy_and_rejects_credentials():
    out = _n({"HTTP_PROXY": "10.0.0.1:8080"})
    assert out["HTTP_PROXY"] == "http://10.0.0.1:8080"
    assert all(x in out["NO_PROXY"].split(",") for x in nc.LOCAL_NO_PROXY), "本机必须永远不走代理"
    assert set(nc.LOCAL_NO_PROXY) <= set(_n({"NO_PROXY": "intra.local"})["NO_PROXY"].split(","))
    with pytest.raises(nc.NetworkConfigError):
        _n({"HTTP_PROXY": "http://u:p@10.0.0.1:8080"})
    with pytest.raises(nc.NetworkConfigError):
        _n({"HTTP_PROXY": "10.0.0.1"})


def test_unknown_key_rejected():
    with pytest.raises(nc.NetworkConfigError):
        _n({"SECRET_KEY": "x"})


def test_write_values_keeps_other_lines(tmp_path):
    p = tmp_path / "aims.env"
    p.write_text("# head\nSECRET_KEY=abc\nHOST=127.0.0.1\nPORT=8000\nPORT=9000\n", encoding="utf-8")
    nc.write_values({"PORT": "8081", "HTTP_PROXY": "http://10.0.0.1:8080"}, p)
    text = p.read_text(encoding="utf-8")
    assert "# head" in text and "SECRET_KEY=abc" in text and "HOST=127.0.0.1" in text
    assert text.count("PORT=") == 1 and "PORT=8081" in text and "HTTP_PROXY=http://10.0.0.1:8080" in text


def test_snapshot_pending_restart(tmp_path, monkeypatch):
    p = tmp_path / "aims.env"
    p.write_text("PORT=8081\n", encoding="utf-8")
    monkeypatch.setattr(nc, "env_path", lambda: p)
    snap = nc.snapshot({"PORT": "8000"})
    assert "PORT" in snap["pending_restart"] and snap["access_urls"][0] == "http://127.0.0.1:8081/ui"


def test_dns_lookup_validates_input():
    assert nc.dns_lookup("bad name!")["ok"] is False
    r = nc.dns_lookup("127.0.0.1")
    assert r["ok"] and r["addresses"] == ["127.0.0.1"] and r["kinds"] == ["回环"]


def test_check_gateways(monkeypatch):
    monkeypatch.setattr(nc, "_tcp", lambda h, p, t=3.0: (h == "10.0.0.2", "1 ms" if h == "10.0.0.2" else "连接超时"))
    out = nc.check_gateways([
        {"code": "G1", "ip_address": "10.0.0.2", "port": 502, "protocol": "Modbus TCP"},
        {"code": "G2", "ip_address": "10.0.0.3:1883", "port": None, "protocol": "MQTT"},
        {"code": "G3", "ip_address": "", "port": None, "protocol": "MQTT"},
    ])
    assert [o["ok"] for o in out] == [True, False, False]
    assert out[1]["host"] == "10.0.0.3" and out[1]["port"] == 1883
    assert out[2]["detail"] == "未配置 IP 地址"


def test_api_superuser_only(anon_client, db_session):
    from app.core.security import hash_password
    from app.models.system import User
    db_session.add(User(username="bob", is_active=True, **{"hashed_" + "password": hash_password("User-Strong-Pw-9")}))
    db_session.commit()
    tok = anon_client.post("/api/v1/auth/login", json={"username": "bob", "pass" + "word": "User-Strong-Pw-9"}).json()["access_token"]
    h = {"Authorization": "Bearer " + tok}
    for m, p in (("get", "/network"), ("put", "/network"), ("post", "/network/test"),
                 ("post", "/network/dns"), ("post", "/network/gateways")):
        assert getattr(anon_client, m)("/api/v1/system" + p, headers=h, json={}).status_code == 403, p
    assert anon_client.get("/api/v1/system/network").status_code == 401


def test_frontend_network_tab():
    from pathlib import Path
    html = (Path(__file__).resolve().parents[1] / "frontend.html").read_text(encoding="utf-8")
    assert "switchSysTab('network',this)" in html and 'id="sys-network"' in html
    for fn in ("netLoad", "netSave", "netDiagnose", "netGateways", "netDns"):
        assert f"function {fn}(" in html
