#!/usr/bin/env python3
"""
Standalone entry point for AIMS Backend (PyInstaller EXE / source).

Fixes for EXE flash-exit:
  - Never use string target "app.main:app" under frozen mode
  - Catch all startup errors and pause so the console stays open
  - Write a crash log next to the EXE
  - Force SQLite + data dir next to the executable
"""
from __future__ import annotations
import logging

import os
import sys
import traceback
import ssl
import threading
import time
import urllib.request
import webbrowser
from pathlib import Path


def _base_dir() -> Path:
    # AIMS_ROOT wins over the executable location: it is what the installer, the
    # launcher and the ops scripts all set, and what makes the whole tree relocatable
    # (a support engineer can point at a copy of an installation without touching it).
    override = os.environ.get("AIMS_ROOT")
    if override:
        return Path(override).expanduser().resolve()
    if getattr(sys, "frozen", False):
        return Path(sys.executable).resolve().parent
    return Path(__file__).resolve().parent


def _bundled_pg(base: Path) -> bool:
    """Is this a managed install with its own PostgreSQL under <base>/pgsql/bin?

    Cheap test (no imports) because it decides which database the whole process
    uses: bundled PostgreSQL (offline installer) or the legacy SQLite file.
    """
    if os.environ.get("AIMS_MANAGED_RUNTIME", "").strip().lower() in ("0", "false", "no", "off"):
        return False
    if os.environ.get("AIMS_DB_MODE", "").strip().lower() in ("sqlite", "external"):
        return False
    exe = "pg_ctl.exe" if os.name == "nt" else "pg_ctl"
    bindir = os.environ.get("AIMS_PG_BINDIR")
    if bindir:
        return (Path(bindir).expanduser() / exe).is_file()
    return (base / "pgsql" / "bin" / exe).is_file()


def _pid_alive(pid: int) -> bool:
    if pid <= 0:
        return False
    if os.name == "nt":
        try:
            import ctypes

            handle = ctypes.windll.kernel32.OpenProcess(0x1000, False, pid)
            if not handle:
                return False
            try:
                code = ctypes.c_ulong()
                if not ctypes.windll.kernel32.GetExitCodeProcess(handle, ctypes.byref(code)):
                    return False
                return code.value == 259  # STILL_ACTIVE
            finally:
                ctypes.windll.kernel32.CloseHandle(handle)
        except Exception:
            return True
    try:
        os.kill(pid, 0)
        return True
    except ProcessLookupError:
        return False
    except OSError:
        return True


def _watch_parent(server) -> None:
    """启动器死了，后端必须跟着退 —— 否则会留下占着 8000 端口的孤儿进程。

    正常退出走托盘菜单，会显式通知本进程关停；这条兜底路径针对的是启动器被
    任务管理器结束、被安装程序强杀、或自身崩溃的情况。父进程一消失，这里就让
    uvicorn 正常关停（关连接池、写日志），而不是让用户下次启动时看到
    "端口被占用"却找不到是谁占的。
    """
    raw = os.environ.get("AIMS_PARENT_PID", "").strip()
    if not raw.isdigit():
        return
    parent = int(raw)
    if parent <= 0 or not _pid_alive(parent):
        return

    def loop() -> None:
        import time as _t

        while True:
            _t.sleep(3.0)
            if not _pid_alive(parent):
                print(f"启动器 (PID {parent}) 已退出，AIMS 后端随之关闭。", flush=True)
                server.should_exit = True
                return

    threading.Thread(target=loop, name="aims-parent-watchdog", daemon=True).start()


def _prepare_env(base: Path) -> None:
    """Set env BEFORE importing app modules so Settings picks them up."""
    os.chdir(base)

    if getattr(sys, "frozen", False) and hasattr(sys, "_MEIPASS"):
        meipass = str(sys._MEIPASS)
        if meipass not in sys.path:
            sys.path.insert(0, meipass)

    if str(base) not in sys.path:
        sys.path.insert(0, str(base))

    data_dir = base / "aims_data"
    data_dir.mkdir(parents=True, exist_ok=True)

    # Managed install: config/aims.env supplies DATABASE_URL etc. (applied in
    # _bootstrap_managed below). Only the legacy SQLite build defaults to a file.
    if not _bundled_pg(base):
        db_file = data_dir / "aims.db"
        db_url = "sqlite:///" + db_file.resolve().as_posix()
        os.environ.setdefault("DATABASE_URL", db_url)
    os.environ.setdefault("AUTO_INIT_DB", "true")
    # NOTE: SECRET_KEY / CORS_ORIGINS / TLS files are deliberately NOT defaulted here.
    # In development (APP_ENV != production) a missing SECRET_KEY is replaced by a random key
    # persisted next to the database, and an empty database gets a development admin
    # (ALLOW_DEV_ADMIN). In production both must be configured externally, and wildcard
    # CORS is never enabled.
    os.environ.setdefault("HOST", "127.0.0.1")
    os.environ.setdefault("PORT", "8000")


