#pragma once

#include <QList>
#include <QRect>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <algorithm>
#include <climits>
#include <cstdlib>

#include "multiscreenoptions.h"

/**
 * A Workspace, as the dashboard keeps it (multi-screen plan, B2/B3): which client monitors take
 * part, which one is the main screen, and each screen's stream settings. Plain values with no
 * Qt GUI types, so the unit tests can drive every rule here without a display.
 *
 * Terms:
 *   monitor — a client monitor, as QGuiApplication::screens() lists it.
 *   screen  — one stream of the Workspace. Screen 0 is the main screen: it plays the audio and
 *             forwards the gamepads, and it runs in the process the user started.
 */

/** One client monitor, in physical pixels (native position and size). */
struct WorkspaceMonitor
{
    // Stable across restarts and re-plugging: model + serial, or Windows' name without them.
    QString key;
    QString label;
    QRect geometry;
    int refreshHz = 60;
    bool hdr = false;
    bool primary = false;
};

/** The saved settings for one monitor. */
struct WorkspaceScreenSetting
{
    QString key;
    bool enabled = true;
    int width = 0;
    int height = 0;
    int fps = 0;
    bool hdr = false;
    bool yuv444 = false;

    QVariantMap toMap() const
    {
        return {
            {"key", key}, {"enabled", enabled}, {"width", width}, {"height", height},
            {"fps", fps}, {"hdr", hdr}, {"yuv444", yuv444},
        };
    }

    static WorkspaceScreenSetting fromMap(const QVariantMap& m)
    {
        WorkspaceScreenSetting s;
        s.key = m.value("key").toString();
        s.enabled = m.value("enabled", true).toBool();
        s.width = m.value("width").toInt();
        s.height = m.value("height").toInt();
        s.fps = m.value("fps").toInt();
        s.hdr = m.value("hdr").toBool();
        s.yuv444 = m.value("yuv444").toBool();
        return s;
    }

    /** The monitor's own mode: what a screen streams until the user picks otherwise. */
    static WorkspaceScreenSetting forMonitor(const WorkspaceMonitor& monitor)
    {
        WorkspaceScreenSetting s;
        s.key = monitor.key;
        s.width = monitor.geometry.width();
        s.height = monitor.geometry.height();
        s.fps = monitor.refreshHz > 0 ? monitor.refreshHz : 60;
        s.hdr = monitor.hdr;
        return s;
    }
};

/** One host's Workspace. */
struct WorkspaceConfig
{
    MultiScreenOptions::HostLayout layout = MultiScreenOptions::HL_EXCLUSIVE;
    // End the host's virtual screens with the Workspace (Disconnect Monitor), so the host's
    // own monitors come back. Off keeps them for the next start, as Remote Monitor always has.
    bool removeOnEnd = true;
    QString mainKey;
    QList<WorkspaceScreenSetting> screens;

    QVariantMap toMap() const
    {
        QVariantList list;
        for (const WorkspaceScreenSetting& s : screens)
            list.append(s.toMap());
        return {
            {"layout", MultiScreenOptions::layoutName(layout)},
            {"removeOnEnd", removeOnEnd},
            {"mainKey", mainKey},
            {"screens", list},
        };
    }

    static WorkspaceConfig fromMap(const QVariantMap& m)
    {
        WorkspaceConfig c;
        MultiScreenOptions::parseLayout(m.value("layout").toString(), c.layout);
        c.removeOnEnd = m.value("removeOnEnd", true).toBool();
        c.mainKey = m.value("mainKey").toString();
        for (const QVariant& v : m.value("screens").toList())
            c.screens.append(WorkspaceScreenSetting::fromMap(v.toMap()));
        return c;
    }

    const WorkspaceScreenSetting* find(const QString& key) const
    {
        for (const WorkspaceScreenSetting& s : screens)
            if (s.key == key)
                return &s;
        return nullptr;
    }

