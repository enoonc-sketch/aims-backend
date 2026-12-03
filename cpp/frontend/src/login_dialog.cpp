// AIMS Qt frontend — Industrial LoginDialog implementation.
#include "login_dialog.h"

#include <QAction>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

namespace aims {

LoginDialog::LoginDialog(ApiClient *api, QWidget *parent)
    : QDialog(parent), api_(api) {
    setWindowTitle(QStringLiteral("AIMS — 工业分析仪智能运维平台"));
    setMinimumWidth(420);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(28, 24, 28, 24);
    root->setSpacing(14);

    // Brand header
    auto *header = new QHBoxLayout();
    auto *badge = new QLabel(QStringLiteral("AIMS"), this);
    badge->setObjectName(QStringLiteral("aimsBrandBadge"));
    auto *titleBox = new QVBoxLayout();
    titleBox->setSpacing(2);
    auto *title = new QLabel(QStringLiteral("工业分析仪智能运维平台"), this);
    title->setStyleSheet(QStringLiteral("font-size: 16px; font-weight: 700;"));
    auto *sub = new QLabel(QStringLiteral("操作员身份认证 · Local SCADA Kernel"), this);
    sub->setStyleSheet(QStringLiteral("font-size: 12px; color: #94A3B8;"));
    titleBox->addWidget(title);
    titleBox->addWidget(sub);
    header->addWidget(badge, 0, Qt::AlignTop);
    header->addSpacing(10);
    header->addLayout(titleBox, 1);
    root->addLayout(header);

    auto *sep = new QFrame(this);
    sep->setFrameShape(QFrame::HLine);
    sep->setStyleSheet(QStringLiteral("color: #334155;"));
    root->addWidget(sep);

    // Credentials form
    auto *form = new QFormLayout();
    form->setSpacing(10);
    userEdit_ = new QLineEdit(this);
    userEdit_->setPlaceholderText(QStringLiteral("请输入用户名"));
    userEdit_->setText(api_->currentUser().isEmpty() ? QStringLiteral("admin")
                                                     : api_->currentUser());

    passEdit_ = new QLineEdit(this);
    passEdit_->setPlaceholderText(QStringLiteral("请输入密码"));
    passEdit_->setEchoMode(QLineEdit::Password);
    auto *togglePw = passEdit_->addAction(QStringLiteral("显示"), QLineEdit::TrailingPosition);
    connect(togglePw, &QAction::triggered, this, [this, togglePw] {
        const bool hidden = passEdit_->echoMode() == QLineEdit::Password;
        passEdit_->setEchoMode(hidden ? QLineEdit::Normal : QLineEdit::Password);
        togglePw->setText(hidden ? QStringLiteral("隐藏") : QStringLiteral("显示"));
    });

    form->addRow(QStringLiteral("用户名"), userEdit_);
    form->addRow(QStringLiteral("密码"), passEdit_);
    root->addLayout(form);

    // Collapsible advanced endpoint row (keeps operator login uncluttered)
    auto *advToggle = new QPushButton(QStringLiteral("▸ 高级连接设置"), this);
    advToggle->setFlat(true);
    advToggle->setStyleSheet(
        QStringLiteral("text-align: left; border: none; background: transparent; color: #94A3B8; padding: 2px 0;"));
    root->addWidget(advToggle);

    endpointRow_ = new QWidget(this);
    auto *epForm = new QFormLayout(endpointRow_);
    epForm->setContentsMargins(0, 0, 0, 0);
    endpointEdit_ = new QLineEdit(endpointRow_);
    endpointEdit_->setText(api_->baseUrl());
    epForm->addRow(QStringLiteral("后端地址"), endpointEdit_);
    endpointRow_->setVisible(false);
    root->addWidget(endpointRow_);
    connect(advToggle, &QPushButton::clicked, this, [this, advToggle] {
        const bool next = !endpointRow_->isVisible();
        endpointRow_->setVisible(next);
        advToggle->setText(next ? QStringLiteral("▾ 隐藏连接设置")
                                : QStringLiteral("▸ 高级连接设置"));
        adjustSize();
    });

    statusLabel_ = new QLabel(this);
    statusLabel_->setWordWrap(true);
    statusLabel_->setVisible(false);
    root->addWidget(statusLabel_);

    loginBtn_ = new QPushButton(QStringLiteral("登录系统"), this);
    loginBtn_->setProperty("primary", true);
    loginBtn_->setDefault(true);
    loginBtn_->setMinimumHeight(34);
    root->addWidget(loginBtn_);
    connect(loginBtn_, &QPushButton::clicked, this, &LoginDialog::doLogin);

    // Forced password change panel (no bypass path when must_change_password=true)
    changeBox_ = new QWidget(this);
    auto *changeForm = new QFormLayout(changeBox_);
    changeForm->setContentsMargins(0, 8, 0, 0);
    changeForm->setSpacing(8);
    changeBox_->setVisible(false);
    curPwEdit_ = new QLineEdit(changeBox_);
    curPwEdit_->setEchoMode(QLineEdit::Password);
    newPwEdit_ = new QLineEdit(changeBox_);
    newPwEdit_->setEchoMode(QLineEdit::Password);
    newPwEdit_->setPlaceholderText(QStringLiteral("至少 8 位，含字母与数字"));
    newPw2Edit_ = new QLineEdit(changeBox_);
    newPw2Edit_->setEchoMode(QLineEdit::Password);
    changeForm->addRow(QStringLiteral("当前密码"), curPwEdit_);
    changeForm->addRow(QStringLiteral("新密码"), newPwEdit_);
    changeForm->addRow(QStringLiteral("确认新密码"), newPw2Edit_);
    auto *changeBtn = new QPushButton(QStringLiteral("修改密码并进入系统"), changeBox_);
    changeBtn->setProperty("primary", true);
    changeForm->addRow(changeBtn);
    connect(changeBtn, &QPushButton::clicked, this, &LoginDialog::doChangePassword);
    connect(newPw2Edit_, &QLineEdit::returnPressed, this, &LoginDialog::doChangePassword);
    root->addWidget(changeBox_);

    connect(userEdit_, &QLineEdit::returnPressed, this, [this] { passEdit_->setFocus(); });
    connect(passEdit_, &QLineEdit::returnPressed, this, &LoginDialog::doLogin);
    passEdit_->setFocus();
}

void LoginDialog::setStatus(const QString &msg, bool isError) {
    statusLabel_->setText(msg);
    statusLabel_->setStyleSheet(
        isError
            ? QStringLiteral("background: rgba(239, 68, 68, 0.16); color: #FCA5A5; "
                             "border: 1px solid #EF4444; border-radius: 4px; padding: 6px 10px;")
            : QStringLiteral("background: rgba(245, 158, 11, 0.16); color: #FCD34D; "
                             "border: 1px solid #F59E0B; border-radius: 4px; padding: 6px 10px;"));
    statusLabel_->setVisible(!msg.isEmpty());
}

void LoginDialog::doLogin() {
    const QString user = userEdit_->text().trimmed();
    if (user.isEmpty() || passEdit_->text().isEmpty()) {
        setStatus(QStringLiteral("请输入用户名和密码。"), true);
        return;
    }
    loginBtn_->setEnabled(false);
    setStatus(QString(), false);
    api_->setBaseUrl(endpointEdit_->text().trimmed());
    const ApiResult r = api_->login(user, passEdit_->text());
    if (!r.ok) {
        loginBtn_->setEnabled(true);
        setStatus(r.status == 401 ? QStringLiteral("用户名或密码错误，请重试。") : r.error, true);
        passEdit_->selectAll();
        passEdit_->setFocus();
        return;
    }
    if (api_->mustChangePassword()) {
        // Web parity: force-change overlay has no close path.
        changeBox_->setVisible(true);
        curPwEdit_->setText(passEdit_->text());
        setStatus(QStringLiteral("账号仍在使用默认口令，请先修改密码后再进入系统。"), false);
        newPwEdit_->setFocus();
        adjustSize();
        return;
    }
    loggedIn_ = true;
    accept();
}

void LoginDialog::doChangePassword() {
    if (newPwEdit_->text() != newPw2Edit_->text()) {
        setStatus(QStringLiteral("两次输入的新密码不一致。"), true);
        return;
    }
    const ApiResult r = api_->changePassword(curPwEdit_->text(), newPwEdit_->text());
    if (!r.ok) {
        setStatus(r.error, true);
        return;
    }
    loggedIn_ = true;
    accept();
}

}  // namespace aims
