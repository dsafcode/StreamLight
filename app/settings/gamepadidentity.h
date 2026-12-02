#pragma once

#include <QSettings>
#include <QString>

#include <cstdint>

/**
 * What a controller tells the host it is (multi-screen plan, C2/C4).
 *
 * The host picks the pad it emulates from the arrival event's type and capabilities. Some pads
 * report a type that hides what they can do — an 8BitDo with gyro shows up as a Switch Pro or
 * an Xbox pad depending on its mode — so each controller model can be told to appear as a
 * DualSense (motion and touchpad through), a Switch Pro or an Xbox pad. Auto keeps what SDL
 * detected, exactly as before.
 *
 * Saved per model (USB vendor and product id), not per port or session: the same pad gets the
 * same answer wherever it is plugged in.
 *
 * Values match LI_CTYPE_* through toArrivalType(); the header has no SDL or Limelight types so
 * the unit tests can use it on its own.
 */
namespace GamepadIdentity
{

enum Appearance
{
    Auto = 0,
    DualSense = 1,
    SwitchPro = 2,
    Xbox = 3,
};

// Limelight.h: LI_CTYPE_UNKNOWN 0, XBOX 1, PS 2, NINTENDO 3 — repeated so this header stands alone.
constexpr uint8_t kTypeXbox = 0x01;
constexpr uint8_t kTypePlayStation = 0x02;
constexpr uint8_t kTypeNintendo = 0x03;

inline QString settingsKey(uint16_t vendorId, uint16_t productId)
{
    return QStringLiteral("gamepadAppearance/%1_%2")
        .arg(vendorId, 4, 16, QLatin1Char('0'))
        .arg(productId, 4, 16, QLatin1Char('0'));
}

inline Appearance appearance(uint16_t vendorId, uint16_t productId)
{
    QSettings settings;
    const int v = settings.value(settingsKey(vendorId, productId), int(Auto)).toInt();
    return (v >= Auto && v <= Xbox) ? Appearance(v) : Auto;
}

inline void setAppearance(uint16_t vendorId, uint16_t productId, Appearance value)
{
    QSettings settings;
    if (value == Auto)
        settings.remove(settingsKey(vendorId, productId));
    else
        settings.setValue(settingsKey(vendorId, productId), int(value));
}

/** The arrival type to send: the detected one for Auto, the chosen one otherwise. */
inline uint8_t toArrivalType(Appearance value, uint8_t detected)
{
    switch (value) {
    case DualSense: return kTypePlayStation;
    case SwitchPro: return kTypeNintendo;
    case Xbox:      return kTypeXbox;
    case Auto:
    default:        return detected;
    }
}

/**
 * Steam Input's virtual controller ("Steam Virtual Gamepad", 28de:11ff). When Steam wraps a pad
 * for StreamLight, the host gets Steam's translation — no gyro, no touchpad, wrong glyphs —
 * instead of the pad itself. Steam Input belongs on the host; on this client it should be off
 * for StreamLight (C4).
 */
inline bool isSteamVirtualPad(uint16_t vendorId, uint16_t productId)
{
    return vendorId == 0x28de && productId == 0x11ff;
}

/** The Steam Input notice is shown once; Settings keeps saying it while it applies. */
inline bool steamNoticeShown()
{
    QSettings settings;
    return settings.value(QStringLiteral("gamepadAppearance/steamNoticeShown"), false).toBool();
}

inline void markSteamNoticeShown()
{
    QSettings settings;
    settings.setValue(QStringLiteral("gamepadAppearance/steamNoticeShown"), true);
}

} // namespace GamepadIdentity
