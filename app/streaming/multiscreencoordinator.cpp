#include "multiscreencoordinator.h"

#include "backend/nvcomputer.h"
#include "backend/nvhttp.h"
#include "streaming/session.h"

#include <Limelight.h>
#include <openssl/rand.h>

#include <QCoreApplication>
#include <QLocalServer>
#include <QLocalSocket>
#include <QProcess>
#include <QThread>
#include <QTimer>

#ifdef Q_OS_WIN32
#include <Windows.h>
#endif

MultiScreenCoordinator::MultiScreenCoordinator(NvComputer* computer, QList<WorkspaceScreenPlan> plans,
                                               MultiScreenOptions::HostLayout layout, bool removeOnEnd,
                                               QObject* parent)
    : QObject(parent),
      m_Computer(computer),
      m_Host(computer->uuid),
      m_Plans(std::move(plans)),
      m_Layout(layout),
      m_RemoveOnEnd(removeOnEnd),
      m_WorkspaceId(QString::number(QCoreApplication::applicationPid()))
{
    for (int k = 1; k < m_Plans.size(); k++) {
        Child child;
        child.plan = m_Plans[k];
        m_Children.append(child);
    }

    if (!m_Children.isEmpty()) {
        m_Server = new QLocalServer(this);
        // Only this user's processes may talk to a Workspace.
        m_Server->setSocketOptions(QLocalServer::UserAccessOption);
        const QString name = MultiScreenOptions::serverName(m_WorkspaceId);
        QLocalServer::removeServer(name);
        if (!m_Server->listen(name)) {
            qWarning() << "[workspace] cannot listen on" << name << ":" << m_Server->errorString();
        }
        connect(m_Server, &QLocalServer::newConnection, this, &MultiScreenCoordinator::onNewConnection);
    }
}

MultiScreenCoordinator::~MultiScreenCoordinator()
{
    for (Child& child : m_Children) {
        if (child.process != nullptr && child.process->state() != QProcess::NotRunning) {
            child.process->kill();
            child.process->waitForFinished(1000);
        }
    }
}

void MultiScreenCoordinator::attach(Session* mainSession)
{
    m_MainSession = mainSession;
    // Queued: connectionStarted is emitted on the connection thread; the children and the
    // socket server belong to this (main) thread.
    connect(mainSession, &Session::connectionStarted, this, &MultiScreenCoordinator::onMainConnected,
            Qt::QueuedConnection);
    connect(mainSession, &Session::quitStarting, this, &MultiScreenCoordinator::onMainEnded,
            Qt::QueuedConnection);
    connect(mainSession, &Session::sessionFinished, this, &MultiScreenCoordinator::onMainEnded,
            Qt::QueuedConnection);
    connect(mainSession, &QObject::destroyed, this, &MultiScreenCoordinator::onMainEnded,
            Qt::QueuedConnection);
    qInfo() << "[workspace]" << m_Plans.size() << "screen(s) for host" << m_Host
            << "layout" << MultiScreenOptions::layoutName(m_Layout);
}

void MultiScreenCoordinator::onMainConnected()
{
    if (m_MainConnected || m_Ending)
        return;
    m_MainConnected = true;
    startNextPending();
}

void MultiScreenCoordinator::startNextPending()
{
    if (m_Ending || m_Starting >= 0)
        return;
    for (int slot = 0; slot < m_Children.size(); slot++) {
        Child& child = m_Children[slot];
        if (child.process == nullptr && !child.up && child.restarts <= kMaxRestarts && !child.userQuit) {
            startChild(slot);
            return;
        }
    }
}

void MultiScreenCoordinator::startChild(int slot)
{
    Child& child = m_Children[slot];
    const QStringList args = WorkspacePlanner::childArguments(m_Host, child.plan, m_Plans.size(),
                                                              m_Layout, m_WorkspaceId);
    qInfo() << "[workspace] starting screen" << child.plan.index << args;

    child.up = false;
    child.process = new QProcess(this);
    child.process->setProgram(QCoreApplication::applicationFilePath());
    child.process->setArguments(args);
    child.process->setProcessChannelMode(QProcess::ForwardedChannels);
    connect(child.process, &QProcess::finished, this, [this, slot]() { onChildExited(slot); });
    connect(child.process, &QProcess::errorOccurred, this, [this, slot](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            qWarning() << "[workspace] screen" << slot + 1 << "failed to start";
            onChildExited(slot);
        }
    });
    m_Starting = slot;
    child.process->start();

    // Never wait forever for one screen: the next one starts anyway.
    QTimer::singleShot(kChildConnectTimeoutMs, this, [this, slot]() {
        if (m_Starting == slot) {
            qWarning() << "[workspace] screen" << slot + 1 << "did not report a connection in time";
            m_Starting = -1;
            startNextPending();
        }
    });
}

