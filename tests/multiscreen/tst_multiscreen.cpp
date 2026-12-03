// Workspace (multi-screen plan, B4): the pure rules behind the `stream` options, the
// dashboard's saved config, the screen order, the host rectangles and the child command line.
#include "streaming/multiscreenoptions.h"
#include "streaming/workspaceplan.h"
#include "settings/gamepadidentity.h"

#include <QtTest>

namespace {

WorkspaceMonitor monitor(const QString& key, int x, int y, int w, int h, int hz, bool hdr, bool primary)
{
    WorkspaceMonitor m;
    m.key = key;
    m.label = key;
    m.geometry = QRect(x, y, w, h);
    m.refreshHz = hz;
    m.hdr = hdr;
    m.primary = primary;
    return m;
}

// The client PC of the plan: an HDR 4K 165 Hz monitor and an SDR 4K 60 Hz one to its left.
QList<WorkspaceMonitor> twoMonitors()
{
    return { monitor("HDR", 0, 0, 3840, 2160, 165, true, true),
             monitor("SDR", -3840, 0, 3840, 2160, 60, false, false) };
}

} // namespace

class TestMultiScreen : public QObject
{
    Q_OBJECT

private slots:
    void inactiveOptionsAddNothingToLaunch()
    {
        MultiScreenOptions ms;
        QVERIFY(!ms.isActive());
        QVERIFY(!ms.sharesPointer());
        QCOMPARE(ms.launchQuery(), QString());
        QCOMPARE(ms.validate(), QString());
    }

    void launchQueryCarriesEveryField()
    {
        MultiScreenOptions ms;
        ms.screenIndex = 1;
        ms.screenCount = 2;
        ms.hasRect = true;
        ms.screenRect = QRect(-3840, 0, 3840, 2160);
        ms.hostLayoutSet = true;
        ms.hostLayout = MultiScreenOptions::HL_EXTENDED;
        QCOMPARE(ms.validate(), QString());
        QCOMPARE(ms.launchQuery(),
                 QStringLiteral("&screenIndex=1&screenCount=2&screenRect=-3840,0,3840,2160&screenHostLayout=extended"));
        QVERIFY(ms.isSubScreen());
        QVERIFY(ms.sharesPointer());
    }

    void singleScreenWorkspaceKeepsPointerLock()
    {
        MultiScreenOptions ms;
        ms.screenIndex = 0;
        ms.screenCount = 1;
        QVERIFY(ms.isActive());
        QVERIFY(!ms.sharesPointer());
        ms.child = true;
        QVERIFY(ms.sharesPointer());
    }

    void validateRejectsBadCombinations()
    {
        MultiScreenOptions ms;
        ms.screenCount = 2;
        QVERIFY(!ms.validate().isEmpty());          // count without index
        ms = {};
        ms.child = true;
        QVERIFY(!ms.validate().isEmpty());          // child without index
        ms = {};
        ms.screenIndex = 2;
        ms.screenCount = 2;
        QVERIFY(!ms.validate().isEmpty());          // index must be below count
        ms.screenIndex = MultiScreenOptions::kMaxScreens;
        ms.screenCount = MultiScreenOptions::kMaxScreens;
        QVERIFY(!ms.validate().isEmpty());          // past the host slots
        ms.screenIndex = 7;
        ms.screenCount = 9;
        QVERIFY(!ms.validate().isEmpty());
        ms.screenCount = 8;
        QCOMPARE(ms.validate(), QString());
    }

    void parseRect_data()
    {
        QTest::addColumn<QString>("text");
        QTest::addColumn<bool>("ok");
        QTest::newRow("plain") << "0,0,1920,1080" << true;
        QTest::newRow("negative offset") << "-3840,0,3840,2160" << true;
        QTest::newRow("spaces") << " 10 , 20 , 30 , 40 " << true;
        QTest::newRow("three parts") << "0,0,1920" << false;
        QTest::newRow("zero width") << "0,0,0,1080" << false;
        QTest::newRow("too wide") << "0,0,16385,1080" << false;
        QTest::newRow("offset too far") << "100001,0,10,10" << false;
        QTest::newRow("plus sign") << "+1,0,10,10" << false;
        QTest::newRow("letters") << "a,0,10,10" << false;
        QTest::newRow("empty part") << "0,,10,10" << false;
    }

    void parseRect()
    {
        QFETCH(QString, text);
        QFETCH(bool, ok);
        QRect r;
        QCOMPARE(MultiScreenOptions::parseRect(text, r), ok);
    }

