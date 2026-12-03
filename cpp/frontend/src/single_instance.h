// AIMS Qt frontend — single instance.
// Qt: QLocalServer ("AIMS.Frontend") is the authoritative lock; it removes
// a stale socket file left by a crashed run, so a killed first instance
// cannot wedge later starts. (An earlier QSharedMemory design did exactly
// that and was removed — see single_instance.cpp.) On Windows the two
// Python mutex names are ALSO claimed, so the Qt frontend never runs side
// by side with the Python launcher / portable backend (hybrid plan §6.1):
//   installer launcher: Global\AIMS.Desktop.Launcher.7f3c1a2b
//   portable backend:   AIMS-Backend-Mutex
// (Names copied verbatim from app/launcher/platform_win.py:20 and
// run_standalone.py:450 via aims-qt-hybrid-plan.md §6.1; no third name invented.)
#pragma once
#include <QLocalServer>
#include <QObject>
#include <QString>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace aims {

class SingleInstance : public QObject {
    Q_OBJECT
public:
    explicit SingleInstance(QObject *parent = nullptr);
    // R17 fix (CI #29): never leak the Windows mutex handles — a
    // refused instance (acquire() returned false) must not keep the
    // process's named mutex object alive for later acquire() calls
    // in this process. release() is a no-op on null handles.
    ~SingleInstance() override { release(); }
    // True when this process owns the instance. A second launch returns
    // false and notifies the running instance to come to front.
    bool acquire();
    void release();

signals:
    void activateRequested();

private:
    QLocalServer *server_ = nullptr;
#ifdef Q_OS_WIN
    HANDLE launcherMutex_ = nullptr;
    HANDLE backendMutex_ = nullptr;
#endif
};

}  // namespace aims
