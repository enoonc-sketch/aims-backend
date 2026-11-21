"""托盘新增功能（补丁 1.0.14-p1）：服务状态 / 异常提醒 / 暂停通知 / 只看严重 / 快速自检 / 高级设置入口。"""
import json
import threading
import time
import types
from pathlib import Path

from app.launcher import main as lm
from app.launcher import platform_win as win
from app.launcher.main import App, load_launcher_prefs


class _Icon:
    def __init__(self):
        self.notes = []
        self.title = ""

    def update_menu(self):
        pass


class _Sup:
    def __init__(self, tmp):
        self.layout = types.SimpleNamespace(data_dir=tmp, logs_dir=tmp, backups_dir=tmp / "bk")
        self.api_port = 1
        self.pg = None
        self.launcher_token = "tok"

    def ui_url(self):
        return "http://127.0.0.1:8000/ui"


def _app(tmp_path, **prefs):
    app = App.__new__(App)
    app.icon = _Icon()
    app._hotkey_listener = None
    app._ui_state = None
    app._alarms = None
    app._alarm_baseline = None
    app._exit = threading.Event()
    app.supervisor = _Sup(tmp_path)
    app.prefs_path = tmp_path / "launcher.json"
    app.prefs = load_launcher_prefs(app.prefs_path)
    app.prefs.update(prefs)
    return app


def _capture_notify(monkeypatch):
    out = []
    monkeypatch.setattr(win, "notify", lambda icon, title, text: out.append((title, text)))
    return out


def test_prefs_defaults_and_bad_values(tmp_path):
    p = tmp_path / "launcher.json"
    p.write_text(json.dumps({"alarm_critical_only": "yes", "alarm_snooze_until": -1, "health_notify": False}))
    prefs = load_launcher_prefs(p)
    assert prefs["alarm_critical_only"] is False and prefs["alarm_snooze_until"] == 0 and prefs["health_notify"] is False


def test_health_notifies_once_on_down_and_once_on_recover(tmp_path, monkeypatch):
    notes = _capture_notify(monkeypatch)
    app = _app(tmp_path)
    app._track_health(False)
    app._track_health(False)
    assert notes == [], "短暂失败不报警"
    app._track_health(False)
    app._track_health(False)
    assert [n[0] for n in notes] == ["AIMS 服务无响应"]
    assert app._service_text() == "服务状态：后端无响应"
    assert "服务无响应" in app._tray_title()
    app._track_health(True)
    app._track_health(True)
    assert [n[1] for n in notes][-1] == "AIMS 服务已恢复正常" and len(notes) == 2


def test_health_notify_can_be_turned_off(tmp_path, monkeypatch):
    notes = _capture_notify(monkeypatch)
    app = _app(tmp_path, health_notify=False)
    for _ in range(5):
        app._track_health(False)
    assert notes == [] and app._service_text() == "服务状态：后端无响应"


def test_snooze_blocks_alarm_bubbles_and_expires(tmp_path, monkeypatch):
    app = _app(tmp_path)
    app._menu_toggle_snooze()
    assert app._snooze_remaining() > 3500
    assert app._snooze_text().startswith("恢复报警通知")
    assert "通知已暂停" in app._tray_title()
    assert app._alarm_notify_allowed([{"severity": "critical"}]) is False
    assert json.loads(app.prefs_path.read_text())["alarm_snooze_until"] > time.time()
    app.prefs["alarm_snooze_until"] = time.time() - 1      # 到期自动恢复
    assert app._alarm_notify_allowed([{"severity": "warning"}]) is True
    assert app._snooze_text() == "暂停报警通知 1 小时"
    app._menu_toggle_snooze()
    app._menu_toggle_snooze()
    assert app._snooze_remaining() == 0


def test_critical_only_filters(tmp_path):
    app = _app(tmp_path, alarm_critical_only=True)
    fresh = [{"severity": "warning"}, {"severity": "critical", "message": "x"}]
    assert app._alarm_notify_allowed(fresh) is True and fresh == [{"severity": "critical", "message": "x"}]
    assert app._alarm_notify_allowed([{"severity": "warning"}]) is False


def test_handle_alarms_uses_filters(tmp_path, monkeypatch):
    notes = _capture_notify(monkeypatch)
    app = _app(tmp_path, alarm_critical_only=True)
    app._handle_alarms({"active": 0, "max_id": 1, "latest": []})
    app._handle_alarms({"active": 1, "max_id": 2, "latest": [{"id": 2, "severity": "warning", "message": "w"}]})
    assert notes == []
    app._handle_alarms({"active": 2, "max_id": 3, "latest": [{"id": 3, "severity": "critical", "message": "c"}]})
    assert notes and notes[-1][0] == "AIMS 严重报警"


def test_advanced_menu_opens_deep_link(tmp_path, monkeypatch):
    opened = []
    monkeypatch.setattr(win, "open_app_window", lambda url: opened.append(url))
    _app(tmp_path)._menu_open_advanced()
    assert opened == ["http://127.0.0.1:8000/ui#sys/advanced"]


def test_self_test_reports_each_check(tmp_path, monkeypatch):
    shown = []
    monkeypatch.setattr(win, "message_box", lambda title, text, error=False: shown.append((title, text, error)))
    app = _app(tmp_path)
    app._alarms = {"active": 2, "critical": 1}
    app._menu_self_test()      # api_port=1：后端必然连不上
    title, text, error = shown[0]
    assert title == "AIMS 快速自检" and error is True
    for frag in ("后端：无响应", "数据库：就绪", "数据盘剩余", "最近备份：没有备份文件", "未处理报警：2 条（严重 1）"):
        assert frag in text, frag


