#pragma once

#include <QRect>
#include <QString>
#include <QStringList>

/**
 * One screen of a Workspace: several streams from one host, one per client monitor, that
 * together show the host as an extended desktop (multi-screen plan, B1).
 *
 * Moonlight's connection code keeps its state in globals, so every screen is its own
 * StreamLight process: screen 0 runs in the process the user started, and the coordinator
 * (multiscreencoordinator.h) starts one `stream` child per extra monitor with these options on
 * its command line.
 *
 * ⚠️ In memory only, like every other `stream` option: StreamingPreferences carries one of these
 * for the session it builds, but save() never writes it and the GUI never reads it, so a
 * Workspace can never leak into an ordinary Play or Resume.
 *
 * Host side (Vibepollo `multiscreen`): /launch takes screenIndex, screenCount, screenRect and
 * screenHostLayout; screen k ≥ 1 gets its own virtual display under the key "<uuid>#screen<k>",
 * and only the Remote Monitor control accepts k ≥ 1.
 */
struct MultiScreenOptions
{
    enum HostLayout
    {
        HL_EXCLUSIVE, // the Workspace screens are the host's only displays
        HL_EXTENDED,  // the Workspace screens sit beside the host's own monitors
    };

    // multi_screen::max_screens on the host: one key per virtual display slot.
    static constexpr int kMaxScreens = 8;
    // Host /launch limits (multi_screen::max_rect_extent / max_rect_offset).
    static constexpr int kMaxRectExtent = 16384;
    static constexpr int kMaxRectOffset = 100000;

    // Remote Monitor, as remote_session.h names it: once screen 0 owns a monitor, the host's
    // app list for this client shrinks to Resume + Disconnect Monitor, so the extra screens
    // launch it by these fixed identities instead of finding it by name.
    static constexpr int kRemoteMonitorAppId = 2147483505;
    static constexpr int kDisconnectMonitorAppId = 2147483502;
    static constexpr const char* kRemoteMonitorUuid = "9a1c5a25-58fe-40e0-b9aa-7d3f00000005";
    static constexpr const char* kDisconnectMonitorUuid = "9a1c5a25-58fe-40e0-b9aa-7d3f00000002";

    // -1: an ordinary stream, and every other field is ignored.
    int screenIndex = -1;
    int screenCount = 0;
    bool hasRect = false;
    QRect screenRect;
    bool hostLayoutSet = false;
    HostLayout hostLayout = HL_EXCLUSIVE;
    // Index into QGuiApplication::screens() for the window; -1 = where the UI was.
    int clientMonitor = -1;
    bool noAudio = false;
    bool noGamepads = false;
    // Started by the coordinator: no history, settings or play time is written.
    bool child = false;
    // The coordinator's local server ("StreamLight-Workspace-<id>"), empty when standalone.
    QString workspaceId;

    bool isActive() const { return screenIndex >= 0; }
    bool isSubScreen() const { return screenIndex >= 1; }

    /**
     * Shares the pointer with other Workspace windows: absolute mouse and no pointer lock, so the
     * cursor can cross from one client monitor to the next the way it does on the host.
     */
    bool sharesPointer() const { return child || (isActive() && screenCount > 1); }

    static QString layoutName(HostLayout layout)
    {
        return layout == HL_EXTENDED ? QStringLiteral("extended") : QStringLiteral("exclusive");
    }

    static bool parseLayout(const QString& text, HostLayout& out)
    {
        const QString t = text.trimmed().toLower();
        if (t == QLatin1String("exclusive")) { out = HL_EXCLUSIVE; return true; }
        if (t == QLatin1String("extended"))  { out = HL_EXTENDED;  return true; }
        return false;
    }

    static QString formatRect(const QRect& r)
    {
        return QStringLiteral("%1,%2,%3,%4").arg(r.x()).arg(r.y()).arg(r.width()).arg(r.height());
    }

    // "x,y,w,h": integers, w and h positive, all inside the host's limits.
    static bool parseRect(const QString& text, QRect& out)
    {
        const QStringList parts = text.trimmed().split(QLatin1Char(','));
        if (parts.size() != 4)
            return false;
        int v[4];
        for (int i = 0; i < 4; i++) {
            bool ok = false;
            const QString p = parts[i].trimmed();
            if (p.isEmpty() || p.startsWith(QLatin1Char('+')))
                return false;
            v[i] = p.toInt(&ok);
            if (!ok)
                return false;
        }
        if (v[2] <= 0 || v[3] <= 0 || v[2] > kMaxRectExtent || v[3] > kMaxRectExtent)
            return false;
        if (qAbs(v[0]) > kMaxRectOffset || qAbs(v[1]) > kMaxRectOffset)
            return false;
        out = QRect(v[0], v[1], v[2], v[3]);
        return true;
    }

    /** Empty when the combination is valid; otherwise a message for the command line. */
    QString validate() const
    {
        if (!isActive()) {
            if (screenCount > 0 || hasRect || hostLayoutSet)
                return QStringLiteral("--screen-count, --screen-rect and --screen-host-layout need --screen-index");
            if (child)
                return QStringLiteral("--multiscreen-child needs --screen-index");
            return QString();
        }
        if (screenIndex >= kMaxScreens)
            return QStringLiteral("--screen-index must be between 0 and %1").arg(kMaxScreens - 1);
        if (screenCount < 1 || screenCount > kMaxScreens)
            return QStringLiteral("--screen-count must be between 1 and %1").arg(kMaxScreens);
        if (screenIndex >= screenCount)
            return QStringLiteral("--screen-index must be lower than --screen-count");
        return QString();
    }

    /**
     * Appended to /launch (NvHTTP::startApp). Empty for an ordinary stream, so the request
     * the host sees is byte for byte what it was before Workspaces existed.
     */
    QString launchQuery() const
    {
        if (!isActive())
            return QString();
        QString q = QStringLiteral("&screenIndex=%1&screenCount=%2").arg(screenIndex).arg(screenCount);
        if (hasRect)
            q += QStringLiteral("&screenRect=") + formatRect(screenRect);
        if (hostLayoutSet)
            q += QStringLiteral("&screenHostLayout=") + layoutName(hostLayout);
        return q;
    }

    /**
     * True in a process started with --multiscreen-child. Such a process saves no host list,
     * settings or history: those belong to the main screen's process, and two processes
     * rewriting the saved host list at once could lose it.
     */
    static bool& readOnlyProcess()
    {
        static bool readOnly = false;
        return readOnly;
    }

    /** The coordinator's server name for a Workspace id (the parent's process id). */
    static QString serverName(const QString& id)
    {
        return QStringLiteral("StreamLight-Workspace-") + id;
    }
};