    /** Every monitor on, the primary one as the main screen, each at its own mode. */
    static WorkspaceConfig defaults(const QList<WorkspaceMonitor>& monitors)
    {
        WorkspaceConfig c;
        for (const WorkspaceMonitor& m : monitors) {
            c.screens.append(WorkspaceScreenSetting::forMonitor(m));
            if (m.primary)
                c.mainKey = m.key;
        }
        if (c.mainKey.isEmpty() && !monitors.isEmpty())
            c.mainKey = monitors.first().key;
        return c;
    }

    /**
     * This config against the monitors connected now: one setting per monitor in their order,
     * a monitor seen for the first time defaulting to its own mode (and off, once a Workspace
     * was saved: plugging in a TV must not grow the Workspace by itself), settings for absent
     * monitors kept so they come back with it, and a main screen that is connected and on.
     */
    WorkspaceConfig reconciled(const QList<WorkspaceMonitor>& monitors) const
    {
        if (screens.isEmpty())
            return defaults(monitors);

        WorkspaceConfig c = *this;
        c.screens.clear();
        for (const WorkspaceMonitor& m : monitors) {
            const WorkspaceScreenSetting* saved = find(m.key);
            WorkspaceScreenSetting s = saved ? *saved : WorkspaceScreenSetting::forMonitor(m);
            if (!saved)
                s.enabled = false;
            if (s.width <= 0 || s.height <= 0) {
                s.width = m.geometry.width();
                s.height = m.geometry.height();
            }
            if (s.fps <= 0)
                s.fps = m.refreshHz > 0 ? m.refreshHz : 60;
            c.screens.append(s);
        }
        for (const WorkspaceScreenSetting& s : screens) {
            bool connected = false;
            for (const WorkspaceMonitor& m : monitors)
                connected = connected || m.key == s.key;
            if (!connected)
                c.screens.append(s);
        }

        const auto usable = [&](const QString& key) {
            for (int i = 0; i < monitors.size(); i++)
                if (monitors[i].key == key)
                    return c.screens[i].enabled;
            return false;
        };
        if (!usable(c.mainKey)) {
            c.mainKey.clear();
            for (int i = 0; i < monitors.size() && c.mainKey.isEmpty(); i++)
                if (c.screens[i].enabled)
                    c.mainKey = monitors[i].key;
        }
        return c;
    }
};

/** One screen of a Workspace about to start. */
struct WorkspaceScreenPlan
{
    int index = 0;          // 0 = main screen
    int clientMonitor = 0;  // index into the monitor list (QGuiApplication::screens())
    QString monitorKey;
    int width = 0;
    int height = 0;
    int fps = 0;
    bool hdr = false;
    bool yuv444 = false;
    // Where this screen sits on the host, relative to screen 0's top-left corner.
    QRect hostRect;
};

