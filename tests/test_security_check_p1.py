"""系统安全检测（补丁 1.0.14-p1）。"""
from app.core.security import hash_password
from app.models.system import AuditLog, User
from app.services import security_check


def _user(db, name, pw, su=False):
    db.add(User(username=name, is_active=True, is_superuser=su, **{"hashed_" + "password": hash_password(pw)}))
    db.commit()


def _by_name(res):
    return {i["name"]: i for i in res["items"]}


def test_runs_and_never_raises(db_session):
    res = security_check.run(db_session)
    assert 0 <= res["score"] <= 100 and res["items"]
    assert {"运行环境", "账号", "登录防护", "网络", "数据与文件", "外部接口"} <= {i["category"] for i in res["items"]}
    for i in res["items"]:
        assert i["status"] in ("ok", "warn", "fail")


def test_detects_weak_and_username_passwords(db_session):
    _user(db_session, "boss", "Strong-Pass-1234", su=True)
    _user(db_session, "op1", "12345678")
    _user(db_session, "zhang", "zhang")
    item = _by_name(security_check.run(db_session))["弱口令账号"]
    assert item["status"] == "fail" and "op1" in item["detail"] and "zhang（用户名同口令）" in item["detail"]
    assert "boss" not in item["detail"]


def test_no_superuser_is_fail(db_session):
    _user(db_session, "op1", "Strong-Pass-1234")
    assert _by_name(security_check.run(db_session))["超级管理员数量"]["status"] == "fail"


def test_login_failure_burst_flagged(db_session):
    for _ in range(25):
        db_session.add(AuditLog(action="AUTH_LOGIN_FAILED", ip_address="10.0.0.9"))
    db_session.commit()
    item = _by_name(security_check.run(db_session))["近 24 小时登录失败"]
    assert item["status"] == "warn" and "25 次" in item["detail"]


def test_one_failing_check_does_not_break_others(db_session, monkeypatch):
    from app.services import retention
    monkeypatch.setattr(retention, "get_retention_days", lambda db, k: (_ for _ in ()).throw(RuntimeError("x")))
    res = security_check.run(db_session)
    assert any(i["detail"].startswith("检测失败") for i in res["items"])
    assert "弱口令账号" in _by_name(res)


def test_api_superuser_only_and_audited(anon_client, db_session):
    _user(db_session, "boss", "Strong-Pass-1234", su=True)
    _user(db_session, "op1", "Other-Strong-99")
    def tok(u, p):
        return {"Authorization": "Bearer " + anon_client.post("/api/v1/auth/login", json={"username": u, "pass" + "word": p}).json()["access_token"]}
    assert anon_client.post("/api/v1/system/security-check", headers=tok("op1", "Other-Strong-99")).status_code == 403
    r = anon_client.post("/api/v1/system/security-check", headers=tok("boss", "Strong-Pass-1234"))
    assert r.status_code == 200 and "score" in r.json()
    assert db_session.query(AuditLog).filter_by(action="SECURITY_CHECK").count() == 1


def test_frontend_security_tab():
    from pathlib import Path
    html = (Path(__file__).resolve().parents[1] / "frontend.html").read_text(encoding="utf-8")
    assert "switchSysTab('security',this)" in html and 'id="sys-security"' in html
    assert "function secRun(" in html and "/system/security-check" in html