def _bootstrap_managed(base: Path):
    """Start the bundled PostgreSQL + reconcile the schema. Returns info or None."""
    if not _bundled_pg(base):
        return None
    from app.deploy import runtime

    return runtime.bootstrap(base, announce=lambda msg: print(msg, flush=True))



def _has_console() -> bool:
    """本进程是否真的有一个可用的控制台（GUI 子系统 EXE 平时没有）。"""
    if os.name != "nt":
        return sys.stdin is not None and sys.stdin.isatty()
    import ctypes

    return ctypes.windll.kernel32.GetConsoleWindow() != 0


def _attach_debug_console() -> None:
    """开发调试模式：给 GUI 子系统的 EXE 现场分配一个控制台窗口。

    触发条件（缺一不可）：打包成 EXE + 显式 AIMS_DEBUG_CONSOLE=1。
    正式用户路径（桌面快捷方式 / 启动器）永远不设这个变量，因此不会弹窗；
    开发人员用「AIMS 调试模式」快捷方式或 run_exe_debug.bat 查看输出。
    """
    if os.name != "nt":
        return  # 源码运行本来就有控制台，无需处理
    if os.environ.get("AIMS_DEBUG_CONSOLE", "").strip().lower() not in ("1", "true", "yes", "on"):
        return
    import ctypes

    kernel32 = ctypes.windll.kernel32
    if kernel32.GetConsoleWindow():
        return  # 已经有控制台（例如源码运行）：不要重复分配
    ATTACH_PARENT_PROCESS = -1
    # 优先挂到父进程（开发人员从 cmd / run_exe_debug.bat 启动 EXE）的控制台；
    # 没有父控制台（双击调试快捷方式）再现场分配一个新窗口。
    if not kernel32.AttachConsole(ATTACH_PARENT_PROCESS):
        if not kernel32.AllocConsole():
            return
    # 把标准流重新接到新控制台上；崩溃日志/uvicorn 输出恢复可见。
    try:
        sys.stdin = open("CONIN$", "r", buffering=1)
        sys.stdout = open("CONOUT$", "w", buffering=1, encoding="utf-8", errors="replace")
        sys.stderr = open("CONOUT$", "w", buffering=1, encoding="utf-8", errors="replace")
        os.dup2(sys.stdout.fileno(), 1)
        os.dup2(sys.stderr.fileno(), 2)
    except Exception:
        logging.getLogger(__name__).debug("ignored exception (best-effort path)", exc_info=True)


def _pause(msg: str = "Press Enter to exit...") -> None:
    """启动失败时停住进程让用户读到原因——但绝不能为此弹 CMD 窗口。

    * 有控制台（源码运行 / 调试模式 / 从 cmd 启动）：按回车退出；
    * GUI 子系统 EXE（正式用户路径）：用 Windows 原生 MessageBox 弹窗，
      点确定退出。原来的 `os.system("pause")` 会瞬间拉起一个 cmd.exe
      窗口，在 GUI 模式下正是"莫名其妙闪出黑框"的来源之一。

    GUI 模式下 stdout 是看不见的：如果只弹一句默认提示，用户拿到手的
    信息量为零（1.0.0 现场实测：弹窗只有 "Press Enter to exit..."，真正的
    崩溃原因全在看不见的控制台里）。所以弹窗正文 = 启动过程捕获到的输出
    （_capture_output）+ 提示语，让用户第一次就能看到失败原因。
    """
    if os.name == "nt" and not _has_console():
        try:
            import ctypes

            MB_OK, MB_ICONERROR = 0x0, 0x10
            ctypes.windll.user32.MessageBoxW(None, _pause_dialog_text(msg),
                                             "AIMS Backend", MB_OK | MB_ICONERROR)
            # 点掉弹窗后直接打开报告所在文件夹：用户不需要知道路径怎么写，
            # 也能把文件直接拖进聊天窗口发给维护者。
            if _LAST_DIAGNOSE is not None:
                try:
                    os.startfile(str(_LAST_DIAGNOSE.parent))  # noqa: S606 (Windows only)
                except Exception:
                    logging.getLogger(__name__).debug("ignored exception (best-effort path)", exc_info=True)
            return
        except Exception:
            logging.getLogger(__name__).debug("ignored exception (best-effort path)", exc_info=True)
    try:
        if sys.stdin and sys.stdin.isatty():
            input(msg)
        else:
            import time
            time.sleep(30)
    except Exception:
        try:
            import time
            time.sleep(30)
        except Exception:
            logging.getLogger(__name__).debug("ignored exception (best-effort path)", exc_info=True)


