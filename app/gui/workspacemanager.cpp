#include "workspacemanager.h"

#include "backend/computermanager.h"
#include "backend/nvcomputer.h"
#include "settings/appsettings.h"
#include "settings/streamingpreferences.h"
#include "streaming/multiscreencoordinator.h"
#include "streaming/session.h"

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QTimer>
#include <QFile>
#include <QGuiApplication>
#include <QScreen>
#include <QSettings>
#include <QStandardPaths>

#ifdef Q_OS_WIN32
#include <windows.h>
#include <dxgi1_6.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>
#endif

namespace {

const char* const kGroup = "workspaces";

QString settingsKey(const QString& hostUuid)
{
    return QStringLiteral("%1/%2").arg(QLatin1String(kGroup), hostUuid);
}

#ifdef Q_OS_WIN32
/** Desktop top-left corners of the outputs Windows is driving in HDR (advanced color) now. */
QList<QPoint> hdrOutputOrigins()
{
    QList<QPoint> origins;
    Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
        return origins;
    Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
    for (UINT a = 0; factory->EnumAdapters1(a, &adapter) != DXGI_ERROR_NOT_FOUND; a++) {
        Microsoft::WRL::ComPtr<IDXGIOutput> output;
        for (UINT o = 0; adapter->EnumOutputs(o, &output) != DXGI_ERROR_NOT_FOUND; o++) {
            Microsoft::WRL::ComPtr<IDXGIOutput6> output6;
            DXGI_OUTPUT_DESC1 desc;
            if (SUCCEEDED(output.As(&output6)) && SUCCEEDED(output6->GetDesc1(&desc)) &&
                    desc.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020) {
                origins.append(QPoint(desc.DesktopCoordinates.left, desc.DesktopCoordinates.top));
            }
            output.Reset();
        }
        adapter.Reset();
    }
    return origins;
}

QString startupShortcutPath(const QString& hostUuid)
{
    // The per-user Startup folder: no scheduled task and no elevation, and the user can see
    // and delete it like any other start-up entry.
    wchar_t* folder = nullptr;
    QString path;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Startup, 0, nullptr, &folder))) {
        path = QDir(QString::fromWCharArray(folder)).filePath(
            QStringLiteral("StreamLight Workspace %1.lnk").arg(hostUuid.left(8)));
    }
    CoTaskMemFree(folder);
    return path;
}

bool writeShortcut(const QString& linkPath, const QString& hostUuid, const QString& description)
{
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool ok = false;
    {
        Microsoft::WRL::ComPtr<IShellLinkW> link;
        if (SUCCEEDED(CoCreateInstance(__uuidof(ShellLink), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))) {
            const QString exe = QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
            const QString args = QStringLiteral("workspace %1").arg(hostUuid);
            link->SetPath(reinterpret_cast<const wchar_t*>(exe.utf16()));
            link->SetArguments(reinterpret_cast<const wchar_t*>(args.utf16()));
            link->SetWorkingDirectory(reinterpret_cast<const wchar_t*>(
                QDir::toNativeSeparators(QCoreApplication::applicationDirPath()).utf16()));
            link->SetDescription(reinterpret_cast<const wchar_t*>(description.utf16()));
            link->SetIconLocation(reinterpret_cast<const wchar_t*>(exe.utf16()), 0);
            Microsoft::WRL::ComPtr<IPersistFile> file;
            if (SUCCEEDED(link.As(&file))) {
                const QString native = QDir::toNativeSeparators(linkPath);
                ok = SUCCEEDED(file->Save(reinterpret_cast<const wchar_t*>(native.utf16()), TRUE));
            }
        }
    }
    if (SUCCEEDED(init))
        CoUninitialize();
    return ok;
}
#endif

QString safeFileName(QString name)
{
    static const QString forbidden = QStringLiteral("<>:\"/\\|?*");
    for (QChar& c : name)
        if (forbidden.contains(c) || c < QChar(32))
            c = QLatin1Char('_');
    return name.trimmed().isEmpty() ? QStringLiteral("host") : name.trimmed();
}

