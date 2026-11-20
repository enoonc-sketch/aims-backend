"""Refresh 宽容窗口的指纹校验（安全报告 L-02）。

宽容分支只在两个请求真正同时刷新同一 token 时到达（UPDATE 抢锁失败）。
本测试用拦截 UPDATE 的方式确定性复现这场竞态：端点读到行时 revoked_at
还是 NULL，但 UPDATE 执行时赢家已经先消费了它——返回 rowcount=0，端点
于是走进宽容分支。此时：
- 同一客户端（同 IP、同 UA）重放 → 宽容通过，200；
- 换了 UA 的重放 → 按盗用处理，401 且整族吊销。
"""
from datetime import datetime, timezone

import pytest
from sqlalchemy import select, text, update

from app.core.security import hash_password, hash_refresh_token
from app.models.system import AuditLog, RefreshToken, User

GOOD_PW = "Correct-Horse-Battery-9"


def _user(db, name="alice"):
    u = User(username=name, hashed_password=hash_password(GOOD_PW), is_active=True)
    db.add(u)
    db.commit()
    return u


class _ZeroRowcount:
    rowcount = 0


def _race_refresh(anon_client, db_session, token, headers=None):
    """模拟真并发：端点 UPDATE 抢锁时赢家已先消费，返回 rowcount=0。"""
    real_execute = db_session.execute
    fired = {"done": False}

    def _execute(stmt, *a, **kw):
        sql = str(stmt)
        if not fired["done"] and sql.startswith("UPDATE refresh_tokens"):
            fired["done"] = True
            # 赢家先消费：直接把该 token 行的 revoked_at 置为现在。
            row = db_session.scalar(
                select(RefreshToken).where(
                    RefreshToken.token_hash == hash_refresh_token(token)
                )
            )
            db_session.execute(
                text("UPDATE refresh_tokens SET revoked_at = :t WHERE id = :i"),
                {"t": datetime.now(timezone.utc), "i": row.id},
            )
            db_session.flush()
            return _ZeroRowcount()
        return real_execute(stmt, *a, **kw)

    db_session.execute = _execute
    try:
        return anon_client.post(
            "/api/v1/auth/refresh",
            json={"refresh_token": token},
            headers=headers or {},
        )
    finally:
        db_session.execute = real_execute


def _actions(db):
    return [r.action for r in db.scalars(select(AuditLog).order_by(AuditLog.id)).all()]


def test_concurrent_refresh_same_fingerprint_gets_grace(anon_client, db_session):
    _user(db_session)
    t1 = anon_client.post(
        "/api/v1/auth/login", json={"username": "alice", "password": GOOD_PW}
    ).json()
    r = _race_refresh(anon_client, db_session, t1["refresh_token"])
    assert r.status_code == 200, r.text
    assert r.json()["refresh_token"] != t1["refresh_token"]
    assert "AUTH_REFRESH_CONCURRENT_GRACE" in _actions(db_session)


def test_concurrent_refresh_different_user_agent_is_theft(anon_client, db_session):
    _user(db_session)
    t1 = anon_client.post(
        "/api/v1/auth/login", json={"username": "alice", "password": GOOD_PW}
    ).json()
    r = _race_refresh(
        anon_client, db_session, t1["refresh_token"],
        headers={"user-agent": "attacker-tool/1.0"},
    )
    assert r.status_code == 401, r.text
    assert "AUTH_REFRESH_REUSE_DETECTED" in _actions(db_session)
    # 整族已吊销：合法的新 token 也死了，用户必须重新登录
    t2 = anon_client.post(
        "/api/v1/auth/login", json={"username": "alice", "password": GOOD_PW}
    ).json()
    assert anon_client.post(
        "/api/v1/auth/refresh", json={"refresh_token": t2["refresh_token"]}
    ).status_code == 200
