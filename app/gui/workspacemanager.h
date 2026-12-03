#pragma once

#include <QObject>
#include <QQmlEngine>
#include <QVariantList>
#include <QVariantMap>

#include "backend/nvapp.h"
#include "streaming/workspaceplan.h"

class ComputerManager;
class NvComputer;
class Session;

/**
 * The Workspace dashboard's backend (multi-screen plan, B3): the client's monitors as Windows
 * arranges them, each host's saved Workspace, and the one-click start.
 *
 * A Workspace streams Remote Monitor once per chosen client monitor. Screen 0 — the main
 * screen, which plays the audio and forwards the gamepads — is an ordinary Session returned to
 * QML for the usual StreamSegue; the MultiScreenCoordinator created beside it starts the other
 * screens once it is connected.
 *
 * ⚠️ Shown only for hosts that report MultiScreenVersion (NvComputer::multiScreenVersion), and a
 * Workspace never starts while this client is running a game on that host: the two would fight
 * over the same desktop.
 */
class WorkspaceManager : public QObject
{
    Q_OBJECT
    // STREAMLIGHT_WORKSPACE_PREVIEW=1: the Workspace tile on every paired host, to look at the
    // dashboard without a multi-screen host. Starting still needs one.
    // =2 also opens the dashboard for the first host a few seconds after start (screenshots).
    Q_PROPERTY(bool previewAllHosts READ previewAllHosts CONSTANT)
    Q_PROPERTY(bool previewOpen READ previewOpen CONSTANT)
    Q_PROPERTY(bool readOnlyProcess READ readOnlyProcess CONSTANT)

public:
    bool previewAllHosts() const { return qEnvironmentVariableIntValue("STREAMLIGHT_WORKSPACE_PREVIEW") >= 1; }
    bool previewOpen() const { return qEnvironmentVariableIntValue("STREAMLIGHT_WORKSPACE_PREVIEW") == 2; }
    bool readOnlyProcess() const { return MultiScreenOptions::readOnlyProcess(); }

    static WorkspaceManager* get(QQmlEngine* engine = nullptr);

    /** Client monitors: key, label, x, y, width, height (physical), refreshHz, hdr, primary. */
    Q_INVOKABLE QVariantList monitors() const;

    /** The host's Workspace against the monitors connected now (see WorkspaceConfig::reconciled). */
    Q_INVOKABLE QVariantMap config(const QString& hostUuid) const;
    Q_INVOKABLE void saveConfig(const QString& hostUuid, const QVariantMap& config);
    Q_INVOKABLE bool hasSavedConfig(const QString& hostUuid) const;

    /** The screens a start would open, in order: index, monitor, width, height, fps, hostRect. */
    Q_INVOKABLE QVariantList preview(const QString& hostUuid, const QVariantMap& config) const;

    /**
     * Screen 0's session for the saved Workspace, with its coordinator attached; null with
     * lastError() set when it cannot start (no monitor chosen, a game running, host offline).
     */
    Q_INVOKABLE Session* createSession(ComputerManager* manager, const QString& hostUuid);
    Session* createSession(NvComputer* computer);
    Q_INVOKABLE QString lastError() const { return m_LastError; }

    /** `StreamLight.exe workspace <host>`, on the desktop or started at sign-in. */
    Q_INVOKABLE bool createDesktopShortcut(const QString& hostUuid, const QString& hostName);
    Q_INVOKABLE bool startsAtSignIn(const QString& hostUuid) const;
    Q_INVOKABLE bool setStartAtSignIn(const QString& hostUuid, const QString& hostName, bool enabled);

    /** Remote Monitor in this host's list, or by its fixed identity when the list hides it. */
    static NvApp remoteMonitorApp(const NvComputer* computer);

    /** Waits, up to timeoutMs, for every Workspace to finish ending. For main()'s way out. */
    void drain(int timeoutMs);

    static QList<WorkspaceMonitor> currentMonitors();
    static WorkspaceConfig loadConfig(const QString& hostUuid);

private:
    explicit WorkspaceManager(QObject* parent = nullptr);

    QString m_LastError;
    int m_ActiveCoordinators = 0;
};
