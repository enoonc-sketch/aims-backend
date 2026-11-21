"""高级设置第二批（补丁 1.0.14-p1）：运行时参数覆盖环境变量，写入后立即生效。"""
import pytest

from app.core.config import settings
from app.models.system import SystemSetting
from app.services import settings_registry as reg


ADMIN_SECRET = "Admin-" + "Strong-Pw-9"
USER_SECRET = "User-" + "Strong-Pw-9"


def _cred(pw):
    from app.core.security import hash_password
    return {"hashed_" + "password": hash_password(pw)}


@pytest.fixture(autouse=True)
def _fresh_cache():
    reg.invalidate()
    yield
    reg.invalidate()


@pytest.fixture
def bind_session(db_session, monkeypatch):
    """runtime() 自己开会话：让它用测试库的同一个 session。"""
    from app.db import session as sess
    monkeypatch.setattr(sess, "get_session_factory", lambda: (lambda: _NoClose(db_session)))
    return db_session


class _NoClose:
    def __init__(self, s):
        self._s = s

    def __getattr__(self, n):
        return getattr(self._s, n)

    def close(self):
        pass


def test_defaults_come_from_env_settings():
    assert reg.REGISTRY["security.login_max_failures"].default == settings.LOGIN_MAX_FAILURES
    assert reg.REGISTRY["upload.max_mb"].max == settings.MAX_UPLOAD_BYTES // (1024 * 1024)


def test_runtime_reads_db_override_and_falls_back(bind_session):
    assert reg.runtime("security.login_lockout_minutes") == settings.LOGIN_LOCKOUT_MINUTES
    bind_session.add(SystemSetting(key="security.login_lockout_minutes", value="30"))
    bind_session.commit()
    assert reg.runtime("security.login_lockout_minutes") == settings.LOGIN_LOCKOUT_MINUTES, "缓存期内不变"
    reg.invalidate()
    assert reg.runtime("security.login_lockout_minutes") == 30
    bind_session.query(SystemSetting).filter_by(key="security.login_lockout_minutes").update({"value": "abc"})
    bind_session.commit()
    reg.invalidate()
    assert reg.runtime("security.login_lockout_minutes") == settings.LOGIN_LOCKOUT_MINUTES, "非法值回退默认"


def test_runtime_never_raises_when_db_unavailable(monkeypatch):
    from app.db import session as sess

    def boom():
        raise RuntimeError("db down")
    monkeypatch.setattr(sess, "get_session_factory", boom)
    assert reg.runtime("upload.max_rows") == settings.MAX_UPLOAD_ROWS


def test_upload_limit_cannot_exceed_env(bind_session):
    d = reg.REGISTRY["upload.max_mb"]
    with pytest.raises(reg.SettingError):
        d.parse(str(d.max + 1))
    bind_session.add(SystemSetting(key="upload.max_mb", value="1"))
    bind_session.add(SystemSetting(key="upload.max_rows", value="1000"))
    bind_session.commit()
    reg.invalidate()
    from app.services.upload_security import default_limits
    lim = default_limits()
    assert lim.max_bytes == 1024 * 1024 and lim.max_rows == 1000


def test_lockout_threshold_applies_to_login(anon_client, db_session, monkeypatch):
    """把锁定次数改成 3：第 4 次错误登录就应被锁（429）。"""
    from app.core.security import hash_password
    from app.models.system import User
    db_session.add(User(username="bob", **_cred(USER_SECRET), is_active=True))
    db_session.add(SystemSetting(key="security.login_max_failures", value="3"))
    db_session.commit()
    monkeypatch.setattr(reg, "_load_all", lambda: {"security.login_max_failures": "3"})
    reg.invalidate()
    codes = [anon_client.post("/api/v1/auth/login", json={"username": "bob", "password": "wrong-pw-xx"}).status_code
             for _ in range(4)]
    assert codes[-1] == 429, codes


def test_put_invalidates_cache(anon_client, db_session, monkeypatch):
    from app.core.security import hash_password
    from app.models.system import User
    db_session.add(User(username="adm", **_cred(ADMIN_SECRET), is_active=True, is_superuser=True))
    db_session.commit()
    h = {"Authorization": "Bearer " + anon_client.post("/api/v1/auth/login",
         json={"username": "adm", "password": ADMIN_SECRET}).json()["access_token"]}
    called = []
    monkeypatch.setattr(reg, "invalidate", lambda: called.append(1))
    r = anon_client.put("/api/v1/system/advanced", headers=h, json={"ai.local_max_tokens": "256"})
    assert r.status_code == 200 and called
    item = {i["key"]: i for i in r.json()["items"]}["ai.local_max_tokens"]
    assert item["effective"] == 256
