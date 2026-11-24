"""后台任务执行全生命周期持久化模型（阶段 F，任务书第十一章）。

进程内 APScheduler 定时器重启即丢失、失败无记录；这张表给每个后台任务的
每次执行留痕：幂等键防重复调度、状态机（Pending/Running/Success/Failed/
Retry/Cancelled/Timeout）、重试计数、超时、执行主机、参数与错误信息。
执行逻辑在 app/services/task_scheduler.ReliableTaskRunner。
"""
from __future__ import annotations

from enum import Enum

from sqlalchemy import Column, DateTime, Index, Integer, JSON, String, Text, func

from app.db.base import Base


class TaskStatus(str, Enum):
    """任务书 11.3 节规定的 7 种标准后台任务状态。"""

    PENDING = "Pending"
    RUNNING = "Running"
    SUCCESS = "Success"
    FAILED = "Failed"
    RETRY = "Retry"
    CANCELLED = "Cancelled"
    TIMEOUT = "Timeout"


class BackgroundTaskExecution(Base):
    """后台任务执行全生命周期追踪表（任务书 11.4 节）。"""

    __tablename__ = "background_task_executions"
    __table_args__ = (
        Index("idx_bg_task_name_status", "task_name", "status"),
        Index("idx_bg_task_idempotency", "idempotency_key", "status"),
    )

    id = Column(Integer, primary_key=True)
    task_id = Column(String(64), unique=True, nullable=False, index=True)
    idempotency_key = Column(String(128), nullable=False, index=True)
    task_name = Column(String(64), nullable=False, index=True)
    status = Column(String(24), nullable=False, default=TaskStatus.PENDING.value, index=True)
    retry_count = Column(Integer, nullable=False, default=0)
    max_retries = Column(Integer, nullable=False, default=3)
    timeout_sec = Column(Integer, nullable=False, default=300)
    execution_host = Column(String(128), nullable=False, default="")
    parameters = Column(JSON, nullable=True)
    error_message = Column(Text, nullable=True)
    start_time = Column(DateTime(timezone=True), nullable=True)
    end_time = Column(DateTime(timezone=True), nullable=True)
    duration_ms = Column(Integer, nullable=True)
    created_at = Column(DateTime(timezone=True), server_default=func.now())