    void rectRoundTrip()
    {
        QRect r;
        QVERIFY(MultiScreenOptions::parseRect(MultiScreenOptions::formatRect(QRect(-5, 7, 1280, 720)), r));
        QCOMPARE(r, QRect(-5, 7, 1280, 720));
    }

    void layoutNames()
    {
        MultiScreenOptions::HostLayout l = MultiScreenOptions::HL_EXCLUSIVE;
        QVERIFY(MultiScreenOptions::parseLayout(" Extended ", l));
        QCOMPARE(l, MultiScreenOptions::HL_EXTENDED);
        QVERIFY(MultiScreenOptions::parseLayout("exclusive", l));
        QCOMPARE(l, MultiScreenOptions::HL_EXCLUSIVE);
        QVERIFY(!MultiScreenOptions::parseLayout("beside", l));
        QCOMPARE(MultiScreenOptions::layoutName(MultiScreenOptions::HL_EXTENDED), QStringLiteral("extended"));
    }

    void defaultsUseEachMonitorsOwnMode()
    {
        const WorkspaceConfig c = WorkspaceConfig::defaults(twoMonitors());
        QCOMPARE(c.mainKey, QStringLiteral("HDR"));
        QCOMPARE(c.screens.size(), 2);
        QCOMPARE(c.screens[0].fps, 165);
        QVERIFY(c.screens[0].hdr);
        QCOMPARE(c.screens[1].fps, 60);
        QVERIFY(!c.screens[1].hdr);
        QVERIFY(c.screens[1].enabled);
        QVERIFY(!c.screens[0].yuv444);
        QVERIFY(c.removeOnEnd);
        QCOMPARE(c.layout, MultiScreenOptions::HL_EXCLUSIVE);
    }

    void configRoundTripsThroughVariantMap()
    {
        WorkspaceConfig c = WorkspaceConfig::defaults(twoMonitors());
        c.layout = MultiScreenOptions::HL_EXTENDED;
        c.removeOnEnd = false;
        c.screens[1].yuv444 = true;
        c.screens[1].width = 2560;
        c.screens[1].height = 1440;
        const WorkspaceConfig back = WorkspaceConfig::fromMap(c.toMap());
        QCOMPARE(back.layout, MultiScreenOptions::HL_EXTENDED);
        QVERIFY(!back.removeOnEnd);
        QCOMPARE(back.mainKey, c.mainKey);
        QCOMPARE(back.screens.size(), 2);
        QVERIFY(back.screens[1].yuv444);
        QCOMPARE(back.screens[1].width, 2560);
    }

    void reconcileAddsNewMonitorsOffAndKeepsAbsentOnes()
    {
        WorkspaceConfig saved = WorkspaceConfig::defaults(twoMonitors());
        saved.screens[1].fps = 30;
        QList<WorkspaceMonitor> now = twoMonitors();
        now.removeLast();
        now.append(monitor("TV", 3840, 0, 1920, 1080, 60, false, false));
        const WorkspaceConfig c = saved.reconciled(now);
        QCOMPARE(c.screens.size(), 3);              // HDR, TV (new), SDR kept for later
        QCOMPARE(c.screens[1].key, QStringLiteral("TV"));
        QVERIFY(!c.screens[1].enabled);             // a new monitor does not join by itself
        QCOMPARE(c.screens[2].key, QStringLiteral("SDR"));
        QCOMPARE(c.screens[2].fps, 30);
        QCOMPARE(c.mainKey, QStringLiteral("HDR"));
    }

    void reconcileMovesMainWhenItsMonitorIsGone()
    {
        WorkspaceConfig saved = WorkspaceConfig::defaults(twoMonitors());
        QList<WorkspaceMonitor> now = twoMonitors();
        now.removeFirst();                          // the main monitor is unplugged
        const WorkspaceConfig c = saved.reconciled(now);
        QCOMPARE(c.mainKey, QStringLiteral("SDR"));
    }

    void planPutsMainFirstThenLeftToRight()
    {
        QList<WorkspaceMonitor> monitors = twoMonitors();
        monitors.append(monitor("RIGHT", 3840, 0, 1920, 1080, 60, false, false));
        WorkspaceConfig c = WorkspaceConfig::defaults(monitors);
        const QList<WorkspaceScreenPlan> plans = WorkspacePlanner::planScreens(c, monitors);
        QCOMPARE(plans.size(), 3);
        QCOMPARE(plans[0].monitorKey, QStringLiteral("HDR"));
        QCOMPARE(plans[0].index, 0);
        QCOMPARE(plans[1].monitorKey, QStringLiteral("SDR"));
        QCOMPARE(plans[2].monitorKey, QStringLiteral("RIGHT"));
        QCOMPARE(plans[2].clientMonitor, 2);
    }