namespace WorkspacePlanner
{

/**
 * The host-side rectangles: the client arrangement copied to the host, so moving the pointer
 * off the right edge of one client monitor lands on the host display that is shown on the
 * monitor to its right. Screen 0 is at (0,0). The others are placed outward from it, nearest
 * first, each touching the already placed neighbour it touches on the desk (on the side that
 * faces the main monitor), its offset along that edge scaled by the neighbour's stream size
 * over its monitor size. Streams of any size keep the desk's order this way; scaling the
 * offsets from the main monitor alone let a full-size laptop screen land on top of its
 * scaled-down neighbour. Anything still overlapping is pushed further out on its side.
 */
inline void mirrorClientArrangement(QList<WorkspaceScreenPlan>& plans, const QList<WorkspaceMonitor>& monitors)
{
    if (plans.isEmpty())
        return;
    enum Side { Left, Right, Above, Below };
    const auto clientOf = [&](int i) { return monitors.at(plans[i].clientMonitor).geometry; };
    const QRect mainClient = clientOf(0);
    const auto sideOf = [&](const QRect& c) {
        if (c.x() + c.width() <= mainClient.x())
            return Left;
        if (c.x() >= mainClient.x() + mainClient.width())
            return Right;
        return c.center().y() < mainClient.center().y() ? Above : Below;
    };
    // Distance between two rectangles' edges (0 when they touch or overlap) on each axis.
    const auto gapX = [](const QRect& a, const QRect& b) {
        return (std::max)({0, b.x() - (a.x() + a.width()), a.x() - (b.x() + b.width())});
    };
    const auto gapY = [](const QRect& a, const QRect& b) {
        return (std::max)({0, b.y() - (a.y() + a.height()), a.y() - (b.y() + b.height())});
    };

    QList<int> order;
    for (int i = 1; i < plans.size(); i++)
        order.append(i);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        return gapX(clientOf(a), mainClient) + gapY(clientOf(a), mainClient) <
               gapX(clientOf(b), mainClient) + gapY(clientOf(b), mainClient);
    });

    plans[0].hostRect = QRect(0, 0, plans[0].width, plans[0].height);
    QList<int> placed {0};
    for (int i : std::as_const(order)) {
        const QRect client = clientOf(i);
        const Side side = sideOf(client);

        // The placed neighbour on the side facing the main monitor (the main one at worst).
        int anchor = 0;
        int best = INT_MAX;
        for (int p : std::as_const(placed)) {
            const QRect pc = clientOf(p);
            const bool facing = side == Left ? pc.center().x() > client.center().x()
                              : side == Right ? pc.center().x() < client.center().x()
                              : side == Above ? pc.center().y() > client.center().y()
                                              : pc.center().y() < client.center().y();
            const int score = gapX(pc, client) + gapY(pc, client);
            if (facing && score < best) {
                best = score;
                anchor = p;
            }
        }
        const QRect a = plans[anchor].hostRect;
        const QRect ac = clientOf(anchor);
        const double sx = ac.width() > 0 ? double(a.width()) / ac.width() : 1.0;
        const double sy = ac.height() > 0 ? double(a.height()) / ac.height() : 1.0;

        QRect r(0, 0, plans[i].width, plans[i].height);
        if (side == Left || side == Right) {
            r.moveLeft(side == Left ? a.x() - r.width() : a.x() + a.width());
            // Keep at least one row shared with the neighbour, so the pointer can cross.
            const int y = a.y() + qRound((client.y() - ac.y()) * sy);
            r.moveTop(std::clamp(y, a.y() - r.height() + 1, a.y() + a.height() - 1));
        }
        else {
            r.moveTop(side == Above ? a.y() - r.height() : a.y() + a.height());
            const int x = a.x() + qRound((client.x() - ac.x()) * sx);
            r.moveLeft(std::clamp(x, a.x() - r.width() + 1, a.x() + a.width() - 1));
        }

        // Still overlapping (two monitors stacked on one side): further out on that side.
        for (int pass = 0; pass <= placed.size(); pass++) {
            bool moved = false;
            for (int p : std::as_const(placed)) {
                const QRect& other = plans[p].hostRect;
                if (!r.intersects(other))
                    continue;
                if (side == Left)
                    r.moveLeft(other.x() - r.width());
                else if (side == Right)
                    r.moveLeft(other.x() + other.width());
                else if (side == Above)
                    r.moveTop(other.y() - r.height());
                else
                    r.moveTop(other.y() + other.height());
                moved = true;
            }
            if (!moved)
                break;
        }
        plans[i].hostRect = r;
        placed.append(i);
    }
}

/**
 * The screens to start, main screen first, then the others left to right (top to bottom on
 * a tie), each with its saved mode. Empty when the main screen is not connected or not on.
 * When more monitors are enabled than maxScreens allows, keeps the ones nearest to main so
 * the remaining screens stay contiguous.
 */
