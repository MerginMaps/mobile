/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#ifndef INTERRUPTIONCLASSIFIER_H
#define INTERRUPTIONCLASSIFIER_H

#include <QString>

#include <optional>

#include "trackingtypes.h"

/**
 * Decides why a tracking session was interrupted, when the controller finds a session whose
 * tracking provider is gone. Pure functions, no state.
 *
 * Reboot is never decided here: the Android boot receiver records it itself.
 */
namespace InterruptionClassifier
{
  //! Android ApplicationExitInfo.REASON_* values
  namespace AndroidExitReason
  {
    constexpr int Unknown = 0;
    constexpr int ExitSelf = 1;
    constexpr int Signaled = 2;
    constexpr int LowMemory = 3;
    constexpr int Crash = 4;
    constexpr int CrashNative = 5;
    constexpr int Anr = 6;
    constexpr int InitializationFailure = 7;
    constexpr int PermissionChange = 8;
    constexpr int ExcessiveResourceUsage = 9;
    constexpr int UserRequested = 10;
    constexpr int UserStopped = 11;
    constexpr int DependencyDied = 12;
    constexpr int Other = 13;
    constexpr int Freezer = 14;
    constexpr int PackageStateChange = 15;
    constexpr int PackageUpdated = 16;
  }

  //! The system's record of how the tracking provider's process ended (Android 11+)
  struct ExitInfo
  {
    int reason = AndroidExitReason::Unknown;
    int status = 0;
    QString description;
  };

  //! What was known about the device when the session was interrupted
  struct ContextFlags
  {
    std::optional<bool> batteryOptimized;
    std::optional<bool> powerSave;
  };

  /**
   * Returns the interruption cause:
   * 1. a cause the tracking provider recorded itself wins (user_close, permission_revoked, location_off, ...);
   * 2. otherwise the Android exit reason, if any;
   * 3. otherwise unknown.
   * The context flags don't change the cause; they're stored with it.
   */
  Tracking::InterruptionCause classify( std::optional<Tracking::InterruptionCause> recordedCause,
                                        const std::optional<ExitInfo> &exitInfo,
                                        const ContextFlags &flags );

  //! Maps an Android exit reason alone
  Tracking::InterruptionCause causeFromExitReason( int reason );
}

#endif // INTERRUPTIONCLASSIFIER_H
