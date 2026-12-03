// AIMS Qt frontend — ApiClient implementation.
#include "api_client.h"

#include <cstdio>
#include <cstdlib>

#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QHttpMultiPart>
#include <QHttpPart>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QSettings>
#include <QTimer>
#include <QUrl>

namespace aims {

namespace {
constexpr int kRefreshLeadMs = 60000;  // refresh ~1 min before expiry (web parity)
constexpr qint64 kMaxRefreshWaitMs = 24LL * 3600 * 1000;

struct ApiClientStartupProbe {
    ApiClientStartupProbe() {
        const char *diag = std::getenv("AIMS_DIAG");
        if (diag && std::string(diag) == "1") {
            std::fprintf(stderr, "[aims_frontend_lib] >>> static-init: api_client.cpp TU\n");
            std::fflush(stderr);
        }
    }
} g_apiClientStartupProbe;
}  // namespace

ApiClient::ApiClient(QObject *parent) : QObject(parent) {
    QSettings s;
    baseUrl_ = s.value(QStringLiteral("api/endpoint"), baseUrl_).toString();
    // Tokens stay in process memory only (never persisted in plaintext registry/INI).
    // Clean up any legacy plaintext tokens from older builds.
    s.remove(QStringLiteral("api/access_token"));
    s.remove(QStringLiteral("api/refresh_token"));
    username_ = s.value(QStringLiteral("api/username")).toString();
    refreshTimer_ = new QTimer(this);
    refreshTimer_->setSingleShot(true);
    connect(refreshTimer_, &QTimer::timeout, this, [this] {
        if (!refresh().ok) emit sessionExpired();
    });
    scheduleRefresh();
}

void ApiClient::setBaseUrl(const QString &url) {
    baseUrl_ = url;
    QSettings s;
    s.setValue(QStringLiteral("api/endpoint"), url);
}

void ApiClient::setOnlineState(bool online, const QString &detail) {
    if (online_ == online && detail.isEmpty()) return;
    online_ = online;
    emit connectionStatusChanged(online_, detail);
}

QString ApiClient::joinUrl(const QString &base, const QString &path) {
    QString b = base;
    while (b.endsWith('/')) b.chop(1);
    return path.startsWith('/') ? b + path : b + '/' + path;
}

QString ApiClient::detailText(const QJsonObject &body, int status) {
    const QJsonValue d = body.value(QStringLiteral("detail"));
    if (d.isArray()) {
        QStringList parts;
        for (const QJsonValue &v : d.toArray())
            parts << (v.isObject() ? v.toObject().value(QStringLiteral("msg")).toString()
                                   : v.toString());
        if (!parts.isEmpty()) return parts.join(QStringLiteral("; "));
    } else if (d.isObject()) {
        return d.toObject().value(QStringLiteral("message")).toString();
    } else if (d.isString()) {
        return d.toString();
    }
    return QStringLiteral("HTTP %1").arg(status);
}

qint64 ApiClient::jwtExpiryMs(const QString &token) {
    const QStringList parts = token.split('.');
    if (parts.size() != 3) return -1;
    QByteArray payload = QByteArray::fromBase64(
        parts[1].toLatin1(), QByteArray::Base64UrlEncoding);
    const QJsonObject obj = QJsonDocument::fromJson(payload).object();
    if (!obj.contains(QStringLiteral("exp"))) return -1;
    return static_cast<qint64>(obj.value(QStringLiteral("exp")).toDouble()) * 1000;
}

void ApiClient::storeTokens(const QJsonObject &data) {
    accessToken_ = data.value(QStringLiteral("access_token")).toString();
    if (data.contains(QStringLiteral("refresh_token")))
        refreshToken_ = data.value(QStringLiteral("refresh_token")).toString();
    if (data.contains(QStringLiteral("must_change_password")))
        mustChange_ = data.value(QStringLiteral("must_change_password")).toBool();
    emit tokensChanged();
    scheduleRefresh();
}

void ApiClient::clearTokens() {
    accessToken_.clear();
    refreshToken_.clear();
    mustChange_ = false;
    pages_.clear();
    pagesUnrestricted_ = false;
    if (refreshTimer_) refreshTimer_->stop();
    emit tokensChanged();
}

void ApiClient::scheduleRefresh() {
    if (!refreshTimer_) return;
    refreshTimer_->stop();
    if (accessToken_.isEmpty() || refreshToken_.isEmpty()) return;
    const qint64 exp = jwtExpiryMs(accessToken_);
    if (exp <= 0) return;
    const qint64 wait = qBound<qint64>(
        5000, exp - QDateTime::currentMSecsSinceEpoch() - kRefreshLeadMs, kMaxRefreshWaitMs);
    refreshTimer_->start(static_cast<int>(wait));
}

ApiResult ApiClient::request(const QString &method, const QString &path,
                             const QByteArray &body, const QString &contentType,
                             int timeoutMs, bool isRetry) {
    ApiResult out;
    QNetworkRequest req(QUrl(joinUrl(baseUrl_, path)));
    req.setHeader(QNetworkRequest::ContentTypeHeader, contentType);
    req.setRawHeader("Accept", "application/json");
    if (!accessToken_.isEmpty())
        req.setRawHeader("Authorization", ("Bearer " + accessToken_).toLatin1());
    QNetworkReply *reply = nullptr;
    if (method == "GET") reply = nam_.get(req);
    else if (method == "POST") reply = nam_.post(req, body);
    else if (method == "PUT") reply = nam_.put(req, body);
    else if (method == "PATCH") reply = nam_.sendCustomRequest(req, "PATCH", body);
    else if (method == "DELETE") reply = nam_.sendCustomRequest(req, "DELETE", body);
    else return out;

    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    timer.start(timeoutMs);
    loop.exec();
    if (!timer.isActive()) {  // timed out
        reply->abort();
        reply->deleteLater();
        out.error = QStringLiteral("请求超时（%1 ms）").arg(timeoutMs);
        setOnlineState(false, out.error);
        return out;
    }
    timer.stop();
    out.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    out.raw = reply->readAll();
    const bool netErr = reply->error() != QNetworkReply::NoError &&
                        out.status == 0;
    reply->deleteLater();
    if (netErr) {
        out.error = QStringLiteral("无法连接后端（%1）").arg(baseUrl_);
        setOnlineState(false, out.error);
        return out;
    }
    setOnlineState(true);
    const QJsonDocument doc = QJsonDocument::fromJson(out.raw);
    if (doc.isObject()) out.json = doc.object();
    else if (doc.isArray()) { out.array = doc.array(); out.isArray = true; }
    out.ok = out.status >= 200 && out.status < 300;
    if (!out.ok) out.error = detailText(out.json, out.status);
    if (out.status == 403 && out.error != QStringLiteral("password_change_required")) {
        out.error = QStringLiteral("没有权限：%1").arg(out.error);
        emit permissionDenied(path, out.error);
    }
    // Single 401 retry via refresh (single-use refresh token: one flight).
    if (out.status == 401 && !isRetry && !refreshToken_.isEmpty() &&
        path != "/auth/refresh" && path != "/auth/login") {
        if (refresh().ok) return request(method, path, body, contentType, timeoutMs, true);
        emit sessionExpired();
    }
    return out;
}

ApiResult ApiClient::get(const QString &path, int timeoutMs) {
    return request("GET", path, {}, "application/json", timeoutMs);
}
ApiResult ApiClient::post(const QString &path, const QJsonObject &body, int timeoutMs) {
    return request("POST", path, QJsonDocument(body).toJson(QJsonDocument::Compact),
                   "application/json", timeoutMs);
}
ApiResult ApiClient::put(const QString &path, const QJsonObject &body, int timeoutMs) {
    return request("PUT", path, QJsonDocument(body).toJson(QJsonDocument::Compact),
                   "application/json", timeoutMs);
}
ApiResult ApiClient::patch(const QString &path, const QJsonObject &body, int timeoutMs) {
    return request("PATCH", path, QJsonDocument(body).toJson(QJsonDocument::Compact),
                   "application/json", timeoutMs);
}
ApiResult ApiClient::del(const QString &path, int timeoutMs) {
    return request("DELETE", path, {}, "application/json", timeoutMs);
}

ApiResult ApiClient::upload(const QString &path, const QString &filePath,
                            const QString &fieldName, int timeoutMs) {
    ApiResult out;
    auto *multi = new QHttpMultiPart(QHttpMultiPart::FormDataType);
    // Heap-allocate QFile parented to multi (stack QFile + setParent causes double-free).
    auto *file = new QFile(filePath, multi);
    if (!file->open(QIODevice::ReadOnly)) {
        delete multi;
        out.error = QStringLiteral("打不开文件：%1").arg(filePath);
        return out;
    }
    QHttpPart part;
    part.setHeader(QNetworkRequest::ContentDispositionHeader,
                   QStringLiteral("form-data; name=\"%1\"; filename=\"%2\"")
                       .arg(fieldName, QFileInfo(filePath).fileName()));
    part.setBodyDevice(file);
    multi->append(part);
    QNetworkRequest req(QUrl(joinUrl(baseUrl_, path)));
    req.setRawHeader("Accept", "application/json");
    if (!accessToken_.isEmpty())
        req.setRawHeader("Authorization", ("Bearer " + accessToken_).toLatin1());
    QNetworkReply *reply = nam_.post(req, multi);
    multi->setParent(reply);
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    timer.start(timeoutMs);
    loop.exec();
    if (!timer.isActive()) {
        reply->abort();
        reply->deleteLater();
        out.error = QStringLiteral("上传超时");
        setOnlineState(false, out.error);
        return out;
    }
    timer.stop();
    out.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    out.raw = reply->readAll();
    const bool netErr = reply->error() != QNetworkReply::NoError && out.status == 0;
    reply->deleteLater();
    if (netErr) {
        out.error = QStringLiteral("上传失败：无法连接后端");
        setOnlineState(false, out.error);
        return out;
    }
    setOnlineState(true);
    const QJsonDocument doc = QJsonDocument::fromJson(out.raw);
    if (doc.isObject()) out.json = doc.object();
    else if (doc.isArray()) { out.array = doc.array(); out.isArray = true; }
    out.ok = out.status >= 200 && out.status < 300;
    if (!out.ok) out.error = detailText(out.json, out.status);
    return out;
}

ApiResult ApiClient::download(const QString &path, int timeoutMs) {
    // Downloads are binary (xlsx/zip/csv/pdf): reuse request() but keep raw.
    return request("GET", path, {}, "application/json", timeoutMs);
}

ApiResult ApiClient::login(const QString &username, const QString &password) {
    QJsonObject body;
    body["username"] = username;
    body["password"] = password;
    ApiResult r = post("/auth/login", body);
    if (r.ok) {
        username_ = username;
        QSettings s;
        s.setValue(QStringLiteral("api/username"), username);
        storeTokens(r.json);
    }
    return r;
}

ApiResult ApiClient::logout() {
    ApiResult r = post("/auth/logout", QJsonObject());
    clearTokens();
    return r;
}

ApiResult ApiClient::refresh() {
    if (refreshToken_.isEmpty() || refreshing_) {
        ApiResult r;
        r.error = QStringLiteral("无 refresh token");
        return r;
    }
    refreshing_ = true;
    QJsonObject body;
    body["refresh_token"] = refreshToken_;
    // Direct call: must not recurse into the 401-retry path.
    ApiResult r = request("POST", "/auth/refresh",
                          QJsonDocument(body).toJson(QJsonDocument::Compact),
                          "application/json", 15000, true);
    refreshing_ = false;
    if (r.ok) storeTokens(r.json);
    else clearTokens();
    return r;
}

ApiResult ApiClient::changePassword(const QString &current, const QString &next) {
    QJsonObject body;
    body["current_password"] = current;
    body["new_password"] = next;
    ApiResult r = post("/auth/change-password", body);
    if (r.ok) {
        mustChange_ = false;
        if (r.json.contains(QStringLiteral("access_token"))) storeTokens(r.json);
    }
    return r;
}

ApiResult ApiClient::me() {
    ApiResult r = get("/auth/me");
    if (r.ok) {
        username_ = r.json.value(QStringLiteral("username")).toString(username_);
        mustChange_ = r.json.value(QStringLiteral("must_change_password")).toBool(mustChange_);
        pages_ = parsePages(r.json, pagesUnrestricted_);
    }
    return r;
}

QSet<QString> ApiClient::parsePages(const QJsonObject &me, bool &unrestricted) {
    QSet<QString> out;
    const QJsonValue v = me.value(QStringLiteral("pages"));
    if (!v.isArray()) {  // null / missing: superuser or no roles
        unrestricted = true;
        return out;
    }
    unrestricted = false;
    for (const QJsonValue &p : v.toArray())
        if (p.isString()) out.insert(p.toString());
    return out;
}

}  // namespace aims