# 启动输出捕获（见 _pause / _capture_output）
_output_buffer: list[str] = []
# 捕获缓冲上限：长期运行的服务会持续写日志（uvicorn 的访问日志也走 stderr），
# 不封顶会一直涨内存。弹窗只要最近一段，超过上限就从前面丢掉。
_OUTPUT_LIMIT_CHARS = 65536


def _trim_output_buffer() -> None:
    total = sum(len(s) for s in _output_buffer)
    while total > _OUTPUT_LIMIT_CHARS and _output_buffer:
        total -= len(_output_buffer.pop(0))


class _Tee:
    """把写入复制进 _output_buffer 的流包装（模块级定义：跨调用 isinstance 才成立）。"""

    def __init__(self, *streams):
        self._streams = [s for s in streams if s is not None]

    def write(self, s):
        _output_buffer.append(s)
        _trim_output_buffer()
        for st in self._streams:
            try:
                st.write(s)
            except Exception:
                logging.getLogger(__name__).debug("ignored exception (best-effort path)", exc_info=True)
        return len(s)

    def flush(self):
        for st in self._streams:
            try:
                st.flush()
            except Exception:
                logging.getLogger(__name__).debug("ignored exception (best-effort path)", exc_info=True)

    def isatty(self):
        return False

    @property
    def encoding(self):
        for st in self._streams:
            if hasattr(st, "encoding"):
                return st.encoding
        return "utf-8"


def _output_tail(limit: int = 1500) -> str:
    """最近捕获到的输出（弹窗正文用），超长只保留尾部（最新信息最重要）。"""
    text = "".join(_output_buffer).strip()
    return text[-limit:] if len(text) > limit else text


def _pause_dialog_text(msg: str) -> str:
    """GUI 报错弹窗的正文：捕获到的输出 + 提示语。"""
    tail = _output_tail()
    return (tail + "\n\n— " + msg) if tail else msg


def _capture_output() -> None:
    """把 stdout/stderr 复制进内存缓冲。

    GUI 子系统 EXE 平时没有控制台，print 出去的排障信息用户根本看不到；
    崩溃时 _pause 用这些内容弹窗，用户才能读到真实原因而不必去翻
    aims_crash.log。已捕获的输出同时会写到原流（有的话），不影响
    调试控制台 / 文件日志 / 从 cmd 启动时的正常输出。
    """
    for name in ("stdout", "stderr"):
        cur = getattr(sys, name, None)
        if isinstance(cur, _Tee):  # 调试模式重接控制台后再调用，不重复包裹
            continue
        setattr(sys, name, _Tee(cur))


def _write_crash_log(base: Path, exc: BaseException) -> Path:
    """Write aims_crash.log; return the path actually written (or the first choice).

    Installed under Program Files the folder next to the EXE is read-only for normal
    users, so fall back to aims_data (the installer makes it writable), then to TEMP.
    """
    import tempfile

    candidates = [base / "aims_crash.log", base / "aims_data" / "aims_crash.log",
                  Path(tempfile.gettempdir()) / "aims_crash.log"]
    for log_path in candidates:
        try:
            with open(log_path, "w", encoding="utf-8") as f:
                f.write("AIMS Backend crash log\n")
                f.write("=" * 60 + "\n")
                f.write(f"executable: {sys.executable}\n")
                f.write(f"cwd: {os.getcwd()}\n")
                f.write(f"frozen: {getattr(sys, 'frozen', False)}\n")
                f.write(f"DATABASE_URL: {os.environ.get('DATABASE_URL')}\n")
                f.write(f"sys.path[:5]: {sys.path[:5]}\n\n")
                f.write(traceback.format_exc())
            return log_path
        except Exception:
            continue
    return candidates[0]


def _open_ui_window(base_url: str, settings) -> bool:
    """Open the UI in the system browser (Edge --app window when available).

    No embedded native window: everything the window needs is already on
    the computer. Always returns False — the browser runs in its own
    process, so the caller keeps waiting on the server thread until Ctrl+C.
    """
    # TLS mode: the browser shows the self-signed cert warning and the user
    # clicks through it (the HTTPS middleware rejects plaintext http with 403).
    try:
        from app.launcher import platform_win as _win

        _win.open_app_window(f"{base_url}/ui")
    except Exception:
        try:
            webbrowser.open(f"{base_url}/ui")
        except Exception:
            logging.getLogger(__name__).debug("ignored exception (best-effort path)", exc_info=True)
    return False


