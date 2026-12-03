// AIMS single-process industrial desktop app — Qt6 HMI + in-process HTTP backend.
//
// Startup order:
//   1. CLI check (--help / --init-only)
//   2. QApplication + rotating desktop log + saved industrial theme
//   3. Single-instance lock (pokable via QLocalSocket)
//   4. Database init (SQLite WAL / PostgreSQL, migrate + seed)
//   5. In-process HTTP service thread (127.0.0.1:PORT)
//   6. Login dialog -> 14-page Industrial HMI MainWindow
//
// Shutdown order is the strict reverse:
//   Qt event loop exits -> stop HTTP -> join HTTP thread -> release lock -> close DB (WAL checkpoint).
#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QMutex>
#include <QSocketNotifier>
#include <QStandardPaths>
#include <QTcpSocket>
#include <QTextStream>
#include <QThread>
#include <QtGlobal>

#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <thread>
#ifndef _WIN32
#include <unistd.h>
#endif

#include "industrial_theme.h"
#include "login_dialog.h"
#include "main_window.h"
#include "server.h"
#include "single_instance.h"

namespace {

using Clock = std::chrono::steady_clock;
Clock::time_point g_t0;
bool g_bench = false;

QMutex g_logMutex;
QString g_logPath;
constexpr qint64 kMaxLogBytes = 5 * 1024 * 1024;  // 5 MB log rotation

void desktopMessageHandler(QtMsgType type, const QMessageLogContext &, const QString &msg) {
    const char *level = "INFO";
    switch (type) {
        case QtDebugMsg: level = "DEBUG"; break;
        case QtInfoMsg: level = "INFO"; break;
        case QtWarningMsg: level = "WARN"; break;
        case QtCriticalMsg: level = "ERROR"; break;
        case QtFatalMsg: level = "FATAL"; break;
    }
    const QString line = QStringLiteral("[%1] [%2] %3\n")
                             .arg(QDateTime::currentDateTime().toString(Qt::ISODateWithMs),
                                  QString::fromLatin1(level), msg);
    QMutexLocker lock(&g_logMutex);
    if (!g_logPath.isEmpty()) {
        QFile f(g_logPath);
        if (f.size() >= kMaxLogBytes) {
            const QString rotated = g_logPath + QStringLiteral(".1");
            QFile::remove(rotated);
            QFile::rename(g_logPath, rotated);
        }
        if (f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
            QTextStream ts(&f);
            ts << line;
        }
    }
    if (type >= QtWarningMsg || g_bench) {
        std::fputs(line.toUtf8().constData(), stderr);
        std::fflush(stderr);
    }
    if (type == QtFatalMsg) std::abort();
}

void installRotatingLog() {
    QString logDir = qEnvironmentVariable("AIMS_LOG_DIR");
    if (logDir.isEmpty()) {
        logDir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) +
                 QStringLiteral("/logs");
    }
    QDir().mkpath(logDir);
    g_logPath = logDir + QStringLiteral("/aims-desktop.log");
    qInstallMessageHandler(&desktopMessageHandler);
}

void bench(const char *stage) {
    if (!g_bench) return;
    const auto ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - g_t0)
            .count();
    std::cerr << "[bench] " << stage << " " << ms << " ms" << std::endl;
}

bool waitForBackend(int port, int timeoutMs) {
    const auto deadline = Clock::now() + std::chrono::milliseconds(timeoutMs);
    while (Clock::now() < deadline) {
        QTcpSocket sock;
        sock.connectToHost(QStringLiteral("127.0.0.1"), static_cast<quint16>(port));
        if (sock.waitForConnected(200)) return true;
        QThread::msleep(100);
    }
    return false;
}

#ifndef _WIN32
int g_signalFd[2] = {-1, -1};

void onUnixSignal(int) {
    if (g_signalFd[1] >= 0) {
        const char b = 1;
        ::write(g_signalFd[1], &b, 1);
    }
}

void installQuitOnSignal(QApplication *app) {
    if (::pipe(g_signalFd) != 0) return;
    auto *notifier = new QSocketNotifier(g_signalFd[0], QSocketNotifier::Read, app);
    QObject::connect(notifier, &QSocketNotifier::activated, app, [app](int) {
        char b = 0;
        ::read(g_signalFd[0], &b, 1);
        qInfo("Received SIGTERM/SIGINT; quitting.");
        aims::MainWindow::setQuitting(true);
        for (QWidget *w : QApplication::topLevelWidgets()) w->close();
        app->quit();
    });
    std::signal(SIGTERM, &onUnixSignal);
    std::signal(SIGINT, &onUnixSignal);
}
#else
void installQuitOnSignal(QApplication *) {}
#endif