# ------------------------------------------------------------- 最近报警（补丁 1.0.14-p1）
def _alarms(n_active, latest):
    return {"active": n_active, "critical": sum(1 for a in latest if a["severity"] == "critical"),
            "max_id": max([a["id"] for a in latest] or [0]), "latest": latest}


def _texts(app):
    from app.launcher.tray_win32 import Menu
    out = []
    for it in app.menu_items():
        if it is Menu.SEPARATOR:
            out.append("SEPARATOR")
        else:
            out.append(it.text(None) if callable(it.text) else it.text)
    return out


def test_recent_alarms_hidden_when_none(tmp_path):
    app = _app(tmp_path)
    assert app._recent_alarm_items() == []
    app._alarms = _alarms(0, [])
    assert app._recent_alarm_items() == []


def test_recent_alarms_listed_after_summary_line(tmp_path):
    app = _app(tmp_path)
    app._alarms = _alarms(7, [
        {"id": 9, "severity": "critical", "message": "温度过高\n请检查", "device_code": "GC-01",
         "component": "CH4", "triggered_at": "2026-11-22T01:05:00+00:00"},
        {"id": 8, "severity": "warning", "message": "压力偏低", "device_id": 3},
    ])
    texts = _texts(app)
    i = texts.index("当前报警：7 条未处理（严重 1）")
    first, second, more = texts[i + 1], texts[i + 2], texts[i + 3]
    assert first.strip().startswith("🔴") and "GC-01/CH4" in first and "温度过高 请检查" in first
    assert second.strip().startswith("🟡") and "设备#3" in second
    assert "另有 5 条" in more
    assert texts[i + 4] == "    登录后可在此确认报警"
    assert texts[i + 5] == "服务状态：运行正常"


def test_recent_alarm_label_is_truncated():
    label = App._recent_alarm_label({"severity": "warning", "message": "长" * 200, "device_code": "X"})
    assert len(label) == 60 and label.endswith("…")


def test_click_recent_alarm_opens_device(tmp_path, monkeypatch):
    opened = []
    monkeypatch.setattr(win, "open_app_window", lambda url: opened.append(url))
    app = _app(tmp_path)
    app._alarms = _alarms(2, [{"id": 2, "severity": "critical", "message": "a", "device_code": "GC 01/#"},
                              {"id": 1, "severity": "warning", "message": "b"}])
    items = app._recent_alarm_items()
    items[0].action()
    items[1].action()
    assert opened == ["http://127.0.0.1:8000/ui#dev/GC%2001%2F%23", "http://127.0.0.1:8000/ui#alarm"]


def test_frontend_handles_device_deep_link():
    html = (Path(__file__).resolve().parents[1] / "frontend.html").read_text(encoding="utf-8")
    assert "if (page === 'dev' && tab) aimsFocusDevice(tab);" in html
    assert "function aimsFocusDevice(code)" in html
    assert "if (tb && p === 'dev') aimsFocusDevice(tb);" in html, "未登录先登录，登录后仍要跳到设备"


# ------------------------------------------------------------- 一键确认报警
def _two_alarms():
    return _alarms(3, [{"id": 5, "severity": "critical", "message": "a", "device_code": "D"},
                       {"id": 4, "severity": "warning", "message": "b", "device_code": "D"}])


def test_ack_item_depends_on_login_and_permission(tmp_path):
    app = _app(tmp_path)
    app._alarms = _two_alarms()
    app._ui_state = {"logged_in": True, "username": "ops", "can_ack_alarms": False}
    last = app._recent_alarm_items()[-1]
    assert last.text == "    当前账号无确认报警权限" and last.enabled is False
    app._ui_state = {"logged_in": True, "username": "ops", "can_ack_alarms": True}
    last = app._recent_alarm_items()[-1]
    assert last.text == "    ✔ 确认以上 2 条报警（ops）" and last.runnable


def test_ack_posts_listed_ids_and_refreshes(tmp_path, monkeypatch):
    app = _app(tmp_path)
    app.supervisor.launcher_token = "tok"
    app._alarms = _two_alarms()
    app._ui_state = {"logged_in": True, "username": "ops", "can_ack_alarms": True}
    posted, notes, refreshed = [], [], []
    monkeypatch.setattr(win, "ask_yes_no", lambda *a: True)
    monkeypatch.setattr(win, "notify", lambda icon, title, text: notes.append(text))
    monkeypatch.setattr(app, "_post_launcher", lambda path, body: (posted.append((path, body)) or
                        (200, {"acknowledged": [5], "skipped": [4], "by": "ops"})))
    monkeypatch.setattr(app, "_refresh_ui_state", lambda with_alarms=False: refreshed.append(with_alarms))
    app._recent_alarm_items()[-1].action()
    assert posted == [("/auth/ui-state/alarms/ack", {"ids": [5, 4]})]
    assert notes and "已确认 1 条" in notes[0] and "1 条已被他人处理" in notes[0]
    assert refreshed == [True]


def test_ack_cancelled_or_409(tmp_path, monkeypatch):
    app = _app(tmp_path)
    shown, posted = [], []
    monkeypatch.setattr(win, "ask_yes_no", lambda *a: False)
    monkeypatch.setattr(app, "_post_launcher", lambda p, b: posted.append(1) or (200, {}))
    app._menu_ack_alarms([1])
    assert posted == [], "用户取消就不发请求"
    monkeypatch.setattr(win, "ask_yes_no", lambda *a: True)
    monkeypatch.setattr(win, "message_box", lambda title, text, error=False: shown.append((title, error)))
    monkeypatch.setattr(app, "_post_launcher", lambda p, b: (409, {"detail": "界面未登录"}))
    app._menu_ack_alarms([1])
    assert shown == [("无法确认", True)]
