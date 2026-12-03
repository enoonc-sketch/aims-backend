// AIMS Qt frontend — Industrial HMI MainWindow implementation.
#include "main_window.h"

#include <QApplication>
#include <QCloseEvent>
#include <QDateTime>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QSettings>
#include <QShortcut>
#include <QStackedWidget>
#include <QStatusBar>
#include <QSystemTrayIcon>
#include <QTimer>
#include <QVBoxLayout>

#include "industrial_theme.h"
#include "login_dialog.h"

namespace aims {

namespace {
QIcon trayIcon(bool hasCriticalAlarm = false) {
    QPixmap pm(32, 32);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setBrush(hasCriticalAlarm ? QColor("#EF4444") : QColor("#0284C7"));
    p.setPen(Qt::NoPen);
    p.drawRoundedRect(pm.rect().adjusted(1, 1, -1, -1), 7, 7);
    p.setPen(Qt::white);
    QFont f = p.font();
    f.setBold(true);
    f.setPixelSize(19);
    p.setFont(f);
    p.drawText(pm.rect(), Qt::AlignCenter, QStringLiteral("A"));
    p.end();
    return QIcon(pm);
}
}  // namespace

MainWindow::MainWindow(ApiClient *api, QWidget *parent)
    : QMainWindow(parent), api_(api) {
    setWindowTitle(QStringLiteral("AIMS — 工业分析仪智能运维平台"));
    resize(1366, 840);
    setMinimumSize(1024, 680);

    auto *central = new QWidget(this);
    auto *rootLayout = new QVBoxLayout(central);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    setupHeaderBar(central);
    rootLayout->addWidget(headerBar_);

    auto *body = new QWidget(central);
    auto *bodyLayout = new QHBoxLayout(body);
    bodyLayout->setContentsMargins(0, 0, 0, 0);
    bodyLayout->setSpacing(0);

    nav_ = new QListWidget(body);
    nav_->setObjectName(QStringLiteral("aimsSidebar"));
    nav_->setFixedWidth(182);
    nav_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    stack_ = new QStackedWidget(body);
    stack_->setContentsMargins(10, 10, 10, 6);

    bodyLayout->addWidget(nav_);
    bodyLayout->addWidget(stack_, 1);
    rootLayout->addWidget(body, 1);
    setCentralWidget(central);

    pages_ = {
        new DashboardPage(api_, this), new DevicePage(api_, this),
        new CommPage(api_, this), new AlarmPage(api_, this),
        new DataPage(api_, this), new AnalysisPage(api_, this),
        new AiCenterPage(api_, this), new KnowledgePage(api_, this),
        new TemplatePage(api_, this), new MaintenancePage(api_, this),
        new AssetPage(api_, this), new LabPage(api_, this),
        new CloudDataPage(api_, this), new SystemPage(api_, this),
    };
    for (PageBase *p : pages_) {
        nav_->addItem(p->pageTitle());
        stack_->addWidget(p);
    }

    connect(nav_, &QListWidget::currentRowChanged, this, &MainWindow::switchPage);
    connect(api_, &ApiClient::sessionExpired, this, &MainWindow::onSessionExpired);
    connect(api_, &ApiClient::permissionDenied, this, &MainWindow::onPermissionDenied);
    connect(api_, &ApiClient::connectionStatusChanged,
            this, &MainWindow::onConnectionStatusChanged);
    auto *sys = qobject_cast<SystemPage*>(pages_.last());
    connect(sys, &SystemPage::requestLogout, this, &MainWindow::onLogout);

    // Status bar: operator hint + live clock
    auto *hintLabel = new QLabel(QStringLiteral("快捷键：F5 刷新 · Ctrl+1~9 切换模块 · Ctrl+T 切换主题"), this);
    hintLabel->setStyleSheet(QStringLiteral("padding-left: 8px;"));
    statusBar()->addWidget(hintLabel, 1);

    clockLabel_ = new QLabel(this);
    clockLabel_->setStyleSheet(QStringLiteral("padding-right: 10px; font-family: Consolas, monospace;"));
    statusBar()->addPermanentWidget(clockLabel_);
    clockTimer_ = new QTimer(this);
    clockTimer_->setInterval(1000);
    connect(clockTimer_, &QTimer::timeout, this, [this] {
        clockLabel_->setText(QDateTime::currentDateTime().toString("yyyy-MM-dd hh:mm:ss"));
    });
    clockTimer_->start();
    clockLabel_->setText(QDateTime::currentDateTime().toString("yyyy-MM-dd hh:mm:ss"));

    // Background HMI header status poll (every 5 s for active alarm count)
    statusPollTimer_ = new QTimer(this);
    statusPollTimer_->setInterval(5000);
    connect(statusPollTimer_, &QTimer::timeout, this, &MainWindow::pollSystemStatus);

    setupShortcuts();
    setupTray();
    restoreWindowState();
    applyPagePermissions();
    updateUserBadge();
    onConnectionStatusChanged(api_->isOnline(), QString());
    pollSystemStatus();
    statusPollTimer_->start();
}

void MainWindow::setupHeaderBar(QWidget *parent) {
    headerBar_ = new QWidget(parent);
    headerBar_->setObjectName(QStringLiteral("aimsHeaderBar"));
    headerBar_->setFixedHeight(48);

    auto *hl = new QHBoxLayout(headerBar_);
    hl->setContentsMargins(14, 6, 14, 6);
    hl->setSpacing(10);

    auto *brand = new QLabel(QStringLiteral("AIMS"), headerBar_);
    brand->setObjectName(QStringLiteral("aimsBrandBadge"));
    hl->addWidget(brand);

    pageHeaderTitle_ = new QLabel(QStringLiteral("监控总览"), headerBar_);
    pageHeaderTitle_->setObjectName(QStringLiteral("aimsPageHeaderTitle"));
    hl->addWidget(pageHeaderTitle_);
    hl->addStretch(1);

    connBadge_ = new QLabel(QStringLiteral("● 在线"), headerBar_);
    connBadge_->setObjectName(QStringLiteral("aimsConnBadge"));
    hl->addWidget(connBadge_);

    alarmBadgeBtn_ = new QPushButton(QStringLiteral("告警: 0"), headerBar_);
    alarmBadgeBtn_->setObjectName(QStringLiteral("aimsAlarmBadge"));
    alarmBadgeBtn_->setCursor(Qt::PointingHandCursor);
    alarmBadgeBtn_->setToolTip(QStringLiteral("点击跳转至报警中心"));
    connect(alarmBadgeBtn_, &QPushButton::clicked, this, [this] {
        if (nav_->count() > 3 && !nav_->item(3)->isHidden()) nav_->setCurrentRow(3);
    });
    hl->addWidget(alarmBadgeBtn_);

    auto *refreshBtn = new QPushButton(QStringLiteral("刷新"), headerBar_);
    refreshBtn->setToolTip(QStringLiteral("刷新当前页面 (F5)"));
    connect(refreshBtn, &QPushButton::clicked, this, &MainWindow::refreshCurrentPage);
    hl->addWidget(refreshBtn);

    themeBtn_ = new QPushButton(
        theme::currentMode() == theme::Mode::Dark ? QStringLiteral("亮色现场")
                                                  : QStringLiteral("暗色中控"),
        headerBar_);
    themeBtn_->setToolTip(QStringLiteral("切换中控暗色/现场亮色主题 (Ctrl+T)"));
    connect(themeBtn_, &QPushButton::clicked, this, &MainWindow::onToggleTheme);
    hl->addWidget(themeBtn_);

    userBadge_ = new QLabel(headerBar_);
    userBadge_->setObjectName(QStringLiteral("aimsUserBadge"));
    hl->addWidget(userBadge_);
}

void MainWindow::setupShortcuts() {
    auto *scRefresh1 = new QShortcut(QKeySequence(Qt::Key_F5), this);
    connect(scRefresh1, &QShortcut::activated, this, &MainWindow::refreshCurrentPage);
    auto *scRefresh2 = new QShortcut(QKeySequence::Refresh, this);
    connect(scRefresh2, &QShortcut::activated, this, &MainWindow::refreshCurrentPage);

    auto *scTheme = new QShortcut(QKeySequence(QStringLiteral("Ctrl+T")), this);
    connect(scTheme, &QShortcut::activated, this, &MainWindow::onToggleTheme);

    for (int i = 0; i < 9; ++i) {
        auto *sc = new QShortcut(QKeySequence(QStringLiteral("Ctrl+%1").arg(i + 1)), this);
        connect(sc, &QShortcut::activated, this, [this, i] {
            if (i < nav_->count() && !nav_->item(i)->isHidden()) nav_->setCurrentRow(i);
        });
    }
}

void MainWindow::refreshCurrentPage() {
    const int idx = stack_->currentIndex();
    if (idx < 0 || idx >= pages_.size()) return;
    pages_[idx]->onLeave();
    pages_[idx]->onEnter();
    pollSystemStatus();
    statusBar()->showMessage(QStringLiteral("已刷新：%1").arg(pages_[idx]->pageTitle()), 2500);
}

void MainWindow::pollSystemStatus() {
    if (!api_->isLoggedIn() || api_->mustChangePassword()) return;
    if (!api_->hasPage(QStringLiteral("dash"))) return;
    const ApiResult r = api_->get(QStringLiteral("/dashboard/stats"), 5000);
    if (!r.ok) return;
    const int active = r.json.value(QStringLiteral("active_alarms")).toInt(
        r.json.value(QStringLiteral("unacknowledged_alarms")).toInt(0));
    const int critical = r.json.value(QStringLiteral("critical_alarms")).toInt(0);
    updateAlarmBadge(active, critical);
}

void MainWindow::updateAlarmBadge(int activeCount, int criticalCount) {
    if (!alarmBadgeBtn_) return;
    if (criticalCount > 0) {
        alarmBadgeBtn_->setText(
            QStringLiteral("● 严重告警 %1 / 总 %2").arg(criticalCount).arg(activeCount));
        alarmBadgeBtn_->setStyleSheet(
            QStringLiteral("background-color: #DC2626; color: #FFFFFF; border-color: #FCA5A5;"));
    } else if (activeCount > 0) {
        alarmBadgeBtn_->setText(QStringLiteral("▲ 活动告警: %1").arg(activeCount));
        alarmBadgeBtn_->setStyleSheet(
            QStringLiteral("background-color: #D97706; color: #0B1120; border-color: #FCD34D;"));
    } else {
        alarmBadgeBtn_->setText(QStringLiteral("✓ 无活动告警"));
        alarmBadgeBtn_->setStyleSheet(
            QStringLiteral("background-color: rgba(16, 185, 129, 0.18); color: #10B981; border-color: #10B981;"));
    }
    if (tray_) {
        tray_->setIcon(trayIcon(criticalCount > 0));
        tray_->setToolTip(activeCount > 0
                              ? QStringLiteral("AIMS — 活动告警: %1").arg(activeCount)
                              : QStringLiteral("AIMS — 运行正常"));
    }
}

void MainWindow::updateUserBadge() {
    if (!userBadge_) return;
    const QString u = api_->currentUser();
    userBadge_->setText(u.isEmpty() ? QStringLiteral("未登录")
                                    : QStringLiteral("操作员: %1").arg(u));
}

void MainWindow::onConnectionStatusChanged(bool online, const QString &detail) {
    if (!connBadge_) return;
    if (online) {
        connBadge_->setText(QStringLiteral("● 内核在线"));
        connBadge_->setStyleSheet(
            QStringLiteral("background-color: rgba(16, 185, 129, 0.18); color: #10B981; "
                           "border: 1px solid #10B981;"));
        connBadge_->setToolTip(api_->baseUrl());
    } else {
        connBadge_->setText(QStringLiteral("● 连接中断"));
        connBadge_->setStyleSheet(
            QStringLiteral("background-color: rgba(239, 68, 68, 0.22); color: #FCA5A5; "
                           "border: 1px solid #EF4444;"));
        connBadge_->setToolTip(detail);
        statusBar()->showMessage(detail, 6000);
    }
}

void MainWindow::onToggleTheme() {
    if (auto *app = qobject_cast<QApplication*>(QApplication::instance())) {
        const theme::Mode next = theme::toggleTheme(*app);
        if (themeBtn_) {
            themeBtn_->setText(next == theme::Mode::Dark ? QStringLiteral("亮色现场")
                                                         : QStringLiteral("暗色中控"));
        }
    }
}

QString MainWindow::pageIdForIndex(int i) {
    // Same order as pages_ and the backend kPageIds; System is always shown
    // (password change / logout live there).
    static const char *kIds[] = {"dash", "dev",  "comm", "alarm", "data", "danal", "ai",
                                 "know", "tpl",  "maint", "asset", "lab", "ext"};
    if (i < 0 || i >= static_cast<int>(sizeof(kIds) / sizeof(kIds[0]))) return QString();
    return QString::fromLatin1(kIds[i]);
}

void MainWindow::applyPagePermissions() {
    api_->me();  // refreshes the page set (UI hint; backend still enforces)
    updateUserBadge();
    int first = -1;
    for (int i = 0; i < nav_->count(); ++i) {
        const QString id = pageIdForIndex(i);
        const bool visible = id.isEmpty() || api_->hasPage(id);
        nav_->item(i)->setHidden(!visible);
        if (visible && first < 0) first = i;
    }
    const int cur = nav_->currentRow();
    // Only move when the current page disappeared: re-entering a visible
    // page here would re-fire its requests (and possibly another 403).
    if (cur < 0 || nav_->item(cur)->isHidden()) nav_->setCurrentRow(first);
}

void MainWindow::onPermissionDenied(const QString &path, const QString &detail) {
    // Non-modal: pages may fire several requests; show one hint, then
    // resync the navigation in case an admin changed this user's role.
    statusBar()->showMessage(QStringLiteral("%1（%2）").arg(detail, path), 8000);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (now - lastDeniedMs_ < 5000) return;
    lastDeniedMs_ = now;
    QTimer::singleShot(0, this, [this] { applyPagePermissions(); });
}

void MainWindow::setupTray() {
    if (!QSystemTrayIcon::isSystemTrayAvailable()) return;
    tray_ = new QSystemTrayIcon(trayIcon(), this);
    tray_->setToolTip(QStringLiteral("AIMS — 运行正常"));
    auto *menu = new QMenu(this);
    auto *showAct = menu->addAction(QStringLiteral("显示主界面"));
    auto *alarmAct = menu->addAction(QStringLiteral("打开报警中心"));
    menu->addSeparator();
    auto *exitAct = menu->addAction(QStringLiteral("退出 AIMS"));
    connect(showAct, &QAction::triggered, this, [this] {
        showNormal(); raise(); activateWindow();
    });
    connect(alarmAct, &QAction::triggered, this, [this] {
        showNormal(); raise(); activateWindow();
        if (nav_->count() > 3 && !nav_->item(3)->isHidden()) nav_->setCurrentRow(3);
    });
    connect(exitAct, &QAction::triggered, this, &MainWindow::onTrayExit);
    tray_->setContextMenu(menu);
    connect(tray_, &QSystemTrayIcon::activated, this, &MainWindow::onTrayActivated);
    tray_->show();
}

void MainWindow::switchPage(int index) {
    if (index < 0 || index >= pages_.size()) return;
    if (nav_->item(index) && nav_->item(index)->isHidden()) return;
    PageBase *cur = qobject_cast<PageBase*>(stack_->currentWidget());
    if (cur) cur->onLeave();
    stack_->setCurrentIndex(index);
    // Forced password change gates navigation (web parity: showPage blocks
    // every page except System until the password is changed).
    if (api_->mustChangePassword() && index != static_cast<int>(pages_.size()) - 1) {
        QMessageBox::information(this, QStringLiteral("需要修改密码"),
                                 QStringLiteral("请先到“系统设置 → 修改密码”改掉默认口令。"));
        nav_->setCurrentRow(static_cast<int>(pages_.size()) - 1);
        return;
    }
    pages_[index]->onEnter();
    const QString title = pages_[index]->pageTitle();
    if (pageHeaderTitle_) pageHeaderTitle_->setText(title);
    setWindowTitle(QStringLiteral("AIMS — %1").arg(title));
}

void MainWindow::onSessionExpired() {
    if (statusPollTimer_) statusPollTimer_->stop();
    QMessageBox::warning(this, QStringLiteral("会话已过期"), QStringLiteral("请重新登录。"));
    showLoginAgain();
}

void MainWindow::onLogout() {
    if (statusPollTimer_) statusPollTimer_->stop();
    hide();
    showLoginAgain();
}

void MainWindow::showLoginAgain() {
    LoginDialog dlg(api_, this);
    if (dlg.exec() == QDialog::Accepted && dlg.loggedIn()) {
        show();
        applyPagePermissions();  // a different user may have logged in
        pollSystemStatus();
        if (statusPollTimer_) statusPollTimer_->start();
    } else {
        QApplication::quit();
    }
}

void MainWindow::onTrayActivated(QSystemTrayIcon::ActivationReason reason) {
    if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick) {
        if (isVisible()) hide();
        else { showNormal(); raise(); activateWindow(); }
    }
}