void printUsage() {
    std::cout << "AIMS single-process industrial app (Qt6 HMI + in-process HTTP backend)\n"
                 "\n"
                 "Usage:\n"
                 "  aims [--minimized]              start the desktop app\n"
                 "  aims --init-only [--report <path>]\n"
                 "                                  init the database, write the\n"
                 "                                  install report JSON, then exit\n"
                 "                                  (installer provision step)\n"
                 "  aims --help                     this help\n"
                 "\n"
                 "Environment:\n"
                 "  AIMS_ENV_FILE=<path>  aims.env location (default: search next\n"
                 "                          to the exe / working directory)\n"
                 "  AIMS_CPP_PORT=<port>  listen port (default: PORT from aims.env,\n"
                 "                          else 8000)\n"
                 "  AIMS_LOG_DIR=<dir>    override desktop rotating log directory\n"
                 "  AIMS_BENCH=1          log startup stage timings to stderr\n"
                 "  AIMS_DIAG=1           enable low-level startup diagnostics\n";
}

}  // namespace

int main(int argc, char *argv[]) {
    g_t0 = Clock::now();
    g_bench = std::getenv("AIMS_BENCH") != nullptr &&
              std::string(std::getenv("AIMS_BENCH")) == "1";

    std::string exe_dir;
    if (argc > 0) {
        std::filesystem::path p(argv[0]);
        if (p.has_parent_path()) exe_dir = p.parent_path().string();
    }

    bool minimized = false;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--help" || a == "-h") {
            printUsage();
            return 0;
        }
        if (a == "--minimized") minimized = true;
    }

    if (const char *d = std::getenv("AIMS_DIAG"); d && std::string(d) == "1") {
        std::fprintf(stderr, "[app main] >>> main() entered (argc=%d)\n", argc);
        std::fflush(stderr);
    }
    const int init_rc = aims::server::init_only_main(argc, argv, exe_dir);
    if (init_rc >= 0) return init_rc;

    QApplication app(argc, argv);
    app.setApplicationName("AIMS");
    app.setApplicationVersion("2.0.0-industrial");
    app.setOrganizationName("AIMS");
    installRotatingLog();
    aims::theme::applySavedTheme(app);

    aims::SingleInstance guard;
    if (!guard.acquire()) {
        qWarning("AIMS is already running; activating the existing window.");
        return 0;
    }

    // 1) Database first (migrate + seed, SQLite WAL + integrity check).
    aims::Settings settings;
    std::unique_ptr<aims::db::Db> db;
    if (!aims::server::init(exe_dir, settings, db)) {
        qCritical("Database initialisation failed; see the log above.");
        guard.release();
        return 1;
    }
    bench("db-init");

    // 2) HTTP service in an in-process thread (same routes, same port).
    const int port = aims::server::effective_port(settings);
    aims::server::register_http(settings, db.get());
    std::thread httpThread([] { aims::server::run_http(); });
    if (!waitForBackend(port, 15000)) {
        qCritical("In-process backend did not start listening on port %d "
                  "within 15 s (is another AIMS already using the port?).",
                  port);
        aims::server::stop_http();
        httpThread.join();
        guard.release();
        return 1;
    }
    bench("backend-listening");

    installQuitOnSignal(&app);

    // 3) Frontend talks to the in-process backend.
    aims::ApiClient api;
    api.setBaseUrl(QStringLiteral("http://127.0.0.1:%1/api/v1").arg(port));

    aims::LoginDialog login(&api);
    bench("login-ready");
    const bool loggedIn =
        (login.exec() == QDialog::Accepted && login.loggedIn());
    if (!loggedIn) {
        aims::server::stop_http();
        httpThread.join();
        guard.release();
        return 0;
    }

    aims::MainWindow window(&api);
    QObject::connect(&guard, &aims::SingleInstance::activateRequested, &window,
                     [&window] { window.showNormal(); window.raise(); window.activateWindow(); });
    if (minimized)
        window.showMinimized();
    else
        window.show();
    bench("main-window-shown");
    const int rc = app.exec();

    // Shutdown, reverse order: stop HTTP first, then join, then release.
    // `db` outlives the HTTP thread and checkpoints WAL in ~SqliteDb().
    aims::server::stop_http();
    httpThread.join();
    guard.release();
    return rc;
}
