// AIMS Qt frontend — MainWindow implementation.
#include "main_window.h"

#include <QApplication>
#include <QCloseEvent>
#include <QDateTime>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QStackedWidget>
#include <QStatusBar>
#include <QSystemTrayIcon>
#include <QTimer>
#include <QVBoxLayout>

#include "login_dialog.h"

namespace aims {

namespace {
// Tray icon: drawn "A" badge (no asset dependency; the launcher tray shows
// the program identity in the overflow popup — same purpose here).
QIcon trayIcon() {
    QPixmap pm(32, 32);
    pm.fill(QColor("#007AFF"));
    QPainter p(&pm);
    p.setPen(Qt::white);
    QFont f = p.font();
    f.setBold(true);
    f.setPixelSize(20);
    p.setFont(f);
    p.drawText(pm.rect(), Qt::AlignCenter, QStringLiteral("A"));
    p.end();
    return QIcon(pm);
}
}  // namespace

MainWindow::MainWindow(ApiClient *api, QWidget *parent)
    : QMainWindow(parent), api_(api) {
    setWindowTitle(QStringLiteral("AIMS"));
    resize(1280, 800);
    auto *central = new QWidget(this);
    auto *layout = new QHBoxLayout(central);
    nav_ = new QListWidget(central);
    nav_->setMaximumWidth(150);
    stack_ = new QStackedWidget(central);
    layout->addWidget(nav_);
    layout->addWidget(stack_, 1);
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
    auto *sys = qobject_cast<SystemPage*>(pages_.last());
    connect(sys, &SystemPage::requestLogout, this, &MainWindow::onLogout);

    clockLabel_ = new QLabel(this);
    statusBar()->addPermanentWidget(clockLabel_);
    clockTimer_ = new QTimer(this);
    clockTimer_->setInterval(1000);  // web clock: 1 s
    connect(clockTimer_, &QTimer::timeout, this, [this] {
        clockLabel_->setText(QDateTime::currentDateTime().toString("yyyy-MM-dd hh:mm:ss"));
    });
    clockTimer_->start();
    clockLabel_->setText(QDateTime::currentDateTime().toString("yyyy-MM-dd hh:mm:ss"));

    setupTray();
    nav_->setCurrentRow(0);
}

void MainWindow::setupTray() {
    if (!QSystemTrayIcon::isSystemTrayAvailable()) return;
    tray_ = new QSystemTrayIcon(trayIcon(), this);
    tray_->setToolTip(QStringLiteral("AIMS"));
    auto *menu = new QMenu(this);
    auto *showAct = menu->addAction(QStringLiteral("显示主界面"));
    auto *exitAct = menu->addAction(QStringLiteral("退出"));
    connect(showAct, &QAction::triggered, this, [this] { showNormal(); raise(); activateWindow(); });
    connect(exitAct, &QAction::triggered, this, &MainWindow::onTrayExit);
    tray_->setContextMenu(menu);
    connect(tray_, &QSystemTrayIcon::activated, this, &MainWindow::onTrayActivated);
    tray_->show();
}

void MainWindow::switchPage(int index) {
    if (index < 0 || index >= pages_.size()) return;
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
    setWindowTitle(QStringLiteral("AIMS — %1").arg(pages_[index]->pageTitle()));
}

void MainWindow::onSessionExpired() {
    QMessageBox::warning(this, QStringLiteral("会话已过期"), QStringLiteral("请重新登录。"));
    showLoginAgain();
}

void MainWindow::onLogout() {
    hide();
    showLoginAgain();
}

void MainWindow::showLoginAgain() {
    LoginDialog dlg(api_, this);
    if (dlg.exec() == QDialog::Accepted && dlg.loggedIn()) {
        show();
        nav_->setCurrentRow(0);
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
                              QStringLiteral("确认退出 AIMS？")) == QMessageBox::Yes)
        QApplication::quit();
}

void MainWindow::setQuitting(bool q) { quitting_ = q; }

bool MainWindow::quitting_ = false;

void MainWindow::closeEvent(QCloseEvent *event) {
    // Signal shutdown: accept immediately, no prompt (see setQuitting).
    if (quitting_) {
        event->accept();
        return;
    }
    // Launcher parity: closing the window asks; the app keeps running in
    // the tray only when the user chooses "minimize to tray".
    const auto ans = QMessageBox::question(
        this, QStringLiteral("退出 AIMS"),
        QStringLiteral("关闭窗口还是最小化到托盘？"),
        QStringLiteral("最小化到托盘"), QStringLiteral("退出"), QStringLiteral("取消"));
    if (ans == 0) { event->ignore(); hide(); if (tray_) tray_->showMessage(QStringLiteral("AIMS"), QStringLiteral("已最小化到托盘")); }
    else if (ans == 1) { event->accept(); }
    else event->ignore();
}

}  // namespace aims
