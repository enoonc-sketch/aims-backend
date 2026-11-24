// AIMS C++ frontend — Stage 0 skeleton.
// Empty Qt Widgets shell: one main window, no pages, no backend calls yet.
// Pages (14) are Stage 5. Kept moc-free on purpose (no Q_OBJECT subclass)
// so the skeleton builds with plain Qt Widgets, no uic/moc step needed.
#include <QApplication>
#include <QMainWindow>

int main(int argc, char *argv[]) {
    QApplication app(argc, argv);
    app.setApplicationName("AIMS");
    app.setApplicationVersion("0.1.0-stage0");
    QMainWindow window;
    window.setWindowTitle("AIMS (C++ / Qt) — stage 0 skeleton");
    window.resize(800, 600);
    window.show();
    return app.exec();
}
