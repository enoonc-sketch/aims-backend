// AIMS Qt frontend — HTTP API client.
// Talks to the C++/Python backend over HTTP 127.0.0.1, same /api/v1/*
// paths and JSON field names as the web frontend (frontend_src/js).
// Auth: short-lived JWT access + rotating single-use refresh token,
// forced password change flag, proactive refresh ~1 min before expiry
// (JWT exp is read client-side for scheduling ONLY, never for trust).
#pragma once
#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QObject>
#include <QSet>
#include <QString>
#include <QTimer>

namespace aims {

// Minimal result carrier: keeps call sites free of QNetworkReply plumbing.
struct ApiResult {
    bool ok = false;
    int status = 0;
    QJsonObject json;     // parsed body when it is an object
    QJsonArray array;     // parsed body when it is an array
    bool isArray = false;
    QByteArray raw;       // raw body (downloads, CSV export)
    QString error;        // human-readable detail (FastAPI `detail` text)
};

class ApiClient : public QObject {
    Q_OBJECT
public:
    explicit ApiClient(QObject *parent = nullptr);

    QString baseUrl() const { return baseUrl_; }
    void setBaseUrl(const QString &url);
    bool isLoggedIn() const { return !accessToken_.isEmpty(); }
    QString accessToken() const { return accessToken_; }
    bool mustChangePassword() const { return mustChange_; }
    QString currentUser() const { return username_; }
    bool isOnline() const { return online_; }

    // Page access from /auth/me "pages" (UI hint only — the backend enforces
    // every request). unrestricted = superuser or user without roles.
    bool pagesUnrestricted() const { return pagesUnrestricted_; }
    bool hasPage(const QString &pageId) const {
        return pagesUnrestricted_ || pages_.contains(pageId);
    }
    // Parse the /auth/me "pages" field: null/missing -> unrestricted.
    static QSet<QString> parsePages(const QJsonObject &me, bool &unrestricted);

    // Synchronous (blocking with local event loop) wrappers — the UI runs
    // them off the paint path; pages call them from slots / worker lambdas.
    // Timeout default 15 s, same as the web frontend (login-gate.js).
    ApiResult get(const QString &path, int timeoutMs = 15000);
    ApiResult post(const QString &path, const QJsonObject &body,
                   int timeoutMs = 15000);
    ApiResult put(const QString &path, const QJsonObject &body,
                  int timeoutMs = 15000);
    ApiResult patch(const QString &path, const QJsonObject &body,
                    int timeoutMs = 15000);
    ApiResult del(const QString &path, int timeoutMs = 15000);
    // Multipart file upload (field name "file"; templates import uses "files").
    ApiResult upload(const QString &path, const QString &filePath,
                     const QString &fieldName = "file",
                     int timeoutMs = 60000);
    // Raw download (template / CSV export). Body lands in result.raw.
    ApiResult download(const QString &path, int timeoutMs = 60000);

    // Auth flows (mirror web frontend aimsFetch / login-gate behaviour).
    ApiResult login(const QString &username, const QString &password);
    ApiResult logout();
    ApiResult refresh();
    ApiResult changePassword(const QString &current, const QString &next);
    ApiResult me();

    // Helpers shared by pages / tests.
    static QString detailText(const QJsonObject &body, int status);
    static qint64 jwtExpiryMs(const QString &token);  // -1 when unreadable
    static QString joinUrl(const QString &base, const QString &path);

signals:
    void sessionExpired();  // refresh failed: UI must show the login page
    void tokensChanged();
    // A request was refused with 403 (not the forced-password gate).
    void permissionDenied(const QString &path, const QString &detail);
    // Emitted whenever backend reachability changes (for HMI header indicator).
    void connectionStatusChanged(bool online, const QString &detail);

private:
    ApiResult request(const QString &method, const QString &path,
                      const QByteArray &body, const QString &contentType,
                      int timeoutMs, bool isRetry = false);
    void storeTokens(const QJsonObject &data);
    void clearTokens();
    void scheduleRefresh();
    void setOnlineState(bool online, const QString &detail = {});

    QNetworkAccessManager nam_;
    QString baseUrl_ = QStringLiteral("http://127.0.0.1:8000/api/v1");
    QString accessToken_;
    QString refreshToken_;
    QString username_;
    bool mustChange_ = false;
    bool online_ = true;
    QSet<QString> pages_;
    bool pagesUnrestricted_ = false;  // deny-by-default until /auth/me answers
    bool refreshing_ = false;
    QTimer *refreshTimer_ = nullptr;
};

}  // namespace aims
