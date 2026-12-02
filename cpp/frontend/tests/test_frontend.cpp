// AIMS Qt frontend — Qt Test suite (Stage 5).
// Run offscreen: QT_QPA_PLATFORM=offscreen ./aims_frontend_test
// Live backend checks run only when AIMS_TEST_BACKEND_URL is set
// (e.g. http://127.0.0.1:18082/api/v1 with TEST_ADMIN_DEFAULT=true).
#include <QtTest/QtTest>

#include <cstdio>

#include <QApplication>
#include <QElapsedTimer>
#include <QJsonDocument>

#include "../src/api_client.h"
#include "../src/main_window.h"
#include "../src/pages.h"
#include "../src/single_instance.h"
#include "../src/trend_chart.h"

namespace {
// R13 diagnostic (T1): the whole run can be killed by ctest's 300 s
// timeout before QTEST_MAIN's qExec() ever prints its "Start testing of"
// banner, which left CI #23 with zero bytes of evidence for where the
// hang is. A global with static storage duration runs its constructor
// during static initialization, strictly before main() and therefore
// before the QApplication in QTEST_MAIN's generated main — so this print
// survives a hang anywhere from process entry through QApplication
// construction. fprintf+fflush (unbuffered) matches init()/cleanup()
// below so a SIGKILL-by-timeout still leaves the line on the runner log.
struct StartupProbe {
 StartupProbe() {
 std::fprintf(stderr, "[frontend_qt_test] >>> static-init: before main()/QApplication\n");
 std::fflush(stderr);
}
} g_startupProbe;
} // namespace

using namespace aims;

