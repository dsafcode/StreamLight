#pragma once

#include <QList>
#include <QRect>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <algorithm>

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
 * monitor to its right. Offsets are measured from the main monitor and scaled by its stream
 * size over its monitor size; anything the scaling made overlap is pushed out along the side
 * it is on. Screen 0 is always at (0,0).
 */
inline void mirrorClientArrangement(QList<WorkspaceScreenPlan>& plans, const QList<WorkspaceMonitor>& monitors)
{
    if (plans.isEmpty())
        return;
    const QRect main = monitors.at(plans.first().clientMonitor).geometry;
    const double sx = main.width() > 0 ? double(plans.first().width) / main.width() : 1.0;
    const double sy = main.height() > 0 ? double(plans.first().height) / main.height() : 1.0;

    QList<QRect> placed;
    QList<QRect> placedClient;
    for (WorkspaceScreenPlan& plan : plans) {
        const QRect client = monitors.at(plan.clientMonitor).geometry;
        QRect r(qRound((client.x() - main.x()) * sx), qRound((client.y() - main.y()) * sy),
                plan.width, plan.height);
        for (int pass = 0; pass < placed.size() * 2 + 1; pass++) {
            bool moved = false;
            for (int j = 0; j < placed.size(); j++) {
                const QRect& other = placed[j];
                if (!r.intersects(other))
                    continue;
                // Push out on the side the client monitor is on, as the desk has them: beside it
                // if the two monitors do not overlap horizontally, else above or below.
                const QRect& otherClient = placedClient[j];
                if (client.right() < otherClient.left())
                    r.moveLeft(other.x() - r.width());
                else if (client.left() > otherClient.right())
                    r.moveLeft(other.x() + other.width());
                else if (client.center().y() < otherClient.center().y())
                    r.moveTop(other.y() - r.height());
                else
                    r.moveTop(other.y() + other.height());
                moved = true;
            }
            if (!moved)
                break;
        }
        plan.hostRect = r;
        placed.append(r);
        placedClient.append(client);
    }
}

/**
 * The screens to start, main screen first, then the others left to right (top to bottom on
 * a tie), each with its saved mode. Empty when the main screen is not connected or not on.
 */
inline QList<WorkspaceScreenPlan> planScreens(const WorkspaceConfig& config, const QList<WorkspaceMonitor>& monitors)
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
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        const QRect ra = monitors[a].geometry, rb = monitors[b].geometry;
        return ra.x() != rb.x() ? ra.x() < rb.x() : ra.y() < rb.y();
    });
    order.prepend(mainMonitor);
    while (order.size() > MultiScreenOptions::kMaxScreens)
        order.removeLast();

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
        QStringLiteral("--no-audio"),
        QStringLiteral("--no-gamepads"),
        QStringLiteral("--multiscreen-child"),
    };
    if (!workspaceId.isEmpty())
        args << QStringLiteral("--workspace-id") << workspaceId;
    return args;
}

} // namespace WorkspacePlanner
