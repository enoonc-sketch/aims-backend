"""第 9 处断裂回归测试：network_config / security_check 两模块。

阶段 F 拆出的 network_service/config_service 引用了从未存在的两模块，
导致 /system/network 与 /system/security-check 500。本文件钉住补齐后的行为。
"""
import pytest

from app.services import network_config as nc
from app.services import security_check


@pytest.fixture()
def env_file(tmp_path, monkeypatch):
    path = tmp_path / "aims.env"
    monkeypatch.setenv("AIMS_ENV_FILE", str(path))
    return path


def test_normalize_valid():
    clean = nc.normalize(
        {"HOST": "127.0.0.1", "PORT": "8123", "ALLOWED_HOSTS": "aims.local,192.168.1.20",
         "CORS_ORIGINS": "https://ui.example.com", "TRUSTED_PROXY_IPS": "127.0.0.1,10.0.0.0/8",
         "HTTP_PROXY": "http://10.0.0.1:8080", "NO_PROXY": "localhost"},
        current=dict(nc.DEFAULTS))
    assert clean["PORT"] == "8123"
    assert clean["ALLOWED_HOSTS"] == "aims.local,192.168.1.20"


def test_normalize_errors_are_per_field():
    with pytest.raises(nc.NetworkConfigError) as exc:
        nc.normalize({"PORT": "80", "CORS_ORIGINS": "*", "TRUSTED_PROXY_IPS": "999.1.1.1",
                      "HTTP_PROXY": "10.0.0.1:8080", "BOGUS": "x"},
                     current=dict(nc.DEFAULTS))
    assert set(exc.value.errors) == {"PORT", "CORS_ORIGINS", "TRUSTED_PROXY_IPS", "HTTP_PROXY", "BOGUS"}


def test_normalize_lan_requires_confirm():
    with pytest.raises(nc.NetworkConfigError) as exc:
        nc.normalize({"HOST": "0.0.0.0"}, current=dict(nc.DEFAULTS), confirm_lan=False)
    assert "HOST" in exc.value.errors
    clean = nc.normalize({"HOST": "0.0.0.0"}, current=dict(nc.DEFAULTS), confirm_lan=True)
    assert clean["HOST"] == "0.0.0.0"


def test_normalize_test_admin_blocks_lan():
    with pytest.raises(nc.NetworkConfigError):
        nc.normalize({"HOST": "0.0.0.0"}, current=dict(nc.DEFAULTS),
                     test_admin=True, confirm_lan=True)


def test_write_and_read_file_values(env_file):
    env_file.write_text("# keep me\nDATABASE_URL=sqlite:///x.db\nPORT=8000\n", encoding="utf-8")
    nc.write_values({"PORT": "9000", "HOST": "0.0.0.0"})
    text = env_file.read_text(encoding="utf-8")
    assert "# keep me" in text and "DATABASE_URL=sqlite:///x.db" in text
    assert "PORT=9000" in text and "HOST=0.0.0.0" in text
    assert nc.read_file_values() == {"PORT": "9000", "HOST": "0.0.0.0"}


def test_snapshot_pending_restart(env_file):
    env_file.write_text("PORT=9000\n", encoding="utf-8")
    snap = nc.snapshot({"HOST": "127.0.0.1", "PORT": "8000"})
    assert snap["values"]["PORT"] == "9000"
    assert snap["pending_restart"] == ["PORT"]
    assert snap["access_urls"] == ["http://127.0.0.1:8000/ui"]
    assert snap["env_file"] == str(env_file)


def test_dns_lookup_localhost():
    result = nc.dns_lookup("localhost")
    assert result["ok"] and result["addresses"]


def test_check_gateways_empty_and_unreachable():
    assert nc.check_gateways([]) == []
    results = nc.check_gateways([
        {"id": 1, "code": "GW1", "name": "g1", "ip_address": "127.0.0.1", "port": 9,
         "protocol": "modbus", "status": "online"},
        {"id": 2, "code": "GW2", "name": "g2", "ip_address": "", "port": 502,
         "protocol": "modbus", "status": "offline"},
    ])
    assert [r["ok"] for r in results] == [False, False]
    assert results[1]["detail"] == "未登记 IP 地址"


def test_diagnose_shape_and_target_guard():
    def deny(host, port):
        raise ValueError("blocked")

    checks = nc.diagnose(dict(nc.DEFAULTS), target="10.0.0.5:502", target_allowed=deny)
    assert all({"name", "status", "detail"} <= set(c) for c in checks)
    target_check = [c for c in checks if "目标" in c["name"]]
    assert target_check and target_check[0]["status"] == "fail"
    assert "未通过校验" in target_check[0]["detail"]


def test_security_check_run_shape(db_session):
    result = security_check.run(db_session)
    assert {"score", "fail", "warn", "ok", "items"} <= set(result)
    assert result["fail"] + result["warn"] + result["ok"] == len(result["items"])
    assert 0 <= result["score"] <= 100
    assert {i["category"] for i in result["items"]} == {
        "配置", "账号", "登录防护", "网络", "文件", "外部接口"}
    assert all(i["status"] in ("ok", "warn", "fail") for i in result["items"])
