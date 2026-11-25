// AIMS Qt frontend — LoginDialog implementation.
#include "login_dialog.h"

#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>

namespace aims {

LoginDialog::LoginDialog(ApiClient *api, QWidget *parent)
    : QDialog(parent), api_(api) {
    setWindowTitle(QStringLiteral("AIMS — 登录"));
    setMinimumWidth(360);
    auto *layout = new QVBoxLayout(this);
    auto *form = new QFormLayout();
    userEdit_ = new QLineEdit(this);
    userEdit_->setText(QStringLiteral("admin"));
    passEdit_ = new QLineEdit(this);
    passEdit_->setEchoMode(QLineEdit::Password);
    endpointEdit_ = new QLineEdit(this);
    endpointEdit_->setText(api_->baseUrl());
    form->addRow(QStringLiteral("用户名"), userEdit_);
    form->addRow(QStringLiteral("密码"), passEdit_);
    form->addRow(QStringLiteral("后端地址"), endpointEdit_);
    layout->addLayout(form);
    loginBtn_ = new QPushButton(QStringLiteral("登录"), this);
    layout->addWidget(loginBtn_);
    connect(loginBtn_, &QPushButton::clicked, this, &LoginDialog::doLogin);
    // Forced password change (no close button path: the dialog stays modal
    // until the password is changed, same as the web overlay).
    changeBox_ = new QWidget(this);
    auto *changeForm = new QFormLayout(changeBox_);
    changeBox_->setVisible(false);
    curPwEdit_ = new QLineEdit(changeBox_);
    curPwEdit_->setEchoMode(QLineEdit::Password);
    newPwEdit_ = new QLineEdit(changeBox_);
    newPwEdit_->setEchoMode(QLineEdit::Password);
    newPw2Edit_ = new QLineEdit(changeBox_);
    newPw2Edit_->setEchoMode(QLineEdit::Password);
    changeForm->addRow(QStringLiteral("当前密码"), curPwEdit_);
    changeForm->addRow(QStringLiteral("新密码"), newPwEdit_);
    changeForm->addRow(QStringLiteral("确认新密码"), newPw2Edit_);
    auto *changeBtn = new QPushButton(QStringLiteral("修改密码"), changeBox_);
    changeForm->addWidget(changeBtn);
    connect(changeBtn, &QPushButton::clicked, this, &LoginDialog::doChangePassword);
    layout->addWidget(changeBox_);
    connect(passEdit_, &QLineEdit::returnPressed, this, &LoginDialog::doLogin);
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
        // Web parity: force-change overlay has no close path.
        changeBox_->setVisible(true);
        curPwEdit_->setText(passEdit_->text());
        loginBtn_->setEnabled(false);
        QMessageBox::information(this, QStringLiteral("需要修改密码"),
                                 QStringLiteral("账号仍在使用默认口令，请先修改密码。"));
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
