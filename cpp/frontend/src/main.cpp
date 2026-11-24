// AIMS C++ frontend — Stage 5 entry point.
// Single-instance guard first, then login, then the 14-page main window.
// The backend is expected on http://127.0.0.1:8000 (editable in the login
// dialog, persisted in QSettings); the single-process merge (frontend +
// backend in one binary) is Stage 6 packaging work, not Stage 5.
#include <QApplication>
#include <QtGlobal>

#include "login_dialog.h"
#include "main_window.h"
#include "single_instance.h"

int main(int argc, char *argv[]) {
    QApplication app(argc, argv);
    app.setApplicationName("AIMS");
    app.setApplicationVersion("0.1.0-stage5");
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

    aims::ApiClient api;
    aims::LoginDialog login(&api);
    if (login.exec() != QDialog::Accepted || !login.loggedIn()) return 0;

    aims::MainWindow window(&api);
    QObject::connect(&guard, &aims::SingleInstance::activateRequested, &window,
                     [&window] { window.showNormal(); window.raise(); window.activateWindow(); });
    window.show();
    const int rc = app.exec();
    guard.release();
    return rc;
}