void MultiScreenCoordinator::onNewConnection()
{
    while (QLocalSocket* socket = m_Server->nextPendingConnection()) {
        socket->setParent(this);
        connect(socket, &QLocalSocket::readyRead, this, [this, socket]() {
            while (socket->canReadLine())
                onChildMessage(socket, socket->readLine().trimmed());
        });
        connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
    }
}

void MultiScreenCoordinator::onChildMessage(QLocalSocket* socket, const QByteArray& line)
{
    const QList<QByteArray> parts = line.split(' ');
    const QByteArray verb = parts.value(0);
    const int index = parts.value(1).toInt();
    const int slot = index - 1;
    const bool valid = slot >= 0 && slot < m_Children.size();

    if (verb == "hello" && valid) {
        m_Children[slot].socket = socket;
        if (m_Ending)
            socket->write("quit\n");
    }
    else if (verb == "up" && valid) {
        qInfo() << "[workspace] screen" << index << "is connected";
        m_Children[slot].up = true;
        if (m_Starting == slot) {
            m_Starting = -1;
            startNextPending();
        }
    }
    else if (verb == "lost" && valid) {
        qWarning() << "[workspace] screen" << index << "lost its stream";
        // Its window would wait on an error dialog: end it, and onChildExited() decides on a
        // second start.
        if (m_Children[slot].process != nullptr)
            m_Children[slot].process->kill();
    }
    else if (verb == "quit-all") {
        qInfo() << "[workspace] a screen was ended by the user: ending the Workspace";
        if (valid)
            m_Children[slot].userQuit = true;
        if (!m_MainEnded && m_MainSession)
            m_MainSession->requestEnd(false);
        endAll();
    }
}

void MultiScreenCoordinator::onChildExited(int slot)
{
    Child& child = m_Children[slot];
    if (child.process == nullptr)
        return;
    const int exitCode = child.process->exitCode();
    child.process->deleteLater();
    child.process = nullptr;
    child.socket = nullptr;
    const bool wasUp = child.up;
    child.up = false;
    if (m_Starting == slot)
        m_Starting = -1;

    if (m_Ending) {
        maybeFinish();
        return;
    }
    if (child.userQuit) {
        endAll();
        return;
    }
    child.restarts++;
    if (child.restarts <= kMaxRestarts) {
        qWarning() << "[workspace] screen" << slot + 1 << "ended unexpectedly (exit" << exitCode
                   << (wasUp ? ", was streaming)" : ", never connected)") << "- starting it again";
    }
    else {
        qWarning() << "[workspace] screen" << slot + 1 << "ended unexpectedly again; leaving it closed";
    }
    startNextPending();
}

void MultiScreenCoordinator::onMainEnded()
{
    if (m_MainEnded)
        return;
    m_MainEnded = true;
    endAll();
}

void MultiScreenCoordinator::endAll()
{
    if (!m_Ending) {
        m_Ending = true;
        m_Starting = -1;
        for (Child& child : m_Children) {
            if (child.process == nullptr)
                continue;
            if (child.socket != nullptr && child.socket->state() == QLocalSocket::ConnectedState) {
                child.socket->write("quit\n");
                child.socket->flush();
            }
            else {
                // Not talking to us yet: nothing to end gracefully.
                child.process->kill();
            }
        }
        // Whatever has not gone by itself after the grace period is stopped.
        QTimer::singleShot(kChildQuitGraceMs, this, [this]() {
            for (Child& child : m_Children)
                if (child.process != nullptr)
                    child.process->kill();
        });
    }
    maybeFinish();
}

void MultiScreenCoordinator::maybeFinish()
{
    if (m_Finished || !m_Ending || !m_MainEnded)
        return;
    for (const Child& child : std::as_const(m_Children))
        if (child.process != nullptr)
            return;
    m_Finished = true;
    if (m_Server != nullptr)
        m_Server->close();
    if (m_RemoveOnEnd)
        disconnectMonitors();
    else {
        emit finished();
        deleteLater();
    }
}

