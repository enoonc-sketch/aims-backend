// AIMS Qt frontend — SingleInstance implementation.
#include "single_instance.h"

#include <QLocalServer>
#include <QLocalSocket>

namespace aims {

SingleInstance::SingleInstance(QObject *parent) : QObject(parent) {}

bool SingleInstance::acquire() {
#ifdef Q_OS_WIN
    launcherMutex_ = CreateMutexW(nullptr, TRUE, L"Global\\AIMS.Desktop.Launcher.7f3c1a2b");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        // R17 fix (CI #29): CreateMutexW returns a handle to the
        // EXISTING mutex even when it reports ALREADY_EXISTS. The old
        // code returned false but kept that handle in launcherMutex_
        // forever (no destructor, and the test never calls release()
        // on a refused instance). The named mutex object therefore
        // survived first.release() — a later acquire() in the same
        // process saw ALREADY_EXISTS again and failed. A refused
        // instance owns nothing, so close the handle at once.
        CloseHandle(launcherMutex_);
        launcherMutex_ = nullptr;
        return false;
    }
    backendMutex_ = CreateMutexW(nullptr, TRUE, L"AIMS-Backend-Mutex");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        // Same leak, plus worse: we already own the launcher mutex
        // above, so give it back before refusing.
        CloseHandle(backendMutex_);
        backendMutex_ = nullptr;
        ReleaseMutex(launcherMutex_);
        CloseHandle(launcherMutex_);
        launcherMutex_ = nullptr;
        return false;
    }
#endif
    // Authoritative lock: QLocalServer. Unlike QSharedMemory, a stale
    // socket file left by a crashed previous instance CAN be removed —
    // but NOT by listen() itself: listen() fails on a stale file (verified
    // 2026-11-25: after SIGKILL, /tmp/AIMS.Frontend survived and every
    // later start reported "already running"). Stage 5's comment claiming
    // listen() clears the residue was wrong. Correct order: probe with a
    // client connect first — success means a live instance owns the name
    // (poke it, exit); failure means the file is stale, so remove it and
    // listen. (Stage 6 fix, single-process startup/shutdown path.)
    QLocalSocket probe;
    probe.connectToServer(QStringLiteral("AIMS.Frontend"));
    if (probe.waitForConnected(1000)) {
        probe.write("activate");
        probe.waitForBytesWritten(1000);
        return false;
    }
    QLocalServer::removeServer(QStringLiteral("AIMS.Frontend"));
    server_ = new QLocalServer(this);
    if (!server_->listen(QStringLiteral("AIMS.Frontend"))) {
        // Lost a startup race to another fresh instance: poke it, exit.
        QLocalSocket sock;
        sock.connectToServer(QStringLiteral("AIMS.Frontend"));
        if (sock.waitForConnected(1000)) {
            sock.write("activate");
            sock.waitForBytesWritten(1000);
        }
        return false;
    }
    connect(server_, &QLocalServer::newConnection, this, [this] {
        QLocalSocket *s = server_->nextPendingConnection();
        if (s) {
            connect(s, &QLocalSocket::readyRead, this, [this, s] {
                if (s->readAll().contains("activate")) emit activateRequested();
            });
            connect(s, &QLocalSocket::disconnected, s, &QLocalSocket::deleteLater);
        }
    });
    // Best-effort second lock: QSharedMemory is intentionally NOT used.
    // A segment left by a SIGKILLed run persists (detach does not remove
    // it), so create() would fail forever and wedge every later start —
    // exactly what the stale-segment failure in testing showed. The local
    // server above is the authoritative lock: a stale socket file is
    // removed by the connect-probe above (stage 6), not by listen().
    return true;
}

void SingleInstance::release() {
#ifdef Q_OS_WIN
    if (launcherMutex_) { ReleaseMutex(launcherMutex_); CloseHandle(launcherMutex_); launcherMutex_ = nullptr; }
    if (backendMutex_) { ReleaseMutex(backendMutex_); CloseHandle(backendMutex_); backendMutex_ = nullptr; }
#endif
    if (server_) { server_->close(); }
}

}  // namespace aims
