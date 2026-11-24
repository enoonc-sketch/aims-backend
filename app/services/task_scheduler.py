"""持久化后台任务执行器（阶段 F，任务书第十一章）。

给进程内 APScheduler 的周期任务套一层可观测、可恢复的执行记录
（app/models/task_execution.BackgroundTaskExecution）：

- 幂等防重：同一 idempotency_key 已在 Running / 已 Success 时跳过重复执行；
- 失败重试：异常后指数退避重试（上限 max_retries），状态落 Retry/Failed；
- 超时标记：任务在线程池里跑，等待超过 timeout_sec 标记 Timeout。
  **注意：Python 线程无法被强杀**——超时只是停止等待并标记状态，
  那个线程仍会在后台跑完；真正的强杀需要进程隔离，本实现不声称能做到；
- 启动恢复：进程重启后把遗留的 Running/Retry 任务标记为待重试或终止，
  防止关键任务永久卡死（recover_interrupted_tasks_on_startup）；
- 最终失败：记 error 日志；若注入了 alarm_notifier 则回调通知
  （当前没有现成的系统级告警通道，默认只记日志）。

调度触发方式不变（仍是 external_scheduler 的 APScheduler 注册），
本模块只负责"执行留痕 + 重试 + 恢复"。
"""
from __future__ import annotations

import logging
import socket
import time
import uuid
from concurrent.futures import ThreadPoolExecutor
from concurrent.futures import TimeoutError as FuturesTimeoutError
from datetime import datetime, timezone
from typing import Callable, Optional

from sqlalchemy import select
from sqlalchemy.orm import Session

from app.models.task_execution import BackgroundTaskExecution, TaskStatus

logger = logging.getLogger("aims.task_scheduler")


def _utcnow() -> datetime:
    return datetime.now(timezone.utc)