QVariantList plansToList(const QList<WorkspaceScreenPlan>& plans)
{
    QVariantList list;
    for (const WorkspaceScreenPlan& p : plans) {
        list.append(QVariantMap {
            {"index", p.index}, {"monitor", p.clientMonitor}, {"key", p.monitorKey},
            {"width", p.width}, {"height", p.height}, {"fps", p.fps},
            {"hdr", p.hdr}, {"yuv444", p.yuv444},
            {"hostX", p.hostRect.x()}, {"hostY", p.hostRect.y()},
            {"hostWidth", p.hostRect.width()}, {"hostHeight", p.hostRect.height()},
        });
    }
    return list;
}

} // namespace

WorkspaceManager::WorkspaceManager(QObject* parent)
    : QObject(parent)
{
}

WorkspaceManager* WorkspaceManager::get(QQmlEngine* engine)
{
    static WorkspaceManager* s_Instance = nullptr;
    if (s_Instance == nullptr) {
        s_Instance = new WorkspaceManager();
        if (engine != nullptr)
            QQmlEngine::setObjectOwnership(s_Instance, QQmlEngine::CppOwnership);
    }
    return s_Instance;
}

QList<WorkspaceMonitor> WorkspaceManager::currentMonitors()
{
    QList<WorkspaceMonitor> monitors;
#ifdef Q_OS_WIN32
    const QList<QPoint> hdr = hdrOutputOrigins();
#else
    const QList<QPoint> hdr;
#endif
    const QScreen* primary = QGuiApplication::primaryScreen();
    for (QScreen* screen : QGuiApplication::screens()) {
        WorkspaceMonitor m;
        // On Windows Qt keeps each screen's native top-left and scales only its size.
        const QRect logical = screen->geometry();
        const qreal dpr = screen->devicePixelRatio();
        m.geometry = QRect(logical.topLeft(),
                           QSize(qRound(logical.width() * dpr), qRound(logical.height() * dpr)));
        m.refreshHz = qMax(1, qRound(screen->refreshRate()));
        m.primary = screen == primary;
        m.hdr = hdr.contains(logical.topLeft());
        const QString model = screen->model().trimmed();
        const QString serial = screen->serialNumber().trimmed();
        m.key = !model.isEmpty() && !serial.isEmpty() ? model + QLatin1Char('#') + serial
                                                      : screen->name();
        const QString maker = screen->manufacturer().trimmed();
        // Windows' own monitor name ("LG TV SSCR2"), as Display Settings shows it. Qt's
        // manufacturer() is a slice of the EDID text ("ek Ltd" for Samsung): not shown.
        m.label = screen->name().isEmpty() ? model : screen->name();
        qInfo() << "[workspace] monitor" << screen->name() << "maker" << maker << "model" << model
                 << "serial" << serial << m.geometry << m.refreshHz << "Hz hdr" << m.hdr;
        monitors.append(m);
    }
    // Two identical monitors without serial numbers would share a key: keep them apart.
    for (int i = 0; i < monitors.size(); i++)
        for (int j = 0; j < i; j++)
            if (monitors[j].key == monitors[i].key)
                monitors[i].key += QStringLiteral("@%1,%2").arg(monitors[i].geometry.x()).arg(monitors[i].geometry.y());
    return monitors;
}

QVariantList WorkspaceManager::monitors() const
{
    QVariantList list;
    int index = 0;
    for (const WorkspaceMonitor& m : currentMonitors()) {
        list.append(QVariantMap {
            {"index", index++}, {"key", m.key}, {"label", m.label},
            {"x", m.geometry.x()}, {"y", m.geometry.y()},
            {"width", m.geometry.width()}, {"height", m.geometry.height()},
            {"refreshHz", m.refreshHz}, {"hdr", m.hdr}, {"primary", m.primary},
        });
    }
    return list;
}

