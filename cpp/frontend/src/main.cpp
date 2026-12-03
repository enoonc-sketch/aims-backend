// AIMS C++ frontend — standalone desktop client entry point.
// Single-instance guard first, then industrial theme, login, and the 14-page HMI.
#include <QApplication>
#include <QtGlobal>

#include "industrial_theme.h"
#include "login_dialog.h"
#include "main_window.h"
#include "single_instance.h"

int main(int argc, char *argv[]) {
    QApplication app(argc, argv);
    app.setApplicationName("AIMS");
    app.setApplicationVersion("2.0.0-industrial");
    app.setOrganizationName("AIMS");
    aims::theme::applySavedTheme(app);

    aims::SingleInstance guard;
    if (!guard.acquire()) {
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