class ReliableTaskRunner:
    """幂等、重试、超时标记、启动恢复的任务执行器（同步执行，调用方线程内跑）。"""

    def __init__(
        self,
        db_factory: Callable[[], Session],
        alarm_notifier: Optional[Callable[[BackgroundTaskExecution], None]] = None,
        hostname: Optional[str] = None,
        sleep_fn: Callable[[float], None] = time.sleep,
    ) -> None:
        self.db_factory = db_factory
        self.alarm_notifier = alarm_notifier
        self.hostname = hostname or socket.gethostname()
        self._sleep = sleep_fn

    # ------------------------------------------------------------------ 恢复
    def recover_interrupted_tasks_on_startup(self) -> int:
        """启动自检：上次崩溃遗留的 Running/Retry 任务，未超重试上限的标记
        Retry 待重跑（由下一次调度触发时以新执行记录接管），超限的终止为
        Failed。返回标记为待重试的数量。"""
        db = self.db_factory()
        try:
            stale = db.scalars(
                select(BackgroundTaskExecution).where(
                    BackgroundTaskExecution.status.in_(
                        [TaskStatus.RUNNING.value, TaskStatus.RETRY.value]
                    )
                )
            ).all()
            recovered = 0
            for t in stale:
                if t.retry_count < t.max_retries:
                    t.status = TaskStatus.RETRY.value
                    t.error_message = "检测到服务非正常重启，任务已标记为待恢复重试"
                    recovered += 1
                else:
                    t.status = TaskStatus.FAILED.value
                    t.error_message = "服务重启后超过最大重试次数，任务终止"
                    t.end_time = _utcnow()
            db.commit()
            if stale:
                logger.info("启动任务自检完成：%d 个中断任务待重试，%d 个终止",
                            recovered, len(stale) - recovered)
            return recovered
        finally:
            db.close()

    # ------------------------------------------------------------------ 执行
    def run_task(
        self,
        task_name: str,
        func: Callable[..., None],
        idempotency_key: str,
        parameters: Optional[dict] = None,
        max_retries: int = 3,
        timeout_sec: int = 300,
    ) -> str:
        """执行一次任务并全程留痕，返回 task_id（幂等跳过时返回既有 task_id）。"""
        db = self.db_factory()
        try:
            existing = db.scalar(
                select(BackgroundTaskExecution).where(
                    BackgroundTaskExecution.idempotency_key == idempotency_key,
                    BackgroundTaskExecution.status.in_(
                        [TaskStatus.RUNNING.value, TaskStatus.SUCCESS.value]
                    ),
                )
            )
            if existing is not None:
                logger.info("跳过重复任务 [name=%s key=%s existing=%s status=%s]",
                            task_name, idempotency_key, existing.task_id, existing.status)
                return existing.task_id

            task_id = f"tsk_{uuid.uuid4().hex[:16]}"
            record = BackgroundTaskExecution(
                task_id=task_id,
                idempotency_key=idempotency_key,
                task_name=task_name,
                status=TaskStatus.RUNNING.value,
                retry_count=0,
                max_retries=max_retries,
                timeout_sec=timeout_sec,
                execution_host=self.hostname,
                parameters=parameters or {},
                start_time=_utcnow(),
            )
            db.add(record)
            db.commit()

            attempt = 0
            while True:
                t0 = time.perf_counter()
                try:
                    # 每轮一个单线程池：超时后 shutdown(wait=False) 不等僵尸线程。
                    # 线程无法强杀，超时仅标记状态（见模块 docstring）。
                    with ThreadPoolExecutor(max_workers=1, thread_name_prefix="aims-task") as ex:
                        future = ex.submit(func, **(parameters or {}))
                        future.result(timeout=timeout_sec)
                    record.status = TaskStatus.SUCCESS.value
                    record.end_time = _utcnow()
                    record.duration_ms = int((time.perf_counter() - t0) * 1000)
                    record.error_message = None
                    db.commit()
                    return task_id
                except FuturesTimeoutError:
                    attempt += 1
                    record.retry_count = attempt
                    record.duration_ms = int((time.perf_counter() - t0) * 1000)
                    record.error_message = f"任务执行超时 (> {timeout_sec}s)，线程无法强杀已放弃等待"
                    record.status = (TaskStatus.TIMEOUT.value if attempt > max_retries
                                     else TaskStatus.RETRY.value)
                    db.commit()
                    logger.warning("任务超时 [name=%s attempt=%s/%s]", task_name, attempt, max_retries)
                except Exception as exc:  # noqa: BLE001
                    attempt += 1
                    record.retry_count = attempt
                    record.duration_ms = int((time.perf_counter() - t0) * 1000)
                    record.error_message = str(exc)[:1000]
                    record.status = (TaskStatus.FAILED.value if attempt > max_retries
                                     else TaskStatus.RETRY.value)
                    db.commit()
                    logger.warning("任务失败 [name=%s attempt=%s/%s]: %s",
                                   task_name, attempt, max_retries, exc)
                if attempt > max_retries:
                    break
                self._sleep(min(2 ** attempt, 15))  # 指数退避

            record.end_time = _utcnow()
            db.commit()
            logger.error("任务最终失败 [name=%s task=%s status=%s]: %s",
                         task_name, task_id, record.status, record.error_message)
            if self.alarm_notifier is not None:
                try:
                    self.alarm_notifier(record)
                except Exception:  # noqa: BLE001
                    logger.exception("任务失败通知回调异常 [name=%s]", task_name)
            return task_id
        finally:
            db.close()


# --------------------------------------------------------------------------- #
# 进程级单例 + 调度器接入助手
# --------------------------------------------------------------------------- #
_runner: Optional[ReliableTaskRunner] = None


def get_runner() -> ReliableTaskRunner:
    global _runner
    if _runner is None:
        from app.db.session import get_session_factory

        _runner = ReliableTaskRunner(get_session_factory())
    return _runner


def run_with_record(task_name: str, func: Callable[..., None], idempotency_key: str,
                    parameters: Optional[dict] = None, **kwargs) -> None:
    """给 APScheduler 周期任务用的接入点：经 runner 执行并留痕；runner 本身
    出问题（记账失败）时退回直接执行——留痕不能把任务本身打死。"""
    try:
        get_runner().run_task(task_name, func, idempotency_key,
                              parameters=parameters, **kwargs)
    except Exception:  # noqa: BLE001
        logger.exception("任务留痕执行失败，退回直接执行 [name=%s]", task_name)
        func(**(parameters or {}))


def slot_key(task_name: str, bucket: str) -> str:
    """周期任务的幂等键：任务名 + 时间槽（如日期/小时/5 分钟桶），
    同一时间槽内重复触发只执行一次。"""
    return f"{task_name}:{bucket}"