def _sqlite_db_path() -> Path | None:
    """The SQLite file behind DATABASE_URL, or None for other databases / in-memory."""
    url = os.environ.get("DATABASE_URL", "")
    if not url.startswith("sqlite:///"):
        return None
    raw = url[len("sqlite:///"):].split("?", 1)[0]
    if not raw or raw.startswith(":memory:"):
        return None
    return Path(raw)


def _backup_database(now: float | None = None) -> Path | None:
    """Copy the SQLite DB to <data dir>/backups/aims-YYYYmmdd-HHMMSS.db at startup.

    At most one backup per 12 h, newest AIMS_BACKUP_KEEP (default 7) are kept,
    AIMS_BACKUP_KEEP=0 turns it off. Uses sqlite3's online backup API, so the copy is
    consistent even if the file is in use. Never raises: a failed backup must not stop startup.
    """
    import sqlite3

    try:
        keep = int(os.environ.get("AIMS_BACKUP_KEEP", "7") or 0)
    except ValueError:
        keep = 7
    db = _sqlite_db_path()
    if keep <= 0 or db is None or not db.is_file() or db.stat().st_size == 0:
        return None
    now = time.time() if now is None else now
    try:
        bdir = db.parent / "backups"
        bdir.mkdir(parents=True, exist_ok=True)
        existing = sorted(bdir.glob("aims-*.db"))
        if existing and now - existing[-1].stat().st_mtime < 12 * 3600:
            return None
        dest = bdir / ("aims-" + time.strftime("%Y%m%d-%H%M%S", time.localtime(now)) + ".db")
        src = sqlite3.connect(f"file:{db.as_posix()}?mode=ro", uri=True)
        try:
            dst = sqlite3.connect(str(dest))
            try:
                src.backup(dst)
            finally:
                dst.close()
        finally:
            src.close()
        for old in sorted(bdir.glob("aims-*.db"))[:-keep]:
            try:
                old.unlink()
            except OSError:
                pass
        print(f"  Backup   : {dest}")
        return dest
    except Exception as e:  # noqa: BLE001
        print(f"  Backup skipped ({e})")
        return None


def _setup_file_logging(base: Path):
    """Also write logs to <data dir>/logs/aims.log (2 MB x 3 files); AIMS_LOG_FILE=0 disables.

    Must run AFTER uvicorn.Config(...): that call reconfigures the uvicorn loggers.
    """
    import logging
    from logging.handlers import RotatingFileHandler

    if os.environ.get("AIMS_LOG_FILE", "1").strip().lower() in ("0", "false", "no", "off"):
        return None
    db = _sqlite_db_path()
    log_dir = (db.parent if db else base / "aims_data") / "logs"
    try:
        log_dir.mkdir(parents=True, exist_ok=True)
        handler = RotatingFileHandler(log_dir / "aims.log", maxBytes=2 * 1024 * 1024,
                                      backupCount=3, encoding="utf-8")
    except Exception as e:  # noqa: BLE001
        print(f"  Log file disabled ({e})")
        return None
    handler.setFormatter(logging.Formatter("%(asctime)s [%(levelname)s] %(name)s: %(message)s"))
    # Root gets it first. uvicorn's own loggers are attached only if they do NOT propagate to
    # root (uvicorn.Config sets propagate=False for "uvicorn" and "uvicorn.access"), otherwise
    # every line would be written twice. "uvicorn.error" propagates into "uvicorn".
    handler._aims_file = True
    for name in ("", "uvicorn", "uvicorn.access"):
        lg = logging.getLogger(name)
        if name and lg.propagate:
            continue
        if not any(getattr(h, "_aims_file", False) for h in lg.handlers):
            lg.addHandler(handler)
    if logging.getLogger().level > logging.INFO or logging.getLogger().level == logging.NOTSET:
        logging.getLogger().setLevel(logging.INFO)
    return handler


_MUTEX_NAME = "AIMS-Backend-Mutex"
_MUTEX_HANDLE = None  # kept for the life of the process; Windows frees it on exit

# 最近一次生成的诊断报告（GUI 弹窗后自动打开所在文件夹，方便用户发给维护者）
_LAST_DIAGNOSE: Path | None = None


def _diagnose(base: Path, reason: str) -> Path | None:
    """启动失败时生成脱敏诊断报告。

    现场只有一句"装完打不开"时，维护者需要的不是猜，而是路径、权限、配置、
    数据库状态、端口占用和各日志尾部——全写进一个文件，用户转发即可。
    本函数失败绝不影响后续错误处理（诊断不能成为新的故障点）。
    """
    global _LAST_DIAGNOSE
    try:
        from app.deploy.diagnose import write_report

        path = write_report(base, reason=reason)
        if path is not None:
            _LAST_DIAGNOSE = path
            print(f"诊断报告: {path}")
            print("（把这份文件发给维护者即可定位；其中不含任何口令明文）")
        return path
    except Exception:
        return None