    void planMirrorsClientArrangement()
    {
        const QList<WorkspaceScreenPlan> plans =
            WorkspacePlanner::planScreens(WorkspaceConfig::defaults(twoMonitors()), twoMonitors());
        QCOMPARE(plans.size(), 2);
        QCOMPARE(plans[0].hostRect, QRect(0, 0, 3840, 2160));
        QCOMPARE(plans[1].hostRect, QRect(-3840, 0, 3840, 2160));   // to the left, as on the desk
    }

    void planResolvesOverlapFromScaledModes()
    {
        // The main monitor streams at 1080p while the other keeps 4K: the scaled offset would
        // put the second screen on top of the first, so it is pushed out to the left.
        WorkspaceConfig c = WorkspaceConfig::defaults(twoMonitors());
        c.screens[0].width = 1920;
        c.screens[0].height = 1080;
        const QList<WorkspaceScreenPlan> plans = WorkspacePlanner::planScreens(c, twoMonitors());
        QCOMPARE(plans[0].hostRect, QRect(0, 0, 1920, 1080));
        QVERIFY(!plans[1].hostRect.intersects(plans[0].hostRect));
        QVERIFY(plans[1].hostRect.right() < plans[0].hostRect.left());
    }

    void planKeepsTheDeskOrderWithAFullSizeLaptopScreen()
    {
        // The desk as reported on 2026-12-02: laptop | U28E590 | LG TV (main). The main and the
        // U28E590 stream at 2560x1440 (scaled from 4K), the laptop at its own 1920x1200.
        QList<WorkspaceMonitor> monitors {
            monitor("LG", 0, 0, 3840, 2160, 120, true, true),
            monitor("U28", -3840, 0, 3840, 2160, 60, false, false),
            monitor("LAPTOP", -5760, 406, 1920, 1200, 165, false, false),
        };
        WorkspaceConfig c = WorkspaceConfig::defaults(monitors);
        c.screens[0].width = 2560;
        c.screens[0].height = 1440;
        c.screens[1].width = 2560;
        c.screens[1].height = 1440;
        const QList<WorkspaceScreenPlan> plans = WorkspacePlanner::planScreens(c, monitors);
        QCOMPARE(plans.size(), 3);
        QCOMPARE(plans[0].monitorKey, QStringLiteral("LG"));
        QCOMPARE(plans[0].hostRect, QRect(0, 0, 2560, 1440));
        QCOMPARE(plans[1].monitorKey, QStringLiteral("LAPTOP"));
        QCOMPARE(plans[2].monitorKey, QStringLiteral("U28"));
        QCOMPARE(plans[2].hostRect, QRect(-2560, 0, 2560, 1440));       // touching the main
        QCOMPARE(plans[1].hostRect, QRect(-2560 - 1920, 271, 1920, 1200)); // touching the U28
        for (int i = 0; i < plans.size(); i++)
            for (int j = i + 1; j < plans.size(); j++)
                QVERIFY(!plans[i].hostRect.intersects(plans[j].hostRect));
    }

    void planCapsToHostMaxKeepingNearestScreensContiguous()
    {
        QList<WorkspaceMonitor> monitors {
            monitor("LG", 0, 0, 3840, 2160, 120, true, true),
            monitor("U28", -3840, 0, 3840, 2160, 60, false, false),
            monitor("LAPTOP", -5760, 406, 1920, 1200, 165, false, false),
        };
        const QList<WorkspaceScreenPlan> plans =
            WorkspacePlanner::planScreens(WorkspaceConfig::defaults(monitors), monitors, 2);
        QCOMPARE(plans.size(), 2);
        QCOMPARE(plans[0].monitorKey, QStringLiteral("LG"));
        QCOMPARE(plans[1].monitorKey, QStringLiteral("U28"));
        QCOMPARE(plans[1].hostRect, QRect(-3840, 0, 3840, 2160));
    }