WorkspaceConfig WorkspaceManager::loadConfig(const QString& hostUuid)
{
    QSettings settings;
    return WorkspaceConfig::fromMap(settings.value(settingsKey(hostUuid)).toMap());
}

bool WorkspaceManager::hasSavedConfig(const QString& hostUuid) const
{
    QSettings settings;
    return settings.contains(settingsKey(hostUuid));
}

QVariantMap WorkspaceManager::config(const QString& hostUuid) const
{
    return loadConfig(hostUuid).reconciled(currentMonitors()).toMap();
}

void WorkspaceManager::saveConfig(const QString& hostUuid, const QVariantMap& config)
{
    if (hostUuid.isEmpty() || MultiScreenOptions::readOnlyProcess())
        return;
    QSettings settings;
    settings.setValue(settingsKey(hostUuid), WorkspaceConfig::fromMap(config).toMap());
}

QVariantList WorkspaceManager::preview(const QString& hostUuid, const QVariantMap& config) const
{
    Q_UNUSED(hostUuid);
    return plansToList(WorkspacePlanner::planScreens(WorkspaceConfig::fromMap(config), currentMonitors()));
}

NvApp WorkspaceManager::remoteMonitorApp(const NvComputer* computer)
{
    if (computer != nullptr) {
        QReadLocker lock(&computer->lock);
        for (const NvApp& app : computer->appList)
            if (hostControlKind(app.id, app.uuid, app.name) == HostControl::RemoteMonitor)
                return app;
    }
    NvApp monitor;
    monitor.id = MultiScreenOptions::kRemoteMonitorAppId;
    monitor.uuid = QString::fromLatin1(MultiScreenOptions::kRemoteMonitorUuid);
    monitor.name = QStringLiteral("Remote Monitor");
    return monitor;
}

Session* WorkspaceManager::createSession(ComputerManager* manager, const QString& hostUuid)
{
    m_LastError.clear();
    if (manager == nullptr) {
        m_LastError = tr("StreamLight is still starting up.");
        return nullptr;
    }
    for (NvComputer* computer : manager->getComputers()) {
        if (computer->uuid == hostUuid)
            return createSession(computer);
    }
    m_LastError = tr("This host is no longer in the list.");
    return nullptr;
}

