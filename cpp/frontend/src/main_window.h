// AIMS Qt frontend — main window: left navigation + stacked 14 pages,
// system tray (QSystemTrayIcon, launcher parity: visible tray identity,
// confirm-on-exit), clock, session-expiry handling.
#pragma once
#include <QLabel>
#include <QListWidget>
#include <QMainWindow>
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

protected:
    void closeEvent(QCloseEvent *event) override;

private slots:
    void switchPage(int index);
    void onSessionExpired();
    void onLogout();
    void onTrayActivated(QSystemTrayIcon::ActivationReason reason);
    void onTrayExit();
    void onPermissionDenied(const QString &path, const QString &detail);

private:
    void setupTray();
public:
    // Re-read /auth/me and show only the pages this user may open.
    void applyPagePermissions();
    // Page id for nav row i ("" = always visible, e.g. System).
    static QString pageIdForIndex(int i);
private:
    static bool quitting_;
    ApiClient *api_;
    QStackedWidget *stack_;
    QListWidget *nav_;
    QSystemTrayIcon *tray_ = nullptr;
    QLabel *clockLabel_;
    QTimer *clockTimer_ = nullptr;
    QList<PageBase*> pages_;
    qint64 lastDeniedMs_ = 0;
};

}  // namespace aims