def _hold_app_mutex():
    """Windows only: create a named mutex so the installer (AppMutex in AIMS-Backend.iss)
    can tell AIMS is running and ask the user to close it before upgrading / uninstalling.
    Returns (handle, already_exists): already_exists is True when another AIMS
    process created the mutex first (ERROR_ALREADY_EXISTS). Never raises."""
    global _MUTEX_HANDLE
    if os.name != "nt":
        return None, False
    try:
        import ctypes

        kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
        _MUTEX_HANDLE = kernel32.CreateMutexW(None, False, _MUTEX_NAME)
        already = ctypes.get_last_error() == 183  # ERROR_ALREADY_EXISTS
    except Exception:  # noqa: BLE001
        _MUTEX_HANDLE = None
        already = False
    return _MUTEX_HANDLE, already


def _list_backups() -> list:
    """Automatic backups, newest first (pre-restore safety copies are not listed)."""
    db = _sqlite_db_path()
    if db is None:
        return []
    return sorted((db.parent / "backups").glob("aims-*.db"), reverse=True)


def _restore_backup(which: str = "latest") -> int:
    """`AIMS-Backend.exe restore [latest|<file name>]`: put a backup back as the live database.

    Refuses while AIMS is running. The current database is first copied to
    backups/pre-restore-<time>.db (never pruned), and the backup is verified with
    PRAGMA integrity_check before anything is replaced.
    """
    import sqlite3

    db = _sqlite_db_path()
    if db is None:
        print("Restore only works with the built-in SQLite database.")
        return 1
    port = os.environ.get("PORT", "8000")
    for scheme in ("http", "https"):
        if _probe_health(f"{scheme}://127.0.0.1:{port}", scheme) is not None:
            print(f"AIMS appears to be running on port {port}. Close it first, then run restore again.")
            return 1
    backups = _list_backups()
    if which in ("", "latest"):
        if not backups:
            print("No backups found.")
            return 1
        chosen = backups[0]
    else:
        chosen = next((b for b in backups if b.name == Path(which).name), None)
        if chosen is None:
            print(f"Backup not found: {which}  (run `backups` to list them)")
            return 1
    try:
        check = sqlite3.connect(f"file:{chosen.as_posix()}?mode=ro", uri=True)
        try:
            ok = check.execute("PRAGMA integrity_check").fetchone()[0] == "ok"
        finally:
            check.close()
    except Exception:  # noqa: BLE001
        ok = False
    if not ok:
        print(f"{chosen.name} is not a healthy SQLite database; nothing was changed.")
        return 1
    try:
        safety = None
        if db.is_file():
            safety = chosen.parent / ("pre-restore-" + time.strftime("%Y%m%d-%H%M%S") + ".db")
            src = sqlite3.connect(f"file:{db.as_posix()}?mode=ro", uri=True)
            try:
                dst = sqlite3.connect(str(safety))
                try:
                    src.backup(dst)
                finally:
                    dst.close()
            finally:
                src.close()
        tmp = db.with_name(db.name + ".restoring")
        src = sqlite3.connect(f"file:{chosen.as_posix()}?mode=ro", uri=True)
        try:
            dst = sqlite3.connect(str(tmp))
            try:
                src.backup(dst)
            finally:
                dst.close()
        finally:
            src.close()
        for side in ("-wal", "-shm"):
            try:
                os.remove(str(db) + side)
            except OSError:
                pass
        os.replace(tmp, db)
    except Exception as e:  # noqa: BLE001
        print(f"Restore failed ({e}); the original database was not replaced.")
        return 1
    print(f"Restored {chosen.name} -> {db}")
    if safety is not None:
        print(f"Previous database kept as {safety}")
    return 0


