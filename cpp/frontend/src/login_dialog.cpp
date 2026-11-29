// AIMS Qt frontend — LoginDialog implementation (with embedded forced-password-change page).
#include "login_dialog.h"

#include <QFormLayout>
#include <QFrame>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QStackedWidget>
#include <QVBoxLayout>

#include "ui_theme.h"

namespace aims {

LoginDialog::LoginDialog(ApiClient *api, QWidget *parent)
    : QDialog(parent), api_(api) {
    ui::applyTheme();
    setWindowTitle(QStringLiteral("AIMS — 登录"));
    setFixedWidth(400);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(20, 20, 20, 20);
    root->setSpacing(12);

    auto *header = new QLabel(QStringLiteral("AIMS 工业分析仪运维平台"), this);
    header->setProperty("role", QStringLiteral("pageTitle"));
    root->addWidget(header);

    auto *card = new QFrame(this);
    card->setProperty("role", QStringLiteral("card"));
    auto *cardLay = new QVBoxLayout(card);
    cardLay->setContentsMargins(16, 16, 16, 16);

    auto *stack = new QStackedWidget(card);
    stack->setObjectName(QStringLiteral("LoginStack"));
    cardLay->addWidget(stack);
    root->addWidget(card);

    // Page 0: Login
    auto *loginPage = new QWidget(stack);
    auto *loginLay = new QVBoxLayout(loginPage);
    loginLay->setContentsMargins(0, 0, 0, 0);
    loginLay->setSpacing(12);
    auto *form = new QFormLayout();
    form->setSpacing(10);
    userEdit_ = new QLineEdit(loginPage);
    userEdit_->setText(QStringLiteral("admin"));
    passEdit_ = new QLineEdit(loginPage);
    passEdit_->setEchoMode(QLineEdit::Password);
    endpointEdit_ = new QLineEdit(loginPage);
    endpointEdit_->setText(api_->baseUrl());
    form->addRow(QStringLiteral("用户名"), userEdit_);
    form->addRow(QStringLiteral("密码"), passEdit_);
    form->addRow(QStringLiteral("后端地址"), endpointEdit_);
    loginLay->addLayout(form);
    loginBtn_ = new QPushButton(QStringLiteral("登录"), loginPage);
    ui::markPrimary(loginBtn_);
    loginLay->addWidget(loginBtn_);
    stack->addWidget(loginPage);

    // Page 1: Embedded forced password change
    changeBox_ = new QWidget(stack);
    auto *changeLay = new QVBoxLayout(changeBox_);
    changeLay->setContentsMargins(0, 0, 0, 0);
    changeLay->setSpacing(10);
    auto *hint = new QLabel(
        QStringLiteral("检测到当前账号仍在使用初始口令，请先设置新密码（至少 12 位，含大小写/数字/符号中至少 3 类）。"),
        changeBox_);
    hint->setWordWrap(true);
    hint->setStyleSheet(QStringLiteral("color: #B45309; background: #FFFBEB; border: 1px solid #FDE68A; border-radius: 6px; padding: 8px;"));
    changeLay->addWidget(hint);
    auto *changeForm = new QFormLayout();
    changeForm->setSpacing(10);
    curPwEdit_ = new QLineEdit(changeBox_);
    curPwEdit_->setEchoMode(QLineEdit::Password);
    newPwEdit_ = new QLineEdit(changeBox_);
    newPwEdit_->setEchoMode(QLineEdit::Password);
    newPw2Edit_ = new QLineEdit(changeBox_);
    newPw2Edit_->setEchoMode(QLineEdit::Password);
    changeForm->addRow(QStringLiteral("当前密码"), curPwEdit_);
    changeForm->addRow(QStringLiteral("新密码"), newPwEdit_);
    changeForm->addRow(QStringLiteral("确认新密码"), newPw2Edit_);
    changeLay->addLayout(changeForm);
    auto *changeBtn = new QPushButton(QStringLiteral("保存新密码并进入系统"), changeBox_);
    ui::markPrimary(changeBtn);
    changeLay->addWidget(changeBtn);
    stack->addWidget(changeBox_);

    connect(loginBtn_, &QPushButton::clicked, this, &LoginDialog::doLogin);
    connect(passEdit_, &QLineEdit::returnPressed, this, &LoginDialog::doLogin);
    connect(changeBtn, &QPushButton::clicked, this, &LoginDialog::doChangePassword);
    connect(newPw2Edit_, &QLineEdit::returnPressed, this, &LoginDialog::doChangePassword);
}

void LoginDialog::doLogin() {
    api_->setBaseUrl(endpointEdit_->text().trimmed());
    const ApiResult r = api_->login(userEdit_->text().trimmed(), passEdit_->text());
    if (!r.ok) {
        QMessageBox::warning(this, QStringLiteral("登录失败"),
                             r.status == 401 ? QStringLiteral("用户名或密码错误") : r.error);
        return;
    }
    if (api_->mustChangePassword()) {
        curPwEdit_->setText(passEdit_->text());
        loginBtn_->setEnabled(false);
        if (auto *stack = findChild<QStackedWidget *>(QStringLiteral("LoginStack"))) {
            stack->setCurrentWidget(changeBox_);
        }
        setWindowTitle(QStringLiteral("AIMS — 首次登录修改密码"));
        newPwEdit_->setFocus();
        return;
    }
    loggedIn_ = true;
    accept();
}

void LoginDialog::doChangePassword() {
    if (newPwEdit_->text() != newPw2Edit_->text()) {
        QMessageBox::warning(this, QStringLiteral("修改密码"), QStringLiteral("两次新密码不一致"));
        return;
    }
    const ApiResult r = api_->changePassword(curPwEdit_->text(), newPwEdit_->text());
    if (!r.ok) {
        QMessageBox::warning(this, QStringLiteral("修改密码失败"), r.error);
        return;
    }
    loggedIn_ = true;
    accept();
}

}  // namespace aims