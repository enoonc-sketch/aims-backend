"""子进程盯守辅助（阶段 F：自 app/launcher/main.py 的 App 拆出）。

后端进程的启停本体仍在 supervisor.py；这里只放与 App 状态无关的
进程等待逻辑（浏览器窗口进程的关闭盯守）。
"""
from __future__ import annotations

import logging
import threading
import time
from typing import Callable

logger = logging.getLogger("aims.launcher")


def watch_browser_window(proc, is_exit: Callable[[], bool], on_closed: Callable[[], None]) -> None:
    """浏览器窗口模式：盯着浏览器进程，窗口关了（且不是启动后几秒内的
    “交接退出”）就回调 on_closed（按“最小化到托盘”提醒一次）。"""

    def _wait() -> None:
        started = time.time()
        try:
            proc.wait()
        except Exception:  # noqa: BLE001
            return
        if is_exit():
            return
        if time.time() - started < 5.0:
            return  # 新进程立刻退出 = 把请求交给已在跑的浏览器，不是用户关窗口
        on_closed()

    threading.Thread(target=_wait, name="aims-browser-window-watch", daemon=True).start()