    void planPlacesScreensAboveAndRight()
    {
        QList<WorkspaceMonitor> monitors {
            monitor("MAIN", 0, 0, 1920, 1080, 60, false, true),
            monitor("TOP", 0, -1080, 1920, 1080, 60, false, false),
            monitor("RIGHT", 1920, 540, 1280, 1024, 60, false, false),
        };
        const QList<WorkspaceScreenPlan> plans =
            WorkspacePlanner::planScreens(WorkspaceConfig::defaults(monitors), monitors);
        QCOMPARE(plans.size(), 3);
        for (const WorkspaceScreenPlan& p : plans) {
            if (p.monitorKey == QStringLiteral("TOP"))
                QCOMPARE(p.hostRect, QRect(0, -1080, 1920, 1080));
            if (p.monitorKey == QStringLiteral("RIGHT"))
                QCOMPARE(p.hostRect, QRect(1920, 540, 1280, 1024));
        }
    }

    void planEmptyWithoutAnEnabledMain()
    {
        WorkspaceConfig c = WorkspaceConfig::defaults(twoMonitors());
        c.screens[0].enabled = false;
        c.screens[1].enabled = false;
        QVERIFY(WorkspacePlanner::planScreens(c, twoMonitors()).isEmpty());
    }

    void planSkipsDisabledMonitors()
    {
        WorkspaceConfig c = WorkspaceConfig::defaults(twoMonitors());
        c.screens[1].enabled = false;
        const QList<WorkspaceScreenPlan> plans = WorkspacePlanner::planScreens(c, twoMonitors());
        QCOMPARE(plans.size(), 1);
        QCOMPARE(plans[0].monitorKey, QStringLiteral("HDR"));
    }

    void childArgumentsMatchTheStreamOptions()
    {
        const QList<WorkspaceScreenPlan> plans =
            WorkspacePlanner::planScreens(WorkspaceConfig::defaults(twoMonitors()), twoMonitors());
        const QStringList args = WorkspacePlanner::childArguments(
            "host-uuid", plans[1], plans.size(), MultiScreenOptions::HL_EXCLUSIVE, "1234");
        const QStringList expected {
            "stream", "host-uuid", "Remote Monitor",
            "--screen-index", "1", "--screen-count", "2",
            "--screen-rect", "-3840,0,3840,2160",
            "--screen-host-layout", "exclusive",
            "--client-monitor", "1",
            "--resolution", "3840x2160", "--fps", "60",
            "--no-hdr", "--no-yuv444",
            "--display-mode", "borderless",
            "--no-vsync", "--no-frame-pacing",
            "--no-audio", "--no-gamepads", "--multiscreen-child",
            "--workspace-id", "1234",
        };
        QCOMPARE(args, expected);
    }

    void gamepadAppearanceMapsToArrivalTypes()
    {
        using namespace GamepadIdentity;
        QCOMPARE(toArrivalType(Auto, 0x03), uint8_t(0x03));
        QCOMPARE(toArrivalType(Auto, 0x00), uint8_t(0x00));
        QCOMPARE(toArrivalType(DualSense, 0x03), kTypePlayStation);
        QCOMPARE(toArrivalType(SwitchPro, 0x01), kTypeNintendo);
        QCOMPARE(toArrivalType(Xbox, 0x02), kTypeXbox);
        QCOMPARE(settingsKey(0x2dc8, 0x3106), QStringLiteral("gamepadAppearance/2dc8_3106"));
    }

    void steamVirtualPadIsRecognised()
    {
        QVERIFY(GamepadIdentity::isSteamVirtualPad(0x28de, 0x11ff));
        QVERIFY(!GamepadIdentity::isSteamVirtualPad(0x28de, 0x1102)); // a real Steam Controller
        QVERIFY(!GamepadIdentity::isSteamVirtualPad(0x2dc8, 0x11ff));
    }

    void gamepadAppearanceIsSavedPerModel()
    {
        QCoreApplication::setOrganizationName("StreamLightTests");
        QCoreApplication::setApplicationName("tst_multiscreen");
        using namespace GamepadIdentity;
        setAppearance(0x2dc8, 0x3106, DualSense);
        QCOMPARE(appearance(0x2dc8, 0x3106), DualSense);
        QCOMPARE(appearance(0x2dc8, 0x3107), Auto);
        setAppearance(0x2dc8, 0x3106, Auto);
        QCOMPARE(appearance(0x2dc8, 0x3106), Auto);
        QSettings().clear();
    }
};

QTEST_GUILESS_MAIN(TestMultiScreen)
#include "tst_multiscreen.moc"
