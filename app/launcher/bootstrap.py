"""启动器引导层（阶段 F：自 app/launcher/main.py 拆出）。

偏好文件读写、日志初始化、启动画面与版本号——与托盘/进程管理无关的
启动前置件。main.py 通过 re-export 保持原导入路径不变。
"""
from __future__ import annotations

import json
import logging
import sys
from pathlib import Path

from app.launcher import PRODUCT_NAME
from app.launcher import platform_win as win

logger = logging.getLogger("aims.launcher")


LAUNCHER_PREFS_NAME = "launcher.json"
DEFAULT_TOGGLE_HOTKEY = "ctrl+alt+a"


def load_launcher_prefs(path: Path) -> dict:
    """读启动器偏好：文件缺失/损坏/值非法时回默认值，绝不因偏好文件坏了而起不来。"""
    prefs = {"close_to_tray_notified": False, "toggle_hotkey": DEFAULT_TOGGLE_HOTKEY, "alarm_notify": True}
    try:
        data = json.loads(Path(path).read_text(encoding="utf-8"))
        if isinstance(data, dict):
            if isinstance(data.get("close_to_tray_notified"), bool):
                prefs["close_to_tray_notified"] = data["close_to_tray_notified"]
            if isinstance(data.get("alarm_notify"), bool):
                prefs["alarm_notify"] = data["alarm_notify"]
            hotkey = data.get("toggle_hotkey")
            if isinstance(hotkey, str) and win.parse_hotkey(hotkey):
                prefs["toggle_hotkey"] = hotkey.strip().lower()
    except Exception:  # noqa: BLE001
        pass
    return prefs


def save_launcher_prefs(path: Path, prefs: dict) -> bool:
    try:
        Path(path).parent.mkdir(parents=True, exist_ok=True)
        Path(path).write_text(json.dumps(prefs, ensure_ascii=False, indent=2),
                              encoding="utf-8")
        return True
    except Exception:  # noqa: BLE001
        logger.warning("could not save launcher prefs: %s", path)
        return False


def _setup_logging(root: Path) -> Path:
    log_dir = root / "aims_data" / "logs"
    log_path = log_dir / "launcher.log"
    # main() 和 App() 都会调用：只装一次 handler，否则每行日志写两遍。
    if getattr(_setup_logging, "_done", False):
        return log_path
    try:
        log_dir.mkdir(parents=True, exist_ok=True)
        handler = logging.FileHandler(log_path, encoding="utf-8")
        handler.setFormatter(logging.Formatter("%(asctime)s [%(levelname)s] %(name)s: %(message)s"))
        root_logger = logging.getLogger()
        root_logger.setLevel(logging.INFO)
        root_logger.addHandler(handler)
        if not getattr(sys, "frozen", False):
            root_logger.addHandler(logging.StreamHandler(sys.stdout))
        _setup_logging._done = True  # type: ignore[attr-defined]
        return log_path
    except Exception:  # noqa: BLE001
        logging.basicConfig(level=logging.INFO)
        return log_path


class Splash:
    """极简启动画面（tkinter 可用时）。没有 tk 就纯日志，不影响启动。"""

    def __init__(self, title: str = PRODUCT_NAME) -> None:
        self.root = None
        self.label = None
        try:
            import tkinter as tk

            self.root = tk.Tk()
            self.root.title(title)
            self.root.overrideredirect(True)
            self.root.attributes("-topmost", True)
            width, height = 460, 150
            x = (self.root.winfo_screenwidth() - width) // 2
            y = (self.root.winfo_screenheight() - height) // 2
            self.root.geometry(f"{width}x{height}+{x}+{y}")
            self.root.configure(bg="#0f172a")
            tk.Label(self.root, text="AIMS 设备智能运维系统", bg="#0f172a", fg="#ffffff",
                     font=("Microsoft YaHei UI", 15, "bold")).pack(pady=(28, 6))
            self.label = tk.Label(self.root, text="正在启动……", bg="#0f172a", fg="#93c5fd",
                                  font=("Microsoft YaHei UI", 9))
            self.label.pack()
            tk.Label(self.root, text="本窗口会在启动完成后自动关闭", bg="#0f172a", fg="#475569",
                     font=("Microsoft YaHei UI", 8)).pack(pady=(18, 0))
            self.root.update()
        except Exception:  # noqa: BLE001
            self.root = None

    def set(self, text: str) -> None:
        if self.root is None:
            return
        try:
            self.label.config(text=text.strip())
            self.root.update()
        except Exception:  # noqa: BLE001
            self.root = None

    def close(self) -> None:
        if self.root is None:
            return
        try:
            self.root.destroy()
        except Exception:  # noqa: BLE001
            pass
        self.root = None


def _version() -> str:
    try:
        from app.deploy import APP_VERSION

        return APP_VERSION
    except Exception:  # noqa: BLE001
        return "0.0.0"
