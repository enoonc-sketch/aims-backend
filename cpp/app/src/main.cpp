// AIMS single-process app — Stage 6 (plan §3.2).
//
// Startup order (exactly the plan's): Qt application -> init database
// (migrate + seed, reused from the backend via server::init) -> start the
// HTTP service in an in-process thread (same routes, same 127.0.0.1:PORT)
// -> open the login window. The frontend's ApiClient points at the
// in-process backend; no second process is ever spawned.
//
// Shutdown order is the reverse: Qt event loop exits -> stop the HTTP
// service (drogon::app().quit()) -> join the HTTP thread -> release the
// single-instance guard -> exit. The database handle outlives the HTTP
// thread (controllers read it through app_context).
//
// CLI:
//   aims [--minimized]            normal start (login window, then 14 pages)
//   aims --init-only [--report <path>]
//                                 installer provision mode: init the DB,
//                                 write the install report JSON, exit.
//                                 No window is created.
//   aims --help                   usage, exit 0.
//
// Env:
//   AIMS_BENCH=1  log stage timings to stderr (cold-start measurement;
//                 see docs/install.md §baseline). Off by default.
#include <QApplication>
#include <QSocketNotifier>
#include <QTcpSocket>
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

#include "login_dialog.h"
#include "main_window.h"
#include "server.h"
#include "single_instance.h"

namespace {

using Clock = std::chrono::steady_clock;
Clock::time_point g_t0;
bool g_bench = false;

void bench(const char *stage) {
    if (!g_bench) return;
    const auto ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - g_t0)
            .count();
    std::cerr << "[bench] " << stage << " " << ms << " ms" << std::endl;
}

// Wait until something accepts TCP on 127.0.0.1:port (the in-process HTTP
// service is up) or the timeout expires. A plain TCP connect is enough:
// the login dialog retries nothing, so the backend must be listening
// before it opens.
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
    // Async-signal-safe: only write() one byte.
    if (g_signalFd[1] >= 0) {
        const char b = 1;
        ::write(g_signalFd[1], &b, 1);
    }
}

// SIGTERM/SIGINT must quit the whole app, not just the HTTP service.
// Drogon installs its own SIGTERM/SIGINT handler in run() (graceful HTTP
// shutdown): on SIGTERM it stops the HTTP loop and returns — which is
// enough for the standalone backend (main() then exits), but in this app
// the Qt event loop would keep running with the login window open and the
// process would ignore `kill` forever (verified 2026-11-25: SigCgt had
// SIGTERM caught, process alive 4+ minutes after SIGTERM). So install our
// handler AFTER the HTTP thread has started (so it wins over Drogon's),
// and let it quit the Qt loop; the normal shutdown path below
// (stop_http + join) still runs afterwards.
void installQuitOnSignal(QApplication *app) {
    if (::pipe(g_signalFd) != 0) return;
    auto *notifier = new QSocketNotifier(g_signalFd[0], QSocketNotifier::Read, app);
    QObject::connect(notifier, &QSocketNotifier::activated, app, [app](int) {
        char b = 0;
        ::read(g_signalFd[0], &b, 1);
        qInfo("Received SIGTERM/SIGINT; quitting.");
        // quit() alone cannot exit a modal dialog's nested event loop
        // (e.g. the login dialog): close every top-level window first so
        // login.exec() returns, then quit the main loop. The main window's
        // closeEvent prompt is suppressed via setQuitting — otherwise a
        // headless `kill` would stall on a dialog nobody can dismiss.
        aims::MainWindow::setQuitting(true);
        for (QWidget *w : QApplication::topLevelWidgets()) w->close();
        app->quit();
    });
    std::signal(SIGTERM, &onUnixSignal);
    std::signal(SIGINT, &onUnixSignal);
}
#else
// Windows has no POSIX pipe()/read()/write() for signal forwarding and no
// SIGTERM semantics: nothing to install; the Qt loop quits via the main
// window close path.
void installQuitOnSignal(QApplication *) {}
#endif

void printUsage() {    std::cout << "AIMS single-process app (Qt frontend + in-process HTTP backend)\n"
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
                 "  AIMS_BENCH=1          log startup stage timings to stderr\n";
}

}  // namespace

int main(int argc, char *argv[]) {
    g_t0 = Clock::now();
    g_bench = std::getenv("AIMS_BENCH") != nullptr &&
              std::string(std::getenv("AIMS_BENCH")) == "1";

    std::string exe_dir;
    if (argc > 0) {
        std::error_code ec;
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

    // Installer provision mode: no QApplication, no window — init the DB
    // and exit. (init_only_main returns -1 when --init-only was not given.)
    // R14 diagnostic (T2): print right at main() entry, before
    // init_only_main is even called, so a hang anywhere inside
    // init_only_main/init() (see server.cpp's diag() prints) is clearly
    // distinguished from main() itself never being reached.
    std::fprintf(stderr, "[app main] >>> main() entered (argc=%d)\n", argc);
    std::fflush(stderr);
    const int init_rc = aims::server::init_only_main(argc, argv, exe_dir);
    if (init_rc >= 0) return init_rc;

    QApplication app(argc, argv);
    app.setApplicationName("AIMS");
    app.setApplicationVersion("0.1.0-stage6");
    app.setOrganizationName("AIMS");

    aims::SingleInstance guard;
    if (!guard.acquire()) {
        // No modal dialog here: a second instance must exit immediately,
        // and a modal box would block forever with no user to dismiss it
        // (e.g. offscreen / automated launch). The running instance is
        // already poked to the front via QLocalSocket inside acquire().
        qWarning("AIMS is already running; activating the existing window.");
        return 0;
    }

    // 1) Database first (migrate + seed, same code as the standalone
    // backend). On failure the app exits before any window appears.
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

    // SIGTERM/SIGINT -> quit the Qt loop (see installQuitOnSignal).
    installQuitOnSignal(&app);

    // 3) Frontend talks to the in-process backend (never to a stale
    // persisted address from a previous dev run).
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
    // `db` outlives the HTTP thread (controllers read it via app_context).
    aims::server::stop_http();
    httpThread.join();
    guard.release();
    return rc;
}
