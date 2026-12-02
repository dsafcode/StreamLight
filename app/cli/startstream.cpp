#include "startstream.h"
#include "backend/computermanager.h"
#include "backend/computerseeker.h"
#include "streaming/session.h"
#include "settings/appsettings.h"
#include "backend/boxartmanager.h"
#include "backend/nvapp.h"
#include "streaming/multiscreenoptions.h"

#include <QCoreApplication>
#include <QTimer>

#define COMPUTER_SEEK_TIMEOUT 30000
#define APP_SEEK_TIMEOUT 10000

namespace CliStartStream
{

enum State {
    StateInit,
    StateSeekComputer,
    StateSeekApp,
    StateStartSession,
    StateFailure,
};

class Event
{
public:
    enum Type {
        AppQuitCompleted,
        AppQuitRequested,
        ComputerFound,
        ComputerUpdated,
        Executed,
        Timedout,
    };

    Event(Type type)
        : type(type), computerManager(nullptr), computer(nullptr) {}

    Type type;
    ComputerManager *computerManager;
    NvComputer *computer;
    QString errorMessage;
};

class LauncherPrivate
{
    Q_DECLARE_PUBLIC(Launcher)

public:
    LauncherPrivate(Launcher *q) : q_ptr(q) {}

    void handleEvent(Event event)
    {
        Q_Q(Launcher);
        Session* session;
        NvApp app;

        switch (event.type) {
        // Occurs when CliStartStreamSegue becomes visible and the UI calls launcher's execute()
        case Event::Executed:
            if (m_State == StateInit) {
                m_State = StateSeekComputer;
                m_ComputerManager = event.computerManager;

                m_ComputerSeeker = new ComputerSeeker(m_ComputerManager, m_ComputerName, q);
                q->connect(m_ComputerSeeker, &ComputerSeeker::computerFound,
                           q, &Launcher::onComputerFound);
                q->connect(m_ComputerSeeker, &ComputerSeeker::errorTimeout,
                           q, &Launcher::onTimeout);
                m_ComputerSeeker->start(COMPUTER_SEEK_TIMEOUT);

                q->connect(m_ComputerManager, &ComputerManager::computerStateChanged,
                           q, &Launcher::onComputerUpdated);
                q->connect(m_ComputerManager, &ComputerManager::quitAppCompleted,
                           q, &Launcher::onQuitAppCompleted);

                emit q->searchingComputer();
            }
            break;
        // Occurs when searched computer is found
        case Event::ComputerFound:
            if (m_State == StateSeekComputer) {
                if (event.computer->pairState == NvComputer::PS_PAIRED) {
                    m_State = StateSeekApp;
                    m_Computer = event.computer;
                    m_TimeoutTimer->start(APP_SEEK_TIMEOUT);
                    emit q->searchingApp();
                } else {
                    m_State = StateFailure;
                    QString msg = QObject::tr("Computer %1 has not been paired. "
                                              "Please open StreamLight to pair before streaming.")
                            .arg(event.computer->name);
                    emit q->failed(msg);
                }
            }
            break;
        // Occurs when a computer is updated
        case Event::ComputerUpdated:
            if (m_State == StateSeekApp) {
                if (m_SessionFactory) {
                    m_TimeoutTimer->stop();
                    QString error;
                    session = m_SessionFactory(m_Computer, error);
                    if (session == nullptr) {
                        m_State = StateFailure;
                        emit q->failed(error);
                        break;
                    }
                    m_State = StateStartSession;
                    emit q->sessionCreated(QStringLiteral("Workspace"), session, QUrl(), false);
                    break;
                }
                int index = getAppIndex();
                if (-1 != index || m_WorkspaceScreen) {
                    // A Workspace screen always streams Remote Monitor, found by its fixed
                    // identity: once this client owns a monitor, the host's list for it holds
                    // only Resume and Disconnect Monitor, so the name lookup cannot find it.
                    app = m_WorkspaceScreen ? workspaceApp() : m_Computer->appList[index];
                    m_TimeoutTimer->stop();
                    if (m_WorkspaceScreen || isNotStreaming() || isStreamingApp(app)) {
                        m_State = StateStartSession;
                        // Global ← host's active profile ← this game's overrides, as a launch
                        // from the GUI builds it, then the command-line options on top. The
                        // clone is owned by the Session.
                        StreamingPreferences* prefs = AppSettingsManager::get()->buildPrefs(
                            m_Preferences, m_Computer->uuid, app.id);
                        if (m_CommandLineOptions) {
                            m_CommandLineOptions(prefs);
                        }
                        session = new Session(m_Computer, app, prefs);
                        prefs->setParent(session);
                        // Only a cover already on disk: nothing here waits for a download,
                        // and without one the curtain simply has no picture, as before.
                        emit q->sessionCreated(app.name, session,
                                               BoxArtManager::cachedBoxArt(m_Computer, app.id),
                                               isStreamingApp(app));
                    } else {
                        emit q->appQuitRequired(getCurrentAppName());
                    }
                }
            }
            break;
        // Occurs when there was another app running on computer and user accepted quit
        // confirmation dialog
        case Event::AppQuitRequested:
            if (m_State == StateSeekApp) {
                m_ComputerManager->quitRunningApp(m_Computer);
            }
            break;
        // Occurs when the previous app quit has been completed, handles quitting errors if any
        // happened. ComputerUpdated event's handler handles session start when previous app has
        // quit.
        case Event::AppQuitCompleted:
            if (m_State == StateSeekApp && !event.errorMessage.isEmpty()) {
                m_State = StateFailure;
                emit q->failed(QObject::tr("Quitting app failed, reason: %1").arg(event.errorMessage));
            }
            break;
        // Occurs when computer or app search timed out
        case Event::Timedout:
            if (m_State == StateSeekComputer) {
                m_State = StateFailure;
                emit q->failed(QObject::tr("Failed to connect to %1").arg(m_ComputerName));
            }
            if (m_State == StateSeekApp) {
                m_State = StateFailure;
                emit q->failed(QObject::tr("Failed to find application %1").arg(m_AppName));
            }
            break;
        }
    }