def _probe_health(base_url: str, scheme: str, timeout: float = 0.5):
    """GET {base_url}/health without any proxy (a system proxy would break localhost).

    Returns the parsed JSON dict (``{}`` if the body is not JSON) when something answers
    200, otherwise None. /health needs no auth and is exempt from HTTPS enforcement, so
    this also works in TLS mode (self-signed cert accepted for this local probe only).
    """
    import ipaddress
    import json
    import urllib.parse

    try:
        handlers = [urllib.request.ProxyHandler({})]
        if scheme == "https":
            # 安全报告 L-01：只有回环地址才跳过证书校验；其它地址用默认校验
            # 上下文。探针只探本机（127.0.0.1），所以正常路径仍是跳过校验。
            host = (urllib.parse.urlparse(base_url).hostname or "").lower()
            loopback = host in {"localhost", "127.0.0.1", "::1"}
            if not loopback:
                try:
                    loopback = ipaddress.ip_address(host).is_loopback
                except ValueError:
                    loopback = False
            context = (
                ssl._create_unverified_context()
                if loopback
                else ssl.create_default_context()
            )
            handlers.append(urllib.request.HTTPSHandler(context=context))
        opener = urllib.request.build_opener(*handlers)
        with opener.open(urllib.request.Request(base_url + "/health"), timeout=timeout) as r:
            if r.status != 200:
                return None
            try:
                data = json.loads(r.read().decode("utf-8", "replace"))
            except Exception:
                data = {}
            return data if isinstance(data, dict) else {}
    except Exception:
        return None


def _install_thread_hook() -> None:
    """线程里未捕获的异常也要留下痕迹。

    uvicorn 的 `Server.run` 在 lifespan 启动失败时调用 `sys.exit(1)`——在工作
    线程里这是"静默死亡"：主线程只看到 server_thread 不再存活，用户看到的是
    "服务没能启动"，真正原因（数据库连不上、迁移失败、端口被抢）藏在 uvicorn
    的日志里。把 SystemExit 与其它异常都打到 stdout（GUI 模式下会被
    _capture_output 捕获进弹窗），排障时就不会只剩一句 "stopped right after starting"。
    """
    def hook(args) -> None:
        try:
            if args.exc_type is SystemExit:
                print(f"服务线程退出：SystemExit({args.exc_value})", flush=True)
                return
            print("服务线程异常：", flush=True)
            traceback.print_exception(args.exc_type, args.exc_value, args.exc_traceback)
        except Exception:
            logging.getLogger(__name__).debug("ignored exception (best-effort path)", exc_info=True)

    try:
        threading.excepthook = hook
    except Exception:  # pragma: no cover - 极老 Python / 受限环境
        logging.getLogger(__name__).debug("ignored exception (best-effort path)", exc_info=True)