namespace {
QString makeJwt(qint64 expSec) {
    const auto b64 = [](const QByteArray &b) {
        return QString::fromLatin1(b.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
    };
    const QByteArray header = QJsonDocument(QJsonObject{{"alg", "HS256"}, {"typ", "JWT"}}).toJson(QJsonDocument::Compact);
    const QByteArray payload = QJsonDocument(QJsonObject{{"exp", expSec}, {"sub", "admin"}}).toJson(QJsonDocument::Compact);
    return b64(header) + "." + b64(payload) + ".sig";
}
}  // namespace

class FrontendTest : public QObject {
    Q_OBJECT
private slots:
    void init();
    void cleanup();
    void apiJoinUrl();
    void apiJwtExpiry();
    void apiDetailText();
    void jsonHelpers();
    void trendChartTenThousandPoints();
    void trendChartScrollPerf();
    void allPagesConstruct();
    void singleInstanceLock();
    void pagesParse();
    void pageIdsMatchNav();
    void liveBackendSmoke();

private:
    ApiClient api_;
};

void FrontendTest::init() {
    std::fprintf(stderr, "[frontend_qt_test] >>> ENTER %s\n", QTest::currentTestFunction());
    std::fflush(stderr);
}

void FrontendTest::cleanup() {
    std::fprintf(stderr, "[frontend_qt_test] <<< LEAVE %s\n", QTest::currentTestFunction());
    std::fflush(stderr);
}

void FrontendTest::apiJoinUrl() {
    QCOMPARE(ApiClient::joinUrl("http://127.0.0.1:8000/api/v1", "/devices"), QString("http://127.0.0.1:8000/api/v1/devices"));
    QCOMPARE(ApiClient::joinUrl("http://127.0.0.1:8000/api/v1/", "devices"), QString("http://127.0.0.1:8000/api/v1/devices"));
}

void FrontendTest::apiJwtExpiry() {
    const qint64 exp = 1790000000;
    QCOMPARE(ApiClient::jwtExpiryMs(makeJwt(exp)), exp * 1000);
    QCOMPARE(ApiClient::jwtExpiryMs("not-a-token"), -1);
}

void FrontendTest::apiDetailText() {
    QCOMPARE(ApiClient::detailText(QJsonObject{{"detail", "oops"}}, 500), QString("oops"));
    QJsonObject arr;
    arr["detail"] = QJsonArray{QJsonObject{{"msg", "first"}}, QJsonObject{{"msg", "second"}}};
    QCOMPARE(ApiClient::detailText(arr, 422), QString("first; second"));
    QCOMPARE(ApiClient::detailText(QJsonObject{}, 404), QString("HTTP 404"));
}

void FrontendTest::jsonHelpers() {
    QJsonObject o{{"a", "x"}, {"n", 42.0}, {"f", 1.5}, {"b", true}, {"nil", QJsonValue()}};
    QCOMPARE(jstr(o, "a"), QString("x"));
    QCOMPARE(jnum(o, "n"), QString("42"));
    QCOMPARE(jnum(o, "f"), QString("1.5"));
    QCOMPARE(jstr(o, "b"), QString("是"));
    QVERIFY(jbool(o, "b"));
    QVERIFY(jstr(o, "nil", "dflt") == "dflt");
    ApiResult r;
    r.isArray = true;
    r.array = QJsonArray{QJsonObject{{"id", 1}}};
    QCOMPARE(jarr(r).size(), 1);
    ApiResult r2;
    r2.json = QJsonObject{{"items", QJsonArray{QJsonObject{}, QJsonObject{}}}};
    QCOMPARE(jarr(r2).size(), 2);
}

void FrontendTest::trendChartTenThousandPoints() {
    TrendChart chart;
    QVector<QPointF> pts;
    pts.reserve(10000);
    for (int i = 0; i < 10000; ++i) pts.append(QPointF(i, qSin(i * 0.01)));
    QElapsedTimer timer;
    timer.start();
    chart.setPoints(pts, "O2");
    const qint64 setMs = timer.elapsed();
    QCOMPARE(chart.pointCount(), 10000);
    qDebug() << "TrendChart setPoints(10000):" << setMs << "ms";
    QVERIFY(setMs < 5000);  // generous bound: series replace must stay interactive
}

void FrontendTest::trendChartScrollPerf() {
    TrendChart chart;
    chart.setMaxPoints(10000);
    QVector<QPointF> seed;
    for (int i = 0; i < 10000; ++i) seed.append(QPointF(i, 1.0));
    chart.setPoints(seed);
    QElapsedTimer timer;
    timer.start();
    for (int i = 0; i < 1000; ++i) chart.appendPoint(QPointF(10000 + i, qSin(i * 0.01)));
    const qint64 ms = timer.elapsed();
    QCOMPARE(chart.pointCount(), 10000);
    qDebug() << "TrendChart 1000x appendPoint (10k window):" << ms << "ms";
    // Frame-rate probe: grab() forces a real raster paint offscreen
    // (plain repaint() is a no-op on the offscreen platform).
    chart.show();
    QApplication::processEvents();
    timer.start();
    for (int i = 0; i < 60; ++i) { const QPixmap pm = chart.grab(); Q_UNUSED(pm); }
    const qint64 paintMs = timer.elapsed();
    qDebug() << "TrendChart 60 grabs (10k pts, offscreen):" << paintMs << "ms ->"
             << (paintMs > 0 ? 60000.0 / paintMs : 0) << "fps";
    QVERIFY(paintMs < 60000);  // 60 frames in < 60 s, i.e. > 1 fps floor; real number above
}

void FrontendTest::allPagesConstruct() {
    const QList<PageBase*> pages = {
        new DashboardPage(&api_), new DevicePage(&api_), new CommPage(&api_),
        new AlarmPage(&api_), new DataPage(&api_), new AnalysisPage(&api_),
        new AiCenterPage(&api_), new KnowledgePage(&api_), new TemplatePage(&api_),
        new MaintenancePage(&api_), new AssetPage(&api_), new LabPage(&api_),
        new CloudDataPage(&api_), new SystemPage(&api_),
    };
    QCOMPARE(pages.size(), 14);
    for (PageBase *p : pages) {
        QVERIFY2(!p->pageTitle().isEmpty(), "page title empty");
        p->show();  // offscreen: constructs widgets, layouts, timers
        QApplication::processEvents();
        p->hide();
    }
    // Alarm page poll interval is the 3 s value that keeps worst-case
    // visibility (one interval + RTT) under the 5 s acceptance criterion.
    auto *alarm = qobject_cast<AlarmPage*>(pages[3]);
    QVERIFY(alarm);
    QCOMPARE(alarm->pollIntervalMs(), 3000);
    qDeleteAll(pages);
}

void FrontendTest::singleInstanceLock() {
    SingleInstance first, second;
    QVERIFY(first.acquire());
    QVERIFY(!second.acquire());  // second instance must be refused
    first.release();
    SingleInstance third;
    QVERIFY(third.acquire());
    third.release();
}

void FrontendTest::pagesParse() {
    bool unrestricted = false;
    // Superuser / no roles: pages = null -> everything visible.
    auto s = ApiClient::parsePages(QJsonObject{{"pages", QJsonValue()}}, unrestricted);
    QVERIFY(unrestricted);
    QVERIFY(s.isEmpty());
    // Missing field behaves like null (older backend).
    ApiClient::parsePages(QJsonObject{}, unrestricted);
    QVERIFY(unrestricted);
    // Restricted list.
    s = ApiClient::parsePages(QJsonObject{{"pages", QJsonArray{"dash", "alarm"}}}, unrestricted);
    QVERIFY(!unrestricted);
    QCOMPARE(s.size(), 2);
    QVERIFY(s.contains("alarm"));
    QVERIFY(!s.contains("dev"));
    // Empty list = no pages (NOT unrestricted).
    s = ApiClient::parsePages(QJsonObject{{"pages", QJsonArray{}}}, unrestricted);
    QVERIFY(!unrestricted);
    QVERIFY(s.isEmpty());
    // Fresh client is deny-by-default until /auth/me answers.
    ApiClient fresh;
    QVERIFY(!fresh.hasPage("dash"));
}

void FrontendTest::pageIdsMatchNav() {
    // 13 permission-gated pages in backend kPageIds order, then System (always visible).
    const QStringList expected = {"dash", "dev", "comm", "alarm", "data", "danal", "ai",
                                  "know", "tpl", "maint", "asset", "lab", "ext"};
    for (int i = 0; i < expected.size(); ++i) QCOMPARE(MainWindow::pageIdForIndex(i), expected[i]);
    QVERIFY(MainWindow::pageIdForIndex(13).isEmpty());
}

void FrontendTest::liveBackendSmoke() {
    const QString base = qEnvironmentVariable("AIMS_TEST_BACKEND_URL");
    if (base.isEmpty()) QSKIP("AIMS_TEST_BACKEND_URL not set; live backend checks skipped");
    api_.setBaseUrl(base);
    const ApiResult login = api_.login("admin", "admin");
    QVERIFY2(login.ok, qPrintable("login failed: " + login.error));
    const ApiResult stats = api_.get("/dashboard/stats");
    QVERIFY2(stats.ok, qPrintable("dashboard/stats failed: " + stats.error));
    QVERIFY(stats.json.contains("total_devices"));
    const ApiResult alarms = api_.get("/alarms");
    QVERIFY2(alarms.ok, qPrintable("alarms failed: " + alarms.error));
    const ApiResult devices = api_.get("/devices?limit=200");
    QVERIFY(devices.ok);
    // Alarm latency probe: create an alarm via a threshold rule path is
    // backend-side; here we measure a plain poll round-trip as the floor.
    QElapsedTimer timer;
    timer.start();
    const ApiResult poll = api_.get("/alarms");
    const qint64 pollMs = timer.elapsed();
    QVERIFY(poll.ok);
    qDebug() << "Alarm poll round-trip:" << pollMs << "ms (3 s poll -> visible < 5 s worst case)";
    QVERIFY(pollMs < 5000);
}

// R14 diagnostic (T1a): QTEST_MAIN(FrontendTest) expands to a main() that
// constructs QApplication and then calls QTest::qExec — both before any
// of our code runs. If the hang is inside QApplication's constructor, the
// static-init probe above (which runs before main()) would already have
// printed, and we would see nothing after it — that is a real result, not
// a gap. This custom main adds one more print strictly between "main()"
// entered" and "QApplication about to construct", so a hang inside
// QApplication construction is distinguished from a hang in process
// entry/loader/other-TU static init (which would stop BEFORE this line).
// What this proves: whether the process reached main() in this
// translation unit at all. What it does NOT prove: which DLL or which
// other static initializer (library/Qt/gtest/OpenSSL/curl/Drogon) is
// responsible if we never get here — for that see the T1(c) loader-check
// suggestion in the R14 task notes (workflow-side, not in this diff).
int main(int argc, char *argv[]) {
    std::fprintf(stderr, "[frontend_qt_test] >>> main entered\n");
    std::fflush(stderr);
    std::fprintf(stderr, "[frontend_qt_test] >>> about to construct QApplication\n");
    std::fflush(stderr);
    QApplication app(argc, argv);
    std::fprintf(stderr, "[frontend_qt_test] >>> QApplication constructed; about to qExec\n");
    std::fflush(stderr);
    FrontendTest tc;
    QTEST_SET_MAIN_SOURCE_PATH
    const int rc = QTest::qExec(&tc, argc, argv);
    std::fprintf(stderr, "[frontend_qt_test] >>> qExec returned %d\n", rc);
    std::fflush(stderr);
    return rc;
}
#include "test_frontend.moc"