Session* WorkspaceManager::createSession(NvComputer* computer)
{
    m_LastError.clear();
    if (m_ActiveCoordinators > 0) {
        m_LastError = tr("The previous Workspace is still closing. Try again in a moment.");
        return nullptr;
    }
    if (computer->multiScreenVersion <= 0) {
        m_LastError = tr("This host does not support Workspaces. It needs the Vibepollo build with multi-screen support.");
        return nullptr;
    }
    if (computer->currentGameId != 0) {
        m_LastError = tr("A game is running on this host. Quit it before starting the Workspace: a Workspace and a game never run at the same time.");
        return nullptr;
    }

    const QList<WorkspaceMonitor> monitors = currentMonitors();
    const WorkspaceConfig config = loadConfig(computer->uuid).reconciled(monitors);
    const int hostMax = computer->multiScreenMax > 0 ? computer->multiScreenMax : MultiScreenOptions::kMaxScreens;
    QList<WorkspaceScreenPlan> plans = WorkspacePlanner::planScreens(config, monitors, hostMax);
    if (plans.isEmpty()) {
        m_LastError = tr("Choose at least one monitor, and a main screen, for this Workspace.");
        return nullptr;
    }

    NvApp app = remoteMonitorApp(computer);
    const WorkspaceScreenPlan& main = plans.first();

    // As a launch from the host page builds it — global ← host profile ← Remote Monitor's
    // own overrides — then the main screen's choices on top. The clone is owned by the Session.
    StreamingPreferences* prefs = AppSettingsManager::get()->buildPrefs(
        StreamingPreferences::get(), computer->uuid, app.id);
    prefs->width = main.width;
    prefs->height = main.height;
    prefs->fps = main.fps;
    prefs->enableHdr = main.hdr;
    prefs->enableYUV444 = main.yuv444;
    prefs->windowMode = StreamingPreferences::WM_FULLSCREEN_DESKTOP;
    prefs->absoluteMouseMode = true;
    // A Workspace is a desktop: the pointer and moving windows must keep up with the hand.
    // V-sync with frame pacing held each frame back for a smooth playout (1-3 frames at 60 Hz),
    // which made the screens whose stream matched their monitor feel slow beside one that ran
    // past it (V-sync is dropped there anyway). Every screen goes the low-delay way.
    prefs->enableVsync = false;
    prefs->framePacingMode = StreamingPreferences::FP_OFF;
    // C3: the main screen forwards the gamepads even while another screen has the focus.
    prefs->backgroundGamepad = true;
    prefs->quitAppAfter = false;
    if (prefs->autoAdjustBitrate) {
        prefs->bitrateKbps = prefs->videoCodecConfig == StreamingPreferences::VCC_FORCE_PYROWAVE
                ? StreamingPreferences::getDefaultPyroWaveBitrate(main.width, main.height, main.fps,
                                                                  main.yuv444, main.hdr)
                : StreamingPreferences::getDefaultBitrate(main.width, main.height, main.fps, main.yuv444);
    }
    MultiScreenOptions ms;
    ms.screenIndex = 0;
    ms.screenCount = plans.size();
    ms.hasRect = true;
    ms.screenRect = main.hostRect;
    ms.hostLayoutSet = true;
    ms.hostLayout = config.layout;
    ms.clientMonitor = main.clientMonitor;
    prefs->multiScreen = ms;

    Session* session = new Session(computer, app, prefs);
    prefs->setParent(session);

    auto* coordinator = new MultiScreenCoordinator(computer, plans, config.layout, config.removeOnEnd, this);
    coordinator->attach(session);
    m_ActiveCoordinators++;
    connect(coordinator, &QObject::destroyed, this, [this]() { m_ActiveCoordinators--; });
    return session;
}

void WorkspaceManager::drain(int timeoutMs)
{
    if (m_ActiveCoordinators <= 0)
        return;
    qInfo() << "[workspace] waiting for" << m_ActiveCoordinators << "Workspace(s) to end";
    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
    QTimer poll;
    connect(&poll, &QTimer::timeout, &loop, [this, &loop]() {
        if (m_ActiveCoordinators <= 0)
            loop.quit();
    });
    timeout.start(timeoutMs);
    poll.start(100);
    loop.exec();
}

bool WorkspaceManager::createDesktopShortcut(const QString& hostUuid, const QString& hostName)
{
#ifdef Q_OS_WIN32
    const QString desktop = QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
    const QString path = QDir(desktop).filePath(
        QStringLiteral("%1 Workspace.lnk").arg(safeFileName(hostName)));
    return writeShortcut(path, hostUuid, tr("Start the StreamLight Workspace for %1").arg(hostName));
#else
    Q_UNUSED(hostUuid);
    Q_UNUSED(hostName);
    return false;
#endif
}

bool WorkspaceManager::startsAtSignIn(const QString& hostUuid) const
{
#ifdef Q_OS_WIN32
    const QString path = startupShortcutPath(hostUuid);
    return !path.isEmpty() && QFile::exists(path);
#else
    Q_UNUSED(hostUuid);
    return false;
#endif
}

bool WorkspaceManager::setStartAtSignIn(const QString& hostUuid, const QString& hostName, bool enabled)
{
#ifdef Q_OS_WIN32
    const QString path = startupShortcutPath(hostUuid);
    if (path.isEmpty())
        return false;
    if (!enabled)
        return !QFile::exists(path) || QFile::remove(path);
    return writeShortcut(path, hostUuid, tr("Start the StreamLight Workspace for %1 at sign-in").arg(hostName));
#else
    Q_UNUSED(hostUuid);
    Q_UNUSED(hostName);
    Q_UNUSED(enabled);
    return false;
#endif
}