    int getAppIndex() const
    {
        for (int i = 0; i < m_Computer->appList.length(); i++) {
            if (m_Computer->appList[i].name.toLower() == m_AppName.toLower()) {
                return i;
            }
        }
        return -1;
    }

    NvApp workspaceApp() const
    {
        for (const NvApp& listed : std::as_const(m_Computer->appList)) {
            if (hostControlKind(listed.id, listed.uuid, listed.name) == HostControl::RemoteMonitor) {
                return listed;
            }
        }
        NvApp monitor;
        monitor.id = MultiScreenOptions::kRemoteMonitorAppId;
        monitor.uuid = QString::fromLatin1(MultiScreenOptions::kRemoteMonitorUuid);
        monitor.name = QStringLiteral("Remote Monitor");
        return monitor;
    }

    bool isNotStreaming() const
    {
        return m_Computer->currentGameId == 0;
    }

    bool isStreamingApp(NvApp app) const
    {
        return m_Computer->currentGameId == app.id;
    }

    QString getCurrentAppName() const
    {
        for (const NvApp& app : std::as_const(m_Computer->appList)) {
            if (m_Computer->currentGameId == app.id) {
                return app.name;
            }
        }
        return "<UNKNOWN>";
    }

    Launcher *q_ptr;
    QString m_ComputerName;
    QString m_AppName;
    StreamingPreferences *m_Preferences;
    std::function<void(StreamingPreferences*)> m_CommandLineOptions;
    bool m_WorkspaceScreen = false;
    std::function<Session*(NvComputer*, QString&)> m_SessionFactory;
    ComputerManager *m_ComputerManager;
    ComputerSeeker *m_ComputerSeeker;
    NvComputer *m_Computer;
    State m_State;
    QTimer *m_TimeoutTimer;
};

Launcher::Launcher(QString computer, QString app,
                   StreamingPreferences* preferences,
                   std::function<void(StreamingPreferences*)> commandLineOptions,
                   QObject *parent)
    : QObject(parent),
      m_DPtr(new LauncherPrivate(this))
{
    Q_D(Launcher);
    d->m_ComputerName = computer;
    d->m_AppName = app;
    d->m_Preferences = preferences;
    d->m_CommandLineOptions = std::move(commandLineOptions);
    d->m_State = StateInit;
    d->m_TimeoutTimer = new QTimer(this);
    d->m_TimeoutTimer->setSingleShot(true);
    connect(d->m_TimeoutTimer, &QTimer::timeout,
            this, &Launcher::onTimeout);
}

Launcher::~Launcher()
{
}

void Launcher::setWorkspaceScreen(bool workspaceScreen)
{
    Q_D(Launcher);
    d->m_WorkspaceScreen = workspaceScreen;
}

void Launcher::setSessionFactory(std::function<Session*(NvComputer*, QString&)> factory)
{
    Q_D(Launcher);
    d->m_SessionFactory = std::move(factory);
}

void Launcher::execute(ComputerManager *manager)
{
    Q_D(Launcher);
    Event event(Event::Executed);
    event.computerManager = manager;
    d->handleEvent(event);
}

void Launcher::quitRunningApp()
{
    Q_D(Launcher);
    Event event(Event::AppQuitRequested);
    d->handleEvent(event);
}

bool Launcher::isExecuted() const
{
    Q_D(const Launcher);
    return d->m_State != StateInit;
}

void Launcher::onComputerFound(NvComputer *computer)
{
    Q_D(Launcher);
    Event event(Event::ComputerFound);
    event.computer = computer;
    d->handleEvent(event);
}

void Launcher::onComputerUpdated(NvComputer *computer)
{
    Q_D(Launcher);
    Event event(Event::ComputerUpdated);
    event.computer = computer;
    d->handleEvent(event);
}

void Launcher::onTimeout()
{
    Q_D(Launcher);
    Event event(Event::Timedout);
    d->handleEvent(event);
}

void Launcher::onQuitAppCompleted(QVariant error)
{
    Q_D(Launcher);
    Event event(Event::AppQuitCompleted);
    event.errorMessage = error.toString();
    d->handleEvent(event);
}

}