def main() -> int:
    # GUI 子系统 EXE：显式调试模式（AIMS_DEBUG_CONSOLE=1）时先分配控制台，
    # 让部署/启动阶段的 print 与 traceback 恢复可见；普通用户路径不设该变量。
    if getattr(sys, "frozen", False):
        _attach_debug_console()
    # 越早捕获越好：main 里任何 print 出来的排障信息，GUI 模式崩溃时都要能进弹窗
    _capture_output()
    _install_thread_hook()
    base = _base_dir()

    # `AIMS-Backend.exe deploy <cmd>` — installer / operations CLI. Handled before
    # _prepare_env so it can drive the cluster without the app's defaults in the way.
    if len(sys.argv) > 1 and sys.argv[1] == "deploy":
        os.chdir(base)
        for p in ({str(base), str(getattr(sys, "_MEIPASS", ""))} - {""}):
            if p not in sys.path:
                sys.path.insert(0, p)
        from app.deploy.cli import main as deploy_main
        return deploy_main(sys.argv[2:])

    _prepare_env(base)

    # 子命令(不启动服务): setup 向导 / 用户管理 / 生成密钥。
    # 合并自 secure 包 run_standalone.py 的分发, 接在 0.5.0 的 app.cli 包上。
    if len(sys.argv) > 1:
        cmd = sys.argv[1]
        if cmd == "diagnose":
            # 启动失败后按这个命令跑一次，得到一份可直接转发的脱敏报告；
            # 它不启动数据库、不监听端口，只收集事实。
            from app.deploy.diagnose import collect, render, write_report

            print(render(collect(base, reason="手动执行 diagnose")))
            path = write_report(base, reason="手动执行 diagnose")
            if path is not None:
                print(f"\n已保存：{path}")
            return 0
        if cmd == "setup":
            from app.cli.setup import main as setup_main
            return setup_main(sys.argv[2:], base=base)
        if cmd == "generate-secret":
            import secrets
            print(secrets.token_urlsafe(64))
            return 0
        if cmd in ("backups", "restore") and _bundled_pg(base):
            # Managed install: backups are pg_dump archives, handled by app/deploy.
            from app.deploy.cli import main as deploy_main
            return deploy_main([cmd] + sys.argv[2:])
        if cmd == "backups":
            items = _list_backups()
            if not items:
                print("No backups yet (they are created automatically at startup).")
            for b in items:
                print(f"{b.name}  {time.strftime('%Y-%m-%d %H:%M', time.localtime(b.stat().st_mtime))}  {b.stat().st_size // 1024} KB")
            return 0
        if cmd == "restore":
            return _restore_backup(sys.argv[2] if len(sys.argv) > 2 else "latest")
        if cmd in ("create-admin", "reset-password", "activate", "list"):
            from app.cli.manage_users import main as manage_users_main
            return manage_users_main()

    print("=" * 60)
    print("  AIMS Backend — starting...")
    print(f"  Base dir : {base}")
    print("=" * 60)
    print()

    # Bundled PostgreSQL: start it and bring the schema up to date before the app
    # imports (Settings reads DATABASE_URL at import time).
    runtime_info = None
    try:
        runtime_info = _bootstrap_managed(base)
    except Exception as exc:  # noqa: BLE001  (DeploymentError carries the user-facing text)
        print("\n" + "!" * 60)
        print("  数据库启动失败 — AIMS 无法运行")
        print("!" * 60)
        print(str(exc))
        detail = ""
        try:
            from app.deploy import runtime as rt
            from app.deploy.paths import load_layout

            detail = rt.diagnostic_tail(load_layout(base))
        except Exception:
            logging.getLogger(__name__).debug("ignored exception (best-effort path)", exc_info=True)
        if detail:
            print("\n最近的日志：\n" + detail)
        _diagnose(base, f"数据库启动失败：{exc}")
        if os.name == "nt":
            try:
                from app.deploy import runtime as rt

                rt.show_error("AIMS Backend — 数据库启动失败", str(exc))
            except Exception:
                logging.getLogger(__name__).debug("ignored exception (best-effort path)", exc_info=True)
        return 3

    print(f"  Database : {os.environ.get('DATABASE_URL')}")
    print()

    try:
        # Rebuild Settings from env we just set (before any DB access)
        from app.core.config import reload_settings
        settings = reload_settings()
        import app.core.config as config_mod
        config_mod.settings = settings

        from app.main import app
        import uvicorn

        host = settings.HOST or "127.0.0.1"
        port = int(settings.PORT or 8000)
        # direct TLS (uvicorn terminates) or behind a trusted TLS proxy => advertise https
        scheme = "https" if (settings.tls_direct or settings.https_required) else "http"
        base_url = f"{scheme}://127.0.0.1:{port}"

        print(f"  App      : {settings.APP_NAME}")
        print(f"  UI       : {base_url}/ui")
        if settings.docs_enabled:
            print(f"  API Docs : {base_url}/docs")
        print(f"  Health   : {base_url}/health")
        print("=" * 60)
        print("Press Ctrl+C to stop the server.")
        print()

        # Single instance: if an AIMS server already answers on this port (the user double-clicked
        # twice), do not start a second server (it would die with "address already in use");
        # just show a window onto the running one. We do not own that server, so we never stop it.
        # Claim the mutex before probing the port: the probe needs the first
        # instance's /health to answer, so two near-simultaneous starts would
        # both probe empty and race to bind the port.
        _mutex_handle, _mutex_exists = _hold_app_mutex()
        if _mutex_exists:
            for _ in range(60):  # the first instance may still be starting; wait up to 30s
                if _probe_health(base_url, scheme) is not None:
                    break
                time.sleep(0.5)
            print(f"{settings.APP_NAME} is already running (or starting) at {base_url}; opening it instead of starting a second server.")
            if os.environ.get("AIMS_OPEN_BROWSER", "1") == "1":
                _open_ui_window(base_url, settings)
            return 0

        existing = _probe_health(base_url, scheme)
        if existing is not None:
            if existing.get("app") == settings.APP_NAME:
                print(f"{settings.APP_NAME} is already running at {base_url}; opening it instead of starting a second server.")
                if os.environ.get("AIMS_OPEN_BROWSER", "1") == "1":
                    _open_ui_window(base_url, settings)
                return 0
            print(f"Port {port} is already used by another service. Set PORT in .env (or free the port) and start again.")
            _diagnose(base, f"端口 {port} 被其他服务占用")
            if getattr(sys, "frozen", False):
                _pause()
            return 1

        # (mutex already claimed above, before the single-instance probe)
        _backup_database()  # before anything touches the DB (after the single-instance check)

        # AIMS_OPEN_BROWSER semantics: "1" (default) = open the UI in the
        # system browser (Edge --app window when available); "0" = open
        # nothing, just serve (headless / remote use).
        # Pass app object, NOT "app.main:app" string (breaks in frozen EXE)
        tls_kwargs = {}
        if settings.tls_direct:
            tls_kwargs = {"ssl_certfile": settings.SSL_CERTFILE, "ssl_keyfile": settings.SSL_KEYFILE}
        config = uvicorn.Config(
            app,
            host=host,
            port=port,
            reload=False,
            log_level="info",
            workers=1,
            # X-Forwarded-Proto/For are honoured ONLY from these peers (TLS-terminating proxy)
            proxy_headers=True,
            forwarded_allow_ips=",".join(settings.trusted_proxy_list) or "127.0.0.1",
            **tls_kwargs,
        )
        server = uvicorn.Server(config)
        _setup_file_logging(base)

        # uvicorn runs in a daemon thread; the main thread waits for the
        # server below until Ctrl+C. (Same pattern as the sing-box generator.)
        server_thread = threading.Thread(target=server.run, daemon=True)
        server_thread.start()
        _watch_parent(server)

        # Wait until the server really answers /health (max 15 s, no proxy:
        # a system proxy would break localhost). Same pattern as sing-box
        # (app.py:285-296). /health needs no auth and is exempt from HTTPS
        # enforcement, so this also works in TLS mode.
        healthy = False
        deadline = time.time() + 15
        while time.time() < deadline:
            if not server_thread.is_alive():
                break  # uvicorn exited already (e.g. port in use): no point waiting 15 s
            if _probe_health(base_url, scheme) is not None:
                healthy = True
                break
            time.sleep(0.15)
        if not healthy:
            if not server_thread.is_alive():
                print(f"The server stopped right after starting. Most likely port {port} is already in use "
                      "by another program: set PORT in .env or free the port. See the messages above.")
            else:
                print("Server did not become ready in 15 s.")
                print(f"If it actually started, open manually: {base_url}/ui")
            server.should_exit = True
            _diagnose(base, f"服务未能在 15 秒内就绪（端口 {port}）")
            if getattr(sys, "frozen", False):
                _pause()  # keep the console open so a double-click user can read the message
            return 1

        if os.environ.get("AIMS_OPEN_BROWSER", "1") == "1":
            _open_ui_window(base_url, settings)
        # The browser runs in its own process: wait for the server thread
        # until Ctrl+C, exactly like the old blocking uvicorn.run().
        try:
            while server_thread.is_alive():
                server_thread.join(timeout=1)
        except KeyboardInterrupt:
            print("\nServer stopped.")
        # The wait loop ended: stop the server.
        server.should_exit = True
        server_thread.join(timeout=5)
        if runtime_info and runtime_info.get("managed"):
            # Only stops PostgreSQL in process mode (service-mode clusters stay up).
            try:
                from app.deploy import runtime as rt

                rt.shutdown(base, started_here=bool(runtime_info.get("started_here")))
            except Exception:
                logging.getLogger(__name__).debug("ignored exception (best-effort path)", exc_info=True)
        return 0

    except KeyboardInterrupt:
        print("\nServer stopped.")
        return 0
    except ValueError as exc:
        # Settings validation failed (missing/weak SECRET_KEY, wildcard CORS, no HTTPS in
        # production ...). Show the reason plainly instead of a stack trace.
        print("\n" + "!" * 60)
        print("  CONFIGURATION ERROR — refusing to start")
        print("!" * 60)
        print(str(exc))
        print()
        print("Provide the settings via environment variables or an untracked .env file")
        print("next to the executable (see .env.example). Generate a SECRET_KEY with:")
        print("  python -m app.cli gen-secret")
        print("Or run the one-step setup wizard (key + HTTPS cert + first admin):")
        print("  python run_standalone.py setup")
        _diagnose(base, f"配置校验失败：{exc}")
        _pause()
        return 2
    except Exception as exc:
        print("\n" + "!" * 60)
        print("  STARTUP FAILED")
        print("!" * 60)
        traceback.print_exc()
        log_path = _write_crash_log(base, exc)
        print()
        print(f"Crash log: {log_path}")
        print("Common fixes:")
        print("  1. Check the message above and your .env / environment variables")
        print("  2. Ensure port 8000 is free")
        print("  3. Run from cmd:  AIMS-Backend.exe")
        print("  4. Re-build with build_exe.bat")
        print("!" * 60)
        _diagnose(base, f"启动异常：{exc.__class__.__name__}: {exc}")
        _pause()
        return 1


if __name__ == "__main__":
    try:
        code = main()
    except Exception:
        traceback.print_exc()
        try:
            _write_crash_log(_base_dir(), Exception("top-level"))
        except Exception:
            logging.getLogger(__name__).debug("ignored exception (best-effort path)", exc_info=True)
        try:
            _diagnose(_base_dir(), "顶层未捕获异常")
        except Exception:
            logging.getLogger(__name__).debug("ignored exception (best-effort path)", exc_info=True)
        _pause()
        code = 1
    sys.exit(code)