void MainWindow::onTrayExit() {
    if (QMessageBox::question(this, QStringLiteral("退出"),
                              QStringLiteral("确认退出 AIMS？")) == QMessageBox::Yes) {
        saveWindowState();
        QApplication::quit();
    }
}

void MainWindow::restoreWindowState() {
    QSettings s;
    const QByteArray geo = s.value(QStringLiteral("ui/geometry")).toByteArray();
    if (!geo.isEmpty()) restoreGeometry(geo);
}

void MainWindow::saveWindowState() {
    QSettings s;
    s.setValue(QStringLiteral("ui/geometry"), saveGeometry());
}

void MainWindow::setQuitting(bool q) { quitting_ = q; }

bool MainWindow::quitting_ = false;

void MainWindow::closeEvent(QCloseEvent *event) {
    saveWindowState();
    // Signal shutdown: accept immediately, no prompt (see setQuitting).
    if (quitting_) {
        event->accept();
        return;
    }
    // Launcher parity: closing the window asks; the app keeps running in
    // the tray only when the user chooses "minimize to tray".
    QMessageBox box(QMessageBox::Question, QStringLiteral("退出 AIMS"),
                    QStringLiteral("关闭窗口还是最小化到托盘？"), QMessageBox::NoButton, this);
    QPushButton *minimizeBtn = box.addButton(QStringLiteral("最小化到托盘"), QMessageBox::AcceptRole);
    QPushButton *exitBtn = box.addButton(QStringLiteral("退出"), QMessageBox::DestructiveRole);
    box.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
    box.exec();
    if (box.clickedButton() == minimizeBtn) {
        event->ignore();
        hide();
        if (tray_) tray_->showMessage(QStringLiteral("AIMS"), QStringLiteral("已最小化到托盘，后台持续监控中"));
    } else if (box.clickedButton() == exitBtn) {
        event->accept();
    } else {
        event->ignore();
    }
}

}  // namespace aims
