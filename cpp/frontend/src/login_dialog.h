// AIMS Qt frontend — Industrial login dialog + forced password change.
// Mirrors the web login gate (js/02-login-gate.js, js/17-system/01-...):
// POST /auth/login, must_change_password blocks navigation until the
// password is changed (POST /auth/change-password).
#pragma once
#include <QDialog>
#include <QLabel>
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
    void setStatus(const QString &msg, bool isError);

    ApiClient *api_;
    bool loggedIn_ = false;
    QLineEdit *userEdit_ = nullptr;
    QLineEdit *passEdit_ = nullptr;
    QLineEdit *endpointEdit_ = nullptr;
    QWidget *endpointRow_ = nullptr;
    QLabel *statusLabel_ = nullptr;
    QWidget *changeBox_ = nullptr;
    QLineEdit *curPwEdit_ = nullptr;
    QLineEdit *newPwEdit_ = nullptr;
    QLineEdit *newPw2Edit_ = nullptr;
    QPushButton *loginBtn_ = nullptr;
};

}  // namespace aims
