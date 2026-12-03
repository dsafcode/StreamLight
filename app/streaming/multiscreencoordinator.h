#pragma once

#include <QObject>
#include <QPointer>
#include <QVector>

#include "workspaceplan.h"

class NvComputer;
class QLocalServer;
class QLocalSocket;
class QProcess;
class Session;

/**
 * Runs a Workspace's extra screens (multi-screen plan, B2).
 *
 * Screen 0 is an ordinary in-process Session. Once it is connected, this starts one
 * `StreamLight.exe stream … --multiscreen-child` process per extra screen, one at a time —
 * each after the previous one reports its connection, because a host without encrypted RTSP
 * matches a pending launch by address and cannot tell two of ours apart.
 *
 *   - screen 0 ending ends every child;
 *   - a child that ends unexpectedly is started again, once;
 *   - ending any child the user's way (quit shortcut, closing its window) ends them all;
 *   - when all are gone, Disconnect Monitor removes the host's virtual screens if the
 *     Workspace says so (removeOnEnd).
 *
 * The children talk back through a local socket named after this process
 * (MultiScreenOptions::serverName), one line per message: "hello <k>", "up <k>", "lost <k>"
 * and "quit-all" from a child, "quit" to one.
 */
class MultiScreenCoordinator : public QObject
{
    Q_OBJECT

public:
    MultiScreenCoordinator(NvComputer* computer, QList<WorkspaceScreenPlan> plans,
                           MultiScreenOptions::HostLayout layout, bool removeOnEnd,
                           QObject* parent = nullptr);
    ~MultiScreenCoordinator() override;

    /** Follows screen 0: children start once it connects and end when it does. */
    void attach(Session* mainSession);

    QString workspaceId() const { return m_WorkspaceId; }

    static constexpr int kChildConnectTimeoutMs = 45000;
    static constexpr int kChildQuitGraceMs = 5000;
    static constexpr int kMaxRestarts = 1;

signals:
    /** Everything has ended and the host has been told; the coordinator deletes itself next. */
    void finished();

private slots:
    void onMainConnected();
    void onMainEnded();
    void onNewConnection();

private:
    struct Child
    {
        WorkspaceScreenPlan plan;
        QProcess* process = nullptr;
        QLocalSocket* socket = nullptr;
        int restarts = 0;
        bool up = false;
        bool userQuit = false;
    };

    void startChild(int slot);
    void startNextPending();
    void onChildMessage(QLocalSocket* socket, const QByteArray& line);
    void onChildExited(int slot);
    void endAll();
    void maybeFinish();
    void disconnectMonitors();

    NvComputer* m_Computer;
    QString m_Host;
    QList<WorkspaceScreenPlan> m_Plans;
    MultiScreenOptions::HostLayout m_Layout;
    bool m_RemoveOnEnd;
    QString m_WorkspaceId;
    QLocalServer* m_Server = nullptr;
    QVector<Child> m_Children;   // one per extra screen: m_Children[k-1] is screen k
    QPointer<Session> m_MainSession;
    bool m_MainConnected = false;
    bool m_MainEnded = false;
    bool m_Ending = false;
    bool m_Finished = false;
    int m_Starting = -1;         // the child whose connection is awaited, or -1
};

/**
 * Keeps a Workspace screen's process at full speed while it streams. Only one screen has the
 * keyboard focus, so Windows treats every other screen's process as a background app; on a
 * laptop it may then throttle it (EcoQoS: efficiency cores, coarse timers), and the pointer lags
 * on that screen. enter() opts the process out of power throttling and raises its priority to
 * above normal; leave() hands both back to Windows. No-ops outside Windows.
 */
namespace WorkspaceProcessQos
{
void enter();
void leave();
}

/**
 * The child's end of the link (a process started with --workspace-id). Created by the Session
 * of a Workspace screen; reports its connection and how it ended, and ends the session when
 * the coordinator says "quit".
 */
class WorkspaceLink : public QObject
{
    Q_OBJECT

public:
    WorkspaceLink(const QString& workspaceId, int screenIndex, Session* session);

    void notifyUp();
    /** The stream ended: "quit-all" if the user ended it, "lost <k>" if it broke. */
    void notifyEnded(bool unexpected);

private:
    void send(const QByteArray& line);

    QLocalSocket* m_Socket;
    int m_ScreenIndex;
    QPointer<Session> m_Session;
    bool m_CoordinatorRequestedQuit = false;
};
