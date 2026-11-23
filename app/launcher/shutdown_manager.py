"""优雅停机（阶段 F：自 app/launcher/main.py 的 App 拆出）。

- install_graceful_signal_handlers：SIGTERM/SIGINT 转 KeyboardInterrupt，
  让无托盘模式的收尾逻辑一定跑到，避免留孤儿后端进程占端口；
- shutdown_app：托盘「退出程序」的收尾顺序（置退出事件 → 停热键 →
  停托盘图标 → Supervisor 关停），与拆分前逐字一致。
"""
from __future__ import annotations

import logging
import signal

logger = logging.getLogger("aims.launcher")


def install_graceful_signal_handlers() -> None:
    """Windows 上服务管理器/taskkill 发的是 SIGTERM（TerminateProcess 则是硬杀），
    这里统一转成 KeyboardInterrupt，让调用方的 finally 收尾逻辑一定跑到。"""

    def _graceful(_sig, _frm):
        raise KeyboardInterrupt

    for sig in (getattr(signal, "SIGTERM", None), getattr(signal, "SIGINT", None)):
        if sig is not None:
            try:
                signal.signal(sig, _graceful)
            except (ValueError, OSError):
                pass


def shutdown_app(app) -> None:
    """App 的统一退出收尾（托盘退出 / 无托盘 Ctrl+C 共用）。"""
    app._exit.set()
    if app._hotkey_listener is not None:
        try:
            app._hotkey_listener.stop()
        except Exception:  # noqa: BLE001
            pass
        app._hotkey_listener = None
    if app.icon is not None:
        try:
            app.icon.stop()
        except Exception:  # noqa: BLE001
            pass
    try:
        app.supervisor.shutdown()
    except Exception:  # noqa: BLE001
        logger.exception("shutdown error")
    logger.info("launcher exited")
