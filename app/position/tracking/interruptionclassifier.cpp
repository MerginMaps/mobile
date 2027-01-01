/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#include "interruptionclassifier.h"

using Tracking::InterruptionCause;

namespace InterruptionClassifier
{
  InterruptionCause classify( std::optional<InterruptionCause> recordedCause, const std::optional<ExitInfo> &exitInfo, const ContextFlags &flags )
  {
    Q_UNUSED( flags )

    if ( recordedCause.has_value() && *recordedCause != InterruptionCause::Unknown )
      return *recordedCause;

    if ( exitInfo.has_value() )
      return causeFromExitReason( exitInfo->reason );

    return InterruptionCause::Unknown;
  }

  InterruptionCause causeFromExitReason( int reason )
  {
    switch ( reason )
    {
      case AndroidExitReason::Crash:
      case AndroidExitReason::CrashNative:
      case AndroidExitReason::Anr:
        return InterruptionCause::Crash;

      case AndroidExitReason::LowMemory:
        return InterruptionCause::LowMemory;

      case AndroidExitReason::PackageUpdated:
        return InterruptionCause::AppUpdate;

      case AndroidExitReason::Signaled:
      case AndroidExitReason::Other:
      case AndroidExitReason::ExcessiveResourceUsage:
      case AndroidExitReason::Freezer:
      case AndroidExitReason::UserRequested: // a recorded user close has already won in classify()
        return InterruptionCause::KilledBySystem;

      case AndroidExitReason::PermissionChange:
        return InterruptionCause::PermissionRevoked;

      case AndroidExitReason::UserStopped: // force stop from Settings
        return InterruptionCause::UserClose;

      default:
        return InterruptionCause::Unknown;
    }
  }
}