void MultiScreenCoordinator::disconnectMonitors()
{
    // Disconnect Monitor from the main screen ends this client's Remote Monitor and every
    // Workspace screen it owns (host: nvhttp.cpp, launch(), screen_request.index == 0). The
    // host answers 410 with a success message: like any host control without a stream.
    NvComputer* computer = m_Computer;
    const WorkspaceScreenPlan main = m_Plans.value(0);
    QThread* worker = QThread::create([computer, main]() {
        STREAM_CONFIGURATION config;
        LiInitializeStreamConfiguration(&config);
        config.width = main.width > 0 ? main.width : 1920;
        config.height = main.height > 0 ? main.height : 1080;
        config.fps = main.fps > 0 ? main.fps : 60;
        config.audioConfiguration = AUDIO_CONFIGURATION_STEREO;
        RAND_bytes(reinterpret_cast<unsigned char*>(config.remoteInputAesKey), sizeof(config.remoteInputAesKey));
        RAND_bytes(reinterpret_cast<unsigned char*>(config.remoteInputAesIv), 4);
        QString rtspSessionUrl;
        bool virtualDisplayReady = false;
        try {
            NvHTTP http(computer);
            http.startApp("launch", false, MultiScreenOptions::kDisconnectMonitorAppId, &config,
                          false, false, 0, false, false, rtspSessionUrl, virtualDisplayReady);
            qInfo() << "[workspace] Disconnect Monitor accepted";
        } catch (const GfeHttpResponseException& e) {
            if (e.getStatusCode() == 410)
                qInfo() << "[workspace] host removed the Workspace screens:" << e.getStatusMessage();
            else
                qWarning() << "[workspace] Disconnect Monitor failed:" << e.getStatusCode() << e.getStatusMessage();
        } catch (const QtNetworkReplyException& e) {
            qWarning() << "[workspace] Disconnect Monitor failed:" << e.toQString();
        }
    });
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    connect(worker, &QThread::finished, this, [this]() {
        emit finished();
        deleteLater();
    });
    worker->start();
}

// ── The child's end ────────────────────────────────────────────────────────────────────

namespace WorkspaceProcessQos
{

#ifdef Q_OS_WIN32
static DWORD s_PreviousPriorityClass = 0;
#endif

void enter()
{
#ifdef Q_OS_WIN32
    PROCESS_POWER_THROTTLING_STATE state {};
    state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    state.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED | PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
    state.StateMask = 0;  // controlled and off: never throttled, timer requests honoured
    const bool unthrottled = SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof(state));

    if (s_PreviousPriorityClass == 0) {
        s_PreviousPriorityClass = GetPriorityClass(GetCurrentProcess());
    }
    const bool raised = SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);
    qInfo() << "[workspace] power throttling" << (unthrottled ? "off" : "unchanged") << "- priority"
            << (raised ? "above normal" : "unchanged");
#endif
}

void leave()
{
#ifdef Q_OS_WIN32
    PROCESS_POWER_THROTTLING_STATE state {};
    state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;  // masks 0: Windows decides again
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof(state));
    if (s_PreviousPriorityClass != 0) {
        SetPriorityClass(GetCurrentProcess(), s_PreviousPriorityClass);
        s_PreviousPriorityClass = 0;
    }
#endif
}

} // namespace WorkspaceProcessQos

WorkspaceLink::WorkspaceLink(const QString& workspaceId, int screenIndex, Session* session)
    : QObject(session),
      m_Socket(new QLocalSocket(this)),
      m_ScreenIndex(screenIndex),
      m_Session(session)
{
    connect(m_Socket, &QLocalSocket::readyRead, this, [this]() {
        while (m_Socket->canReadLine()) {
            if (m_Socket->readLine().trimmed() == "quit" && m_Session) {
                qInfo() << "[workspace] the Workspace is ending: closing this screen";
                m_CoordinatorRequestedQuit = true;
                m_Session->requestEnd(false);
            }
        }
    });
    m_Socket->connectToServer(MultiScreenOptions::serverName(workspaceId));
    if (m_Socket->waitForConnected(2000)) {
        send(QByteArrayLiteral("hello ") + QByteArray::number(m_ScreenIndex));
    }
    else {
        qWarning() << "[workspace] no coordinator at" << MultiScreenOptions::serverName(workspaceId);
    }
}

void WorkspaceLink::notifyUp()
{
    send(QByteArrayLiteral("up ") + QByteArray::number(m_ScreenIndex));
}

void WorkspaceLink::notifyEnded(bool unexpected)
{
    if (m_CoordinatorRequestedQuit)
        return;
    send(unexpected ? QByteArrayLiteral("lost ") + QByteArray::number(m_ScreenIndex)
                    : QByteArrayLiteral("quit-all"));
}

void WorkspaceLink::send(const QByteArray& line)
{
    if (m_Socket->state() != QLocalSocket::ConnectedState)
        return;
    m_Socket->write(line + '\n');
    // Synchronous on purpose: the last message is written just before this process exits.
    m_Socket->waitForBytesWritten(1000);
}
