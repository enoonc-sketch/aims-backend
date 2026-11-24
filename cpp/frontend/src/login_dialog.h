// AIMS Qt frontend — login dialog + forced password change.
// Mirrors the web login gate (js/02-login-gate.js, js/17-system/01-...):
// POST /auth/login, must_change_password blocks navigation until the
// password is changed (POST /auth/change-password).
#pragma once
#include <QDialog>
#include <QLineEdit>
#include <QPushButton>
#include <QWidget>

#include "api_client.h"

namespace aims {

class LoginDialog : public QDialog {
    Q_OBJECT
public:
    explicit LoginDialog(ApiClient *api, QWidget *parent = nullptr);
    bool loggedIn() const { return loggedIn_; }

private slots:
    void doLogin();
    void doChangePassword();

private:
    ApiClient *api_;
    bool loggedIn_ = false;
    QLineEdit *userEdit_, *passEdit_, *endpointEdit_;
    QWidget *changeBox_;
    QLineEdit *curPwEdit_, *newPwEdit_, *newPw2Edit_;
    QPushButton *loginBtn_;
};

}  // namespace aims