inline QList<WorkspaceScreenPlan> planScreens(const WorkspaceConfig& config,
                                              const QList<WorkspaceMonitor>& monitors,
                                              int maxScreens = MultiScreenOptions::kMaxScreens)
{
    const WorkspaceConfig c = config.reconciled(monitors);
    QList<int> order;
    int mainMonitor = -1;
    for (int i = 0; i < monitors.size(); i++) {
        if (!c.screens[i].enabled)
            continue;
        if (monitors[i].key == c.mainKey)
            mainMonitor = i;
        else
            order.append(i);
    }
    if (mainMonitor < 0)
        return {};
    const int limit = std::clamp(maxScreens, 1, MultiScreenOptions::kMaxScreens);
    if (order.size() + 1 > limit) {
        const QRect mainGeom = monitors[mainMonitor].geometry;
        const auto gapX = [](const QRect& a, const QRect& b) {
            return (std::max)({0, b.x() - (a.x() + a.width()), a.x() - (b.x() + b.width())});
        };
        const auto gapY = [](const QRect& a, const QRect& b) {
            return (std::max)({0, b.y() - (a.y() + a.height()), a.y() - (b.y() + b.height())});
        };
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
            const QRect ra = monitors[a].geometry, rb = monitors[b].geometry;
            const int da = gapX(ra, mainGeom) + gapY(ra, mainGeom);
            const int db = gapX(rb, mainGeom) + gapY(rb, mainGeom);
            if (da != db)
                return da < db;
            return ra.x() != rb.x() ? ra.x() < rb.x() : ra.y() < rb.y();
        });
        while (order.size() > limit - 1)
            order.removeLast();
    }
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        const QRect ra = monitors[a].geometry, rb = monitors[b].geometry;
        return ra.x() != rb.x() ? ra.x() < rb.x() : ra.y() < rb.y();
    });
    order.prepend(mainMonitor);

    QList<WorkspaceScreenPlan> plans;
    for (int monitor : std::as_const(order)) {
        const WorkspaceScreenSetting& s = c.screens[monitor];
        WorkspaceScreenPlan p;
        p.index = plans.size();
        p.clientMonitor = monitor;
        p.monitorKey = s.key;
        p.width = s.width;
        p.height = s.height;
        p.fps = s.fps;
        p.hdr = s.hdr;
        p.yuv444 = s.yuv444;
        plans.append(p);
    }
    mirrorClientArrangement(plans, monitors);
    return plans;
}

/** The options for screen k's own process: `StreamLight.exe stream <host> "Remote Monitor" …`. */
inline QStringList childArguments(const QString& host, const WorkspaceScreenPlan& plan, int screenCount,
                                  MultiScreenOptions::HostLayout layout, const QString& workspaceId)
{
    QStringList args {
        QStringLiteral("stream"), host, QStringLiteral("Remote Monitor"),
        QStringLiteral("--screen-index"), QString::number(plan.index),
        QStringLiteral("--screen-count"), QString::number(screenCount),
        QStringLiteral("--screen-rect"), MultiScreenOptions::formatRect(plan.hostRect),
        QStringLiteral("--screen-host-layout"), MultiScreenOptions::layoutName(layout),
        QStringLiteral("--client-monitor"), QString::number(plan.clientMonitor),
        QStringLiteral("--resolution"), QStringLiteral("%1x%2").arg(plan.width).arg(plan.height),
        QStringLiteral("--fps"), QString::number(plan.fps),
        plan.hdr ? QStringLiteral("--hdr") : QStringLiteral("--no-hdr"),
        plan.yuv444 ? QStringLiteral("--yuv444") : QStringLiteral("--no-yuv444"),
        QStringLiteral("--display-mode"), QStringLiteral("borderless"),
        // Low delay, as the main screen (WorkspaceManager::createSession).
        QStringLiteral("--no-vsync"), QStringLiteral("--no-frame-pacing"),
        QStringLiteral("--no-audio"),
        QStringLiteral("--no-gamepads"),
        QStringLiteral("--multiscreen-child"),
    };
    if (!workspaceId.isEmpty())
        args << QStringLiteral("--workspace-id") << workspaceId;
    return args;
}

} // namespace WorkspacePlanner
