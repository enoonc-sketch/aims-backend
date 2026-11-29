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
#include "ui_theme.h"

namespace aims {

namespace {
QIcon trayIcon() {
    QPixmap pm(32, 32);
    pm.fill(QColor("#1D4ED8"));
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
    ui::applyTheme();
    setWindowTitle(QStringLiteral("AIMS"));
    resize(1320, 760);

    auto *central = new QWidget(this);
    auto *layout = new QHBoxLayout(central);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    nav_ = new QListWidget(central);
    nav_->setObjectName(QStringLiteral("NavRail"));
    nav_->setFixedWidth(196);
    nav_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    stack_ = new QStackedWidget(central);
    layout->addWidget(nav_);
    layout->addWidget(stack_, 1);
    setCentralWidget(central);

    auto *dashPage = new DashboardPage(api_, this);
    auto *alarmPage = new AlarmPage(api_, this);
    auto *devPage = new DevicePage(api_, this);
    auto *commPage = new CommPage(api_, this);
    auto *maintPage = new MaintenancePage(api_, this);
    auto *dataPage = new DataPage(api_, this);
    auto *analysisPage = new AnalysisPage(api_, this);
    auto *labPage = new LabPage(api_, this);
    auto *aiPage = new AiCenterPage(api_, this);
    auto *knowPage = new KnowledgePage(api_, this);
    auto *tplPage = new TemplatePage(api_, this);
    auto *assetPage = new AssetPage(api_, this);
    auto *cloudPage = new CloudDataPage(api_, this);
    auto *sysPage = new SystemPage(api_, this);

    // 5-group field-workflow navigation:
    // 1. 运行总览 → 2. 监控与设备 → 3. 标定与分析 → 4. AI 与知识 → 5. 系统与运维
    struct NavGroup {
        QString title;
        QList<PageBase *> items;
    };
    const QList<NavGroup> groups = {
        {QStringLiteral("运行总览"), {dashPage}},
        {QStringLiteral("监控与设备"), {alarmPage, devPage, commPage}},
        {QStringLiteral("标定与分析"), {maintPage, dataPage, analysisPage, labPage}},
        {QStringLiteral("AI 与知识"), {aiPage, knowPage, tplPage}},
        {QStringLiteral("系统与运维"), {assetPage, cloudPage, sysPage}},
    };

    int alarmNavRow = -1;
    int firstPageNavRow = -1;
    for (const NavGroup &g : groups) {
        auto *hdr = new QListWidgetItem(g.title, nav_);
        hdr->setFlags(Qt::NoItemFlags);
        hdr->setData(Qt::UserRole, -1);
        for (PageBase *p : g.items) {
            const int pageIdx = static_cast<int>(pages_.size());
            pages_.push_back(p);
            stack_->addWidget(p);
            auto *it = new QListWidgetItem(p->pageTitle(), nav_);
            it->setData(Qt::UserRole, pageIdx);
            const int row = nav_->row(it);
            if (firstPageNavRow < 0) firstPageNavRow = row;
            if (p == alarmPage) alarmNavRow = row;
        }
    }

    connect(dashPage, &DashboardPage::navigateToAlarms, this, [this, alarmNavRow] {
        if (alarmNavRow >= 0) nav_->setCurrentRow(alarmNavRow);
    });
    connect(nav_, &QListWidget::currentRowChanged, this, &MainWindow::switchPage);
    connect(api_, &ApiClient::sessionExpired, this, &MainWindow::onSessionExpired);
    connect(sysPage, &SystemPage::requestLogout, this, &MainWindow::onLogout);

    clockLabel_ = new QLabel(this);
    statusBar()->addPermanentWidget(clockLabel_);
    clockTimer_ = new QTimer(this);
    clockTimer_->setInterval(1000);
    connect(clockTimer_, &QTimer::timeout, this, [this] {
        clockLabel_->setText(QDateTime::currentDateTime().toString("yyyy-MM-dd hh:mm:ss"));
    });
    clockTimer_->start();
    clockLabel_->setText(QDateTime::currentDateTime().toString("yyyy-MM-dd hh:mm:ss"));

    setupTray();
    if (firstPageNavRow >= 0) nav_->setCurrentRow(firstPageNavRow);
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

void MainWindow::switchPage(int row) {
    if (row < 0 || row >= nav_->count()) return;
    QListWidgetItem *item = nav_->item(row);
    if (!item) return;
    const int pageIdx = item->data(Qt::UserRole).toInt();
    if (pageIdx < 0 || pageIdx >= pages_.size()) return;

    PageBase *cur = qobject_cast<PageBase *>(stack_->currentWidget());
    if (cur) cur->onLeave();

    const int sysPageIdx = static_cast<int>(pages_.size()) - 1;
    if (api_->mustChangePassword() && pageIdx != sysPageIdx) {
        QMessageBox::information(this, QStringLiteral("需要修改密码"),
                                 QStringLiteral("请先到“系统设置 → 修改密码”改掉默认口令。"));
        nav_->setCurrentRow(nav_->count() - 1);
        return;
    }

    stack_->setCurrentIndex(pageIdx);
    pages_[pageIdx]->onEnter();
    setWindowTitle(QStringLiteral("AIMS — %1").arg(pages_[pageIdx]->pageTitle()));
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
        for (int i = 0; i < nav_->count(); ++i) {
            if (nav_->item(i)->data(Qt::UserRole).toInt() == 0) {
                nav_->setCurrentRow(i);
                break;
            }
        }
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
    if (quitting_) {
        event->accept();
        return;
    }
    const auto ans = QMessageBox::question(
        this, QStringLiteral("退出 AIMS"),
        QStringLiteral("关闭窗口还是最小化到托盘？"),
        QStringLiteral("最小化到托盘"), QStringLiteral("退出"), QStringLiteral("取消"));
    if (ans == 0) {
        event->ignore();
        hide();
        if (tray_) tray_->showMessage(QStringLiteral("AIMS"), QStringLiteral("已最小化到托盘"));
    } else if (ans == 1) {
        event->accept();
    } else {
        event->ignore();
    }
}

}  // namespace aims