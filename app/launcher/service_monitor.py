"""后端看门狗（阶段 F：自 app/launcher/main.py 的 App 拆出）。

职责不变：后端进程异常退出时按策略有限次自愈（快速崩溃指数退避，
超过上限止损并告知用户），避免"崩溃-重启"死循环。策略是纯函数，
与 App._restart_policy 的历史语义逐字一致。
"""
from __future__ import annotations

import logging
import threading
import time
from typing import Callable, Optional

logger = logging.getLogger("aims.launcher")

MAX_BACKEND_RESTARTS = 3
QUICK_CRASH_SECONDS = 60.0


def restart_policy(restarts: int, since_last_start: float,
                   max_restarts: int = MAX_BACKEND_RESTARTS,
                   quick_crash_seconds: float = QUICK_CRASH_SECONDS) -> tuple[str, float]:
    """崩溃后的处置策略（纯函数，便于测试）。

    返回 ("restart", 延迟秒数) 或 ("give_up", 0)。
    """
    if restarts >= max_restarts:
        return ("give_up", 0.0)
    if since_last_start < quick_crash_seconds:
        # 1.5s / 3s / 6s 退避：给瞬时故障（端口抢占、OOM 回收）留出恢复时间
        return ("restart", 1.5 * (2 ** restarts))
    return ("restart", 2.0)


class BackendWatchdog:
    """盯后端子进程的守护线程：崩溃自愈、超限止损。

    通过回调与 App 解耦：get_proc 取当前后端进程、restart 拉起后端、
    on_give_up 止损通知、notify 自愈成功通知、is_exit 查退出事件。
    """

    def __init__(
        self,
        *,
        get_proc: Callable[[], object],
        restart: Callable[[], None],
        on_give_up: Callable[[int, object], None],
        is_exit: Callable[[], bool],
        notify: Optional[Callable[[], None]] = None,
        max_restarts: int = MAX_BACKEND_RESTARTS,
        quick_crash_seconds: float = QUICK_CRASH_SECONDS,
    ) -> None:
        self._get_proc = get_proc
        self._restart = restart
        self._on_give_up = on_give_up
        self._is_exit = is_exit
        self._notify = notify
        self._max_restarts = max_restarts
        self._quick_crash_seconds = quick_crash_seconds

    def start(self) -> None:
        threading.Thread(target=self.run, name="aims-backend-watchdog", daemon=True).start()

    def run(self) -> None:
        restarts = 0
        started_at = time.time()
        while not self._is_exit():
            time.sleep(2.0)
            if self._is_exit():
                return
            proc = self._get_proc()
            if proc is None or proc.poll() is None:
                continue
            code = proc.returncode
            action, delay = restart_policy(
                restarts, time.time() - started_at,
                max_restarts=self._max_restarts,
                quick_crash_seconds=self._quick_crash_seconds,
            )
            logger.error("backend exited unexpectedly (code=%s); policy=%s delay=%.1fs restarts=%s",
                         code, action, delay, restarts)
            if action == "give_up":
                self._on_give_up(restarts, code)
                return
            time.sleep(delay)
            if self._is_exit():
                return
            try:
                self._restart()
            except Exception as exc:  # noqa: BLE001  (SupervisorError 已含日志尾巴)
                logger.error("backend auto-restart failed: %s", exc)
                restarts += 1
                started_at = time.time()
                continue
            restarts += 1
            started_at = time.time()
            logger.info("backend auto-restarted (attempt %s)", restarts)
            if self._notify is not None:
                try:
                    self._notify()
                except Exception:  # noqa: BLE001
                    pass
