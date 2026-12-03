// AIMS Qt frontend — Industrial HMI MainWindow:
// Top SCADA status bar (live alarm counter, connection health, operator chip,
// theme switch, refresh), styled sidebar navigation, 14 stacked pages,
// operator keyboard shortcuts (F5, Ctrl+1..9, Ctrl+T), window state persistence,
// system tray with alarm status, and session-expiry / RBAC enforcement.
#pragma once
#include <QLabel>
#include <QListWidget>
#include <QMainWindow>
#include <QPushButton>
#include <QStackedWidget>
#include <QSystemTrayIcon>
#include <QTimer>

#include "api_client.h"
#include "pages.h"

namespace aims {

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(ApiClient *api, QWidget *parent = nullptr);
    void showLoginAgain();  // after logout / session expiry
    // Signal shutdown (SIGTERM/SIGINT): the next closeEvent accepts
    // immediately without the "minimize to tray / quit / cancel" prompt,
    // so a headless `kill` can always stop the app (stage 6).
    static void setQuitting(bool q);

    // Re-read /auth/me and show only the pages this user may open.
    void applyPagePermissions();
    // Page id for nav row i ("" = always visible, e.g. System).
    static QString pageIdForIndex(int i);

protected:
    void closeEvent(QCloseEvent *event) override;

private slots:
    void switchPage(int index);
    void refreshCurrentPage();
    void pollSystemStatus();
    void onSessionExpired();
    void onLogout();
    void onTrayActivated(QSystemTrayIcon::ActivationReason reason);
    void onTrayExit();
    void onPermissionDenied(const QString &path, const QString &detail);
    void onConnectionStatusChanged(bool online, const QString &detail);
    void onToggleTheme();

private:
    void setupHeaderBar(QWidget *parent);
    void setupShortcuts();
    void setupTray();
    void updateAlarmBadge(int activeCount, int criticalCount);
    void updateUserBadge();
    void restoreWindowState();
    void saveWindowState();

    static bool quitting_;
    ApiClient *api_;
    QWidget *headerBar_ = nullptr;
    QLabel *pageHeaderTitle_ = nullptr;
    QLabel *connBadge_ = nullptr;
    QPushButton *alarmBadgeBtn_ = nullptr;
    QLabel *userBadge_ = nullptr;
    QPushButton *themeBtn_ = nullptr;
    QStackedWidget *stack_ = nullptr;
    QListWidget *nav_ = nullptr;
    QSystemTrayIcon *tray_ = nullptr;
    QLabel *clockLabel_ = nullptr;
    QTimer *clockTimer_ = nullptr;
    QTimer *statusPollTimer_ = nullptr;
    QList<PageBase*> pages_;
    qint64 lastDeniedMs_ = 0;
};

}  // namespace aims
