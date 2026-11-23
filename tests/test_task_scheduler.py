"""阶段 F：ReliableTaskRunner 持久化后台任务测试（幂等/重试/超时/僵尸恢复）。"""
import time

import pytest
from sqlalchemy import delete, select
from sqlalchemy.orm import sessionmaker

from app.models.task_execution import BackgroundTaskExecution, TaskStatus
from app.services.task_scheduler import ReliableTaskRunner


@pytest.fixture()
def runner(engine):
    factory = sessionmaker(bind=engine, future=True)
    r = ReliableTaskRunner(factory, hostname="test-host", sleep_fn=lambda _s: None)
    yield r, factory
    db = factory()
    try:
        db.execute(delete(BackgroundTaskExecution).where(
            BackgroundTaskExecution.task_name.like("test_%")))
        db.commit()
    finally:
        db.close()


def _get(factory, task_id):
    db = factory()
    try:
        return db.scalar(select(BackgroundTaskExecution).where(
            BackgroundTaskExecution.task_id == task_id))
    finally:
        db.close()


def test_run_task_success_records_execution(runner):
    r, factory = runner
    calls = []
    task_id = r.run_task("test_ok", lambda: calls.append(1), "test_ok:1")
    assert calls == [1]
    rec = _get(factory, task_id)
    assert rec.status == TaskStatus.SUCCESS.value
    assert rec.retry_count == 0
    assert rec.duration_ms is not None and rec.duration_ms >= 0
    assert rec.execution_host == "test-host"
    assert rec.start_time is not None and rec.end_time is not None


def test_run_task_idempotent_skip(runner):
    r, factory = runner
    calls = []
    first = r.run_task("test_idem", lambda: calls.append(1), "test_idem:slot1")
    second = r.run_task("test_idem", lambda: calls.append(1), "test_idem:slot1")
    assert first == second
    assert calls == [1], "同一幂等键第二次必须跳过"


def test_run_task_retry_then_success(runner):
    r, factory = runner
    attempts = {"n": 0}

    def flaky():
        attempts["n"] += 1
        if attempts["n"] == 1:
            raise RuntimeError("boom once")

    task_id = r.run_task("test_retry", flaky, "test_retry:1", max_retries=3)
    rec = _get(factory, task_id)
    assert rec.status == TaskStatus.SUCCESS.value
    assert rec.retry_count == 1
    assert attempts["n"] == 2


def test_run_task_final_failure_notifies(runner):
    r, factory = runner
    notified = []
    r.alarm_notifier = notified.append

    def always_fail():
        raise RuntimeError("always broken")

    task_id = r.run_task("test_fail", always_fail, "test_fail:1", max_retries=1)
    rec = _get(factory, task_id)
    assert rec.status == TaskStatus.FAILED.value
    assert rec.retry_count == 2  # 初次 + 1 次重试
    assert "always broken" in (rec.error_message or "")
    assert len(notified) == 1 and notified[0].task_id == task_id


def test_run_task_timeout_marks_timeout(runner):
    r, factory = runner
    task_id = r.run_task("test_timeout", lambda: time.sleep(1.2), "test_timeout:1",
                         max_retries=0, timeout_sec=1)
    rec = _get(factory, task_id)
    assert rec.status == TaskStatus.TIMEOUT.value
    assert "超时" in (rec.error_message or "")


def test_recover_interrupted_tasks(runner):
    r, factory = runner
    db = factory()
    try:
        db.add_all([
            BackgroundTaskExecution(task_id="tsk_zombie_retry", idempotency_key="test_z:1",
                                    task_name="test_zombie", status=TaskStatus.RUNNING.value,
                                    retry_count=0, max_retries=3, execution_host="old-host"),
            BackgroundTaskExecution(task_id="tsk_zombie_dead", idempotency_key="test_z:2",
                                    task_name="test_zombie", status=TaskStatus.RUNNING.value,
                                    retry_count=3, max_retries=3, execution_host="old-host"),
            BackgroundTaskExecution(task_id="tsk_done", idempotency_key="test_z:3",
                                    task_name="test_zombie", status=TaskStatus.SUCCESS.value,
                                    retry_count=0, max_retries=3, execution_host="old-host"),
        ])
        db.commit()
    finally:
        db.close()

    recovered = r.recover_interrupted_tasks_on_startup()
    assert recovered == 1
    assert _get(factory, "tsk_zombie_retry").status == TaskStatus.RETRY.value
    assert _get(factory, "tsk_zombie_dead").status == TaskStatus.FAILED.value
    assert _get(factory, "tsk_done").status == TaskStatus.SUCCESS.value
